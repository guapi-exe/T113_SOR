#define _XOPEN_SOURCE 600
#include "management.h"
#ifdef DSC_PHONE_VIDEO
#include "video.h"
#endif
#include "screen_terminal.h"
#include "firmware_device.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifndef _WIN32
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>
#else
#include <windows.h>
#include <bcrypt.h>
#endif

enum { GRANTS=8, REMOTE_TERMINALS=2, TERMINALS=REMOTE_TERMINALS+1, OUTPUT_BYTES=65536 };
typedef struct {char id[33],name[81],token[65],touch_key[65];} Grant;
typedef struct {
    char id[33],name[33];int master,pid,closed;
    unsigned char output[OUTPUT_BYTES];uint64_t begin,end;
    unsigned char input[8192];size_t input_used,input_sent;
    uint64_t last_activity;
} Terminal;
static struct {
    Desk *owner;int initialized,udp,attempts,grant_count,cast_challenge;
    char id[65],challenge[33],pin[7],tmux[DESK_PATH];
    uint64_t expires,cooldown,last_pair_request,last_auth;
    Grant grants[GRANTS];Terminal terminals[TERMINALS];
    int retired[32],page_pid,pending_rows;
} management;

static int random_bytes(void *out,size_t count){
#ifdef _WIN32
    return BCryptGenRandom(NULL,out,(ULONG)count,BCRYPT_USE_SYSTEM_PREFERRED_RNG)==0;
#else
    int fd=open("/dev/urandom",O_RDONLY|O_CLOEXEC);if(fd<0)return 0;
    size_t used=0;while(used<count){ssize_t n=read(fd,(char*)out+used,count-used);if(n>0)used+=(size_t)n;else if(errno!=EINTR){close(fd);return 0;}}
    close(fd);return 1;
#endif
}
static int random_hex(char *out,size_t bytes){
    unsigned char data[32];const char *hex="0123456789abcdef";if(bytes>32||!random_bytes(data,bytes))return 0;
    for(size_t i=0;i<bytes;i++){out[i*2]=hex[data[i]>>4];out[i*2+1]=hex[data[i]&15];}out[bytes*2]=0;return 1;
}
static int equal_secret(const char *a,const char *b){size_t n=strlen(a);unsigned diff=0;if(n!=strlen(b)||!n)return 0;for(size_t i=0;i<n;i++)diff|=(unsigned char)a[i]^(unsigned char)b[i];return diff==0;}
static cJSON *failure(const char *message){cJSON *v=cJSON_CreateObject();cJSON_AddBoolToObject(v,"ok",0);cJSON_AddStringToObject(v,"error",message);return v;}
static int save_grants(Desk *d){
    char path[DESK_PATH],error[DESK_ERR];snprintf(path,sizeof(path),"%s/pairing.json",d->state_dir);
    cJSON *v=cJSON_CreateObject(),*list=cJSON_AddArrayToObject(v,"clients");cJSON_AddStringToObject(v,"deviceId",management.id);
    for(int i=0;i<management.grant_count;i++){Grant *g=&management.grants[i];cJSON *r=cJSON_CreateObject();cJSON_AddItemToArray(list,r);cJSON_AddStringToObject(r,"id",g->id);cJSON_AddStringToObject(r,"name",g->name);cJSON_AddStringToObject(r,"token",g->token);if(*g->touch_key)cJSON_AddStringToObject(r,"touchKey",g->touch_key);}
    int ok=desk_write_json(path,v,error);cJSON_Delete(v);
#ifndef _WIN32
    if(ok)chmod(path,0600);
#endif
    return ok;
}
static void terminal_close(Terminal *t){
#ifndef _WIN32
    if(t->master>=0)close(t->master);
    if(t->pid>0){kill(t->pid,SIGHUP);if(waitpid(t->pid,NULL,WNOHANG)==0)for(int i=0;i<32;i++)if(!management.retired[i]){management.retired[i]=t->pid;break;}}
#endif
    t->master=-1;t->pid=0;t->closed=1;
}
void desk_management_close(void){
    if(!management.initialized)return;
    for(int i=0;i<TERMINALS;i++)terminal_close(&management.terminals[i]);
#ifndef _WIN32
    for(int i=0;i<32;i++)if(management.retired[i]){kill(management.retired[i],SIGKILL);while(waitpid(management.retired[i],NULL,0)<0&&errno==EINTR){}}
    if(management.page_pid>0){kill(management.page_pid,SIGKILL);while(waitpid(management.page_pid,NULL,0)<0&&errno==EINTR){}}
    if(management.udp>=0)close(management.udp);
#endif
    memset(&management,0,sizeof(management));management.udp=-1;
    for(int i=0;i<TERMINALS;i++)management.terminals[i].master=-1;
}
int desk_has_clients(void){return management.initialized && management.grant_count>0;}
void desk_management_init(Desk *d){
    if(management.initialized)desk_management_close();
    memset(&management,0,sizeof(management));management.udp=-1;management.owner=d;management.initialized=1;
    for(int i=0;i<TERMINALS;i++)management.terminals[i].master=-1;
    char path[DESK_PATH];snprintf(path,sizeof(path),"%s/pairing.json",d->state_dir);
    char *text=desk_read(path,16384);cJSON *v=text?dj_parse(text):NULL;free(text);
    const char *id=dj_str(v,"deviceId","");if(strlen(id)>5&&strlen(id)<sizeof(management.id))snprintf(management.id,sizeof(management.id),"%s",id);
    cJSON *list=dj_get(v,"clients");for(cJSON *r=list?list->child:NULL;r&&management.grant_count<GRANTS;r=r->next){
        const char *token=dj_str(r,"token",""),*cid=dj_str(r,"id","");if(strlen(token)!=64||strlen(cid)!=32)continue;
        Grant *g=&management.grants[management.grant_count++];snprintf(g->token,sizeof(g->token),"%s",token);snprintf(g->id,sizeof(g->id),"%s",cid);snprintf(g->name,sizeof(g->name),"%.80s",dj_str(r,"name","DSC"));
        const char *key=dj_str(r,"touchKey","");
        if(strlen(key)==64&&strspn(key,"0123456789abcdef")==64)memcpy(g->touch_key,key,65);
    }cJSON_Delete(v);
    /* Keep only the board's public identifier across a reset. Never copy grants. */
    const char *identity=getenv("DSC_IDENTITY_FILE");
    if(identity&&*identity&&!*management.id){
        char *saved=desk_read(identity,64);
        if(saved&&strlen(saved)==36&&!strncmp(saved,"dsc-",4)&&strspn(saved+4,"0123456789abcdef")==32){
            memcpy(management.id,saved,37);save_grants(d);
        }
        free(saved);
    }
    if(!*management.id){char hex[33];if(random_hex(hex,16)){snprintf(management.id,sizeof(management.id),"dsc-%s",hex);save_grants(d);}}
    if(identity&&*identity&&*management.id){
        char err[DESK_ERR],*old=desk_read(identity,64);
        if(!old||strcmp(old,management.id))desk_write_atomic(identity,management.id,err);
        free(old);
    }
#ifndef _WIN32
#ifndef DSC_PROTECTED_CORE
    const char *tmux=getenv("DSC_TMUX");
    if(tmux&&tmux[0]=='/'&&strlen(tmux)<sizeof(management.tmux)&&!access(tmux,X_OK))snprintf(management.tmux,sizeof(management.tmux),"%s",tmux);
    else for(int i=0;i<4;i++){const char *candidate=i==0?"/tmp/dsc-home/assets/tmux/run-tmux":i==1?"/usr/bin/tmux":i==2?"/tmp/dsc-management-deps/tmux-compat-2.9a/run-tmux":"/opt/dsc/assets/tmux/run-tmux";if(!access(candidate,X_OK)){snprintf(management.tmux,sizeof(management.tmux),"%s",candidate);break;}}
#else
    management.tmux[0]=0; /* No privileged shell in the production profile. */
#endif
    /* Private/headless service instances must not contend with the physical
     * screen's LAN advertisement port. Normal device startup leaves this unset. */
    if(!getenv("DSC_DISABLE_DISCOVERY")||strcmp(getenv("DSC_DISABLE_DISCOVERY"),"1"))
        management.udp=socket(AF_INET,SOCK_DGRAM,0);
    if(management.udp>=0){int one=1;setsockopt(management.udp,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one));struct sockaddr_in a={0};a.sin_family=AF_INET;a.sin_port=htons(17833);a.sin_addr.s_addr=htonl(INADDR_ANY);
        if(bind(management.udp,(struct sockaddr*)&a,sizeof(a))){close(management.udp);management.udp=-1;}else{fcntl(management.udp,F_SETFL,O_NONBLOCK);fcntl(management.udp,F_SETFD,FD_CLOEXEC);}}
