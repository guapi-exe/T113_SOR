#include "desk.h"
#include "desk_music.h"
#include "time_zones.h"
#include "desk_printers.h"
#include "desk_clock.h"
#include "desk_weather.h"
#include "desk_links.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int dj_type(const cJSON *v,int type){return v && (v->type & 255)==type;}
cJSON *dj_get(const cJSON *obj,const char *key){
    cJSON *v;if(!dj_type(obj,cJSON_Object))return NULL;
    for(v=obj->child;v;v=v->next)if(v->string&&!strcmp(v->string,key))return v;
    return NULL;
}
const char *dj_str(const cJSON *o,const char *k,const char *fallback){cJSON *v=dj_get(o,k);return dj_type(v,cJSON_String)?v->valuestring:fallback;}
double dj_num(const cJSON *o,const char *k,double fallback){cJSON *v=dj_get(o,k);return dj_type(v,cJSON_Number)&&isfinite(v->valuedouble)?v->valuedouble:fallback;}
int dj_bool(const cJSON *o,const char *k,int fallback){cJSON *v=dj_get(o,k);return dj_type(v,cJSON_True)?1:dj_type(v,cJSON_False)?0:fallback;}
void dj_set(cJSON *o,const char *k,cJSON *v){
    cJSON *it;int i=0;if(!o||!v)return;
    for(it=o->child;it;it=it->next,i++)if(it->string&&!strcmp(it->string,k)){cJSON_DeleteItemFromArray(o,i);break;}
    cJSON_AddItemToObject(o,k,v);
}
cJSON *dj_clone(const cJSON *v){return v?cJSON_Duplicate(v,1):cJSON_CreateObject();}
cJSON *dj_parse(const char *text){
    int depth=0,quoted=0,escape=0;const unsigned char *p=(const unsigned char*)text;
    if(!text||strlen(text)>DESK_MAX_BODY)return NULL;
    for(;*p;p++){
        if(quoted){if(escape)escape=0;else if(*p=='\\')escape=1;else if(*p=='"')quoted=0;else if(*p<32)return NULL;}
        else if(*p=='"')quoted=1;
        else if(*p=='{'||*p=='['){if(++depth>32)return NULL;}
        else if(*p=='}'||*p==']'){if(--depth<0)return NULL;}
    }
    if(quoted||depth)return NULL;
    return cJSON_ParseWithOpts(text,NULL,1);
}
static int fail(char *error,const char *message){snprintf(error,DESK_ERR,"%s",message);return 0;}
static int string_limit(const cJSON *v,const char *key,size_t min,size_t max){const char *s=dj_str(v,key,NULL);return s&&strlen(s)>=min&&strlen(s)<=max;}
static int number_range(const cJSON *v,const char *key,double low,double high){cJSON *n=dj_get(v,key);return dj_type(n,cJSON_Number)&&isfinite(n->valuedouble)&&n->valuedouble>=low&&n->valuedouble<=high;}
static int one_of(const char *v,const char *options){char b[256];const char *start=options,*end;size_t n;if(!v)return 0;do{end=strchr(start,'|');n=end?(size_t)(end-start):strlen(start);if(n<sizeof(b)){memcpy(b,start,n);b[n]=0;if(!strcmp(v,b))return 1;}start=end?end+1:NULL;}while(start);return 0;}
static int color_valid(const char *s){int i;if(!s||strlen(s)!=7||*s!='#')return 0;for(i=1;i<7;i++)if(!isxdigit((unsigned char)s[i]))return 0;return 1;}
int desk_id_valid(const char *s){size_t i,n;if(!s)return 0;n=strlen(s);if(n<2||n>48||s[0]<'a'||s[0]>'z')return 0;for(i=1;i<n;i++)if(!((s[i]>='a'&&s[i]<='z')||(s[i]>='0'&&s[i]<='9')||s[i]=='-'))return 0;return 1;}
int desk_manifest_valid(const cJSON *v,char *error){
    cJSON *a,*it,*other;
    if(!dj_type(v,cJSON_Object)||dj_num(v,"schemaVersion",0)!=1||!desk_id_valid(dj_str(v,"id",NULL)))return fail(error,"Invalid card schemaVersion or id");
    if(!string_limit(v,"name",1,192)||!string_limit(v,"version",0,32)||!string_limit(v,"description",0,2048)||!string_limit(v,"author",0,320)||!string_limit(v,"icon",0,128))return fail(error,"Invalid card metadata");
    if(!one_of(dj_str(v,"category",NULL),"utility|ai|finance|audio|custom")||!color_valid(dj_str(v,"accent",NULL))||strcmp(dj_str(v,"entry",""),"card.lua"))return fail(error,"Invalid category, accent or entry");
    if(!number_range(v,"refreshMs",33,86400000)||floor(dj_num(v,"refreshMs",0))!=dj_num(v,"refreshMs",0))return fail(error,"refreshMs must be 33..86400000");
    a=dj_get(v,"surfaces");if(a){if(!cJSON_IsArray(a)||cJSON_GetArraySize(a)>2)return fail(error,"Invalid card surfaces");for(it=a->child;it;it=it->next){if(!cJSON_IsString(it)||!one_of(it->valuestring,"preview|detail"))return fail(error,"Invalid card surface");for(cJSON *prior=a->child;prior!=it;prior=prior->next)if(!strcmp(prior->valuestring,it->valuestring))return fail(error,"Duplicate card surface");}}
    a=dj_get(v,"permissions");if(!dj_type(a,cJSON_Array)||cJSON_GetArraySize(a)>8)return fail(error,"Invalid permissions");
    for(it=a->child;it;it=it->next){
        if(!dj_type(it,cJSON_String)||!one_of(it->valuestring,"clock|clock.control|notes.local|printer.local|ai.usage|conversations.summary|stocks.quote|audio.level|system.info|storage.state"))return fail(error,"Unknown permission");
        if(!strcmp(it->valuestring,"printer.local")&&strcmp(dj_str(v,"id",""),"printers"))return fail(error,"Printer permission is reserved for the built-in card");
        for(other=it->next;other;other=other->next)if(dj_type(other,cJSON_String)&&!strcmp(it->valuestring,other->valuestring))return fail(error,"Duplicate permission");
    }
    a=dj_get(v,"settings");if(!dj_type(a,cJSON_Array)||cJSON_GetArraySize(a)>32)return fail(error,"Invalid settings schema");
    for(it=a->child;it;it=it->next)if(!string_limit(it,"key",1,64)||!string_limit(it,"label",0,256)||!one_of(dj_str(it,"type",NULL),"string|number|boolean|select"))return fail(error,"Invalid setting definition");
    return 1;
}
int desk_settings_valid(const cJSON *v,char *error){
    cJSON *a,*it;double rotation=dj_num(v,"rotation",-1);
    if(!dj_type(v,cJSON_Object)||!one_of(dj_str(v,"mode",NULL),"cards|wired|wireless"))return fail(error,"Invalid display mode");
    if(!number_range(v,"brightness",5,100)||!number_range(v,"carouselSeconds",2,86400)||!number_range(v,"fpsLimit",1,60))return fail(error,"Invalid brightness, carousel interval or FPS limit");
    if(dj_get(v,"speakerVolume")&&(!number_range(v,"speakerVolume",0,100)||floor(dj_num(v,"speakerVolume",-1))!=dj_num(v,"speakerVolume",-1)))return fail(error,"Invalid speaker volume");
    if(rotation!=0&&rotation!=90&&rotation!=180&&rotation!=270)return fail(error,"Invalid rotation");
    if(!one_of(dj_str(v,"theme",NULL),"dark|light")||!one_of(dj_str(v,"layout",NULL),"single|grid"))return fail(error,"Invalid theme or layout");
    a=dj_get(v,"appearance");
    if(a){
        if(!cJSON_IsObject(a)||cJSON_GetArraySize(a)>6)return fail(error,"Invalid appearance");
        for(it=a->child;it;it=it->next){
            const char *key=it->string,*str=it->valuestring;
            if(!strcmp(key,"accent")||!strcmp(key,"tint")){
                if(!cJSON_IsString(it)||(*str&&!color_valid(str)))return fail(error,"Invalid theme colour");
            }else if(!strcmp(key,"shade")){
                if(!cJSON_IsNumber(it)||it->valuedouble<0||it->valuedouble>100||floor(it->valuedouble)!=it->valuedouble)return fail(error,"Invalid wallpaper shade");
            }else if(!strcmp(key,"wallpaper")){
                if(!cJSON_IsString(it)||(*str&&(strlen(str)!=64||strspn(str,"0123456789abcdef")!=64)))return fail(error,"Invalid wallpaper id");
            }else if(!strcmp(key,"motion")){
                if(!cJSON_IsString(it)||!one_of(str,"fluid|quick|reduced"))return fail(error,"Invalid motion");
            }else if(!strcmp(key,"radius")){
                if(!cJSON_IsNumber(it)||(it->valuedouble!=10&&it->valuedouble!=20&&it->valuedouble!=30))return fail(error,"Invalid corner radius");
            }else return fail(error,"Unknown appearance field");
            for(cJSON *prev=a->child;prev!=it;prev=prev->next)if(!strcmp(prev->string,key))return fail(error,"Repeated appearance field");
        }
    }
    if(!desk_zone_find(dj_str(v,"timeZone",NULL)))return fail(error,"Unknown IANA time zone");
    if(!desk_id_valid(dj_str(v,"activeCardId",NULL)))return fail(error,"Invalid activeCardId");
    a=dj_get(v,"gridLayout");
    if(a){
        if(!cJSON_IsObject(a)||cJSON_GetArraySize(a)>2)return fail(error,"Invalid home grids");
        for(cJSON *g=a->child;g;g=g->next){
            int side=!strcmp(g->string,"portrait");
            if((!side&&strcmp(g->string,"landscape"))||!cJSON_IsObject(g)||cJSON_GetArraySize(g)>DESK_MAX_CARDS||dj_get(a,g->string)!=g)return fail(error,"Invalid grid");
            for(it=g->child;it;it=it->next){
                double anchor=dj_num(it,"cell",-1);const char *shape=dj_str(it,"size","");
                if(!desk_id_valid(it->string)||dj_get(g,it->string)!=it||!cJSON_IsObject(it)||cJSON_GetArraySize(it)!=2||
                   !(anchor>=0&&anchor<256&&floor(anchor)==anchor))return fail(error,"Invalid tile placement");
                int pos=(int)anchor%4;
                if(!((!side&&!strcmp(shape,"small"))||(!side&&!strcmp(shape,"tall")&&pos<2)||
                   (!strcmp(shape,"wide")&&!(pos%2))||(!strcmp(shape,"full")&&!pos)))return fail(error,"Invalid tile footprint");
            }
        }
    }
    a=dj_get(v,"cardSpans");
    if(a){
        if(!cJSON_IsObject(a)||cJSON_GetArraySize(a)>DESK_MAX_CARDS)return fail(error,"Invalid tile count");
        for(it=a->child;it;it=it->next)if(!desk_id_valid(it->string)||!cJSON_IsNumber(it)||
            (it->valuedouble!=1&&it->valuedouble!=2&&it->valuedouble!=4))return fail(error,"Invalid tile size");
    }
    if(dj_get(v,"quietNotifications")&&!cJSON_IsBool(dj_get(v,"quietNotifications")))return fail(error,"Invalid quiet setting");
    a=dj_get(v,"cardOrder");if(!dj_type(a,cJSON_Array)||cJSON_GetArraySize(a)>DESK_MAX_CARDS)return fail(error,"Invalid cardOrder");
    for(it=a->child;it;it=it->next)if(!dj_type(it,cJSON_String)||!desk_id_valid(it->valuestring))return fail(error,"Invalid cardOrder id");
    if(!dj_get(v,"carouselEnabled")||!dj_get(v,"encoderReversed")||!dj_get(v,"showStatusBar"))return fail(error,"Missing setting flags");
    a=dj_get(v,"secondaryDisplay");
    if(!dj_type(a,cJSON_Object)||!one_of(dj_str(a,"mode",NULL),"wired|wireless")||
       !one_of(dj_str(a,"profile",NULL),"quality|balanced|fast|original")||
       (dj_num(a,"fpsLimit",0)!=30&&dj_num(a,"fpsLimit",0)!=45&&dj_num(a,"fpsLimit",0)!=60))
        return fail(error,"Invalid secondary display mode, profile or FPS limit");
    return desk_display_settings_valid(v,error);
}
int desk_scene_valid(const cJSON *v,char *error){
    if(dj_get(v,"dataStatus")&&!one_of(dj_str(v,"dataStatus",NULL),"loading|ready|cached|stale|offline|error|unconfigured"))return fail(error,"Invalid card status");
    cJSON *nodes,*n,*values,*value;const char *keys[]={"x","y","width","height","fontSize","radius","value","opacity","strokeWidth","rangeMin","rangeMax"};size_t i;
    if(!dj_type(v,cJSON_Object)||!number_range(v,"width",1,4096)||!number_range(v,"height",1,4096)||!color_valid(dj_str(v,"background",NULL)))return fail(error,"Invalid scene dimensions/background");
    nodes=dj_get(v,"nodes");if(!dj_type(nodes,cJSON_Array)||cJSON_GetArraySize(nodes)>256)return fail(error,"Scene requires at most 256 nodes");
    int moving_selectors=0,avatars=0;
    for(n=nodes->child;n;n=n->next){
        if(dj_get(n,"motion")&&(!one_of(dj_str(n,"motion",NULL),"selection|action-focus")||strcmp(dj_str(n,"type",""),"rect")||++moving_selectors>12))return fail(error,"Selection motion requires at most 12 rectangles");
        if(dj_get(n,"focusInset")&&(!number_range(n,"focusInset",0,64)||strcmp(dj_str(n,"motion",""),"action-focus")))return fail(error,"Invalid action focus inset");
        if(!string_limit(n,"id",1,128)||!one_of(dj_str(n,"type",NULL),"text|rect|line|progress|sparkline|bars|icon|avatar|heatmap|usage-chart")||!number_range(n,"x",-4096,8192)||!number_range(n,"y",-4096,8192))return fail(error,"Invalid scene node");
        if(!strcmp(dj_str(n,"type",""),"icon")&&!one_of(dj_str(n,"icon",NULL),"monitor|github|git-merge|git-pull-request|git-commit-horizontal|git-branch|git-fork|star|book-marked|circle-dot|message-square|package|server|hard-drive|lightbulb|house|plug|door-open|pin|layers|bell|power|calendar-days|circle-alert|wifi-off|printer-3d|copy|wifi|sun|volume-2|moon|settings|x|chevron-left|clock|hourglass|timer|alarm-clock|cpu|memory-stick|thermometer|activity|network|file-text|square-check|timer-reset|minus|plus|circle-play|fan|gpu|arrow-down|arrow-up|map-pin|chevron-right|chevron-down|refresh-cw|wind|droplet|waves|thermometer-sun|cloud|cloud-sun|cloud-moon|cloud-rain|cloud-snow|cloud-fog|cloud-lightning|cloud-rain-wind|sunrise|sunset|gauge|eye|search|check|delete|locate-fixed|umbrella|navigation-2|pause|list|layout-grid|maximize|minimize|volume-x|gamepad-2|library|play|heart|info|history|trophy|shuffle|music|skip-back|skip-forward|disc-3|repeat|repeat-1|battery|battery-charging|battery-warning|wx-coast"))return fail(error,"Unknown built-in SVG icon");
        for(i=0;i<sizeof(keys)/sizeof(*keys);i++)if(dj_get(n,keys[i])&&!number_range(n,keys[i],-8192,8192))return fail(error,"Scene contains invalid numeric geometry");
        if(dj_get(n,"text")&&!string_limit(n,"text",0,16384))return fail(error,"Text node exceeds length limit");
        if(dj_get(n,"knobRadius")&&!number_range(n,"knobRadius",0,256))return fail(error,"Invalid slider handle radius");
        if(dj_get(n,"centered")&&!cJSON_IsBool(dj_get(n,"centered")))return fail(error,"Invalid bar alignment");
        if(dj_get(n,"color")&&!color_valid(dj_str(n,"color",NULL)))return fail(error,"Invalid node color");
        if(dj_get(n,"background")&&!color_valid(dj_str(n,"background",NULL)))return fail(error,"Invalid node background");
        values=dj_get(n,"values");if(values){if(!dj_type(values,cJSON_Array)||cJSON_GetArraySize(values)>512)return fail(error,"Too many chart samples");for(value=values->child;value;value=value->next)if(!dj_type(value,cJSON_Number)||!isfinite(value->valuedouble)||fabs(value->valuedouble)>1e12)return fail(error,"Invalid chart sample");}
        if(!strcmp(dj_str(n,"type",""),"avatar")){
            cJSON *parts=dj_get(n,"palette");
            if(++avatars>4||!cJSON_IsArray(parts)||cJSON_GetArraySize(parts)!=4)return fail(error,"Invalid avatar strips");
            cJSON_ArrayForEach(value,parts)if(!cJSON_IsString(value)||strlen(value->valuestring)!=4096||strspn(value->valuestring,"0123456789abcdefABCDEF")!=4096)return fail(error,"Invalid RGB565 avatar");
        }
        if(!strcmp(dj_str(n,"type",""),"heatmap")){
            if(!cJSON_IsArray(values)||cJSON_GetArraySize(values)<1||cJSON_GetArraySize(values)>366)return fail(error,"Invalid annual heatmap length");
            for(value=values->child;value;value=value->next)if(value->valuedouble<0&&value->valuedouble!=-1&&value->valuedouble!=-2)return fail(error,"Invalid heatmap sentinel");else if(value->valuedouble>1)return fail(error,"Heatmap samples must be normalized");
            if(dj_get(n,"startWeekday")&&(!number_range(n,"startWeekday",0,6)||floor(dj_num(n,"startWeekday",0))!=dj_num(n,"startWeekday",0)))return fail(error,"Invalid heatmap weekday");
            if(dj_get(n,"cellGap")&&!number_range(n,"cellGap",0,32))return fail(error,"Invalid heatmap gap");
            cJSON *palette=dj_get(n,"palette");if(palette){if(!cJSON_IsArray(palette)||cJSON_GetArraySize(palette)!=5)return fail(error,"Heatmap requires five colors");for(value=palette->child;value;value=value->next)if(!cJSON_IsString(value)||!color_valid(value->valuestring))return fail(error,"Invalid heatmap color");}
        }
        if(!strcmp(dj_str(n,"type",""),"usage-chart")){
            cJSON *series=dj_get(n,"series");int count=-1;
            if(!cJSON_IsArray(series)||cJSON_GetArraySize(series)>6)return fail(error,"Chart allows at most six series");
            for(cJSON *s=series->child;s;s=s->next){cJSON *samples=dj_get(s,"values");int size=cJSON_GetArraySize(samples);
                if(!string_limit(s,"label",0,80)||!color_valid(dj_str(s,"color",NULL))||!cJSON_IsArray(samples)||size<1||size>366||(count>=0&&count!=size))return fail(error,"Invalid chart series");count=size;
                for(cJSON *p=samples->child;p;p=p->next)if(!cJSON_IsNumber(p)||!isfinite(p->valuedouble)||(p->valuedouble<0&&p->valuedouble!=-1)||p->valuedouble>1)return fail(error,"Chart series must be normalized or unknown");
            }
            if(dj_get(n,"variant")&&!one_of(dj_str(n,"variant",NULL),"stacked|candles"))return fail(error,"Unknown chart variant");
            if(dj_get(n,"bucketSize")&&(!number_range(n,"bucketSize",1,366)||floor(dj_num(n,"bucketSize",1))!=dj_num(n,"bucketSize",1)))return fail(error,"Invalid candle bucket");
        }
        if(dj_get(n,"rangeMin")||dj_get(n,"rangeMax"))if(!number_range(n,"rangeMin",-8192,8192)||!number_range(n,"rangeMax",-8192,8192)||dj_num(n,"rangeMin",0)>=dj_num(n,"rangeMax",0))return fail(error,"Invalid chart range");
        cJSON *xs=dj_get(n,"xValues");if(xs){double previous=-1;if(!dj_type(xs,cJSON_Array)||cJSON_GetArraySize(xs)!=cJSON_GetArraySize(values))return fail(error,"Invalid chart sample positions");
            for(value=xs->child;value;value=value->next){if(!dj_type(value,cJSON_Number)||!isfinite(value->valuedouble)||value->valuedouble<0||value->valuedouble<previous||value->valuedouble>1)return fail(error,"Invalid chart sample position");previous=value->valuedouble;}}
    }
    cJSON *actions=dj_get(v,"actions"),*sc=dj_get(v,"scroll");
    int first=0,end=0;
    if(sc){
        const char *keys[]={"top","height","extent","offset","minOffset","maxOffset","nodeStart","nodeEnd","actionStart","actionEnd"};
        int a[10];
        for(int i=0;i<10;i++){
            double val=dj_num(sc,keys[i],-1);
            if(!number_range(sc,keys[i],0,1048576)||val!=floor(val))return fail(error,"Invalid scroll field");
            a[i]=(int)val;
        }
        if(!desk_id_valid(dj_str(sc,"key",NULL))||a[1]<1||a[0]+a[1]>dj_num(v,"height",0)||a[2]<=a[1]||
            a[4]>a[3]||a[3]>a[5]||a[5]>a[2]-a[1]||a[6]>=a[7]||a[7]>cJSON_GetArraySize(nodes)||
            a[8]>a[9]||a[9]>cJSON_GetArraySize(actions))return fail(error,"Invalid scroll window");
        first=a[8];end=a[9];
    }
    if(actions){
        if(!cJSON_IsArray(actions)||cJSON_GetArraySize(actions)>64)return fail(error,"Scene allows at most 64 actions");
        int tab_count=0,selected_tabs=0,idx=0;
        for(cJSON *a=actions->child;a;a=a->next,idx++){
            int moving=idx>=first&&idx<end;
            if(moving&&(dj_get(a,"tabSelected")||dj_get(a,"navigation")))return fail(error,"Fixed navigation cannot scroll");
            if(!string_limit(a,"id",1,64)||!number_range(a,"x",0,dj_num(v,"width",0))||!number_range(a,"y",moving?-4096:0,moving?8192:dj_num(v,"height",0))||
               !number_range(a,"width",1,dj_num(v,"width",0))||!number_range(a,"height",1,dj_num(v,"height",0))||
               dj_num(a,"x",0)+dj_num(a,"width",0)>dj_num(v,"width",0)||dj_num(a,"y",0)+dj_num(a,"height",0)>(moving?8192:dj_num(v,"height",0)))return fail(error,"Invalid card action bounds");
            if(dj_get(a,"navigation")&&strcmp(dj_str(a,"navigation",""),"home"))return fail(error,"Invalid card navigation");
            const cJSON *tab=dj_get(a,"tabSelected");
            if(tab){
                if(!cJSON_IsBool(tab)||dj_get(a,"navigation")||dj_get(a,"clock")||dj_get(a,"notes")||dj_get(a,"printer"))
                    return fail(error,"A page tab must be a plain card action with a boolean selection");
                tab_count++;
                selected_tabs+=cJSON_IsTrue(tab);
            }
            if(dj_get(a,"clock")&&(!cJSON_IsObject(dj_get(a,"clock"))||dj_get(a,"navigation")))return fail(error,"Invalid clock action");
            if(dj_get(a,"notes")&&(!cJSON_IsObject(dj_get(a,"notes"))||dj_get(a,"navigation")||dj_get(a,"clock")))return fail(error,"Invalid notes action");
            if(dj_get(a,"printer")&&(!cJSON_IsObject(dj_get(a,"printer"))||dj_get(a,"navigation")||dj_get(a,"clock")||dj_get(a,"notes")||dj_get(dj_get(a,"printer"),"secret")))return fail(error,"Invalid printer action");
            for(cJSON *b=actions->child;b!=a;b=b->next)if(!strcmp(dj_str(a,"id",""),dj_str(b,"id","")))return fail(error,"Duplicate card action ID");
        }
        if(tab_count&&selected_tabs!=1)return fail(error,"Page tabs need one selected action");
    }
    return 1;
}
int desk_data_valid(const cJSON *v,char *error){
    if(!dj_type(v,cJSON_Object)||dj_num(v,"schemaVersion",0)!=1||!dj_type(dj_get(v,"usage"),cJSON_Object)||!dj_type(dj_get(v,"conversations"),cJSON_Array)||!dj_type(dj_get(v,"stocks"),cJSON_Array)||!dj_type(dj_get(v,"audio"),cJSON_Object)||!dj_type(dj_get(v,"system"),cJSON_Object))return fail(error,"Invalid DataSnapshot");
    const cJSON *states=dj_get(v,"cardStatus"), *it=NULL;
    if(states){
        if(!cJSON_IsObject(states)||cJSON_GetArraySize(states)>DESK_MAX_CARDS)return fail(error,"Invalid card states");
        cJSON_ArrayForEach(it,states){
            if(!desk_id_valid(it->string)||!cJSON_IsString(it)||!one_of(it->valuestring,"loading|ready|cached|stale|offline|error|unconfigured"))
                return fail(error,"Invalid card state");
        }
    }
    if(cJSON_GetArraySize(dj_get(v,"conversations"))>100||cJSON_GetArraySize(dj_get(v,"stocks"))>50)return fail(error,"Snapshot exceeds record limit");return 1;
}
cJSON *desk_default_settings(void){cJSON *settings=dj_parse("{\"mode\":\"cards\",\"brightness\":35,\"rotation\":0,\"theme\":\"dark\",\"layout\":\"single\",\"activeCardId\":\"clock\",\"cardOrder\":[\"clock\",\"ai-usage\",\"ai-tasks\",\"system\",\"pc-monitor\",\"printers\",\"notes\",\"weather\",\"calendar\",\"music\",\"github\",\"servers\",\"smart-home\",\"smart-slot\"],\"carouselEnabled\":false,\"carouselSeconds\":20,\"fpsLimit\":30,\"encoderReversed\":false,\"showStatusBar\":true,\"timeZone\":\"Asia/Shanghai\"}");desk_settings_migrate(settings);return settings;}
cJSON *desk_default_data(void){return dj_parse("{\"schemaVersion\":1,\"receivedAt\":null,\"usage\":{\"source\":\"none\",\"scope\":\"unconfigured\",\"collectedAt\":null,\"sourceLastEventAt\":null,\"freshness\":\"unconfigured\",\"period\":\"today\",\"timeZone\":\"UTC\",\"requests\":0,\"inputTokens\":0,\"outputTokens\":0,\"cacheReadTokens\":0,\"cacheWriteTokens\":0,\"totalTokens\":0,\"costUsd\":null,\"estimatedCost\":false,\"models\":[],\"daily\":[],\"warnings\":[]},\"conversations\":[],\"stocks\":[],\"audio\":{\"available\":false,\"rms\":0,\"peak\":0,\"bands\":[],\"updatedAt\":null,\"source\":\"unavailable\"},\"system\":{\"cpuPercent\":null,\"memoryUsedMb\":null,\"memoryTotalMb\":null,\"temperatureC\":null,\"uptimeSeconds\":null,\"ipAddress\":null}}");}
int desk_permission(const DeskCard *card,const char *permission){cJSON *a=dj_get(card->manifest,"permissions"),*v;for(v=a?a->child:NULL;v;v=v->next)if(dj_type(v,cJSON_String)&&!strcmp(v->valuestring,permission))return 1;return 0;}
cJSON *desk_context(Desk *d,DeskCard *card){
    cJSON *ctx=cJSON_CreateObject(),*data=desk_default_data();time_t now=time(NULL);struct tm local;char stamp[40];const char *zone=dj_str(d->settings,"timeZone","UTC");int offset=0;
    const char *permissions[]={"ai.usage","conversations.summary","stocks.quote","audio.level","system.info"};const char *fields[]={"usage","conversations","stocks","audio","system"};size_t i;
    if(desk_local_time(zone,now,&local,&offset)){strftime(stamp,sizeof(stamp),"%Y-%m-%dT%H:%M:%S",&local);desk_zone_suffix(offset,stamp+strlen(stamp));}else snprintf(stamp,sizeof(stamp),"1970-01-01T00:00:00Z");
    for(i=0;i<5;i++)if(desk_permission(card,permissions[i])){
        const cJSON *feed=dj_get(d->data,fields[i]);
        /* An invocation ends before the next snapshot is accepted. Keep the
         * immutable annual history in one place until it is converted to Lua. */
        int view=i==0&&card->builtin&&!strcmp(card->id,"ai-usage")&&cJSON_IsObject(feed);
        dj_set(data,fields[i],view?cJSON_CreateObjectReference(feed->child):dj_clone(feed));
    }
    const cJSON *state=dj_get(dj_get(d->data,"cardStatus"),card->id);
    if(cJSON_IsString(state)){
        cJSON *row=cJSON_AddObjectToObject(data,"cardStatus");
        if(row)cJSON_AddStringToObject(row,card->id,state->valuestring);
    }
    dj_set(data,"receivedAt",dj_clone(dj_get(d->data,"receivedAt")));
    if(dj_get(d->data,"demo"))dj_set(data,"demo",cJSON_CreateBool(dj_bool(d->data,"demo",0)));
    cJSON_AddStringToObject(ctx,"now",stamp);cJSON_AddNumberToObject(ctx,"epochSeconds",(double)now);cJSON_AddStringToObject(ctx,"timeZone",zone);
    const DeskZone *tz=desk_zone_find(zone);
    if(tz)cJSON_AddStringToObject(ctx,"timeZoneCity",tz->city);
    if(desk_permission(card,"ai.usage")){
        const DeskZone *usage_zone=desk_zone_find(dj_str(dj_get(data,"usage"),"timeZone",zone));
        int pairs[32],n=desk_zone_window(usage_zone?usage_zone:tz,(int64_t)now,pairs,32);
        if(n)cJSON_AddItemToObject(ctx,"usageTimeOffsets",cJSON_CreateIntArray(pairs,n));
    }
    if(card->builtin&&desk_links_card(card->id))cJSON_AddItemToObject(ctx,"link",desk_links_snapshot(d,card->id));
    if(card->builtin&&!strcmp(card->id,"music"))
        cJSON_AddItemToObject(ctx,"music",desk_music_snapshot(d));
    if(card->builtin&&!strcmp(card->id,"weather"))
        cJSON_AddItemToObject(ctx,"weather",desk_weather_snapshot(d,d->focused||!d->home.enabled));
    if(card->builtin&&!strcmp(card->id,"ai-tasks")&&d->agent_tasks){
        uint64_t age=(desk_millis()-d->agent_tasks_at)/1000;
        cJSON *tasks=dj_clone(d->agent_tasks);
        if(tasks){dj_set(tasks,"age",cJSON_CreateNumber((double)age));cJSON_AddItemToObject(ctx,"agentTasks",tasks);}
    }
    if(card->builtin&&!strcmp(card->id,"pc-monitor")&&d->computer){
        uint64_t t=desk_millis(),age=t>d->computer_at?t-d->computer_at:0;
        if(desk_pc_phase(d,t)){
            cJSON *sample=dj_clone(d->computer);
            if(sample){dj_set(sample,"receivedAgeMs",cJSON_CreateNumber((double)age));cJSON_AddItemToObject(ctx,"computer",sample);}
        }
    }
    if(d->clock&&desk_permission(card,"clock"))cJSON_AddItemToObject(ctx,"clock",desk_clock_snapshot(d->clock,desk_millis(),(int64_t)now,zone));
    if(d->notes&&desk_permission(card,"notes.local"))cJSON_AddItemToObject(ctx,"notes",desk_notes_snapshot(d));
    if(d->focused&&card->builtin&&!strcmp(card->id,"notes"))desk_notes_editor_context(d,ctx);
    if(card->builtin&&!strcmp(card->id,"printers")&&desk_permission(card,"printer.local"))
        cJSON_AddItemToObject(ctx,"printers",desk_printer_card_snapshot(d));
    if(!strcmp(card->id,"clock")&&*d->clock_action_error)cJSON_AddStringToObject(ctx,"actionError",d->clock_action_error);
    cJSON_AddStringToObject(ctx,"theme",dj_str(d->settings,"theme","dark"));cJSON_AddStringToObject(ctx,"locale","zh-CN");
    cJSON_AddNumberToObject(ctx,"width",d->width);cJSON_AddNumberToObject(ctx,"height",d->height);
    cJSON_AddStringToObject(ctx,"surface",d->home.enabled&&!d->focused?"preview":"detail");
    cJSON_AddNumberToObject(ctx,"actionFocus",d->home.option);
    if(d->focused)cJSON_AddItemToObject(ctx,"scrollOffsets",desk_scroll_offsets(d,card->id));
    cJSON_AddItemToObject(ctx,"settings",dj_clone(card->settings));cJSON_AddItemToObject(ctx,"state",desk_permission(card,"storage.state")?dj_clone(card->state):cJSON_CreateObject());
    cJSON_AddItemToObject(ctx,"data",data);cJSON_AddBoolToObject(ctx,"focused",d->focused);return ctx;
}
cJSON *desk_card_json(const DeskCard *card){cJSON *v=cJSON_CreateObject();cJSON_AddItemToObject(v,"manifest",dj_clone(card->manifest));cJSON_AddItemToObject(v,"settings",dj_clone(card->settings));cJSON_AddBoolToObject(v,"enabled",card->enabled);cJSON_AddBoolToObject(v,"builtin",card->builtin);if(*card->error)cJSON_AddStringToObject(v,"lastError",card->error);return v;}
