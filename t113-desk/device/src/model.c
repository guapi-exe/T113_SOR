#include "desk.h"
#include "desk_music.h"
#include "time_zones.h"
#include "desk_printers.h"
#include "desk_clock.h"
#include "desk_weather.h"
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
    if(!desk_zone_find(dj_str(v,"timeZone",NULL)))return fail(error,"Unknown IANA time zone");
    if(!desk_id_valid(dj_str(v,"activeCardId",NULL)))return fail(error,"Invalid activeCardId");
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
    cJSON *nodes,*n,*values,*value;const char *keys[]={"x","y","width","height","fontSize","radius","value","opacity","strokeWidth","rangeMin","rangeMax"};size_t i;
    if(!dj_type(v,cJSON_Object)||!number_range(v,"width",1,4096)||!number_range(v,"height",1,4096)||!color_valid(dj_str(v,"background",NULL)))return fail(error,"Invalid scene dimensions/background");
    nodes=dj_get(v,"nodes");if(!dj_type(nodes,cJSON_Array)||cJSON_GetArraySize(nodes)>256)return fail(error,"Scene requires at most 256 nodes");
    int moving_selectors=0;
    for(n=nodes->child;n;n=n->next){
        if(dj_get(n,"motion")&&(!one_of(dj_str(n,"motion",NULL),"selection|action-focus")||strcmp(dj_str(n,"type",""),"rect")||++moving_selectors>12))return fail(error,"Selection motion requires at most 12 rectangles");
        if(dj_get(n,"focusInset")&&(!number_range(n,"focusInset",0,64)||strcmp(dj_str(n,"motion",""),"action-focus")))return fail(error,"Invalid action focus inset");
        if(!string_limit(n,"id",1,128)||!one_of(dj_str(n,"type",NULL),"text|rect|line|progress|sparkline|bars|icon|heatmap|usage-chart")||!number_range(n,"x",-4096,8192)||!number_range(n,"y",-4096,8192))return fail(error,"Invalid scene node");
        if(!strcmp(dj_str(n,"type",""),"icon")&&!one_of(dj_str(n,"icon",NULL),"monitor|copy|wifi|sun|volume-2|moon|settings|x|chevron-left|clock|hourglass|timer|alarm-clock|cpu|memory-stick|thermometer|activity|network|file-text|square-check|timer-reset|minus|plus|circle-play|fan|gpu|arrow-down|arrow-up|map-pin|chevron-right|chevron-down|refresh-cw|wind|droplet|waves|thermometer-sun|cloud|cloud-sun|cloud-moon|cloud-rain|cloud-snow|cloud-fog|cloud-lightning|cloud-rain-wind|sunrise|sunset|gauge|eye|search|check|delete|locate-fixed|umbrella|navigation-2|pause|list|layout-grid|maximize|minimize|volume-x|gamepad-2|library|play|heart|info|history|trophy|shuffle|music|skip-back|skip-forward|disc-3|repeat|repeat-1|battery|battery-charging|battery-warning|wx-coast"))return fail(error,"Unknown built-in SVG icon");
        for(i=0;i<sizeof(keys)/sizeof(*keys);i++)if(dj_get(n,keys[i])&&!number_range(n,keys[i],-8192,8192))return fail(error,"Scene contains invalid numeric geometry");
        if(dj_get(n,"text")&&!string_limit(n,"text",0,16384))return fail(error,"Text node exceeds length limit");
        if(dj_get(n,"knobRadius")&&!number_range(n,"knobRadius",0,256))return fail(error,"Invalid slider handle radius");
        if(dj_get(n,"centered")&&!cJSON_IsBool(dj_get(n,"centered")))return fail(error,"Invalid bar alignment");
        if(dj_get(n,"color")&&!color_valid(dj_str(n,"color",NULL)))return fail(error,"Invalid node color");
        if(dj_get(n,"background")&&!color_valid(dj_str(n,"background",NULL)))return fail(error,"Invalid node background");
        values=dj_get(n,"values");if(values){if(!dj_type(values,cJSON_Array)||cJSON_GetArraySize(values)>512)return fail(error,"Too many chart samples");for(value=values->child;value;value=value->next)if(!dj_type(value,cJSON_Number)||!isfinite(value->valuedouble)||fabs(value->valuedouble)>1e12)return fail(error,"Invalid chart sample");}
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
    cJSON *actions=dj_get(v,"actions");
    if(actions){
        if(!cJSON_IsArray(actions)||cJSON_GetArraySize(actions)>64)return fail(error,"Scene allows at most 64 actions");
        int tab_count=0,selected_tabs=0;
        for(cJSON *a=actions->child;a;a=a->next){
            if(!string_limit(a,"id",1,64)||!number_range(a,"x",0,dj_num(v,"width",0))||!number_range(a,"y",0,dj_num(v,"height",0))||
               !number_range(a,"width",1,dj_num(v,"width",0))||!number_range(a,"height",1,dj_num(v,"height",0))||
               dj_num(a,"x",0)+dj_num(a,"width",0)>dj_num(v,"width",0)||dj_num(a,"y",0)+dj_num(a,"height",0)>dj_num(v,"height",0))return fail(error,"Invalid card action bounds");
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
    if(cJSON_GetArraySize(dj_get(v,"conversations"))>100||cJSON_GetArraySize(dj_get(v,"stocks"))>50)return fail(error,"Snapshot exceeds record limit");return 1;
}
cJSON *desk_default_settings(void){cJSON *settings=dj_parse("{\"mode\":\"cards\",\"brightness\":35,\"rotation\":0,\"theme\":\"dark\",\"layout\":\"single\",\"activeCardId\":\"clock\",\"cardOrder\":[\"clock\",\"ai-usage\",\"conversations\",\"stocks\",\"system\",\"notes\"],\"carouselEnabled\":false,\"carouselSeconds\":20,\"fpsLimit\":30,\"encoderReversed\":false,\"showStatusBar\":true,\"timeZone\":\"Asia/Shanghai\"}");desk_settings_migrate(settings);return settings;}
cJSON *desk_default_data(void){return dj_parse("{\"schemaVersion\":1,\"receivedAt\":null,\"usage\":{\"source\":\"none\",\"scope\":\"unconfigured\",\"collectedAt\":null,\"sourceLastEventAt\":null,\"freshness\":\"unconfigured\",\"period\":\"today\",\"timeZone\":\"UTC\",\"requests\":0,\"inputTokens\":0,\"outputTokens\":0,\"cacheReadTokens\":0,\"cacheWriteTokens\":0,\"totalTokens\":0,\"costUsd\":null,\"estimatedCost\":false,\"models\":[],\"daily\":[],\"warnings\":[]},\"conversations\":[],\"stocks\":[],\"audio\":{\"available\":false,\"rms\":0,\"peak\":0,\"bands\":[],\"updatedAt\":null,\"source\":\"unavailable\"},\"system\":{\"cpuPercent\":null,\"memoryUsedMb\":null,\"memoryTotalMb\":null,\"temperatureC\":null,\"uptimeSeconds\":null,\"ipAddress\":null}}");}
int desk_permission(const DeskCard *card,const char *permission){cJSON *a=dj_get(card->manifest,"permissions"),*v;for(v=a?a->child:NULL;v;v=v->next)if(dj_type(v,cJSON_String)&&!strcmp(v->valuestring,permission))return 1;return 0;}
cJSON *desk_context(Desk *d,DeskCard *card){
    cJSON *ctx=cJSON_CreateObject(),*data=desk_default_data();time_t now=time(NULL);struct tm local;char stamp[40];const char *zone=dj_str(d->settings,"timeZone","UTC");int offset=0;
    const char *permissions[]={"ai.usage","conversations.summary","stocks.quote","audio.level","system.info"};const char *fields[]={"usage","conversations","stocks","audio","system"};size_t i;
    if(desk_local_time(zone,now,&local,&offset)){strftime(stamp,sizeof(stamp),"%Y-%m-%dT%H:%M:%S",&local);desk_zone_suffix(offset,stamp+strlen(stamp));}else snprintf(stamp,sizeof(stamp),"1970-01-01T00:00:00Z");
    for(i=0;i<5;i++)if(desk_permission(card,permissions[i]))dj_set(data,fields[i],dj_clone(dj_get(d->data,fields[i])));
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
    if(card->builtin&&!strcmp(card->id,"music"))
        cJSON_AddItemToObject(ctx,"music",desk_music_snapshot(d));
    if(card->builtin&&!strcmp(card->id,"weather"))
        cJSON_AddItemToObject(ctx,"weather",desk_weather_snapshot(d,d->focused||!d->home.enabled));
    if(card->builtin&&!strcmp(card->id,"pc-monitor")&&d->computer&&desk_millis()-d->computer_at<9000)
        cJSON_AddItemToObject(ctx,"computer",dj_clone(d->computer));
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
    cJSON_AddItemToObject(ctx,"settings",dj_clone(card->settings));cJSON_AddItemToObject(ctx,"state",desk_permission(card,"storage.state")?dj_clone(card->state):cJSON_CreateObject());
    cJSON_AddItemToObject(ctx,"data",data);cJSON_AddBoolToObject(ctx,"focused",d->focused);return ctx;
}
cJSON *desk_card_json(const DeskCard *card){cJSON *v=cJSON_CreateObject();cJSON_AddItemToObject(v,"manifest",dj_clone(card->manifest));cJSON_AddItemToObject(v,"settings",dj_clone(card->settings));cJSON_AddBoolToObject(v,"enabled",card->enabled);cJSON_AddBoolToObject(v,"builtin",card->builtin);if(*card->error)cJSON_AddStringToObject(v,"lastError",card->error);return v;}
