#include "desk.h"
#include "desk_music.h"
#include "pocket.h"
#include "desk_weather.h"
#include "desk_links.h"
#include "screen_terminal.h"
#include "update_sha256.h"
#include "desk_clock.h"
#include "desk_battery.h"
#include "desk_printers.h"
#include "management.h"
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET socket_t;
#define BAD_SOCKET INVALID_SOCKET
#define close_socket closesocket
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/select.h>
#if defined(__linux__) && defined(DSC_PHONE_VIDEO) && defined(DESK_WITH_ALSA) && defined(DESK_WITH_CURL)
void desk_tv_watch(const Desk *d,fd_set *reads,fd_set *writes,int *maximum);
#endif
#include <sys/socket.h>
#include <unistd.h>
typedef int socket_t;
#define BAD_SOCKET (-1)
#define close_socket close
#endif
enum { CLIENTS=6, HEADER_LIMIT=8192 };
enum { CAST_AVC=1, CAST_HEVC=2, CAST_TOUCH=3, MUSIC_LIVE=4 };
typedef struct Client {socket_t fd;char *input,*output;size_t capacity,used,header,expected,output_length,sent;uint64_t deadline;int parsed,origin,json_body,jpeg,upgrade,avc,need_idr,avc_errors;unsigned sequence;
#ifdef DSC_PHONE_VIDEO
    unsigned media_w,media_h,media_refs,lower_pixels;uint64_t resized_at;
#endif

    int touch_stream;unsigned rhythm;
    char nonce[33];
    uint64_t touch_start,touch_next;
    char method[8],path[128],auth[280];} Client;
static int no_case(const char *a,const char *b){while(*a&&*b){if(tolower((unsigned char)*a++)!=tolower((unsigned char)*b++))return 0;}return !*a&&!*b;}
static int nonblocking(socket_t fd){
#ifdef _WIN32
    u_long one=1;return ioctlsocket(fd,FIONBIO,&one)==0;
#else
    int flags=fcntl(fd,F_GETFL,0),descriptor=fcntl(fd,F_GETFD,0);return flags>=0&&descriptor>=0&&fcntl(fd,F_SETFL,flags|O_NONBLOCK)==0&&fcntl(fd,F_SETFD,descriptor|FD_CLOEXEC)==0;
#endif
}
static int pending(void){
#ifdef _WIN32
    int error=WSAGetLastError();return error==WSAEWOULDBLOCK||error==WSAEINTR;
#else
    return errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR;
#endif
}
static void client_close(Client *c){if(c->fd!=BAD_SOCKET)close_socket(c->fd);free(c->input);free(c->output);memset(c,0,sizeof(*c));c->fd=BAD_SOCKET;}
/* A synchronous display handoff may outlive the request read deadline. Give a
 * completed JSON response its own bounded write window and try it immediately,
 * before the next frame, touch reconnection or provider poll. */
