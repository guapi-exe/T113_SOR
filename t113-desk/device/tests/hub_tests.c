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
static void test_agent_tasks(void){
    static Desk test;
    test.settings=desk_default_settings();
    test.card_count=1;DeskCard *c=&test.cards[0];strcpy(c->id,"ai-tasks");c->builtin=1;
    cJSON *v=dj_parse("{\"status\":\"ok\",\"sources\":[\"Codex\"],\"now\":42,\"items\":[{\"id\":\"1234567890abcdef\",\"agent\":\"Codex\",\"title\":\"build\",\"phase\":\"input\",\"step\":\"waiting\",\"start\":37,\"changed\":41,\"last\":42}]}");
    REQUIRE(v&&!task_snapshot(&test,v,1000));
    c->enabled=1;c->builtin=0;REQUIRE(!task_snapshot(&test,v,1000));
    c->builtin=1;REQUIRE(task_snapshot(&test,v,1200));
    cJSON_AddStringToObject(cJSON_GetArrayItem(dj_get(v,"items"),0),"prompt","blocked");
    REQUIRE(!task_snapshot(&test,v,1300)&&test.agent_tasks_at==1200);
    cJSON_Delete(v);
    v=dj_parse("{\"title\":\"AI\",\"message\":\"Codex\",\"eventId\":\"1111222233334444\",\"tone\":\"input\"}");
    REQUIRE(task_notice(&test,v,5000)&&task_notice(&test,v,5010));
    REQUIRE(test.notice_count==1&&test.notices[0].audible==DSC_TONE_INPUT);
    dj_set(v,"eventId",cJSON_CreateString("1111222233334445"));dj_set(v,"tone",cJSON_CreateString("done"));
    REQUIRE(!task_notice(&test,v,5200));REQUIRE(task_notice(&test,v,6100));
    REQUIRE(test.notice_count==2&&test.notices[1].audible==DSC_TONE_DONE);
    dj_set(test.settings,"quietNotifications",cJSON_CreateBool(1));
    dj_set(v,"eventId",cJSON_CreateString("1111222233334446"));dj_set(v,"tone",cJSON_CreateString("error"));
    REQUIRE(task_notice(&test,v,7500)&&test.notice_count==2&&test.history_count==3);
    cJSON_Delete(v);cJSON_Delete(test.settings);cJSON_Delete(test.agent_tasks);
}
/* Exercise the packaged Lua (including sandbox restrictions) with a real card context. */
static int task_has(const cJSON *scene,const char *key,const char *id){
    const cJSON *n;cJSON_ArrayForEach(n,dj_get(scene,key))if(!strcmp(dj_str(n,"id",""),id))return 1;
    return 0;
}
static cJSON *task_scene(Desk *d,DeskCard *card,const char *expected){
    char error[DESK_ERR]={0};cJSON *ctx=desk_context(d,card);
    dj_set(ctx,"surface",cJSON_CreateString(d->focused?"detail":"preview"));
    cJSON *scene=desk_run_card(d,card,"render",ctx,NULL,error,NULL);cJSON_Delete(ctx);
    if(!scene||!desk_scene_valid(scene,error)){fprintf(stderr,"task scene: %s\n",error);exit(1);}
    REQUIRE(!strcmp(dj_str(scene,"dataStatus",""),expected));return scene;
}
static void task_select(Desk *d,DeskCard *card,const char *id){
    char err[DESK_ERR]={0};cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"type","action");cJSON_AddStringToObject(v,"id",id);
    int ok=desk_card_event(d,card,v,err);cJSON_Delete(v);if(!ok)fprintf(stderr,"action %s: %s\n",id,err);REQUIRE(ok);
}
static void test_task_card(const char *cards,const char *dir){
    static Desk d;char error[DESK_ERR]={0},path[DESK_PATH];desk_mkdir(dir);
    snprintf(path,sizeof(path),"%s/tasks-%llu",dir,(unsigned long long)desk_millis());
    REQUIRE(desk_init(&d,cards,path,error));DeskCard *c=desk_find(&d,"ai-tasks");REQUIRE(c&&c->builtin&&c->enabled);
    d.width=1024;d.height=768;d.home.enabled=1;d.focused=0;
    cJSON *scene=task_scene(&d,c,"offline");REQUIRE(task_has(scene,"nodes","empty"));cJSON_Delete(scene);
    cJSON *v=dj_parse("{\"status\":\"ok\",\"sources\":[\"Codex\"],\"now\":42,\"items\":["
        "{\"id\":\"1234567890abcdef\",\"agent\":\"Codex\",\"title\":\"build\",\"phase\":\"input\",\"step\":\"waiting\",\"start\":37,\"changed\":41,\"last\":42},"
        "{\"id\":\"1111222233334444\",\"agent\":\"Codex\",\"title\":\"test\",\"phase\":\"done\",\"step\":\"done\",\"start\":30,\"changed\":36,\"last\":36}]}");
    REQUIRE(task_snapshot(&d,v,desk_millis()));cJSON_Delete(v);
    cJSON *ctx=desk_context(&d,desk_find(&d,"clock"));REQUIRE(!dj_get(ctx,"agentTasks"));cJSON_Delete(ctx);
    scene=task_scene(&d,c,"ready");REQUIRE(task_has(scene,"nodes","metric-num-2"));cJSON_Delete(scene);
    d.focused=1;task_select(&d,c,"tab-2");scene=task_scene(&d,c,"ready");
    REQUIRE(task_has(scene,"actions","job-1234567890abcdef")&&!task_has(scene,"actions","job-1111222233334444"));cJSON_Delete(scene);
    task_select(&d,c,"job-1234567890abcdef");scene=task_scene(&d,c,"ready");
    REQUIRE(task_has(scene,"nodes","hint")&&task_has(scene,"actions","dismiss"));cJSON_Delete(scene);
    d.agent_tasks_at=desk_millis()-30000;scene=task_scene(&d,c,"cached");REQUIRE(!task_has(scene,"nodes","hint"));cJSON_Delete(scene);
    d.agent_tasks_at=desk_millis()-80000;scene=task_scene(&d,c,"stale");
    int marked=0;const cJSON *n;cJSON_ArrayForEach(n,dj_get(scene,"nodes"))if(!strcmp(dj_str(n,"text",""),"已过期"))marked=1;
    REQUIRE(marked&&!task_has(scene,"nodes","hint"));cJSON_Delete(scene);
    task_select(&d,c,"dismiss");task_select(&d,c,"group-4");scene=task_scene(&d,c,"stale");
    REQUIRE(task_has(scene,"actions","job-1111222233334444")&&!task_has(scene,"actions","job-1234567890abcdef"));cJSON_Delete(scene);
    d.agent_tasks_at=desk_millis()-601000;desk_tick(&d);REQUIRE(!d.agent_tasks);cJSON_Delete(task_scene(&d,c,"offline"));desk_close(&d);
}
int main(int argc,char **argv){
    if(argc==3)test_task_card(argv[1],argv[2]);
    test_agent_tasks();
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
