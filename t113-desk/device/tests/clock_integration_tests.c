#include "desk.h"
#include "desk_clock.h"
#include <stdio.h>
#include <string.h>
static int failures;
#define CHECK(x) do{if(!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);failures++;}}while(0)
static int command(Desk *d,const char *json){
    cJSON *action=dj_parse(json),*reply=NULL;char error[DESK_ERR]={0};
    int status=desk_clock_action(d->clock,action,desk_millis(),(int64_t)time(NULL),"UTC",&reply,error);
    if(status!=200)fprintf(stderr,"Clock action: %s\n",error);cJSON_Delete(action);cJSON_Delete(reply);return status;
}
int main(int argc,char **argv){
    if(argc!=3)return 2;Desk d;char error[DESK_ERR]={0},path[DESK_PATH];
    desk_mkdir(argv[2]);snprintf(path,sizeof(path),"%s/run-%llu",argv[2],(unsigned long long)desk_millis());
    CHECK(desk_init(&d,argv[1],path,error));if(!d.clock)return 1;
    d.width=1024;d.height=768;d.home.enabled=1;
    cJSON *ctx=desk_context(&d,desk_find(&d,"clock"));CHECK(cJSON_IsObject(dj_get(ctx,"clock")));cJSON_Delete(ctx);
    ctx=desk_context(&d,desk_find(&d,"notes"));CHECK(!dj_get(ctx,"clock"));cJSON_Delete(ctx);
    CHECK(command(&d,"{\"type\":\"timer.start\",\"durationSeconds\":1,\"sound\":\"silent\"}")==200);
    dj_set(d.settings,"mode",cJSON_CreateString("wireless"));desk_sleep(1100);desk_tick(&d);
    CHECK(desk_clock_has_ring(d.clock));CHECK(!d.clock_notice_visible);
    dj_set(d.settings,"mode",cJSON_CreateString("cards"));d.display.state=DESK_DISPLAY_CLOCK;desk_tick(&d);
    CHECK(d.clock_notice_visible);CHECK(d.display.state==DESK_DISPLAY_ACTIVE);
    cJSON *scene=desk_clock_notice_scene(&d);CHECK(scene&&desk_scene_valid(scene,error));cJSON_Delete(scene);
    cJSON *event=dj_parse("{\"type\":\"touch\",\"phase\":\"up\",\"x\":0.5,\"y\":0.65}");CHECK(desk_event(&d,event,error));CHECK(desk_clock_has_ring(d.clock));
    /* A stray release, a cancelled touch and a drag never silence a reminder. */
    dj_set(event,"phase",cJSON_CreateString("down"));CHECK(desk_event(&d,event,error));
    dj_set(event,"phase",cJSON_CreateString("cancel"));CHECK(desk_event(&d,event,error));
    dj_set(event,"phase",cJSON_CreateString("up"));CHECK(desk_event(&d,event,error));CHECK(desk_clock_has_ring(d.clock));
    dj_set(event,"x",cJSON_CreateNumber(.91));dj_set(event,"y",cJSON_CreateNumber(.12));
    dj_set(event,"phase",cJSON_CreateString("down"));CHECK(desk_event(&d,event,error));
    dj_set(event,"phase",cJSON_CreateString("move"));dj_set(event,"x",cJSON_CreateNumber(.7));CHECK(desk_event(&d,event,error));
    dj_set(event,"phase",cJSON_CreateString("up"));CHECK(desk_event(&d,event,error));CHECK(desk_clock_has_ring(d.clock));
    dj_set(event,"x",cJSON_CreateNumber(.91));dj_set(event,"phase",cJSON_CreateString("down"));CHECK(desk_event(&d,event,error));
    dj_set(event,"phase",cJSON_CreateString("up"));CHECK(desk_event(&d,event,error));cJSON_Delete(event);
    CHECK(!desk_clock_has_ring(d.clock));CHECK(!d.clock_notice_visible);
    /* An arbitrary card may draw an action payload; that does not grant control. */
    cJSON_Delete(d.frame);d.frame=dj_parse("{\"width\":1024,\"height\":768,\"background\":\"#19191B\",\"nodes\":[],\"actions\":[{\"id\":\"start\",\"x\":0,\"y\":0,\"width\":100,\"height\":100,\"clock\":{\"type\":\"timer.start\",\"durationSeconds\":30,\"sound\":\"silent\"}}]}");
    dj_set(d.settings,"activeCardId",cJSON_CreateString("notes"));d.focused=1;uint64_t revision=desk_clock_revision(d.clock);
    CHECK(desk_card_touch(&d,0.02,0.02,error)==-1);CHECK(desk_clock_revision(d.clock)==revision);
    dj_set(d.settings,"activeCardId",cJSON_CreateString("clock"));CHECK(desk_card_touch(&d,0.02,0.02,error)==1);
    CHECK(desk_clock_revision(d.clock)>revision);
    CHECK(command(&d,"{\"type\":\"timer.cancel\"}")==200);
    DeskCard *clock_card=desk_find(&d,"clock");dj_set(clock_card->state,"editor",cJSON_CreateString("custom"));
    CHECK(desk_render(&d,error));
    CHECK(desk_home_touch(&d,"down",0.02,0.5,error));CHECK(desk_home_touch(&d,"up",0.02,0.5,error));
    CHECK(!strcmp(dj_str(clock_card->state,"editor",""),"custom"));
    event=dj_parse("{\"type\":\"back\"}");CHECK(desk_event(&d,event,error));CHECK(d.focused);CHECK(!dj_get(clock_card->state,"editor"));
    CHECK(desk_event(&d,event,error));CHECK(!d.focused);cJSON_Delete(event);
    desk_close(&d);printf("Clock integration: %s\n",failures?"FAILED":"passed");return failures?1:0;
}
