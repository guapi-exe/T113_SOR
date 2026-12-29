#if defined(__linux__) && defined(DSC_SSH_COMPAT_SHA256) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
/* Network cards. The UI thread owns the configuration, last good values and
 * dynamic card. Workers receive only one private configuration and return a
 * bounded, projected result. No worker may mutate live card state. */
#include "desk_links.h"
#include "desk_clock.h"
#include "desk_music.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#pragma comment(lib,"winhttp.lib")
#elif defined(DESK_WITH_CURL)
#include <pthread.h>
#include <curl/curl.h>
#endif
#define HOST_COUNT 16
#define ENTITY_COUNT 48
#define FEED_GIT 0
#define FEED_HA 1
#define FEED_NODE 2
#define FEED_COUNT (FEED_NODE+HOST_COUNT)
#define TOKEN_LIMIT 1024
#define LINK_MAX_RESPONSE (1024u*1024u)
#define LINK_PRIVATE "links-private.json"
typedef struct Job {
    int index,operation,brightness;
    char entity[96],expected[8],directory[DESK_PATH],public_key[96],observed[56];
    const char *failure,*message;
    cJSON *config,*previous,*output,*catalog;
    unsigned discovery;
#ifdef _WIN32
    HANDLE thread;
    volatile LONG cancel,done;
#elif defined(DESK_WITH_CURL)
    pthread_t thread;
    int cancel,done;
#else
    int done;
#endif
} Job;
typedef struct Feed {
    cJSON *data;
    uint64_t updated,next,requested;
    unsigned failures;
    const char *error;
    Job *job;
    int discard;
    char observed[56];
} Feed;
typedef struct DeskLinks {
    cJSON *config,*slot,*catalog;
    unsigned discovery;
    int discover;
    uint64_t catalog_expiry;
    Feed feed[FEED_COUNT];
    uint64_t slot_at,hold_until,deadline,notice_until,check_at;
    char chosen[24],directory[DESK_PATH],public_key[96];
    int cursor;
    unsigned serial,prompt;
    int target,operation,brightness;
    char expected[8];
    const char *message;
    int network;
} Links;
static int eq(const char *a,const char *b){return a&&b&&!strcmp(a,b);}
static int starts(const char *s,const char *prefix){return !strncmp(s,prefix,strlen(prefix));}
static int has(const cJSON *a,const char *s){
    const cJSON *v;cJSON_ArrayForEach(v,a)if(cJSON_IsString(v)&&eq(v->valuestring,s))return 1;
    return 0;
}
static const char *source_id(int index){return index==FEED_GIT?"github":index==FEED_HA?"smart-home":"servers";}
int desk_links_card(const char *id){return eq(id,"github")||eq(id,"servers")||eq(id,"smart-home")||eq(id,"smart-slot");}
static int safe_text(const char *s,size_t size){
    if(!s||!*s||strlen(s)>size)return 0;
    for(;*s;s++)if((unsigned char)*s<32||*s==127)return 0;
    return 1;
}
static int chars(const char *s,size_t cap,const char *extra){
    if(!safe_text(s,cap))return 0;
    for(;*s;s++)if(!((*s>='a'&&*s<='z')||(*s>='A'&&*s<='Z')||(*s>='0'&&*s<='9')||strchr(extra,*s)))return 0;
    return 1;
}
static int account(const char *s){return chars(s,39,"-")&&*s!='-'&&s[strlen(s)-1]!='-'&&!strstr(s,"--");}
static int repo_name(const char *s){
    const char *slash=strchr(s,'/');char owner[40];
    if(!slash||slash-s>39||!chars(slash+1,100,".-_")||eq(slash+1,".")||eq(slash+1,".."))return 0;
    memcpy(owner,s,slash-s);owner[slash-s]=0;return account(owner);
}
static int entity_kind(const char *s){
    const char *dot=strchr(s,'.');if(!dot||strlen(s)>92||!chars(dot+1,90,"_"))return 0;
    if(starts(s,"light."))return 2;
    if(starts(s,"switch.")||starts(s,"fan."))return 1;
    if(starts(s,"input_boolean.")||starts(s,"humidifier."))return 1;
    if(starts(s,"sensor.")||starts(s,"binary_sensor.")||starts(s,"climate.")||starts(s,"cover.")||starts(s,"media_player.")||
        starts(s,"vacuum.")||starts(s,"air_quality.")||starts(s,"weather.")||starts(s,"device_tracker.")||starts(s,"number."))return 3;
    return 0;
}
/* Accept only literal, canonical LAN origins. No URL credentials, redirects,
 * proxy settings, DNS rebinding, path segments or links to the metadata IP. */