static void client_flush(Client *c){
    int n=send(c->fd,c->output+c->sent,(int)(c->output_length-c->sent),0);
    if(n<=0){if(n==0||!pending())client_close(c);return;}
    c->sent+=(size_t)n;
    if(c->sent!=c->output_length)return;
    if(c->avc||c->touch_stream||c->rhythm){free(c->output);c->output=NULL;c->output_length=c->sent=0;}
    else client_close(c);
}
static void response(Client *c,int status,cJSON *body){
    c->deadline=desk_millis()+5000;
    char header[256],*text=cJSON_PrintUnformatted(body);size_t length;int n;cJSON_Delete(body);if(!text)text=(char*)calloc(3,1);if(!text)return;length=strlen(text);
    n=snprintf(header,sizeof(header),"HTTP/1.1 %d %s\r\nContent-Type: application/json; charset=utf-8\r\nContent-Length: %zu\r\nConnection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n\r\n",status,status==200?"OK":status==401?"Unauthorized":status==404?"Not Found":status==501?"Not Implemented":"Error",length);
    c->output=(char*)malloc((size_t)n+length);if(c->output){memcpy(c->output,header,(size_t)n);memcpy(c->output+n,text,length);c->output_length=(size_t)n+length;}free(text);
}
static void error_response(Client *c,int status,const char *message){cJSON *v=cJSON_CreateObject();cJSON_AddBoolToObject(v,"ok",0);cJSON_AddStringToObject(v,"error",message);response(c,status,v);}
static int authorized(Desk *d,Client *c){size_t a=strlen(d->token),b=strlen(c->auth),i;unsigned diff=0;if(b<8||memcmp(c->auth,"Bearer ",7))return 0;if(a&&b==a+7){for(i=0;i<a;i++)diff|=(unsigned char)d->token[i]^(unsigned char)c->auth[i+7];if(!diff)return 1;}return desk_management_authorized(c->auth+7);}
static int direct_route(const Desk *d,const Client *c){
#ifdef __linux__
    struct sockaddr_in local={0};socklen_t len=sizeof local;
    return d->direct.phase==DIRECT_READY&&!getsockname(c->fd,(void*)&local,&len)&&
           local.sin_family==AF_INET&&local.sin_addr.s_addr==inet_addr(DIRECT_HOST);
#else
    (void)d;(void)c;return 0;
#endif
}
static void note_management(Desk *d,Client *c){
    struct sockaddr_in peer;
#ifdef _WIN32
    int len=sizeof(peer);
#else
    socklen_t len=sizeof(peer);
#endif
    d->management_last_seen=desk_millis();d->management_transport=0;
    /* Only authenticated reads via this group count. The desktop handshake
     * reads state; the mobile app loads its initial snapshot via sync. */
    if(!strcmp(c->method,"GET")&&direct_route(d,c)){
        if(!strcmp(c->path,"/v1/state"))d->direct.desktop_verified=1;
        if(d->direct.desktop_verified||!strcmp(c->path,"/v1/sync"))d->direct.app_verified=1;
    }
    if(!getpeername(c->fd,(struct sockaddr*)&peer,&len)&&peer.sin_family==AF_INET){
        int loopback=(ntohl(peer.sin_addr.s_addr)>>24)==127;
        d->management_transport=loopback?(dj_bool(dj_get(d->data,"system"),"usbConnected",0)?1:0):2;
        /* The desktop polls this authenticated endpoint while it follows the
         * display mode. Match the actual destination, never a client header. */
        if(!loopback&&!c->origin&&!strcmp(c->method,"GET")&&!strcmp(c->path,"/v1/system")&&!direct_route(d,c)){
            struct sockaddr_in local={0};char ip[INET_ADDRSTRLEN];len=sizeof local;
            if(!getsockname(c->fd,(void*)&local,&len)&&local.sin_family==AF_INET&&
               inet_ntop(AF_INET,&local.sin_addr,ip,sizeof ip))desk_lan_contact(&d->lan,ip,d->management_last_seen);
        }
    }
}
static cJSON *sync_card(const DeskCard *card,int include_source){
    if(!card)return cJSON_CreateNull();
    cJSON *out=desk_card_json(card);cJSON_DeleteItemFromObjectCaseSensitive(out,"lastError");
    DscSha256 hash;unsigned char digest[32];char hex[65];
    dsc_sha_init(&hash);dsc_sha_update(&hash,(const unsigned char*)card->source,strlen(card->source));
    dsc_sha_final(&hash,digest);dsc_sha_hex(digest,hex);cJSON_AddStringToObject(out,"sourceHash",hex);
    if(include_source)cJSON_AddStringToObject(out,"source",card->source);
    return out;
}
static cJSON *shared_card_state(const DeskCard *card){
    cJSON *value=dj_clone(card->state);
    if(card->builtin&&!strcmp(card->id,"printers"))cJSON_DeleteItemFromObjectCaseSensitive(value,"confirm");
    return value;
}
static cJSON *state_hash(const DeskCard *card){
    cJSON *state=shared_card_state(card);
    char *serialized=cJSON_PrintUnformatted(state),hex[65];unsigned char digest[32];DscSha256 hash;
    cJSON_Delete(state);
    if(!serialized)return NULL;
    dsc_sha_init(&hash);dsc_sha_update(&hash,(const unsigned char *)serialized,strlen(serialized));
    free(serialized);dsc_sha_final(&hash,digest);dsc_sha_hex(digest,hex);
    return cJSON_CreateString(hex);
}
static void sync_state_route(Desk *d,Client *c,const char *id){
    DeskCard *card=desk_find(d,id);
    if(!card||!desk_permission(card,"storage.state")){error_response(c,404,"No shared card state");return;}
    cJSON *state=shared_card_state(card);
    if(!strcmp(c->method,"GET")){response(c,200,state);return;}
    if(strcmp(c->method,"POST")||c->origin||!c->json_body||c->expected-c->header>2*DESK_MAX_STATE+512){
        cJSON_Delete(state);error_response(c,400,"Invalid state update");return;
    }
    cJSON *body=dj_parse(c->input+c->header),*next=dj_get(body,"value");char error[DESK_ERR];
    int status=200;
    if(!cJSON_IsObject(next)||(card->builtin&&dj_get(next,"_draft")))status=400;
    else if(!cJSON_Compare(state,dj_get(body,"expected"),1))status=409;
    else{
        cJSON *owned=dj_clone(next);
        if(card->builtin&&!strcmp(id,"printers")){
            cJSON_DeleteItemFromObjectCaseSensitive(owned,"confirm");
            if(dj_get(card->state,"confirm"))dj_set(owned,"confirm",dj_clone(dj_get(card->state,"confirm")));
        }
        if(!desk_store_card_state(d,card,owned,error))status=400;
        else if(!strcmp(dj_str(d->settings,"activeCardId",""),id))desk_render(d,error);
    }
    cJSON_Delete(state);cJSON_Delete(body);
    if(status==200)response(c,200,state_hash(card));else error_response(c,status,"Card state changed or invalid");
}
static void sync_route(Desk *d,Client *c){
    if(!strncmp(c->path,"/v1/sync/states/",16)){sync_state_route(d,c,c->path+16);return;}
    const char *card_id=!strncmp(c->path,"/v1/sync/cards/",15)?c->path+15:NULL;
    if(card_id&&!desk_id_valid(card_id)){error_response(c,400,"Invalid card id");return;}
    DeskCard *card=card_id?desk_find(d,card_id):NULL;
    if(!strcmp(c->method,"GET")){
        if(card_id){if(card)response(c,200,sync_card(card,1));else error_response(c,404,"Card not found");return;}
        if(strcmp(c->path,"/v1/sync")){error_response(c,404,"Unknown sync resource");return;}
        cJSON *out=cJSON_CreateObject(),*cards=cJSON_AddObjectToObject(out,"cards");
        cJSON_AddStringToObject(out,"deviceId",desk_management_id());
        cJSON_AddItemToObject(out,"settings",dj_clone(d->settings));
        cJSON_AddNumberToObject(out,"notesRevision",dj_num(desk_notes_readonly(d),"revision",0));
        cJSON_AddItemToObject(out,"system",dj_clone(dj_get(d->data,"system")));
        cJSON_AddItemToObject(out,"audio",dj_clone(dj_get(d->data,"audio")));
        cJSON *states=cJSON_AddObjectToObject(out,"stateHashes");
        for(size_t i=0;i<d->card_count;i++){
            DeskCard *entry=d->cards+i;
            cJSON_AddItemToObject(cards,entry->id,sync_card(entry,0));
            if(desk_permission(entry,"storage.state"))cJSON_AddItemToObject(states,entry->id,state_hash(entry));
        }
        response(c,200,out);return;
    }
    if(strcmp(c->method,"POST")||c->origin||!c->json_body||(!card_id&&strcmp(c->path,"/v1/sync/settings"))){
        error_response(c,400,"Invalid sync request");return;
    }
    cJSON *body=dj_parse(c->input+c->header),*current=card_id?sync_card(card,0):dj_clone(d->settings);
    const cJSON *next=dj_get(body,"value");
    int matches=cJSON_Compare(current,dj_get(body,"expected"),1);cJSON_Delete(current);
    if(!next||!matches){cJSON_Delete(body);error_response(c,next?409:400,"Sync base changed or missing");return;}
    char error[DESK_ERR]={0};int ok;
    if(!card_id)ok=desk_save_settings(d,next,error);
    else if(cJSON_IsNull(next))ok=card&&desk_remove(d,card_id,error);
    else ok=desk_install(d,card_id,next,error);
    cJSON_Delete(body);
    if(ok)response(c,200,card_id?sync_card(desk_find(d,card_id),0):dj_clone(d->settings));
    else error_response(c,400,*error?error:"Cannot update this resource");
}
/* Aggregate host metrics only. No process names, addresses or files. */
static int monitor_enabled(Desk *d){
    DeskCard *card=desk_find(d,"pc-monitor");
    return card&&card->builtin&&card->enabled&&!strcmp(dj_str(d->settings,"mode","cards"),"cards");
}
static int usage_rate_visible(Desk *d){
    return d->display.state==DESK_DISPLAY_ACTIVE && d->focused && !d->settings_ui &&
           !d->clock_notice_visible && !d->screen_terminal &&
           !strcmp(dj_str(d->settings,"mode","cards"),"cards") &&
           !strcmp(dj_str(d->settings,"activeCardId",""),"ai-usage");
}
/* Short-lived rate buckets are only for the current screen. Keep them out of
 * the flash-backed sync journal and never update the full scan timestamp. */