#endif
}
int desk_cast_begin(Desk *d){
    if(d->tv||*d->cast_session||!random_hex(d->cast_session,32))return 0;
    d->cast_deadline=desk_millis()+60000;
    d->cast_sequence=0;
    return 1;
}
const char *desk_management_id(void){return *management.id?management.id:"t113-desk";}
/* Separate from the HTTP bearer. Only disclose this at physical code pairing. */
const char *desk_cast_touch_key(const char *token){
    for(int i=0;i<management.grant_count;i++){
        Grant *g=management.grants+i;
        if(*g->touch_key&&equal_secret(token,g->token))return g->touch_key;
    }
    return NULL;
}
int desk_management_authorized(const char *token){
    for(int i=0;i<management.grant_count;i++)if(equal_secret(token,management.grants[i].token)){management.last_auth=desk_millis();return 1;}return 0;
}
int desk_management_pairing_active(void){return management.initialized&&*management.challenge&&desk_millis()<management.expires;}
static cJSON *pair_start(Desk *d,int *status,int guest){
    if(*d->cast_session||(desk_management_pairing_active()&&management.cast_challenge!=guest)){
        *status=409;return failure("Another session is active");
    }
    uint64_t now=desk_millis();if(now<management.cooldown){*status=429;return failure("Pairing is temporarily locked; retry later");}
    if(strcmp(dj_str(d->settings,"mode","cards"),"cards")){*status=409;return failure("Return the screen to cards mode before showing a pairing code");}
    if(!desk_management_pairing_active()){
        if(management.last_pair_request&&now-management.last_pair_request<30000){*status=429;return failure("Please wait before requesting a new code");}
        unsigned value;if(!random_hex(management.challenge,16)||!random_bytes(&value,sizeof(value))){*status=503;return failure("Random source unavailable");}
        management.cast_challenge=guest;
        snprintf(management.pin,sizeof(management.pin),"%06u",value%1000000u);management.expires=now+120000;management.attempts=0;management.last_pair_request=now;
        desk_display_input_at(d,now,time(NULL));char ignored[DESK_ERR];desk_render(d,ignored);
    }
    char expiry[32];desk_iso(time(NULL)+(time_t)((management.expires-now)/1000),expiry);
    cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"challengeId",management.challenge);cJSON_AddStringToObject(v,"deviceId",management.id);cJSON_AddStringToObject(v,"expiresAt",expiry);cJSON_AddNumberToObject(v,"codeLength",6);return v;
}
static cJSON *pair_complete(Desk *d,const cJSON *body,int *status,int guest){
    uint64_t now=desk_millis();if(now<management.cooldown){*status=429;return failure("Pairing is temporarily locked");}
    if(!desk_management_pairing_active()||management.cast_challenge!=guest||strcmp(dj_str(body,"challengeId",""),management.challenge)){*status=410;return failure("Pairing code expired; request a new code");}
    const char *code=dj_str(body,"code",""),*name=dj_str(body,"name","DSC");int valid=strlen(code)==6;
    for(size_t i=0;i<strlen(code);i++)if(code[i]<'0'||code[i]>'9')valid=0;
    if(!valid||!equal_secret(code,management.pin)){
        if(++management.attempts>=5){management.challenge[0]=management.pin[0]=0;management.cooldown=now+60000;char ignored[DESK_ERR];desk_render(d,ignored);}
        *status=403;return failure("Pairing code did not match");
    }
    /* Guest codes never create a management grant or touch the paired client list. */
    if(guest){
        if(!desk_cast_begin(d)){*status=409;return failure("Display busy");}
        d->cast_usb_only=1;
        management.challenge[0]=management.pin[0]=0;
        char ignored[DESK_ERR];desk_render(d,ignored);
        cJSON *r=cJSON_CreateObject();cJSON_AddStringToObject(r,"session",d->cast_session);
#ifdef DSC_PHONE_VIDEO
        cJSON_AddBoolToObject(r,"h264",!d->headless);
        cJSON_AddBoolToObject(r,"h265",!d->headless&&video_hevc_available());
#endif
        return r;
    }
    int slot=management.grant_count;
    /* A phone upgrading its existing pairing must prove both the old grant
     * and a fresh on-screen code. It must not consume another client slot. */
    const char *previous=dj_str(body,"replaceToken","");
    if(strlen(previous)==64)for(int i=0;i<management.grant_count;i++)
        if(equal_secret(previous,management.grants[i].token)){slot=i;break;}
    if(slot>=GRANTS){*status=409;return failure("Paired computer limit reached");}
    if(strlen(name)>80){*status=400;return failure("Computer name too long");}
    Grant fresh={0},*g=management.grants+slot,old=*g;
    int adding=slot==management.grant_count;
    if(!random_hex(fresh.token,32)||!random_hex(fresh.id,16)||
       (dj_bool(body,"touch",0)&&!random_hex(fresh.touch_key,32))){*status=503;return failure("Random source unavailable");}
    snprintf(fresh.name,sizeof(fresh.name),"%s",name);*g=fresh;management.grant_count+=adding;
    if(!save_grants(d)){management.grant_count-=adding;*g=old;*status=500;return failure("Cannot save pairing");}
    cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"deviceId",management.id);cJSON_AddStringToObject(v,"clientId",g->id);cJSON_AddStringToObject(v,"token",g->token);
    if(*g->touch_key)cJSON_AddStringToObject(v,"touchKey",g->touch_key);
    management.challenge[0]=management.pin[0]=0;management.last_auth=now;char ignored[DESK_ERR];desk_render(d,ignored);return v;
}
cJSON *desk_usb_cast_pair(Desk *d,const char *action,const cJSON *body,int *status){
    if(!strcmp(action,"request"))return pair_start(d,status,1);
    if(!strcmp(action,"confirm"))return pair_complete(d,body,status,1);
    if(!strcmp(action,"cancel")){
        if(!desk_management_pairing_active()||!management.cast_challenge||
           strcmp(dj_str(body,"challengeId",""),management.challenge)){
            *status=410;return failure("Expired request");
        }
        management.challenge[0]=management.pin[0]=0;
        char ignored[DESK_ERR];desk_render(d,ignored);
        return dj_parse("{\"ok\":true}");
    }
    *status=404;return failure("Unknown action");
}
static void pair_node(cJSON *nodes,const char *id,const char *type,double x,double y,double w,double h,const char *color,const char *text,int size){
    cJSON *n=cJSON_CreateObject();cJSON_AddItemToArray(nodes,n);cJSON_AddStringToObject(n,"id",id);cJSON_AddStringToObject(n,"type",type);cJSON_AddNumberToObject(n,"x",x);cJSON_AddNumberToObject(n,"y",y);cJSON_AddNumberToObject(n,"width",w);cJSON_AddNumberToObject(n,"height",h);cJSON_AddStringToObject(n,"color",color);
    if(text){cJSON_AddStringToObject(n,"text",text);cJSON_AddNumberToObject(n,"fontSize",size);cJSON_AddStringToObject(n,"align","center");}else cJSON_AddNumberToObject(n,"radius",20);
}
cJSON *desk_management_pairing_scene(Desk *d){
    cJSON *v=cJSON_CreateObject(),*nodes=cJSON_AddArrayToObject(v,"nodes");cJSON_AddNumberToObject(v,"width",d->width);cJSON_AddNumberToObject(v,"height",d->height);int dark=strcmp(dj_str(d->settings,"theme","dark"),"light")!=0;
    cJSON_AddStringToObject(v,"background",dark?"#19191B":"#F6F6F5");cJSON_AddBoolToObject(v,"pairPanel",1);
    const char *ink=dark?"#F7F5F8":"#1F2022",*muted=dark?"#ACAEAE":"#636669";
    double sx=d->width/1024.,sy=d->height/768.,sc=sx<sy?sx:sy;
    double unit=sc*(sy>sx?1.28:1),left=(d->width-672*unit)/2,top=(d->height-438*unit)/2;
    pair_node(nodes,"pair-panel","rect",left,top,672*unit,438*unit,dark?"#232325":"#FFFFFF",NULL,0);
    left+=24*unit;
    pair_node(nodes,"pair-heading","text",left,top+39*unit,624*unit,50*unit,ink,management.cast_challenge?"USB 临时投屏":"连接 DSC",(int)(30*unit));
    pair_node(nodes,"pair-hint","text",left,top+102*unit,624*unit,46*unit,muted,management.cast_challenge?"在浏览器中输入以下六位码":"在电脑或手机上的 DSC 中输入配对码",(int)(21*unit));
    char pin[16];snprintf(pin,sizeof(pin),"%c %c %c  %c %c %c",management.pin[0],management.pin[1],management.pin[2],management.pin[3],management.pin[4],management.pin[5]);
    pair_node(nodes,"pair-code","text",left,top+160*unit,624*unit,102*unit,ink,pin,(int)(66*unit));
    pair_node(nodes,"pair-expiry","text",left,top+282*unit,624*unit,40*unit,muted,management.cast_challenge?"两分钟内有效 · 仅允许本次投屏":"配对码两分钟内有效",(int)(19*unit));
    pair_node(nodes,"pair-cancel","text",left,top+365*unit,624*unit,43*unit,ink,"轻点屏幕或按下滚轮取消",(int)(20*unit));return v;
}
int desk_management_pairing_input(Desk *d,const cJSON *event){
    if(!desk_management_pairing_active())return 0;
    const char *type=dj_str(event,"type","");if(!strcmp(type,"back")||!strcmp(type,"click")||(!strcmp(type,"touch")&&!strcmp(dj_str(event,"phase",""),"up"))){management.challenge[0]=management.pin[0]=0;char error[DESK_ERR];desk_render(d,error);}return 1;
}
static char *base64_encode(const unsigned char *bytes,size_t count){
    static const char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";char *out=malloc((count+2)/3*4+1);if(!out)return NULL;size_t used=0;
    for(size_t i=0;i<count;i+=3){unsigned a=bytes[i],b=i+1<count?bytes[i+1]:0,c=i+2<count?bytes[i+2]:0;out[used++]=alphabet[a>>2];out[used++]=alphabet[((a&3)<<4)|(b>>4)];out[used++]=i+1<count?alphabet[((b&15)<<2)|(c>>6)]:'=';out[used++]=i+2<count?alphabet[c&63]:'=';}out[used]=0;return out;
}
static Terminal *find_terminal(const char *id){if(!management.initialized||!*id)return NULL;for(int i=0;i<TERMINALS;i++)if(*management.terminals[i].id&&!strcmp(management.terminals[i].id,id))return &management.terminals[i];return NULL;}
static int queue_input(Terminal *t,const char *bytes,size_t length){
    size_t pending=t->input_used-t->input_sent;
    if(length>sizeof(t->input)-pending)return 0;
    memmove(t->input,t->input+t->input_sent,pending);
    memcpy(t->input+pending,bytes,length);
    t->input_sent=0;t->input_used=pending+length;
    return 1;
}
static cJSON *console_status(void){
    cJSON *v=cJSON_CreateObject(),*sessions=cJSON_AddArrayToObject(v,"sessions");cJSON_AddBoolToObject(v,"available",*management.tmux!=0);cJSON_AddBoolToObject(v,"tmuxAvailable",*management.tmux!=0);cJSON_AddStringToObject(v,"transport","lan");
#ifdef DSC_PROTECTED_CORE
    cJSON_AddStringToObject(v,"reason","受保护固件未开放系统终端");
#else
    if(!*management.tmux)cJSON_AddStringToObject(v,"reason","设备尚未安装 tmux 终端组件");
#endif
    for(int i=0;i<REMOTE_TERMINALS;i++){Terminal *t=&management.terminals[i];if(*t->id&&!t->closed){cJSON *s=cJSON_CreateObject();cJSON_AddItemToArray(sessions,s);cJSON_AddStringToObject(s,"sessionId",t->id);cJSON_AddStringToObject(s,"name",t->name);cJSON_AddStringToObject(s,"mode","tmux");}}return v;
}
static int geometry(const cJSON *body,int *cols,int *rows){double c=dj_num(body,"cols",80),r=dj_num(body,"rows",24);*cols=(int)c;*rows=(int)r;return c==*cols&&r==*rows&&*cols>=20&&*cols<=300&&*rows>=5&&*rows<=120;}
static cJSON *terminal_open(const cJSON *body,int *status,int screen){
#ifdef _WIN32
    (void)body;*status=501;return failure("PTY requires the Linux device");
#else
#ifdef DSC_PROTECTED_CORE
    *status=403;return failure("受保护固件未开放系统终端");
#endif
    int cols,rows;if(!*management.tmux){*status=501;return failure("tmux is not installed on the device");}if(!geometry(body,&cols,&rows)){*status=400;return failure("Invalid terminal dimensions");}
    const char *name=screen?"screen":dj_str(body,"session","main");if(!strncmp(name,"dsc-",4))name+=4;
    if(!screen&&strcmp(name,"main")&&strcmp(name,"session2")){*status=400;return failure("Choose main or session2");}
    int retired=0;for(int i=0;i<32;i++)if(management.retired[i])retired++;if(retired>=30){*status=503;return failure("Terminal clients are still detaching");}
    Terminal *t=NULL;
    for(int i=screen?REMOTE_TERMINALS:0;i<(screen?TERMINALS:REMOTE_TERMINALS);i++)
        if(management.terminals[i].master<0){t=&management.terminals[i];break;}
    if(!t){*status=409;return failure("Terminal clients are already attached");}
    memset(t,0,sizeof(*t));t->master=-1;if(!random_hex(t->id,16)){*status=503;return failure("Random source unavailable");}snprintf(t->name,sizeof(t->name),"dsc-%s",name);
    int master=posix_openpt(O_RDWR|O_NOCTTY|O_CLOEXEC);if(master<0||grantpt(master)||unlockpt(master)){if(master>=0)close(master);*status=500;return failure("Cannot open device PTY");}
    char *slave_name=ptsname(master);if(!slave_name){close(master);*status=500;return failure("Cannot locate device PTY");}
    int slave=open(slave_name,O_RDWR|O_NOCTTY);if(slave<0){close(master);*status=500;return failure("Cannot open device PTY slave");}
    struct winsize ws={(unsigned short)rows,(unsigned short)cols,0,0};ioctl(slave,TIOCSWINSZ,&ws);
    pid_t pid=fork();if(pid<0){close(master);close(slave);*status=500;return failure("Cannot start terminal client");}
    if(pid==0){
        setsid();ioctl(slave,TIOCSCTTY,0);dup2(slave,0);dup2(slave,1);dup2(slave,2);
        for(int fd=3;fd<1024;fd++)close(fd);
        setenv("TERM","xterm-256color",1);setenv("LC_ALL","C.UTF-8",1);
        unsetenv("ENV");unsetenv("BASH_ENV");
        /* Tina's login profile resets the wall clock. A terminal attachment is
         * an interactive, non-login shell and must not rerun boot scripts. */
        /* Also clear ENV inside a newly created pane: an already-running tmux
         * server can retain an environment from an earlier runtime version. */
        execl(management.tmux,management.tmux,"-L","dsc-managed","-f","/dev/null","new-session","-A","-s",t->name,"/bin/sh","-c","unset ENV BASH_ENV; exec /bin/sh",(char*)NULL);_exit(127);
    }
    close(slave);fcntl(master,F_SETFL,O_NONBLOCK);t->master=master;t->pid=(int)pid;t->last_activity=desk_millis();
    cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"sessionId",t->id);cJSON_AddStringToObject(v,"name",t->name);cJSON_AddStringToObject(v,"mode","tmux");return v;