static int origin(const char *s){
    unsigned a,b,c,d,port;char normalized[64],tail;int https=starts(s,"https://");
    if(!starts(s,"http://")&&!https)return 0;
    if(strlen(s)>32||sscanf(s+(https?8:7),"%3u.%3u.%3u.%3u:%5u%c",&a,&b,&c,&d,&port,&tail)!=5)return 0;
    if(!(a==10||(a==172&&b>=16&&b<=31)||(a==192&&b==168)
#ifdef _WIN32
        ||(a==127&&b==0&&c==0&&d==1)
#endif
        )||b>255||c>255||d>255||!port||port>65535)return 0;
    snprintf(normalized,sizeof(normalized),"http%s://%u.%u.%u.%u:%u",https?"s":"",a,b,c,d,port);
    return eq(s,normalized);
}
static int cancelled(Job *j);
#include "links_ssh.inc"
/* The desktop owns SSH authorization. This handle is not an address; it must
 * never be handed to curl, a shell or the on-screen SSH helper. */
static int paired_host(const char *base){
    const char *prefix="desktop-ssh://";
    if(!starts(base,prefix))return 0;
    const char *p=base+strlen(prefix);
    return strlen(p)==32 && strspn(p,"0123456789abcdef")==32;
}
static int paired_config(const cJSON *host){return paired_host(dj_str(host,"base",""));}
static int allowed_icon(const char *s){
    const char *icons[]={"lightbulb","plug","fan","thermometer","droplet","door-open","monitor","house","activity","power","wind","gauge","sun","moon","music","eye","bell","cloud","wifi","cpu"};
    for(size_t i=0;i<sizeof(icons)/sizeof(*icons);i++)if(eq(icons[i],s))return 1;
    return 0;
}
static int allowed_slot(const char *s){return eq(s,"printers")||eq(s,"servers")||eq(s,"timer")||eq(s,"github")||eq(s,"music");}
static cJSON *defaults(void){return dj_parse("{\"revision\":0,\"github\":{},\"servers\":{\"hosts\":[]},\"smart-home\":{\"entities\":[]},\"smart-slot\":{\"sources\":[\"printers\",\"servers\",\"timer\",\"music\",\"github\"],\"hold\":15,\"pin\":\"\"}}");}
/* Project known fields instead of retaining the submitted JSON. A blank token
 * only means keep the existing token when the exact origin is unchanged. */
