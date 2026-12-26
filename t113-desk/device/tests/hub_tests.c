/* Exercise the management handler using a deterministic clock and display adapter.
 * The real HTTP server checks bearer tokens before dispatching to this handler. */
#include "desk.h"
#include "pocket.h"
#include "management.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#include <utime.h>
#endif
#define REQUIRE(e) do{if(!(e)){fprintf(stderr,"hub check failed at %d: %s\n",__LINE__,#e);exit(1);}}while(0)
typedef struct {char *input,*method;int origin,json_body,code;size_t expected,header;} Client;
static int fail_display;
static uint64_t now_ms;
static void response(Client *c,int status,cJSON *body){c->code=status;cJSON_Delete(body);}
static void error_response(Client *c,int status,const char *message){(void)message;c->code=status;}
static int switch_display(Desk *d,cJSON *settings,char *error){
    (void)error;if(fail_display)return 0;
    cJSON_Delete(d->settings);d->settings=dj_clone(settings);return d->settings!=NULL;
}
#define desk_millis() now_ms
#define desk_save_settings switch_display
#include "../src/device_hub.inc"
#undef desk_millis
#undef desk_save_settings
static int report(Desk *d,const char *op,const char *who,const char *extra){
    char body[320];snprintf(body,sizeof body,"{\"deviceId\":\"%s\",\"owner\":\"%s\",\"action\":\"%s\",\"mode\":\"wireless\"%s}",desk_management_id(),who,op,extra);
    Client c={.method="POST",.json_body=1,.input=body,.expected=strlen(body)};
    hub_route(d,&c);return c.code;
}
static int request(Desk *d,const char *op,const char *who){
    return report(d,op,who,",\"receiving\":true");
}
#ifndef _WIN32
static void test_cache(void){
    char folder[]="hub-test-XXXXXX";REQUIRE(mkdtemp(folder));
    int fd=hub_dir(folder);REQUIRE(fd>=0);
    const char *files[]={"old.tmp","new.tmp","backup.bin","linked.tmp"};
    time_t now=time(NULL);
    for(int i=0;i<4;i++){
        int out=openat(fd,files[i],O_WRONLY|O_CREAT|O_EXCL,0600);REQUIRE(out>=0);
        REQUIRE(write(out,"123",3)==3);close(out);
        struct timespec stamp={now-(i==1?60:90000),0},ts[2]={stamp,stamp};
        REQUIRE(!utimensat(fd,files[i],ts,0));
    }
    REQUIRE(!symlinkat("backup.bin",fd,"link.tmp"));
    REQUIRE(!linkat(fd,"linked.tmp",fd,"hard.tmp",0));
    HubStorage scan={.remaining=64,.now=now};
    hub_folder(&scan,hub_dir(folder),HUB_CACHE,1);REQUIRE(scan.reclaimable==3&&scan.cleared==0);
    HubStorage clean={.remaining=64,.now=now,.clean=1};
    hub_folder(&clean,hub_dir(folder),HUB_CACHE,1);REQUIRE(clean.cleared==3&&!clean.failed);
    REQUIRE(faccessat(fd,"old.tmp",F_OK,0)==-1&&errno==ENOENT);
    for(int i=1;i<4;i++)REQUIRE(!unlinkat(fd,files[i],0));
    REQUIRE(!unlinkat(fd,"link.tmp",0));REQUIRE(!unlinkat(fd,"hard.tmp",0));close(fd);REQUIRE(!rmdir(folder));
}
#endif
int main(void){
    static Desk d;const char *a="desktop-session-one",*b="desktop-session-two";
    d.settings=desk_default_settings();d.display.state=DESK_DISPLAY_ACTIVE;
    d.home.pressed=1;REQUIRE(request(&d,"enter",a)==409);d.home.pressed=0;
    d.display.state=DESK_DISPLAY_OFF;REQUIRE(request(&d,"enter",a)==409);
    d.display.state=DESK_DISPLAY_CLOCK;d.display.reason=DESK_REASON_IDLE;
    now_ms=1000;REQUIRE(request(&d,"enter",a)==200);REQUIRE(request(&d,"leave",b)==409);
    now_ms=51000;hub_tick(&d,now_ms);REQUIRE(request(&d,"alive",a)==200);
    now_ms+=29000;REQUIRE(request(&d,"alive",b)==409);hub_tick(&d,now_ms);
    REQUIRE(!strcmp(dj_str(d.settings,"mode",""),"wireless"));
    fail_display=1;hub_tick(&d,now_ms+1000);REQUIRE(d.hub_deadline!=0);
    fail_display=0;hub_tick(&d,now_ms+6000);
    REQUIRE(!d.hub_deadline&&!d.hub_owner[0]&&!strcmp(dj_str(d.settings,"mode",""),"cards"));
    now_ms+=6000;
    REQUIRE(request(&d,"alive",a)==409);REQUIRE(hub_resumable(&d,now_ms));
    REQUIRE(request(&d,"resume",b)==409);d.home.panel=1;REQUIRE(request(&d,"resume",a)==409);d.home.panel=0;
    REQUIRE(request(&d,"resume",a)==200);REQUIRE(request(&d,"resume",a)==409);
    REQUIRE(request(&d,"alive",a)==200);REQUIRE(request(&d,"leave",a)==200);
    REQUIRE(request(&d,"resume",a)==409); /* explicit exit */
    REQUIRE(request(&d,"enter",b)==200);
    now_ms+=45000;REQUIRE(report(&d,"alive",b,",\"receiving\":false")==200);
    now_ms+=11000;hub_tick(&d,now_ms);REQUIRE(!d.hub_deadline);
    REQUIRE(!hub_resumable(&d,now_ms));
    REQUIRE(request(&d,"enter",b)==200);now_ms+=50000;
    REQUIRE(report(&d,"alive",b,"")==200); /* previous clients */
    now_ms+=6000;hub_tick(&d,now_ms);REQUIRE(d.hub_deadline);
    now_ms+=25000;hub_tick(&d,now_ms);REQUIRE(!d.hub_deadline);
    REQUIRE(request(&d,"resume",b)==409); /* never confirmed a picture */
    REQUIRE(request(&d,"enter",b)==200);REQUIRE(request(&d,"alive",b)==200);
    now_ms+=31000;hub_tick(&d,now_ms);REQUIRE(hub_resumable(&d,now_ms));
    REQUIRE(!hub_resumable(&d,now_ms+12ULL*60*60*1000));
    d.display.initialized=1;d.headless=1;desk_display_input_at(&d,now_ms,time(NULL));
    REQUIRE(!d.hub_resume_owner[0]);REQUIRE(request(&d,"resume",b)==409);
    REQUIRE(!strcmp(dj_str(d.settings,"mode",""),"cards"));
    dj_set(d.settings,"mode",cJSON_CreateString("wired"));hub_tick(&d,999999);
    REQUIRE(!strcmp(dj_str(d.settings,"mode",""),"wired"));cJSON_Delete(d.settings);
#ifndef _WIN32
    test_cache();
#endif
    puts("Hub checks passed");return 0;
}