#endif
}
static cJSON *terminal_request(const char *path,const cJSON *body,int *status,int screen){
    Terminal *t=find_terminal(dj_str(body,"sessionId",""));
    if(!t||(t==&management.terminals[REMOTE_TERMINALS])!=screen){*status=404;return failure("Terminal attachment no longer exists");}
    t->last_activity=desk_millis();
    if(!strcmp(path,"/v1/terminal/read")){
        double n=dj_num(body,"cursor",0);if(n<0||n>1e12||(double)(uint64_t)n!=n){*status=400;return failure("Invalid output cursor");}
        uint64_t cursor=(uint64_t)n;int truncated=cursor<t->begin;if(cursor<t->begin)cursor=t->begin;if(cursor>t->end)cursor=t->end;
        size_t length=(size_t)(t->end-cursor);if(length>16384)length=16384;unsigned char bytes[16384];for(size_t i=0;i<length;i++)bytes[i]=t->output[(cursor+i)%OUTPUT_BYTES];char *encoded=base64_encode(bytes,length);
        cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"data",encoded?encoded:"");free(encoded);cJSON_AddStringToObject(v,"encoding","base64");cJSON_AddNumberToObject(v,"cursor",(double)(cursor+length));cJSON_AddBoolToObject(v,"closed",t->closed&&cursor+length>=t->end);cJSON_AddBoolToObject(v,"truncated",truncated);return v;
    }
    if(!strcmp(path,"/v1/terminal/close")){terminal_close(t);return dj_parse("{\"ok\":true,\"sessionPreserved\":true}");}