static cJSON *section(const char *id,const cJSON *v,const cJSON *old){
    if(!cJSON_IsObject(v)||!desk_links_card(id))return NULL;
    cJSON *out=cJSON_CreateObject(),*list,*item;
    if(eq(id,"github")){
        const char *login=dj_str(v,"login",""),*repo=dj_str(v,"repo","");
        if(!*login&&!*repo&&!v->child)return out;
        if(!account(login)||(*repo&&!repo_name(repo)))goto invalid;
        cJSON_AddStringToObject(out,"login",login);if(*repo)cJSON_AddStringToObject(out,"repo",repo);
    }else if(eq(id,"servers")){
        cJSON *hosts=dj_get(v,"hosts");if(!cJSON_IsArray(hosts)||cJSON_GetArraySize(hosts)>HOST_COUNT)goto invalid;
        list=cJSON_AddArrayToObject(out,"hosts");
        cJSON_ArrayForEach(item,hosts){
            const char *base=dj_str(item,"base",""),*mount=dj_str(item,"mount","/"),*name=dj_str(item,"name","");
            int ssh=ssh_config(item),paired=paired_host(base);
            if(paired&&(!ssh_mount(mount)||dj_get(item,"user")||dj_get(item,"fingerprint")))goto invalid;
            if(!safe_text(name,48)||!(paired||(ssh?ssh_origin(base):origin(base)))||*mount!='/'||!safe_text(mount,90)||strpbrk(mount,"\"\\"))goto invalid;
            for(cJSON *other=list->child;other;other=other->next)
                if(eq(name,dj_str(other,"name",""))||(eq(base,dj_str(other,"base",""))&&eq(mount,dj_str(other,"mount",""))))goto invalid;
            cJSON *host=cJSON_CreateObject();cJSON_AddItemToArray(list,host);
            if(ssh){
                const char *user=dj_str(item,"user",""),*pin=dj_str(item,"fingerprint","");
                if(!chars(user,32,"_.-")||*user=='-'||*user=='.'||!ssh_mount(mount)||(*pin&&!pin_valid(pin)))goto invalid;
                cJSON_AddStringToObject(host,"user",user);
                if(*pin)cJSON_AddStringToObject(host,"fingerprint",pin);
            }
            cJSON_AddStringToObject(host,"name",name);cJSON_AddStringToObject(host,"base",base);cJSON_AddStringToObject(host,"mount",mount);
        }
    }else if(eq(id,"smart-home")){
        const char *base=dj_str(v,"base",""),*token=dj_str(v,"token","");
        cJSON *ids=dj_get(v,"entities");if(!cJSON_IsArray(ids)||cJSON_GetArraySize(ids)>ENTITY_COUNT)goto invalid;
        list=cJSON_AddArrayToObject(out,"entities");
        cJSON *options=dj_get(v,"options"),*dest=NULL;
        if(options&&!cJSON_IsObject(options))goto invalid;
        if(!*base&&!*token&&!ids->child)return out;
        if(!*token&&eq(base,dj_str(old,"base","")))token=dj_str(old,"token","");
        if(!origin(base)||!chars(token,TOKEN_LIMIT,"._-+/=")||strlen(token)<16||!ids->child)goto invalid;
        cJSON_AddStringToObject(out,"base",base);cJSON_AddStringToObject(out,"token",token);
        cJSON_ArrayForEach(item,ids){
            if(!cJSON_IsString(item)||!entity_kind(item->valuestring)||has(list,item->valuestring))goto invalid;
            cJSON_AddItemToArray(list,cJSON_CreateString(item->valuestring));
            cJSON *spec=dj_get(options,item->valuestring);
            if(!spec)continue;
            const char *alias=dj_str(spec,"alias",""),*room=dj_str(spec,"room",""),*icon=dj_str(spec,"icon","");
            if(!cJSON_IsObject(spec)||(*alias&&!safe_text(alias,64))||(*room&&!safe_text(room,48))||(*icon&&!allowed_icon(icon)))goto invalid;
            if(!dest)dest=cJSON_AddObjectToObject(out,"options");
            cJSON *cfg=cJSON_AddObjectToObject(dest,item->valuestring);
            if(*alias)cJSON_AddStringToObject(cfg,"alias",alias);
            if(*room)cJSON_AddStringToObject(cfg,"room",room);
            if(*icon)cJSON_AddStringToObject(cfg,"icon",icon);
            if(dj_bool(spec,"favorite",0))cJSON_AddBoolToObject(cfg,"favorite",1);
            if(dj_bool(spec,"readOnly",0))cJSON_AddBoolToObject(cfg,"readOnly",1);
        }
    }else{
        cJSON *ids=dj_get(v,"sources");double hold=dj_num(v,"hold",15);const char *pin=dj_str(v,"pin","");
        if(!cJSON_IsArray(ids)||cJSON_GetArraySize(ids)>5||!isfinite(hold)||floor(hold)!=hold||hold<5||hold>300)goto invalid;
        list=cJSON_AddArrayToObject(out,"sources");
        cJSON_ArrayForEach(item,ids){
            if(!cJSON_IsString(item)||!allowed_slot(item->valuestring)||has(list,item->valuestring))goto invalid;
            cJSON_AddItemToArray(list,cJSON_CreateString(item->valuestring));
        }
        if(*pin&&!eq(pin,"clock")&&!has(list,pin))goto invalid;
        cJSON_AddStringToObject(out,"pin",pin);cJSON_AddNumberToObject(out,"hold",hold);
    }
    return out;
invalid:
    cJSON_Delete(out);return NULL;
}
#include "links_parse.inc"
#include "links_fetch.inc"
#include "desk_printers.h"
static int enabled(Desk *d,const char *id){DeskCard *card=desk_find(d,id);return card&&card->enabled&&card->builtin;}
static cJSON *config_for(Links *l,int i){
    cJSON *v=dj_get(l->config,source_id(i));
    if(i>=FEED_NODE)return cJSON_GetArrayItem(dj_get(v,"hosts"),i-FEED_NODE);
    return dj_get(v,i==FEED_GIT?"login":"base")?v:NULL;
}
static int stale(Feed *f,int i,uint64_t now){
    return !f->updated||f->error||now-f->updated>(i==FEED_GIT?900000:i==FEED_HA?30000:60000);
}
static void note(Links *l,uint64_t now,const char *message){l->message=message;l->notice_until=now+5000;}
static void refresh(Links *l,const char *id,uint64_t now,int reset){
    for(int i=0;i<FEED_COUNT;i++)if(eq(source_id(i),id)){
        Feed *f=&l->feed[i];
        if(reset){
            if(f->job){cancel_job(f->job);f->discard=1;}
            cJSON_Delete(f->data);f->data=NULL;f->updated=0;f->error=NULL;f->failures=0;f->requested=0;f->observed[0]=0;
            if(i==FEED_HA){
                l->operation=0;l->message=NULL;l->serial++;l->discover=0;l->discovery++;
                cJSON_Delete(l->catalog);l->catalog=NULL;
            }
        }
        if(!f->requested||now-f->requested>=(i==FEED_GIT?60000u:2500u)){
            f->next=0;f->requested=now?now:1;
        }
    }
    if(eq(id,"smart-slot")){l->slot_at=0;l->hold_until=0;}
    l->check_at=0;
}
/* Reordering and renaming hosts should not blank every chart. Jobs stay
 * in their original slots until the worker is reaped. Move only the last
 * completed sample, and never across a credential or mount change. */