static int usage_rate_sample(Desk *d,const cJSON *body){
    static const char *const keys[]={"tokensPerMinute","outputTokensPerMinute","requestsPerMinute"};
    cJSON *usage=dj_get(d->data,"usage"),*samples=dj_get(body,"samples");
    double sums[3]={0},stamp=dj_num(body,"updatedAtEpoch",0),now=(double)time(NULL),last=stamp-60;
    double prior=dj_num(dj_get(usage,"rate"),"updatedAtEpoch",0);
    if(!cJSON_IsObject(usage)||!cJSON_IsObject(body)||dj_num(body,"windowSeconds",0)!=60||
       !isfinite(stamp)||stamp!=floor(stamp)||stamp<=now-60||stamp>now+3||
       (prior<=now+3 && stamp<prior)||(samples&&(!cJSON_IsArray(samples)||cJSON_GetArraySize(samples)>60)))return 0;
    for(const cJSON *row=samples?samples->child:NULL;row;row=row->next){
        if(!cJSON_IsArray(row)||cJSON_GetArraySize(row)!=4)return 0;
        const cJSON *n=row->child;
        if(!cJSON_IsNumber(n)||!isfinite(n->valuedouble)||n->valuedouble!=floor(n->valuedouble)||
           n->valuedouble<=last||n->valuedouble>stamp)return 0;
        last=n->valuedouble;
        for(int k=0;k<3;k++){
            n=n->next;
            if(!cJSON_IsNumber(n)||!isfinite(n->valuedouble)||n->valuedouble<0||n->valuedouble!=floor(n->valuedouble))return 0;
            sums[k]+=n->valuedouble;
            if(sums[k]>9007199254740991.0)return 0;
        }
        if(row->child->next->next->valuedouble>row->child->next->valuedouble)return 0;
    }
    for(int k=0;k<3;k++)if(dj_num(body,keys[k],-1)!=sums[k])return 0;
    cJSON *rate=cJSON_CreateObject();
    if(!rate)return 0;
    cJSON_AddNumberToObject(rate,"updatedAtEpoch",stamp);
    cJSON_AddNumberToObject(rate,"windowSeconds",60);
    const char *updated=dj_str(body,"updatedAt","");
    if(strlen(updated)<=40)cJSON_AddStringToObject(rate,"updatedAt",updated);
    for(int k=0;k<3;k++)cJSON_AddNumberToObject(rate,keys[k],sums[k]);
    if(samples)cJSON_AddItemToObject(rate,"samples",dj_clone(samples));
    dj_set(usage,"rate",rate);
    return 1;
}
static int computer_visible(Desk *d){
    if(d->display.state!=DESK_DISPLAY_ACTIVE||d->clock_notice_visible||d->settings_ui||d->screen_terminal||d->pocket)return 0;
    if(d->focused)return !strcmp(dj_str(d->settings,"activeCardId",""),"pc-monitor");
    const cJSON *nodes=dj_get(d->frame,"nodes");
    for(const cJSON *n=nodes?nodes->child:NULL;n;n=n->next)
        if(!strcmp(dj_str(n,"id",""),"home-pc-monitor-pc-name"))return 1;
    return 0;
}
/* Optional, negotiated extension. Never accept a free-form telemetry object. */
static int computer_sensors(const cJSON *obj){
    static const struct {const char *key;double max;} fields[]={
        {"cpuName",0},{"gpuName",0},{"cpuMHz",30000},{"cpuTempC",150},
        {"cpuFanRPM",30000},{"gpuFanRPM",30000},{"cpuPowerMW",2000000},
        {"cpuVoltageMV",3000},{"memoryMTs",60000},{"gpuMHz",60000},
        {"gpuMaxMHz",60000},{"gpuMemoryMHz",60000},{"gpuPowerMW",3000000},
        {"uptimeSeconds",1e12},{"diskUsedMiB",1e14},{"diskTotalMiB",1e14},
        {"diskReadBps",1e14},{"diskWriteBps",1e14}
    };
    if(!cJSON_IsObject(obj))return 0;
    unsigned seen=0;
    for(const cJSON *v=obj->child;v;v=v->next){
        size_t i=0;while(i<sizeof(fields)/sizeof(*fields)&&strcmp(v->string,fields[i].key))i++;
        if(i==sizeof(fields)/sizeof(*fields)||(seen&(1u<<i)))return 0;
        seen|=1u<<i;
        if(!fields[i].max){
            if(!cJSON_IsString(v)||!*v->valuestring||strlen(v->valuestring)>32)return 0;
            for(const unsigned char *c=(const unsigned char *)v->valuestring;*c;c++)if(*c<32||*c>126)return 0;
        }else if(!cJSON_IsNumber(v)||!(v->valuedouble>=0&&v->valuedouble<=fields[i].max)||floor(v->valuedouble)!=v->valuedouble)return 0;
    }
    return dj_num(obj,"diskUsedMiB",0)<=dj_num(obj,"diskTotalMiB",0);
}
/* v1 is still accepted as-is. v2 adds a fixed set of bounded aggregate
 * counters and a monotone time axis shared by the trailing histories. */
static int computer_sample(Desk *d,const cJSON *body){
    static const struct {const char *name;double max;int history;} fields[]={
        {"cpuPercent",100,0},{"memoryUsedMiB",1e9,0},{"memoryTotalMiB",1e9,0},
        {"rxBps",1e14,0},{"txBps",1e14,0},{"cpuHistory",100,1},{"memoryHistory",100,1},
        {"rxHistory",1e14,1},{"txHistory",1e14,1},{"gpuPercent",100,0},{"gpuHistory",100,1},
        {"gpuTempC",150,0},{"vramUsedMiB",1e9,0},{"vramTotalMiB",1e9,0},{"sampleAgeMs",240000,1}
    };
    if(!monitor_enabled(d)||!cJSON_IsObject(body))return 0;
    const cJSON *extra=dj_get(body,"sensors");
    int count=cJSON_GetArraySize(body)-(extra!=NULL),v2=count==(int)(sizeof(fields)/sizeof(fields[0]));
    if(extra&&(!v2||!computer_sensors(extra)))return 0;
    if(count!=9&&!v2)return 0;
    const cJSON *ages=dj_get(body,"sampleAgeMs");
    int length=v2?cJSON_GetArraySize(ages):30;
    if(length<1||length>30)return 0;
    for(int k=0;k<count;k++){
        const cJSON *n=dj_get(body,fields[k].name);if(!n)return 0;
        double limit=fields[k].max;
        if(!fields[k].history){
            if(!cJSON_IsNull(n)&&(!cJSON_IsNumber(n)||!(n->valuedouble>=0&&n->valuedouble<=limit)))return 0;
        }else{
            if(!cJSON_IsArray(n)||cJSON_GetArraySize(n)>length)return 0;
            for(const cJSON *it=n->child;it;it=it->next){
                if(!cJSON_IsNumber(it)||!(it->valuedouble>=0&&it->valuedouble<=limit))return 0;
                if(n==ages&&(it->next?it->valuedouble<=it->next->valuedouble:it->valuedouble!=0))return 0;
            }
        }
    }
    if(dj_num(body,"memoryUsedMiB",0)>dj_num(body,"memoryTotalMiB",0)||
       dj_num(body,"vramUsedMiB",0)>dj_num(body,"vramTotalMiB",0))return 0;
    cJSON *sample=dj_clone(body);if(!sample)return 0;
    if(!d->computer)desk_notify_from(d,DSC_MSG_PC,"电脑已连接","电脑性能数据已开始更新",0);
    cJSON_Delete(d->computer);d->computer=sample;d->computer_at=desk_millis();desk_card_invalidate_auto(d,"pc-monitor");return 1;
}
#include "mobile_cast.inc"
#include "device_hub.inc"
/* Only a paired metadata sender can own the render-output connection. A
 * later pairing or a closed card makes both the socket and its lease stale. */