#ifndef _WIN32
    if(t->closed){*status=410;return failure("Terminal client is closed; reattach to the tmux session");}
    if(!strcmp(path,"/v1/terminal/write")){
        const char *data=dj_str(body,"data",NULL);size_t length=data?strlen(data):0;if(!data||length>4096){*status=400;return failure("Terminal input exceeds 4096 bytes");}
        if(!queue_input(t,data,length)){*status=503;return failure("Terminal input is busy; retry");}
        cJSON *v=cJSON_CreateObject();cJSON_AddNumberToObject(v,"written",length);return v;
    }
    if(!strcmp(path,"/v1/terminal/resize")){int cols,rows;if(!geometry(body,&cols,&rows)){*status=400;return failure("Invalid terminal dimensions");}struct winsize ws={(unsigned short)rows,(unsigned short)cols,0,0};if(ioctl(t->master,TIOCSWINSZ,&ws)){*status=500;return failure("Cannot resize PTY");}return dj_parse("{\"ok\":true}");}
#endif
    *status=404;return failure("Unknown terminal operation");
}
int desk_terminal_attach_screen(char id[33],int cols,int rows,char *error){
    cJSON *geometry=cJSON_CreateObject();int status=200;
    cJSON_AddNumberToObject(geometry,"cols",cols);cJSON_AddNumberToObject(geometry,"rows",rows);
    cJSON *reply=terminal_open(geometry,&status,1);
    snprintf(id,33,"%s",dj_str(reply,"sessionId",""));
    if(!*id)snprintf(error,DESK_ERR,"%s",dj_str(reply,"error","无法打开终端"));
    cJSON_Delete(geometry);cJSON_Delete(reply);return *id!=0;
}
void desk_terminal_detach_screen(const char *id){
    Terminal *t=find_terminal(id);
    if(t==&management.terminals[REMOTE_TERMINALS]){
        management.pending_rows=0;
        if(!t->closed)terminal_close(t);
    }
}
int desk_terminal_screen_attached(const char *id){
    Terminal *t=&management.terminals[REMOTE_TERMINALS];
    if(!management.initialized||!*id||strcmp(t->id,id)||t->closed)return 0;
    t->last_activity=desk_millis();return 1;
}
int desk_terminal_screen_write(const char *id,const char *bytes,size_t length){
    return desk_terminal_screen_attached(id)&&queue_input(&management.terminals[REMOTE_TERMINALS],bytes,length);
}
#ifndef _WIN32
static void flush_screen_scroll(void){
    if(management.page_pid>0||!management.pending_rows)return;
    int rows=management.pending_rows;
    char count[16];
    snprintf(count,sizeof(count),"%d",abs(rows));
    pid_t pid=fork();
    if(pid<0)return;
    if(pid==0){
        int sink=open("/dev/null",O_RDWR);
        if(sink<0)_exit(1);
        for(int fd=0;fd<=2;fd++)dup2(sink,fd);
        for(int fd=3;fd<1024;fd++)close(fd);
        if(rows>0){
            execl(management.tmux,management.tmux,"-L","dsc-managed","copy-mode","-t","dsc-screen",";",
                  "send-keys","-t","dsc-screen","-X","-N",count,"scroll-up",(char *)NULL);
        }else{
            execl(management.tmux,management.tmux,"-L","dsc-managed","send-keys","-t","dsc-screen",
                  "-X","-N",count,"scroll-down-and-cancel",(char *)NULL);
        }
        _exit(127);
    }
    management.page_pid=pid;
    management.pending_rows=0;
}
#endif
int desk_terminal_screen_scroll(const char *id,int rows){
#ifdef _WIN32
    (void)id;(void)rows;return 0;
#else
    if(!desk_terminal_screen_attached(id))return 0;
    /* Merge touch samples while a single tmux command is in flight. */
    int pending=management.pending_rows+rows;
    management.pending_rows=pending>2000?2000:pending < -2000?-2000:pending;
    flush_screen_scroll();
    return 1;
#endif
}
void desk_management_poll(Desk *d){
    if(!management.initialized)return;
    if(*management.challenge&&desk_millis()>=management.expires){management.challenge[0]=management.pin[0]=0;char error[DESK_ERR];desk_render(d,error);}
#ifndef _WIN32
    for(int i=0;i<32;i++)if(management.retired[i]&&waitpid(management.retired[i],NULL,WNOHANG)!=0)management.retired[i]=0;
    if(management.page_pid>0&&waitpid(management.page_pid,NULL,WNOHANG)>0)management.page_pid=0;
    flush_screen_scroll();
    for(int i=0;i<TERMINALS;i++){Terminal *t=&management.terminals[i];if(t->master<0)continue;unsigned char bytes[4096];
        if(desk_millis()-t->last_activity>120000){terminal_close(t);continue;}
        if(t->input_used>t->input_sent){ssize_t n=write(t->master,t->input+t->input_sent,t->input_used-t->input_sent);if(n>0)t->input_sent+=(size_t)n;}
        for(int batch=0;batch<4;batch++){ssize_t n=read(t->master,bytes,sizeof(bytes));if(n<=0){if(!n||(errno!=EAGAIN&&errno!=EINTR)){terminal_close(t);}break;}
            if(i==REMOTE_TERMINALS){
                desk_screen_terminal_feed(d,(const char *)bytes,(size_t)n);
                continue;
            }
            for(ssize_t j=0;j<n;j++)t->output[t->end++%OUTPUT_BYTES]=bytes[j];if(t->end-t->begin>OUTPUT_BYTES)t->begin=t->end-OUTPUT_BYTES;}
        if(t->pid>0&&waitpid(t->pid,NULL,WNOHANG)==t->pid)t->pid=0;
    }
    if(management.udp>=0)for(int packet=0;packet<4;packet++){
        char input[513];struct sockaddr_in remote;socklen_t length=sizeof(remote);ssize_t n=recvfrom(management.udp,input,512,0,(struct sockaddr*)&remote,&length);if(n<0)break;input[n]=0;
        cJSON *request=dj_parse(input);const char *nonce=dj_str(request,"nonce","");
        if(!strcmp(dj_str(request,"type",""),"dsc.discover")&&dj_num(request,"version",0)==1&&strlen(nonce)==32){
            cJSON *reply=cJSON_CreateObject();cJSON_AddStringToObject(reply,"type","dsc.device");cJSON_AddNumberToObject(reply,"version",1);cJSON_AddStringToObject(reply,"nonce",nonce);cJSON_AddStringToObject(reply,"id",management.id);cJSON_AddStringToObject(reply,"name","DSC 桌面屏");cJSON_AddStringToObject(reply,"model","t113-s3");cJSON_AddStringToObject(reply,"runtimeVersion",DESK_VERSION);cJSON_AddNumberToObject(reply,"port",d->port);char *payload=cJSON_PrintUnformatted(reply);if(payload)sendto(management.udp,payload,strlen(payload),0,(struct sockaddr*)&remote,length);free(payload);cJSON_Delete(reply);
        }cJSON_Delete(request);
    }
#endif
}
int desk_management_route(Desk *d,const char *method,const char *path,const cJSON *body,int authenticated,cJSON **result,int *status){
    *status=200;
    if(!strcmp(method,"POST")&&!strcmp(path,"/v1/pair/start")){*result=pair_start(d,status,0);return 1;}
    if(!strcmp(method,"POST")&&!strcmp(path,"/v1/pair/complete")){*result=pair_complete(d,body,status,0);return 1;}
    if(!strcmp(path,"/v1/firmware")||!strncmp(path,"/v1/firmware/",13)){
        if(!authenticated){*status=401;*result=failure("Pair this computer before managing firmware");return 1;}
        return desk_firmware_route(d,method,path,body,result,status);
    }
    if(strncmp(path,"/v1/terminal",12))return 0;
    if(!authenticated){*status=401;*result=failure("Pair this computer before opening a terminal");return 1;}
    if(!strcmp(method,"GET")&&!strcmp(path,"/v1/terminal")){*result=console_status();return 1;}
    if(strcmp(method,"POST")){*status=405;*result=failure("POST required");return 1;}
    *result=!strcmp(path,"/v1/terminal/open")?terminal_open(body,status,0):terminal_request(path,body,status,0);return 1;
}