static void reconfigure_servers(Links *l,const cJSON *next,uint64_t now){
    Feed saved[HOST_COUNT]={0};
    const cJSON *host;int dest=0;
    cJSON_ArrayForEach(host,dj_get(next,"hosts")){
        for(int src=FEED_NODE;src<FEED_COUNT;src++){
            const cJSON *old=config_for(l,src);
            if(!old||!eq(dj_str(old,"base",""),dj_str(host,"base",""))||
               !eq(dj_str(old,"mount","/"),dj_str(host,"mount","/"))||
               !eq(dj_str(old,"user",""),dj_str(host,"user",""))||
               !eq(dj_str(old,"fingerprint",""),dj_str(host,"fingerprint","")))continue;
            saved[dest]=l->feed[src];l->feed[src].data=NULL;
            break;
        }
        dest++;
    }
    refresh(l,"servers",now,1);
    for(int i=0;i<dest;i++){
        Feed *f=&l->feed[FEED_NODE+i];
        f->data=saved[i].data;f->updated=saved[i].updated;
        f->failures=saved[i].failures;f->error=saved[i].error;
        memcpy(f->observed,saved[i].observed,sizeof(f->observed));
    }
}
static int save_config(Desk *d,const char *id,const cJSON *input){
    Links *l=d->links;char path[DESK_PATH],error[DESK_ERR];
    if(eq(id,"smart-home")&&l->feed[FEED_HA].job&&l->feed[FEED_HA].job->operation)return 409;
    cJSON *next=section(id,input,dj_get(l->config,id));if(!next)return 400;
    cJSON *v=dj_clone(l->config);dj_set(v,id,next);
    dj_set(v,"revision",cJSON_CreateNumber(dj_num(l->config,"revision",0)+1));
    snprintf(path,sizeof(path),"%s/" LINK_PRIVATE,d->state_dir);
    if(!desk_write_json(path,v,error)){cJSON_Delete(v);return 500;}
    if(eq(id,"servers"))reconfigure_servers(l,next,desk_millis());
    else refresh(l,id,desk_millis(),1);
    cJSON_Delete(l->config);l->config=v;
    desk_card_invalidate(d,id);
    if(!eq(id,"smart-home")){cJSON_Delete(l->slot);l->slot=NULL;l->slot_at=0;desk_card_invalidate(d,"smart-slot");}
    d->card_redraw_pending=1;return 200;
}
static void load_config(Desk *d){
    char path[DESK_PATH];Links *l=d->links;l->config=defaults();
    snprintf(path,sizeof(path),"%s/" LINK_PRIVATE,d->state_dir);char *text=desk_read(path,64u*1024);
    if(!text)return;
    cJSON *root=dj_parse(text),*key,*next;free(text);
    if(cJSON_IsObject(root)){
        cJSON_ArrayForEach(key,root){
            if(!key->string)continue;
            if(eq(key->string,"revision")){
                double rev=dj_num(root,"revision",0);if(rev>=0&&rev<1e12)dj_set(l->config,"revision",cJSON_CreateNumber(floor(rev)));
            }else if((next=section(key->string,key,NULL)))dj_set(l->config,key->string,next);
        }
    }
    cJSON_Delete(root);
}
void desk_links_init(Desk *d){
    if(d->links||(!desk_find(d,"github")&&!desk_find(d,"servers")&&!desk_find(d,"smart-home")&&!desk_find(d,"smart-slot")))return;
    Links *l=calloc(1,sizeof(*l));if(!l)return;d->links=l;l->serial=1;load_config(d);
    snprintf(l->directory,sizeof(l->directory),"%s",d->state_dir);
#ifdef _WIN32
    l->network=1;
#elif defined(DESK_WITH_CURL)
    l->network=curl_global_init(CURL_GLOBAL_DEFAULT)==CURLE_OK;
#endif
}
void desk_links_close(Desk *d){
    Links *l=d->links;if(!l)return;
    for(int i=0;i<FEED_COUNT;i++)if(l->feed[i].job)cancel_job(l->feed[i].job);
    for(int i=0;i<FEED_COUNT;i++){
        Job *j=l->feed[i].job;if(j){join_job(j);free_job(j);}cJSON_Delete(l->feed[i].data);
    }
#if defined(DESK_WITH_CURL) && !defined(_WIN32)
    if(l->network)curl_global_cleanup();
#endif
    cJSON_Delete(l->catalog);cJSON_Delete(l->config);cJSON_Delete(l->slot);free(l);d->links=NULL;
}
static int start_job(Links *l,int i,uint64_t now,int op,const cJSON *target){
    Feed *f=&l->feed[i];cJSON *config=config_for(l,i);if(!config||f->job||(i>=FEED_NODE&&paired_config(config)))return 0;
    Job *j=calloc(1,sizeof(*j));
    if(j){
        j->config=dj_clone(config);j->index=i;j->operation=op;
        if(i==FEED_HA&&l->discover&&!op)j->discovery=l->discovery;
        if(i>=FEED_NODE||i==FEED_GIT)j->previous=dj_clone(f->data);
        if(i>=FEED_NODE)snprintf(j->directory,sizeof(j->directory),"%s",l->directory);
        if(op){
            snprintf(j->entity,sizeof(j->entity),"%s",dj_str(target,"id",""));
            snprintf(j->expected,sizeof(j->expected),"%s",l->expected);j->brightness=l->brightness;
        }
        if(l->network&&j->config&&run_job(j)){f->job=j;f->requested=now;return 1;}
        free_job(j);
    }
    f->error="采集不可用";f->next=now+60000;return 0;
}
static int finish_job(Links *l,int i,uint64_t now){
    Feed *f=l->feed+i;Job *j=f->job;
    if(!j||!done(j))return 0;
    join_job(j);f->job=NULL;
    if(f->discard){f->discard=0;free_job(j);return 0;}
    unsigned interval=i==FEED_GIT?300000:i==FEED_HA?10000:15000;
    if(*j->public_key)snprintf(l->public_key,sizeof(l->public_key),"%s",j->public_key);
    if(i>=FEED_NODE)snprintf(f->observed,sizeof(f->observed),"%s",j->observed);
    f->error=j->failure;
    if(j->output){
        if(i==FEED_HA)sensor_history(j->output,f->data);
        cJSON_Delete(f->data);f->data=j->output;j->output=NULL;f->updated=now;f->failures=0;
    }else if(f->failures<4)f->failures++;
    f->next=now+((uint64_t)interval<<f->failures);
    if(i==FEED_HA){
        l->serial++;
        if(j->discovery&&j->discovery==l->discovery&&l->discover){
            cJSON_Delete(l->catalog);l->catalog=j->catalog;j->catalog=NULL;l->discover=0;
        }else if(l->discover)f->next=0;
        if(j->message)note(l,now,j->message);
        if(j->operation&&!f->error)f->next=now+1500;
    }
    if(i>=FEED_NODE&&f->data&&!f->error&&!dj_get(f->data,"cpu")&&dj_get(f->data,"cores"))f->next=now+2500;
    free_job(j);return 1;
}
#include "links_slot.inc"
static int watch(Desk *d,int i){
    Links *l=d->links;const char *key=source_id(i);
    if(enabled(d,key))return 1;
    return i!=FEED_HA&&enabled(d,"smart-slot")&&has(dj_get(dj_get(l->config,"smart-slot"),"sources"),key);
}
static int visible(Desk *d,const char *id){
    if(!d->focused&&!eq(dj_str(d->settings,"layout","single"),"single"))return enabled(d,id);
    return eq(id,dj_str(d->settings,"activeCardId",""));
}
int desk_links_tick(Desk *d){
    Links *l=d->links;if(!l)return 0;uint64_t now=desk_millis();
    if(now<l->check_at||d->home.pressed||d->orientation_contact)return 0;
    l->check_at=now+150;int render=0,running=0;
    if((l->discover||l->catalog)&&now>=l->catalog_expiry){
        cJSON_Delete(l->catalog);l->catalog=NULL;l->discover=0;
    }
    if(l->operation&&(now>=l->deadline||!d->focused||!visible(d,"smart-home"))){l->operation=0;render=1;}
    if(l->message&&now>=l->notice_until){l->message=NULL;render|=visible(d,"smart-home");}
    for(int i=0;i<FEED_COUNT;i++){
        Feed *f=l->feed+i;
        if(finish_job(l,i,now)){
            desk_card_invalidate_auto(d,source_id(i));
            render|=visible(d,source_id(i));if(i!=FEED_HA)l->slot_at=0;
        }
        if(f->job)running++;
    }
    /* Reserve one extra worker for a direct tap; never flood a small board. */
    int ssh_busy=0,head=l->cursor;
    for(int i=FEED_NODE;i<FEED_COUNT;i++)if(l->feed[i].job&&ssh_config(l->feed[i].job->config))ssh_busy=1;
    for(int step=0;step<FEED_COUNT&&running<2;step++){
        int i=(head+step)%FEED_COUNT;
        Feed *f=l->feed+i;
        if(f->job||!config_for(l,i)||now<f->next||(i==FEED_HA&&l->operation))continue;
        if(!watch(d,i)&&(!f->requested||f->next)&&!(i==FEED_HA&&l->discover))continue;
        if(i>=FEED_NODE&&paired_config(config_for(l,i))){
            if(f->updated&&now-f->updated>60000&&!f->error){
                f->error="等待电脑连接";l->slot_at=0;desk_card_invalidate_auto(d,"servers");render|=visible(d,"servers");
            }
            continue;
        }
        int ssh=i>=FEED_NODE&&ssh_config(config_for(l,i));
        if(ssh&&ssh_busy)continue;
        l->cursor=(i+1)%FEED_COUNT;
        if(start_job(l,i,now,0,NULL)){running++;ssh_busy|=ssh;}else render|=visible(d,source_id(i));
    }
    if(now>=l->slot_at&&enabled(d,"smart-slot")&&visible(d,"smart-slot")){
        make_slot(d,now);desk_card_invalidate_auto(d,"smart-slot");render=1;
    }
    return render;
}
static const char *command_name(int op){return op==1?"开启":op==2?"关闭":op==3?"调暗 10%":"调亮 10%";}
static cJSON *feed_value(Feed *f,int i,uint64_t now){
    cJSON *v=dj_clone(f->data);
    if(f->error)cJSON_AddStringToObject(v,"error",f->error);
    if(f->updated){cJSON_AddNumberToObject(v,"age",(double)(now-f->updated)/1000);cJSON_AddBoolToObject(v,"stale",stale(f,i,now));}
    cJSON_AddBoolToObject(v,"loading",f->job&&!f->discard);
    return v;
}
cJSON *desk_links_snapshot(Desk *d,const char *id){
    Links *l=d->links;if(!l)return cJSON_CreateObject();uint64_t now=desk_millis();
    if(eq(id,"smart-slot")){
        if(!l->slot||(now>=l->slot_at&&!d->home.pressed&&!d->orientation_contact&&!desk_renderer_animating(d)))make_slot(d,now);
        return dj_clone(l->slot);
    }
    if(eq(id,"servers")){
        cJSON *out=cJSON_CreateObject(),*items=cJSON_AddArrayToObject(out,"items");
        for(int i=FEED_NODE;i<FEED_COUNT;i++){
            const cJSON *config=config_for(l,i);if(!config)continue;
            cJSON *a=feed_value(&l->feed[i],i,now);cJSON_AddItemToArray(items,a);
            cJSON_AddStringToObject(a,"name",dj_str(config,"name",""));cJSON_AddStringToObject(a,"mount",dj_str(config,"mount","/"));
            cJSON_AddStringToObject(a,"via",paired_config(config)?"本机 SSH":ssh_config(config)?"SSH":"Exporter");
            const char *hidden[]={"_idle","_total","_boot","_stamp","_remote","_rx","_tx"};
            for(size_t k=0;k<sizeof(hidden)/sizeof(*hidden);k++)cJSON_DeleteItemFromObjectCaseSensitive(a,hidden[k]);
        }
        return out;
    }
    if(eq(id,"github")){
        cJSON *out=feed_value(&l->feed[0],0,now);const cJSON *g=config_for(l,0);
        cJSON_DeleteItemFromObjectCaseSensitive(out,"_calendarAt");cJSON_DeleteItemFromObjectCaseSensitive(out,"_profileAt");
        if(g){cJSON_AddStringToObject(out,"login",dj_str(g,"login",""));cJSON_AddStringToObject(out,"repo",dj_str(g,"repo",""));}return out;
    }
    if(eq(id,"smart-home")){
        Feed *f=l->feed+FEED_HA;cJSON *out=feed_value(f,FEED_HA,now);
        const cJSON *cfg=config_for(l,FEED_HA);
        if(cfg&&!f->data){
            cJSON *items=cJSON_AddArrayToObject(out,"items"),*item;
            cJSON_ArrayForEach(item,dj_get(cfg,"entities"))cJSON_AddItemToArray(items,home_projection(item->valuestring,NULL));
        }
        apply_home_preferences(out,cfg);
        cJSON_AddNumberToObject(out,"serial",l->serial);
        cJSON_AddBoolToObject(out,"pending",f->job&&f->job->operation);
        if(l->message&&now<l->notice_until)cJSON_AddStringToObject(out,"message",l->message);
        if(l->operation&&now<l->deadline&&d->focused&&visible(d,id)){
            cJSON *a=cJSON_GetArrayItem(dj_get(out,"items"),l->target),*confirm=cJSON_AddObjectToObject(out,"confirm");
            cJSON_AddStringToObject(confirm,"name",dj_str(a,"name",""));cJSON_AddStringToObject(confirm,"label",command_name(l->operation));
            if(dj_get(a,"room"))cJSON_AddStringToObject(confirm,"room",dj_str(a,"room",""));
            cJSON_AddStringToObject(confirm,"id",dj_str(a,"id",""));
            cJSON_AddStringToObject(confirm,"current",dj_str(a,"display",""));
            if(l->operation>=3)cJSON_AddNumberToObject(confirm,"target",fmax(1,fmin(255,l->brightness+(l->operation==3?-26:26))));
            cJSON_AddNumberToObject(confirm,"serial",l->prompt);
        }
        return out;
    }
    return cJSON_CreateObject();
}
/* Accept only bounded samples for a saved, still-current local binding.
 * Transport status is an enum, never arbitrary SSH stderr. */