static char rhythm_owner[280];
static unsigned rhythm_generation;
static uint64_t rhythm_until;
static int rhythm_current(Client *c,uint64_t now){
    return now<rhythm_until&&!strcmp(c->auth,rhythm_owner);
}
static void rhythm_start(Desk *d,Client *c){
    static const char header[]="HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: DSC-Rhythm/1\r\n\r\n";
    uint64_t now=desk_millis();
    if(c->origin||strcmp(c->method,"GET")||c->upgrade!=MUSIC_LIVE||c->expected!=c->header){
        error_response(c,400,"Expected a paired rhythm stream");return;
    }
    if(!rhythm_current(c,now)||!desk_music_ready(d)){error_response(c,409,"Music not active");return;}
    c->output=malloc(sizeof header);if(!c->output){client_close(c);return;}
    memcpy(c->output,header,sizeof header);c->output_length=sizeof header-1;
    if(!++rhythm_generation)++rhythm_generation;
    c->rhythm=rhythm_generation;c->used=0;c->deadline=now+2200;
}
static void rhythm_read(Desk *d,Client *c){
    int n=recv(c->fd,c->input+c->used,(int)(c->capacity-c->used),0);
    if(n<=0){if(!n||!pending())client_close(c);return;}
    c->used+=(size_t)n;
    size_t pos=0;
    while(c->used-pos>=MUSIC_HEADER){
        const unsigned char *p=(const unsigned char *)c->input+pos;
        size_t bytes=MUSIC_HEADER+((p[3]&1)?MUSIC_AUDIO:0);
        if(p[3]>1){client_close(c);return;}
        if(c->used-pos<bytes)break;
        if(!desk_music_receive(d,p,bytes)){client_close(c);return;}
        c->deadline=desk_millis()+2200;pos+=bytes;
    }
    if(pos){c->used-=pos;if(c->used)memmove(c->input,c->input+pos,c->used);}
}
static void route(Desk *d,Client *c){
    if(!strcmp(c->path,"/v1/cast")||!strncmp(c->path,"/v1/cast/",9)){cast_route(d,c);return;}
    cJSON *body=NULL,*result=NULL,*settings,*it;char error[DESK_ERR]="Invalid request";int ok=0;size_t i;const char *id;
    if(!strcmp(c->method,"GET")&&!strcmp(c->path,"/v1/health")){
        cJSON *health=desk_health(d);
        if(direct_route(d,c))
            cJSON_AddItemToArray(dj_get(health,"capabilities"),cJSON_CreateString("network.p2p.v1"));
        response(c,200,health);return;
    }
    if(!strncmp(c->path,"/v1/pair/",9)||!strncmp(c->path,"/v1/terminal",12)||!strncmp(c->path,"/v1/firmware",12)){
        int status=200;if(c->origin){error_response(c,403,"Browser-origin management requests are not accepted");return;}
        if(strcmp(c->method,"GET")){
            if(!c->json_body||c->expected-c->header>32768){error_response(c,415,"Management operations require bounded application/json");return;}
            body=dj_parse(c->input+c->header);if(!body||!cJSON_IsObject(body)){cJSON_Delete(body);error_response(c,400,"Expected a JSON object");return;}
        }
        int handled=desk_management_route(d,c->method,c->path,body,authorized(d,c),&result,&status);cJSON_Delete(body);
        if(handled)response(c,status,result);else error_response(c,404,"Unknown management endpoint");return;
    }
    if(!authorized(d,c)){error_response(c,401,"A valid configured pairing token is required");return;}
    note_management(d,c);
    if(!strcmp(c->path,"/v1/desk-hub")){hub_route(d,c);return;}
    if(!strcmp(c->path,"/v1/appearance/wallpaper")||!strncmp(c->path,"/v1/appearance/card/",20)){
        if(c->origin){error_response(c,403,"Paired app only");return;}
        if(strcmp(c->method,"GET")){
            if(strcmp(c->method,"PUT")||!c->json_body||c->expected-c->header>132u*1024){error_response(c,400,"Invalid wallpaper request");return;}
            body=dj_parse(c->input+c->header);
            if(!cJSON_IsObject(body)){cJSON_Delete(body);error_response(c,400,"Expected object");return;}
        }
        int code=400;
        result=!strncmp(c->path,"/v1/appearance/card/",20)?desk_card_wall_exchange(d,c->path+20,body,&code,error):
            desk_wall_exchange(d,body,&code,error);
        cJSON_Delete(body);
        if(result)response(c,code,result);else error_response(c,code,error);
        return;
    }
    if(!strcmp(c->path,"/v1/links")){
        if(c->origin){error_response(c,403,"Paired app only");return;}
        if(strcmp(c->method,"GET")){
            if(strcmp(c->method,"POST")||!c->json_body||c->expected-c->header>48u*1024){error_response(c,400,"Invalid card service command");return;}
            body=dj_parse(c->input+c->header);
            if(!cJSON_IsObject(body)){cJSON_Delete(body);error_response(c,400,"Expected object");return;}
        }
        int status;result=desk_links_exchange(d,body,&status);cJSON_Delete(body);
        if(result)response(c,status,result);
        else error_response(c,status,status==409?"Configuration changed or command pending":status==500?"Settings not saved":"Invalid or unsupported card service");
        return;
    }
    if(!strcmp(c->path,"/v1/music/live")){rhythm_start(d,c);return;}
    if(!strcmp(c->path,"/v1/music")){
        if(c->origin||strcmp(c->method,"PUT")||!c->json_body||c->expected-c->header>96u*1024){error_response(c,400,"Invalid music sample");return;}
        uint64_t now=desk_millis();
        if(now<rhythm_until&&!rhythm_current(c,now)&&desk_music_metadata(d)){error_response(c,409,"Another player is connected");return;}
        body=dj_parse(c->input+c->header);result=desk_music_exchange(d,body);cJSON_Delete(body);
        if(result){
            snprintf(rhythm_owner,sizeof rhythm_owner,"%s",c->auth);rhythm_until=now+6000;
            response(c,200,result);
        }else error_response(c,409,"Music source inactive or invalid");return;
    }
    if(!strcmp(c->path,"/v1/pocket")){
        if(c->origin){error_response(c,403,"Paired app only");return;}
        if(strcmp(c->method,"GET")){
            if(strcmp(c->method,"POST")||!c->json_body||c->expected-c->header>264u*1024){error_response(c,400,"Invalid game transfer");return;}
            body=dj_parse(c->input+c->header);if(!cJSON_IsObject(body)){cJSON_Delete(body);error_response(c,400,"Invalid request");return;}
        }
        int status=200;result=desk_pocket_transfer(d,body,&status);cJSON_Delete(body);response(c,status,result);return;
    }
    if(!strcmp(c->path,"/v1/tv")){
        if(c->origin){error_response(c,403,"Paired app only");return;}
        if(!strcmp(c->method,"GET")){response(c,200,desk_tv_snapshot(d));return;}
        if(strcmp(c->method,"POST")||!c->json_body||c->expected-c->header>128){error_response(c,400,"Invalid TV command");return;}
        body=dj_parse(c->input+c->header);const char *command=dj_str(body,"action","");
        if(!strcmp(command,"open"))ok=desk_tv_open(d,error);
        else if(!strcmp(command,"close")){ok=1;if(d->tv){desk_tv_close(d);ok=desk_render(d,error);}}
        else{cJSON_Delete(body);error_response(c,400,"Unknown TV command");return;}
        cJSON_Delete(body);if(ok)response(c,200,desk_tv_snapshot(d));else error_response(c,409,error);return;
    }
    if(!strcmp(c->path,"/v1/weather")){
        DeskCard *weather=desk_find(d,"weather");
        if(!weather||!weather->enabled||!d->weather){error_response(c,404,"Weather not enabled");return;}
        if(c->origin){error_response(c,403,"Paired app only");return;}
        if(!strcmp(c->method,"GET")){response(c,200,desk_weather_snapshot(d,1));return;}
        if(strcmp(c->method,"POST")||!c->json_body||c->expected-c->header>1024){error_response(c,400,"Invalid weather command");return;}
        body=dj_parse(c->input+c->header);
        int rc=desk_weather_request(d,body);cJSON_Delete(body);
        if(rc==202)response(c,202,desk_weather_snapshot(d,0));else error_response(c,rc,"Weather request not accepted");
        return;
    }
    if(!strcmp(c->path,"/v1/printers")&&!strcmp(c->method,"GET")){
        cJSON *snapshot=desk_printers_snapshot(d);
        /* Keep the writable LAN list compatible with earlier controllers. Only
         * share the public device rows, never account or authentication state. */
        if(snapshot){
            cJSON *view=desk_cloud_view(d), *rows=NULL;
            if(view&&dj_bool(view,"loggedIn",0)&&cJSON_IsArray(dj_get(view,"devices")))
                rows=cJSON_DetachItemFromObjectCaseSensitive(view,"devices");
            cJSON_AddItemToObject(snapshot,"cloudPrinters",rows?rows:cJSON_CreateArray());
            cJSON_Delete(view);
        }
        if(snapshot)response(c,200,snapshot);else error_response(c,503,"Printer service unavailable");
        return;
    }
    if(!strcmp(c->path,"/v1/printers/actions")&&!strcmp(c->method,"POST")){
        if(c->origin||!c->json_body||c->expected-c->header>4096){error_response(c,400,"Invalid printer request");return;}
        body=dj_parse(c->input+c->header);
        int status=cJSON_IsObject(body)?desk_printers_action(d,body,error):400;
        cJSON_Delete(body);
        if(status==202)response(c,202,dj_parse("{\"queued\":true}"));else error_response(c,status,error);
        return;
    }
    if(!strcmp(c->path,"/v1/sync")||!strncmp(c->path,"/v1/sync/",9)){sync_route(d,c);return;}
    if(!strncmp(c->path,"/v1/clock/sounds",16)){
        int status=200;
        if(c->origin){error_response(c,403,"Browser-origin sound requests are not accepted");return;}
        if(!strcmp(c->method,"POST")){
            if(!c->json_body||c->expected-c->header>980000){error_response(c,413,"Sound request exceeds limit");return;}
            body=dj_parse(c->input+c->header);if(!cJSON_IsObject(body)){cJSON_Delete(body);error_response(c,400,"Expected sound JSON object");return;}
        }
        int handled=desk_clock_sounds_route(d->clock,c->method,c->path,body,desk_millis(),(int64_t)time(NULL),dj_str(d->settings,"timeZone","UTC"),&result,&status);
        cJSON_Delete(body);if(handled)response(c,status,result);else error_response(c,404,"Unknown sound endpoint");return;
    }
    if(!strcmp(c->method,"POST")&&!strcmp(c->path,"/v1/clock/time")){
        if(c->origin||!c->json_body||c->expected-c->header>128){error_response(c,400,"Clock sync requires bounded application/json");return;}
        body=dj_parse(c->input+c->header);double epoch=dj_num(body,"epochSeconds",0);
        int valid=cJSON_IsObject(body)&&cJSON_IsNumber(dj_get(body,"epochSeconds"))&&isfinite(epoch)&&floor(epoch)==epoch&&epoch>=1704067200.&&epoch<=2147483647.;
        cJSON_Delete(body);if(!valid){error_response(c,400,"Clock time is outside supported 2024-2038 range");return;}
#ifdef __linux__
        struct timespec ts={(time_t)epoch,0};
        if(clock_settime(CLOCK_REALTIME,&ts)){error_response(c,500,"Device could not update system time");return;}
        response(c,200,desk_clock_snapshot(d->clock,desk_millis(),(int64_t)time(NULL),dj_str(d->settings,"timeZone","UTC")));
#else
        error_response(c,501,"Time synchronization is only available on the physical Linux device");
#endif
        return;
    }
    if(!strcmp(c->method,"POST")&&!strcmp(c->path,"/v1/clock/actions")){
        if(c->origin||!c->json_body||c->expected-c->header>16384){error_response(c,400,"Clock actions require bounded application/json without browser Origin");return;}
        body=dj_parse(c->input+c->header);
        int status=desk_clock_action(d->clock,body,desk_millis(),(int64_t)time(NULL),dj_str(d->settings,"timeZone","UTC"),&result,error);
        cJSON_Delete(body);if(status==200){char ignored[DESK_ERR];desk_clock_notice_poll(d);desk_card_invalidate(d,"clock");desk_render(d,ignored);response(c,status,result);}else{cJSON_Delete(result);error_response(c,status,error);}return;
    }
    if(!strcmp(c->method,"POST")&&!strcmp(c->path,"/v1/notes/actions")){
        if(c->origin||!c->json_body||c->expected-c->header>16384){error_response(c,400,"Notes actions require bounded JSON");return;}
        body=dj_parse(c->input+c->header);int status=desk_notes_action(d,body,error);cJSON_Delete(body);
        if(status==200){char ignored[DESK_ERR];desk_card_invalidate(d,"notes");desk_render(d,ignored);response(c,200,desk_notes_snapshot(d));}else error_response(c,status,error);return;
    }
    if(!strcmp(c->method,"GET")){
        if(!strcmp(c->path,"/v1/state"))result=desk_state(d);
        else if(!strcmp(c->path,"/v1/clock"))result=desk_clock_snapshot(d->clock,desk_millis(),(int64_t)time(NULL),dj_str(d->settings,"timeZone","UTC"));
        else if(!strcmp(c->path,"/v1/notes"))result=desk_notes_snapshot(d);
        else if(!strcmp(c->path,"/v1/cards/metrics"))result=desk_card_metrics(d);
        else if(!strcmp(c->path,"/v1/diagnostics"))result=desk_diagnostics(d);
        else if(!strcmp(c->path,"/v1/battery"))result=desk_battery_status();
        else if(!strcmp(c->path,"/v1/system")){
            result=cJSON_CreateObject();cJSON_AddItemToObject(result,"system",dj_clone(dj_get(d->data,"system")));
            cJSON_AddStringToObject(result,"deviceId",desk_management_id());cJSON_AddStringToObject(result,"version",DESK_VERSION);
            cJSON_AddNumberToObject(result,"hubVersion",1);
            cJSON_AddBoolToObject(result,"agentTasks",task_enabled(d));
            cJSON_AddBoolToObject(result,"hubReady",hub_ready(d));
            cJSON_AddBoolToObject(result,"hubActive",!!d->hub_deadline);
            cJSON_AddBoolToObject(result,"hubResumable",hub_resumable(d,desk_millis()));
            cJSON_AddBoolToObject(result,"hubLibrary",!!d->pocket);
            cJSON_AddBoolToObject(result,"usageRateVisible",usage_rate_visible(d));
            cJSON_AddBoolToObject(result,"musicRemote",desk_music_remote(d));
            cJSON_AddBoolToObject(result,"musicMetadata",desk_music_metadata(d));
            cJSON_AddBoolToObject(result,"computerMonitor",monitor_enabled(d));
            cJSON_AddNumberToObject(result,"computerMetricsVersion",2);
            cJSON_AddBoolToObject(result,"computerSensors",1);
            cJSON_AddBoolToObject(result,"computerVisible",monitor_enabled(d)&&computer_visible(d));
            cJSON_AddBoolToObject(result,"computerIdle",d->display.state!=DESK_DISPLAY_ACTIVE);
            cJSON_AddStringToObject(result,"mode",dj_str(d->settings,"mode","cards"));cJSON_AddStringToObject(result,"timeZone",dj_str(d->settings,"timeZone","UTC"));
            cJSON_AddItemToObject(result,"secondaryDisplay",dj_clone(dj_get(d->settings,"secondaryDisplay")));
        }
        else if(!strcmp(c->path,"/v1/companion"))result=desk_companion_status(d);
        else if(!strcmp(c->path,"/v1/companion/memory"))result=desk_companion_memory(d);
        else if(!strcmp(c->path,"/v1/audio"))result=desk_audio_status(d);
        else if(!strcmp(c->path,"/v1/orientation"))result=desk_orientation_status(d);
        else if(!strcmp(c->path,"/v1/battery"))result=desk_battery_status();
        else if(!strcmp(c->path,"/v1/display"))result=desk_display_status(d);
        else if(!strcmp(c->path,"/v1/home-frame")){
            if(c->origin||d->focused||d->settings_ui||d->screen_terminal||d->printer_editor||d->clock_notice_visible||d->display.state!=DESK_DISPLAY_ACTIVE||!dj_get(d->frame,"deckStart")||strcmp(dj_str(d->settings,"mode","cards"),"cards")){
                error_response(c,409,"Home is not visible");return;
            }
            result=desk_frame_snapshot(d);
        }
        else if(!strcmp(c->path,"/v1/frame"))result=desk_frame_snapshot(d);
        else if(!strcmp(c->path,"/v1/renderer")){result=desk_renderer_status(d);desk_touch_timing(d,result);}
        else if(!strcmp(c->path,"/v1/cards")){result=cJSON_CreateArray();for(i=0;i<d->card_count;i++)cJSON_AddItemToArray(result,desk_card_json(d->cards+i));}
        if(result)response(c,200,result);else error_response(c,404,"Unknown endpoint");return;
    }
    if(strcmp(c->method,"DELETE")){body=dj_parse(c->input+c->header);if(!body){error_response(c,400,"Invalid JSON or request exceeds nesting limit");return;}}
    if(!strcmp(c->method,"PUT")&&!strcmp(c->path,"/v1/usage-rate")){
        if(!usage_rate_visible(d)){cJSON_Delete(body);error_response(c,409,"Usage detail is not active");return;}
        ok=!c->origin&&c->json_body&&c->expected-c->header<=8192&&usage_rate_sample(d,body);
        if(!ok)snprintf(error,sizeof(error),"Invalid or stale usage sample");
    }
    else if(!strcmp(c->method,"PUT")&&!strcmp(c->path,"/v1/computer")){
        ok=!c->origin&&c->json_body&&c->expected-c->header<=6144&&computer_sample(d,body);
        if(!ok)snprintf(error,sizeof(error),"Invalid or disabled computer sample");
    }
    else if(!strcmp(c->method,"PUT")&&!strcmp(c->path,"/v1/settings")){ok=desk_save_settings(d,body,error);if(ok)result=dj_clone(d->settings);}
    else if(!strcmp(c->method,"PUT")&&!strcmp(c->path,"/v1/orientation")){if(c->origin||!c->json_body||c->expected-c->header>512){cJSON_Delete(body);error_response(c,400,"Invalid orientation request");return;}ok=desk_orientation_action(d,body,error);if(ok)result=desk_orientation_status(d);}
    else if(!strcmp(c->method,"PUT")&&!strcmp(c->path,"/v1/companion")){ok=desk_companion_save(d,body,error);if(ok)result=desk_companion_status(d);}
    else if(!strcmp(c->method,"PUT")&&!strcmp(c->path,"/v1/companion/credential")){ok=desk_companion_credential(d,body,error);if(ok)result=desk_companion_status(d);}
    else if(!strcmp(c->method,"POST")&&!strcmp(c->path,"/v1/companion/message")){ok=desk_companion_message(d,body,error);if(ok)result=desk_companion_status(d);}
    else if(!strcmp(c->method,"POST")&&!strcmp(c->path,"/v1/companion/cancel")){ok=desk_companion_cancel(d,error);if(ok)result=desk_companion_status(d);}
    else if(!strcmp(c->method,"DELETE")&&!strcmp(c->path,"/v1/companion/history")){ok=desk_companion_clear(d,error);if(ok)result=desk_companion_status(d);}
    else if(!strcmp(c->method,"DELETE")&&!strcmp(c->path,"/v1/companion/memory")){ok=desk_companion_memory_clear(d,error);if(ok)result=desk_companion_memory(d);}
    else if(!strcmp(c->method,"PUT")&&!strcmp(c->path,"/v1/audio")){ok=desk_audio_save(d,body,error);if(ok)result=desk_audio_status(d);}
    else if(!strcmp(c->method,"PUT")&&!strcmp(c->path,"/v1/data")){ok=desk_save_data(d,body,error);if(ok)result=dj_clone(d->data);}
    else if(!strcmp(c->method,"PUT")&&!strcmp(c->path,"/v1/integrations/alphavantage")){ok=desk_save_integration(d,body,error);if(ok){result=cJSON_CreateObject();cJSON_AddBoolToObject(result,"ok",1);cJSON_AddBoolToObject(result,"configured",*d->stock_key!=0);}}
    else if(!strncmp(c->path,"/v1/cards/",10)){id=c->path+10;if(!desk_id_valid(id)){snprintf(error,sizeof(error),"Invalid card id");}else if(!strcmp(c->method,"PUT")){ok=desk_install(d,id,body,error);if(ok)result=desk_card_json(desk_find(d,id));}else if(!strcmp(c->method,"DELETE")){ok=desk_remove(d,id,error);if(ok)result=dj_parse("{\"ok\":true}");}}
    else if(!strcmp(c->method,"POST")&&!strcmp(c->path,"/v1/input")){ok=desk_event(d,body,error);if(ok)result=desk_frame_snapshot(d);}
    else if(!strcmp(c->method,"POST")&&!strcmp(c->path,"/v1/display")){ok=desk_display_action(d,dj_str(body,"action",""),error);if(ok)result=desk_display_status(d);}
    else if(!strcmp(c->method,"POST")&&!strcmp(c->path,"/v1/mode")){it=dj_get(body,"mode");if(dj_type(it,cJSON_String)){settings=dj_clone(d->settings);dj_set(settings,"mode",dj_clone(it));cJSON *secondary=dj_get(settings,"secondaryDisplay");if(dj_get(body,"profile"))dj_set(secondary,"profile",dj_clone(dj_get(body,"profile")));if(dj_get(body,"fpsLimit"))dj_set(secondary,"fpsLimit",dj_clone(dj_get(body,"fpsLimit")));ok=desk_save_settings(d,settings,error);cJSON_Delete(settings);if(ok)result=dj_clone(d->settings);}}
    else{cJSON_Delete(body);error_response(c,404,"Unknown endpoint");return;}
    cJSON_Delete(body);if(ok)response(c,200,result?result:dj_parse("{\"ok\":true}"));else{cJSON_Delete(result);error_response(c,!strncmp(error,"unsupported:",12)?501:400,error);}
}
static int parse_headers(Client *c){
    char *end=strstr(c->input,"\r\n\r\n"),*line,*next,*colon,*value;char version[16],*number_end;unsigned long length=0;int lengths=0,authorizations=0,transfer=0;
    if(!end)return c->used>HEADER_LIMIT?-1:0;c->header=(size_t)(end-c->input)+4;if(c->header>HEADER_LIMIT)return -1;
    line=c->input;next=strstr(line,"\r\n");if(!next)return -1;*next=0;if(sscanf(line,"%7s %127s %15s",c->method,c->path,version)!=3||strcmp(version,"HTTP/1.1"))return -1;line=next+2;
    while(line<end){next=strstr(line,"\r\n");if(!next)return -1;*next=0;colon=strchr(line,':');if(!colon)return -1;*colon=0;value=colon+1;while(*value==' '||*value=='\t')value++;
        if(no_case(line,"Content-Length")){if(++lengths!=1||!*value||!isdigit((unsigned char)*value))return -1;length=strtoul(value,&number_end,10);if(*number_end||length>DESK_MAX_BODY)return -1;}
        else if(no_case(line,"Authorization")){if(++authorizations!=1||strlen(value)>=sizeof(c->auth))return -1;snprintf(c->auth,sizeof(c->auth),"%s",value);}
        else if(no_case(line,"X-DSC-Frame")){
            if(c->sequence||!*value||!isdigit((unsigned char)*value)||strlen(value)>9)return -1;
            c->sequence=(unsigned)strtoul(value,&number_end,10);if(*number_end||!c->sequence)return -1;
        }
        else if(no_case(line,"Content-Type")&&no_case(value,"image/jpeg"))c->jpeg=1;
        else if(no_case(line,"Upgrade")){
            if(c->upgrade)return -1;
            if(no_case(value,"DSC-AVC/1"))c->upgrade=CAST_AVC;
            else if(no_case(value,"DSC-HEVC/1"))c->upgrade=CAST_HEVC;
            else if(no_case(value,"DSC-Touch/1"))c->upgrade=CAST_TOUCH;
            else if(no_case(value,"DSC-Rhythm/1")&&!strcmp(c->path,"/v1/music/live"))c->upgrade=MUSIC_LIVE;
            else return -1;
        }
        else if(no_case(line,"Transfer-Encoding"))transfer=1;
        else if(no_case(line,"Origin"))c->origin=1;
        else if(no_case(line,"Content-Type")&&!strncmp(value,"application/json",16))c->json_body=1;
        line=next+2;
    }
    if(transfer||(c->jpeg&&(c->json_body||strcmp(c->path,"/v1/cast/frame")||length>196608)))return -1;
    if((!strcmp(c->method,"PUT")||!strcmp(c->method,"POST"))&&!lengths)return -1;
    c->expected=c->header+length;c->parsed=1;return 1;
}
int desk_http_run(Desk *d,volatile int *stopping,char *error){
    socket_t listener=BAD_SOCKET;struct sockaddr_in address;Client clients[CLIENTS];int i,one=1,rc;fd_set readfds,writefds;socket_t maximum;struct timeval timeout;
#ifdef _WIN32
    WSADATA ws;if(WSAStartup(MAKEWORD(2,2),&ws)){snprintf(error,DESK_ERR,"Winsock initialization failed");return 0;}
#endif
    memset(clients,0,sizeof(clients));for(i=0;i<CLIENTS;i++)clients[i].fd=BAD_SOCKET;
    listener=socket(AF_INET,SOCK_STREAM,0);if(listener==BAD_SOCKET)goto fail;
    setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,(const char*)&one,sizeof(one));memset(&address,0,sizeof(address));address.sin_family=AF_INET;address.sin_port=htons((unsigned short)d->port);
    if(inet_pton(AF_INET,d->bind,&address.sin_addr)!=1||bind(listener,(struct sockaddr*)&address,sizeof(address))||listen(listener,8)||!nonblocking(listener))goto fail;
    desk_management_init(d);
    fprintf(stdout,"DSC %s listening on %s:%d (%s); token is never logged\n",DESK_VERSION,d->bind,d->port,d->headless?"headless":"fbdev");fflush(stdout);
    const char *ready=getenv("DSC_READY_FILE");
    uint64_t healthy_at=desk_millis()+15000;
    while(!*stopping&&!d->maintenance_requested&&!d->panel_reopen_failed){
        if(ready&&*ready&&(d->frame||d->renderer_suspended)&&desk_millis()>=healthy_at){
            char why[DESK_ERR];
            if(desk_write_atomic(ready,"ready",why))ready=NULL;
            else healthy_at=desk_millis()+5000;
        }
        uint64_t now;desk_management_poll(d);desk_tick(d);now=desk_millis();hub_tick(d,now);FD_ZERO(&readfds);FD_ZERO(&writefds);FD_SET(listener,&readfds);maximum=listener;
        for(i=0;i<CLIENTS;i++){Client *c=clients+i;if(c->fd==BAD_SOCKET)continue;
            if(c->touch_stream){
                if(!cast_owner(d,c)||now>c->deadline||!touch_pump(d,c,now)){
                    touch_close(d,c);continue;
                }
            }
            if(c->rhythm&&(c->rhythm!=rhythm_generation||!rhythm_current(c,now)||!desk_music_ready(d))){client_close(c);continue;}
            if(now>c->deadline||(c->avc&&!cast_owner(d,c))){
#ifdef DSC_PHONE_VIDEO
            if(c->avc){avc_close(d,c);continue;}
#endif
            client_close(c);continue;}if(c->output)FD_SET(c->fd,&writefds);else FD_SET(c->fd,&readfds);if(c->fd>maximum)maximum=c->fd;}
        int encoder=desk_input_notify_fd(d),scanout=-1;
#if defined(__linux__) && defined(DSC_PHONE_VIDEO) && defined(DESK_WITH_ALSA) && defined(DESK_WITH_CURL)
        if(d->tv)desk_tv_watch(d,&readfds,&writefds,&maximum);
#endif
#ifndef _WIN32
        /* Wake on a real panel event, like touch and encoder input. The
         * renderer drains the socket on the next tick; this loop never
         * competes with the page transition worker for its timestamps. */
        if(!d->display.standby)scanout=desk_renderer_notify_fd(d);
        if(scanout>=0&&scanout<FD_SETSIZE){
            FD_SET(scanout,&readfds);
            if(scanout>maximum)maximum=scanout;
        }else scanout=-1;
        int touch=desk_touch_notify_fd(d);
        if(touch>=0&&touch<FD_SETSIZE){
            FD_SET(touch,&readfds);
            if(touch>maximum)maximum=touch;
        }
        if(encoder>=0&&encoder<FD_SETSIZE){
            FD_SET(encoder,&readfds);
            if(encoder>maximum)maximum=encoder;
        }
#endif
        timeout.tv_sec=0;
        /* Keep the short timeout for polled GPIO and timer fallback. */
        if(d->display.standby)timeout.tv_usec=encoder<0?12000:200000;
        else if(d->gpio_fd>=0&&encoder<0)timeout.tv_usec=1000;
        else if(desk_pocket_playing(d))timeout.tv_usec=1500;
        else if(scanout>=0)timeout.tv_usec=6000;
        else if(desk_renderer_animating(d))timeout.tv_usec=1000;
        else timeout.tv_usec=(d->notice_start||d->clock_notice_visible)?2000:1000*desk_renderer_wait_ms(d,10);
        rc=select((int)maximum+1,&readfds,&writefds,NULL,&timeout);if(rc<0){if(pending())continue;goto fail;}if(!rc)continue;
        if(FD_ISSET(listener,&readfds)){socket_t fd=accept(listener,NULL,NULL);if(fd!=BAD_SOCKET){for(i=0;i<CLIENTS;i++)if(clients[i].fd==BAD_SOCKET)break;if(i==CLIENTS||!nonblocking(fd))close_socket(fd);else{Client *c=clients+i;c->fd=fd;c->capacity=HEADER_LIMIT;c->input=(char*)calloc(c->capacity+1,1);c->deadline=now+5000;if(!c->input)client_close(c);}}}
        for(i=0;i<CLIENTS;i++){Client *c=clients+i;if(c->fd==BAD_SOCKET)continue;
            if(c->output&&FD_ISSET(c->fd,&writefds)){
                int was_touch=c->touch_stream&&cast_owner(d,c);client_flush(c);
                if(was_touch&&c->fd==BAD_SOCKET)desk_cast_end(d);
            }
            else if(!c->output&&FD_ISSET(c->fd,&readfds)){
#ifdef DSC_PHONE_VIDEO
                if(c->avc){avc_read(d,c);continue;}
#endif
                if(c->rhythm){rhythm_read(d,c);continue;}
                /* The touch socket is strictly outbound after the upgrade. */
                if(c->touch_stream){touch_close(d,c);continue;}
                /* A tiny status/input request should not clear a 1 MiB buffer.
                 * Grow only after the existing parser validates Content-Length. */
                if(c->parsed&&c->expected>c->capacity){
                    char *input=realloc(c->input,c->expected+2);
                    if(!input){error_response(c,503,"Request memory unavailable");continue;}
                    c->input=input;c->capacity=c->expected+1;
                }
                size_t available=c->capacity-c->used;int n;if(!available){error_response(c,413,"Request too large");continue;}n=recv(c->fd,c->input+c->used,(int)available,0);
                if(n>0){c->used+=(size_t)n;c->input[c->used]=0;if(!c->parsed&&parse_headers(c)<0){error_response(c,400,"Malformed HTTP headers");continue;}if(c->parsed&&c->used>=c->expected){if(c->used!=c->expected||(!c->jpeg&&memchr(c->input+c->header,0,c->expected-c->header))){error_response(c,400,"Pipelined, NUL or trailing request data is not supported");continue;}route(d,c);if(c->output&&!c->avc&&!c->upgrade)client_flush(c);}}
                else if(n==0||!pending())client_close(c);
            }
        }
    }
    desk_management_close();for(i=0;i<CLIENTS;i++)client_close(clients+i);close_socket(listener);
#ifdef _WIN32
    WSACleanup();
#endif
    if(d->panel_reopen_failed){snprintf(error,DESK_ERR,"Panel resources unavailable after DSI restart");return 0;}
    return 1;
fail:snprintf(error,DESK_ERR,"HTTP listener failed; verify IPv4 address and available port");for(i=0;i<CLIENTS;i++)client_close(clients+i);if(listener!=BAD_SOCKET)close_socket(listener);
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