static int desktop_sample(Desk *d,const cJSON *cmd){
    Links *l=d->links;uint64_t now=desk_millis();
    const char *base=dj_str(cmd,"base",""),*mount=dj_str(cmd,"mount","");
    if(!paired_host(base)||!ssh_mount(mount))return 400;
    int i;for(i=FEED_NODE;i<FEED_COUNT;i++){
        cJSON *host=config_for(l,i);
        if(host&&eq(dj_str(host,"base",""),base)&&eq(dj_str(host,"mount","/"),mount))break;
    }
    if(i==FEED_COUNT)return 409;
    Feed *f=l->feed+i;
    const char *code=dj_str(cmd,"error",""),*text=dj_str(cmd,"metrics","");
    if(*code){
        const char *message=eq(code,"auth")?"SSH 认证失败":eq(code,"trust")?"请核对主机指纹":
            eq(code,"timeout")?"SSH 连接超时":eq(code,"probe")?"指标不可用":eq(code,"offline")?"SSH 连接失败":NULL;
        if(!message||*text)return 400;
        f->error=message;
    }else{
        if(!*text||strlen(text)>32768)return 400;
        size_t size=strlen(text)+1;char *sample=malloc(size);if(!sample)return 500;
        memcpy(sample,text,size);
        cJSON *data=desk_links_metrics(sample,mount,f->data);free(sample);
        if(!data)return 400;
        cJSON_Delete(f->data);f->data=data;f->updated=now;f->error=NULL;
    }
    f->requested=now;f->next=now+60000;l->check_at=0;l->slot_at=0;
    return 200;
}
/* Never replace a current on-device calendar, or apply an earlier account's
 * grid. The companion sends only dated cells, using the same parser as curl. */
static int desktop_calendar(Desk *d,const cJSON *cmd){
    Links *l=d->links;Feed *f=l->feed+FEED_GIT;const cJSON *cfg=config_for(l,FEED_GIT);
    if(!cfg||f->job||!eq(dj_str(cfg,"login",""),dj_str(cmd,"login","")))return 409;
    if(f->data&&dj_get(f->data,"calendar")&&!dj_get(f->data,"calendarError"))return 409;
    const char *cells=dj_str(cmd,"cells","");if(!*cells||strlen(cells)>24576)return 400;
    cJSON *cal=desk_links_calendar(cells);if(!cal)return 400;
    if(!f->data)f->data=cJSON_CreateObject();
    dj_set(f->data,"calendar",cal);dj_set(f->data,"_calendarAt",cJSON_CreateNumber((double)desk_millis()));
    cJSON_DeleteItemFromObjectCaseSensitive(f->data,"calendarError");
    return 200;
}
cJSON *desk_links_exchange(Desk *d,const cJSON *cmd,int *status){
    Links *l=d->links;*status=200;
    if(!l){*status=404;return NULL;}
    if(cmd){
        const char *type=dj_str(cmd,"type",""),*id=dj_str(cmd,"source","");
        if(!desk_links_card(id)||!cJSON_IsObject(cmd)){*status=400;return NULL;}
        if(eq(type,"desktop-sample")||eq(type,"desktop-calendar")){
            if(dj_num(cmd,"revision",-1)!=dj_num(l->config,"revision",0)){*status=409;return NULL;}
            *status=eq(type,"desktop-sample")&&eq(id,"servers")?desktop_sample(d,cmd):
                    eq(type,"desktop-calendar")&&eq(id,"github")?desktop_calendar(d,cmd):400;
            if(*status!=200)return NULL;
            desk_card_invalidate_auto(d,id);desk_card_invalidate_auto(d,"smart-slot");
            if(visible(d,id)||visible(d,"smart-slot"))d->card_redraw_pending=1;
            cJSON *ok=cJSON_CreateObject();cJSON_AddBoolToObject(ok,"accepted",1);return ok;
        }
        if(eq(type,"discover")||eq(type,"catalog")){
            if(!eq(id,"smart-home")||!config_for(l,FEED_HA)||!l->network){*status=400;return NULL;}
            if(dj_num(cmd,"revision",-1)!=dj_num(l->config,"revision",0)){*status=409;return NULL;}
            uint64_t now=desk_millis();Feed *f=&l->feed[FEED_HA];
            if(eq(type,"discover")){
                if(l->operation||(f->job&&f->job->operation)){*status=409;return NULL;}
                if(!l->discover||now>=l->catalog_expiry){
                    l->discovery++;l->discover=1;l->catalog_expiry=now+20000;
                    cJSON_Delete(l->catalog);l->catalog=NULL;f->next=0;l->check_at=0;
                }
            }else if(dj_num(cmd,"ticket",-1)!=l->discovery||now>=l->catalog_expiry){*status=409;return NULL;}
            cJSON *result=cJSON_CreateObject();cJSON_AddNumberToObject(result,"ticket",l->discovery);
            cJSON_AddBoolToObject(result,"pending",l->discover);
            if(!l->discover){
                if(l->catalog){cJSON_AddItemToObject(result,"entities",l->catalog);l->catalog=NULL;}
                else cJSON_AddStringToObject(result,"error",f->error?f->error:"请重新查找设备");
            }
            return result;
        }
        if(eq(type,"save")){
            if(dj_num(cmd,"revision",-1)!=dj_num(l->config,"revision",0)){*status=409;return NULL;}
            *status=save_config(d,id,dj_get(cmd,"config"));if(*status!=200)return NULL;
        }else if(eq(type,"refresh"))refresh(l,id,desk_millis(),0);
        else{*status=400;return NULL;}
    }
    cJSON *out=cJSON_CreateObject(),*cfg=dj_clone(l->config),*home=dj_get(cfg,"smart-home");
    cJSON_AddBoolToObject(home,"hasToken",dj_get(home,"token")!=NULL);cJSON_DeleteItemFromObjectCaseSensitive(home,"token");
    cJSON *features=cJSON_AddObjectToObject(out,"features");
    cJSON_AddNumberToObject(features,"hosts",HOST_COUNT);cJSON_AddNumberToObject(features,"entities",ENTITY_COUNT);
    cJSON_AddBoolToObject(features,"rooms",1);cJSON_AddBoolToObject(features,"ssh",ssh_supported());
    cJSON_AddBoolToObject(features,"desktopSsh",1);cJSON_AddBoolToObject(features,"desktopCalendar",1);
    cJSON *ssh=cJSON_AddObjectToObject(out,"ssh"),*peers=cJSON_AddArrayToObject(ssh,"peers");
    for(int i=FEED_NODE;i<FEED_COUNT;i++){
        cJSON *v=config_for(l,i);if(!v||!ssh_config(v))continue;
        if(*l->public_key&&!dj_get(ssh,"publicKey"))cJSON_AddStringToObject(ssh,"publicKey",l->public_key);
        if(*l->feed[i].observed){
            cJSON *peer=cJSON_CreateObject();cJSON_AddItemToArray(peers,peer);
            cJSON_AddStringToObject(peer,"base",dj_str(v,"base",""));
            cJSON_AddStringToObject(peer,"fingerprint",l->feed[i].observed);
        }
    }
    cJSON_AddItemToObject(out,"config",cfg);cJSON_AddBoolToObject(out,"network",l->network);
    cJSON *data=cJSON_AddObjectToObject(out,"data");const char *ids[]={"github","servers","smart-home","smart-slot"};
    for(int i=0;i<4;i++)cJSON_AddItemToObject(data,ids[i],desk_links_snapshot(d,ids[i]));
    return out;
}
static int home_action(Desk *d,const char *id){
    Links *l=d->links;Feed *f=&l->feed[FEED_HA];uint64_t now=desk_millis();
    if(eq(id,"back")||eq(id,"cancel")){l->operation=0;return eq(id,"cancel");}
    if(starts(id,"tab-")||starts(id,"room-")||starts(id,"view-")||starts(id,"page-")||eq(id,"rooms"))return 0;
    if(!d->physical_input){note(l,now,"请在屏幕上确认");return 1;}
    if(f->job||stale(f,FEED_HA,now)){
        l->operation=0;note(l,now,"正在更新，请稍候");refresh(l,"smart-home",now,0);return 1;
    }
    const cJSON *items=dj_get(f->data,"items");
    if(starts(id,"apply-")){
        char want[40];snprintf(want,sizeof(want),"apply-%u",l->prompt);
        int op=l->operation;l->operation=0;
        const cJSON *a=cJSON_GetArrayItem(items,l->target);
        if(!op||!eq(want,id)||now>=l->deadline||!a||!eq(dj_str(a,"state",""),l->expected)){
            note(l,now,"确认已过期");return 1;
        }
        l->message=NULL;
        if(!start_job(l,FEED_HA,now,op,a))note(l,now,"无法发送操作");
        return 1;
    }
    int index=0;unsigned serial=0;char kind[9],extra;
    if(sscanf(id,"%8[a-z]-%d-%u%c",kind,&index,&serial,&extra)!=3||serial!=l->serial||index<1||index>ENTITY_COUNT)return 1;
    const cJSON *item=cJSON_GetArrayItem(items,index-1);
    if(!dj_bool(item,"available",0)||!dj_bool(item,"control",0)||home_readonly(config_for(l,FEED_HA),dj_str(item,"id","")))return 1;
    const char *state=dj_str(item,"state","");
    if(eq(kind,"switch"))l->operation=eq(state,"on")?2:1;
    else if(dj_bool(item,"dimmer",0)&&(eq(kind,"dim")||eq(kind,"raise")))l->operation=eq(kind,"dim")?3:4;
    else return 1;
    l->brightness=(int)dj_num(item,"brightness",-1);l->target=index-1;l->deadline=now+12000;l->prompt++;
    snprintf(l->expected,sizeof(l->expected),"%s",state);return 1;
}
int desk_links_action(Desk *d,DeskCard *card,const char *id){
    Links *l=d->links;if(!l||!card||!card->builtin||!card->enabled||!d->focused||!desk_links_card(card->id))return 0;
    if(eq(id,"refresh")){refresh(l,card->id,desk_millis(),0);return 1;}
    if(eq(card->id,"smart-home"))return home_action(d,id);
    if(!eq(card->id,"smart-slot")||eq(id,"back")||starts(id,"peek-")||eq(id,"follow"))return 0;
    const char *dash=strchr(id,'-'),*key=dash?dash+1:"";
    if(!eq(id,"automatic")&&!slot_index(dj_get(l->slot,"items"),key))return 1;
    if(starts(id,"open-")){
        const char *target=eq(key,"timer")?"clock":key;
        if(enabled(d,target)){dj_set(d->settings,"activeCardId",cJSON_CreateString(target));d->home.option=0;}
    }else if(eq(id,"automatic")||starts(id,"pin-")||starts(id,"choose-")){
        cJSON *v=dj_clone(dj_get(l->config,"smart-slot"));dj_set(v,"pin",cJSON_CreateString(key));
        if(save_config(d,"smart-slot",v)!=200)desk_notify_from(d,DSC_MSG_SLOT,"动态卡片","未能保存卡位设置",0);
        cJSON_Delete(v);
    }
    return 1;
}
