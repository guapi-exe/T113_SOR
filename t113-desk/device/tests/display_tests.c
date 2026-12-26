#include "desk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#define remove_directory _rmdir
#else
#include <unistd.h>
#define remove_directory rmdir
#endif
static int failures;
#define CHECK(condition,message) do{if(!(condition)){fprintf(stderr,"FAIL: %s\n",message);failures++;}}while(0)
static cJSON *node(cJSON *scene,const char *id){cJSON *n,*nodes=dj_get(scene,"nodes");for(n=nodes?nodes->child:NULL;n;n=n->next)if(!strcmp(dj_str(n,"id",""),id))return n;return NULL;}
static cJSON *idle(Desk *d){return dj_get(d->settings,"idleClock");}
static void power_keys(Desk *d){
    char error[DESK_ERR]={0}; WheelSwitch w={0};
    CHECK(!wheel_sample(&w,0,10)&&!wheel_sample(&w,0,4100),"inherited hold ignored");
    CHECK(!wheel_sample(&w,1,4200)&&!wheel_sample(&w,1,4230),"inherited release ignored");
    CHECK(!wheel_sample(&w,0,4300)&&!wheel_sample(&w,0,4330)&&!wheel_sample(&w,0,5100),"no early back");
    CHECK(!wheel_sample(&w,1,5200)&&wheel_sample(&w,1,5230)==WHEEL_BACK,"normal hold returns once");
    CHECK(!wheel_sample(&w,0,6000)&&!wheel_sample(&w,0,6030)&&wheel_sample(&w,0,9030)==WHEEL_STANDBY,"three seconds powers down");
    CHECK(!wheel_sample(&w,0,9999)&&!wheel_sample(&w,1,10000)&&!wheel_sample(&w,1,10030),"release cannot wake");
    CHECK(!wheel_sample(&w,0,10100)&&!wheel_sample(&w,0,10130)&&!wheel_sample(&w,1,10200)&&wheel_sample(&w,1,10230)==WHEEL_CLICK,"short press wakes");
    CHECK(desk_display_action(d,"standby",error)&&d->display.standby&&!d->display.effective,"standby turns backlight off");
    cJSON *tap=dj_parse("{\"type\":\"click\"}");
    CHECK(desk_event(d,tap,error)&&d->display.standby,"remote generic input does not wake");
    CHECK(desk_local_event(d,tap,error)&&!d->display.standby&&d->display.effective==47&&!d->focused,"waking click consumed");
    cJSON_Delete(tap);
    CHECK(desk_display_action(d,"standby",error)&&desk_display_action(d,"wake",error)&&!d->display.standby,"paired wake");
    CHECK(desk_display_action(d,"standby",error),"standby before restart");
    desk_display_init(d,0,time(NULL));CHECK(!d->display.standby&&d->display.state==DESK_DISPLAY_ACTIVE,"boot defaults to on");
}
static void scheduled_idle(Desk *d){
    char error[DESK_ERR]={0};
    cJSON *old=d->settings;d->settings=dj_clone(old);
    cJSON *policy=dj_get(d->settings,"idlePolicy");
    CHECK(policy&&!dj_bool(policy,"scheduled",1)&&dj_num(policy,"startMinute",-1)==1380&&dj_num(policy,"endMinute",-1)==420,"old settings retain all-day policy with overnight defaults");
    if(!policy){cJSON_Delete(d->settings);d->settings=old;return;}
    dj_set(d->settings,"timeZone",cJSON_CreateString("Asia/Shanghai"));
    dj_set(idle(d),"enabled",cJSON_CreateTrue());dj_set(idle(d),"idleSeconds",cJSON_CreateNumber(300));
    dj_set(idle(d),"fadeSeconds",cJSON_CreateNumber(0));dj_set(policy,"scheduled",cJSON_CreateTrue());
    const time_t start=(time_t)1577836800+15*3600; /* Shanghai 23:00 */
    const uint64_t t=86400000;
    desk_display_init(d,0,start-3600);
    desk_display_update_at(d,t-1000,start-1);
    CHECK(d->display.state==DESK_DISPLAY_ACTIVE&&!strcmp(d->display.idle_phase,"awake"),"long daytime idle never sleeps");
    desk_display_update_at(d,t,start);desk_display_update_at(d,t+299999,start+299);
    CHECK(d->display.state==DESK_DISPLAY_ACTIVE,"start resets daytime idle");
    desk_display_update_at(d,t+300000,start+300);
    CHECK(d->display.state==DESK_DISPLAY_CLOCK&&d->display.reason==DESK_REASON_IDLE,"23:05 enters clock");
    CHECK(desk_display_input_at(d,t+3500000,start+3500),"night input wakes");
    desk_display_update_at(d,t+3600000,start+3600);desk_display_update_at(d,t+3799999,start+3799);
    CHECK(d->display.state==DESK_DISPLAY_ACTIVE,"real input postpones sleep");
    desk_display_update_at(d,t+3800000,start+3800);
    CHECK(d->display.state==DESK_DISPLAY_CLOCK,"midnight does not reset overnight timer");
    desk_display_update_at(d,t+28800000,start+28800);
    CHECK(d->display.state==DESK_DISPLAY_ACTIVE&&d->display.effective==47,"07:00 wakes and restores brightness");
    dj_set(policy,"action",cJSON_CreateString("off"));
    dj_set(policy,"startMinute",cJSON_CreateNumber(480));dj_set(policy,"endMinute",cJSON_CreateNumber(600));
    desk_display_update_at(d,t+32400000,start+32400);desk_display_update_at(d,t+32700000,start+32700);
    CHECK(d->display.state==DESK_DISPLAY_OFF&&d->display.effective==0,"non-wrapping interval turns off backlight");
    desk_display_update_at(d,t+39600000,start+39600);
    CHECK(d->display.state==DESK_DISPLAY_ACTIVE&&d->display.effective==47,"scheduled off wakes at end");
    desk_display_init(d,0,start+32400);desk_display_action_at(d,"off",1000,start+32401,error);
    desk_display_update_at(d,7200000,start+39600);
    CHECK(d->display.state==DESK_DISPLAY_OFF&&d->display.reason==DESK_REASON_MANUAL,"manual off survives end boundary");
    desk_display_init(d,0,0);desk_display_update_at(d,700000,700);
    CHECK(d->display.state==DESK_DISPLAY_ACTIVE&&!strcmp(d->display.idle_phase,"waiting"),"invalid time waits for sync");
    desk_display_update_at(d,700100,start+32400);
    CHECK(d->display.state==DESK_DISPLAY_ACTIVE,"time sync starts a fresh interval");
    d->cast_sequence=1;desk_display_update_at(d,1500000,start+33200);d->cast_sequence=0;
    CHECK(d->display.state==DESK_DISPLAY_ACTIVE,"active cast suppresses scheduled idle");
    desk_display_update_at(d,2000000,start+33700);
    CHECK(d->display.state==DESK_DISPLAY_OFF,"idle after cast enters scheduled sleep");
    desk_display_update_at(d,2000010,start+33700+86400);
    CHECK(d->display.state==DESK_DISPLAY_ACTIVE,"clock correction across windows starts a fresh countdown");
    dj_set(policy,"endMinute",cJSON_CreateNumber(480));CHECK(!desk_settings_valid(d->settings,error),"equal boundaries rejected");
    dj_set(policy,"endMinute",cJSON_CreateNumber(1440));CHECK(!desk_settings_valid(d->settings,error),"out-of-day time rejected");
    dj_set(policy,"endMinute",cJSON_CreateNumber(599.5));CHECK(!desk_settings_valid(d->settings,error),"fractional minutes rejected");
    dj_set(policy,"endMinute",cJSON_CreateNumber(600));CHECK(desk_settings_valid(d->settings,error),"valid policy accepted");
    cJSON_Delete(d->settings);d->settings=old;
}
int main(int argc,char **argv){
    Desk d;char error[DESK_ERR]={0},directory[DESK_PATH],path[DESK_PATH],*before,*after;
    cJSON *settings,*scene,*event,*status;uint64_t activity,now;unsigned writes;size_t i;int saved_focus;double first_x;const time_t epoch=(time_t)1577836800;unsigned long process;
    if(argc!=3)return 2;
#ifdef _WIN32
    process=(unsigned long)GetCurrentProcessId();
#else
    process=(unsigned long)getpid();
#endif
    CHECK(desk_mkdir(argv[2]),"test state parent");snprintf(directory,sizeof(directory),"%s/run-%lu",argv[2],process);CHECK(desk_mkdir(directory),"test state directory");
    settings=desk_default_settings();cJSON_DeleteItemFromObject(settings,"idleClock");cJSON_DeleteItemFromObject(settings,"idlePolicy");dj_set(settings,"brightness",cJSON_CreateNumber(47));dj_set(settings,"activeCardId",cJSON_CreateString("notes"));snprintf(path,sizeof(path),"%s/settings.json",directory);CHECK(desk_write_json(path,settings,error),"write old settings fixture");cJSON_Delete(settings);
    CHECK(desk_init(&d,argv[1],directory,error),"old state initialization");CHECK(dj_num(d.settings,"brightness",0)==47&&!strcmp(dj_str(d.settings,"activeCardId",""),"notes"),"migration preserves brightness and active card");CHECK(!dj_bool(idle(&d),"enabled",1)&&dj_num(idle(&d),"fadeSeconds",0)==2,"migration fills disabled idle-clock defaults");
    power_keys(&d);
    dj_set(idle(&d),"fadeSeconds",cJSON_CreateNumber(1.5));CHECK(!desk_settings_valid(d.settings,error),"fractional fade duration is rejected consistently");dj_set(idle(&d),"fadeSeconds",cJSON_CreateNumber(2));
    scheduled_idle(&d);
    before=desk_read(path,DESK_MAX_BODY);CHECK(before&&strstr(before,"idleClock"),"migration persists new settings once");
    dj_set(d.settings,"timeZone",cJSON_CreateString("UTC"));dj_set(idle(&d),"enabled",cJSON_CreateTrue());dj_set(idle(&d),"idleSeconds",cJSON_CreateNumber(15));dj_set(idle(&d),"brightness",cJSON_CreateNumber(8));desk_display_init(&d,1000,epoch);
    CHECK(!desk_display_update_at(&d,15999,epoch+14)&&d.display.state==DESK_DISPLAY_ACTIVE,"idle timer waits for actual threshold");CHECK(desk_display_update_at(&d,16000,epoch+15)&&d.display.state==DESK_DISPLAY_CLOCK,"idle timeout enters independent clock");CHECK(d.display.target==8&&d.display.effective==47,"dim starts from current brightness");
    desk_display_update_at(&d,17000,epoch+16);CHECK(d.display.effective>8&&d.display.effective<47,"dim fades through intermediate brightness");desk_display_update_at(&d,18000,epoch+17);CHECK(d.display.effective==8,"dim reaches saved screensaver brightness");writes=d.backlight_writes;for(i=0;i<100;i++)desk_display_update_at(&d,18000+i,epoch+17);CHECK(d.backlight_writes==writes,"stable brightness does not rewrite PWM");
    saved_focus=d.focused=1;CHECK(desk_display_input_at(&d,19000,epoch+18)==1,"first real input is consumed while waking");CHECK(d.focused==saved_focus&&!strcmp(dj_str(d.settings,"activeCardId",""),"notes"),"wake preserves card and focus");desk_display_update_at(&d,21000,epoch+20);CHECK(d.display.effective==47&&d.display.target==47,"wake restores saved manual brightness");CHECK(!desk_display_input_at(&d,22000,epoch+21),"next real input is actionable");
    CHECK(desk_display_action_at(&d,"off",23000,epoch,error)&&d.display.effective==0,"manual off writes zero immediately");CHECK(desk_display_input_at(&d,24000,epoch)==1&&d.display.state==DESK_DISPLAY_ACTIVE,"manual off consumes the waking input");
    dj_set(idle(&d),"fadeSeconds",cJSON_CreateNumber(0));dj_set(d.settings,"brightness",cJSON_CreateNumber(5));dj_set(idle(&d),"brightness",cJSON_CreateNumber(30));CHECK(desk_display_action_at(&d,"sleep",25000,epoch,error)&&d.display.target==5,"idle brightness is capped by saved manual value");
    /* Rendering is built into the runtime, with every installed card disabled. */
    for(i=0;i<d.card_count;i++)d.cards[i].enabled=0;
    dj_set(idle(&d),"hourFormat",cJSON_CreateString("24h"));dj_set(idle(&d),"showSeconds",cJSON_CreateTrue());scene=desk_display_scene(&d,2048,1536);CHECK(!strcmp(dj_str(node(scene,"idle-time"),"text",""),"00:00:00"),"24-hour UTC idle time");CHECK(!strcmp(dj_str(scene,"background",""),"#000000"),"idle clock has black background");first_x=dj_num(node(scene,"idle-time"),"x",0);cJSON_Delete(scene);
    dj_set(idle(&d),"hourFormat",cJSON_CreateString("12h"));scene=desk_display_scene(&d,2048,1536);CHECK(!strcmp(dj_str(node(scene,"idle-time"),"text",""),"12:00:00")&&!strcmp(dj_str(node(scene,"idle-period"),"text",""),"AM"),"12-hour midnight formatting");cJSON_Delete(scene);
    dj_set(idle(&d),"showSeconds",cJSON_CreateFalse());dj_set(idle(&d),"showDate",cJSON_CreateFalse());dj_set(idle(&d),"style",cJSON_CreateString("minimal"));desk_display_update_at(&d,65000,epoch+40);scene=desk_display_scene(&d,2048,1536);CHECK(node(scene,"idle-date")==NULL&&strlen(dj_str(node(scene,"idle-time"),"text",""))==5,"date/seconds options");CHECK(dj_num(node(scene,"idle-time"),"x",0)!=first_x,"minute-scale position drift");cJSON_Delete(scene);
    dj_set(d.settings,"timeZone",cJSON_CreateString("Asia/Tokyo"));desk_display_update_at(&d,66000,epoch);scene=desk_display_scene(&d,2048,1536);CHECK(!strcmp(dj_str(node(scene,"idle-time"),"text",""),"09:00"),"Tokyo local clock");cJSON_Delete(scene);
    desk_display_update_at(&d,67000,(time_t)0);scene=desk_display_scene(&d,2048,1536);CHECK(!strcmp(dj_str(node(scene,"idle-time"),"text",""),"--:--")&&*d.display.warning,"uninitialized platform time is explicit and safe");cJSON_Delete(scene);
    {struct tm tm;CHECK(!desk_local_time("Asia/Tokyo",(time_t)INT64_MAX,&tm,NULL),"overflowing platform time is rejected before offset addition");}
    CHECK(desk_display_update_at(&d,67001,epoch+59),"NTP initialization redraws immediately before old refresh deadline");
    CHECK(d.display.next_frame==68001,"minute refresh aligns with the upcoming wall-clock boundary");
    CHECK(desk_display_update_at(&d,68001,epoch+60),"cross-minute refresh is timely");
    CHECK(!desk_display_update_at(&d,68002,epoch+60),"unchanged minute does not rerender in a busy loop");
    dj_set(d.settings,"timeZone",cJSON_CreateString("UTC"));CHECK(desk_display_update_at(&d,69000,epoch+86399),"clock jump redraws immediately");CHECK(desk_display_update_at(&d,70000,epoch+86400),"midnight refresh is timely");scene=desk_display_scene(&d,2048,1536);CHECK(!strcmp(dj_str(node(scene,"idle-time"),"text",""),"12:00"),"midnight remains correct in 12-hour mode");cJSON_Delete(scene);
    desk_display_update_at(&d,100,epoch);status=desk_display_status(&d);CHECK(dj_num(status,"idleSeconds",-1)==0,"monotonic rollback cannot underflow idle seconds");cJSON_Delete(status);
    /* Legacy mode bypasses the controller and does not touch the backlight. */
    dj_set(d.settings,"mode",cJSON_CreateString("wired"));writes=d.backlight_writes;desk_display_update_at(&d,200000,epoch);CHECK(d.display.state==DESK_DISPLAY_ACTIVE&&writes==d.backlight_writes,"legacy mode does not enter saver or write PWM");CHECK(!desk_display_action_at(&d,"sleep",200001,epoch,error)&&strstr(error,"unsupported"),"legacy sleep explicitly unsupported");CHECK(!desk_display_action_at(&d,"off",200001,epoch,error),"legacy off explicitly unsupported");
    dj_set(d.settings,"mode",cJSON_CreateString("cards"));dj_set(idle(&d),"enabled",cJSON_CreateFalse());now=desk_millis();desk_display_init(&d,now,epoch);activity=d.display.last_activity;
    event=dj_parse("{\"type\":\"tick\"}");CHECK(desk_event(&d,event,error),"tick input accepted");CHECK(d.display.last_activity==activity,"ticks do not count as user activity");cJSON_Delete(event);
    for(i=0;i<d.card_count;i++)d.cards[i].enabled=1;
    dj_set(d.settings,"carouselEnabled",cJSON_CreateTrue());d.focused=0;d.next_carousel=0;desk_tick(&d);CHECK(d.display.last_activity==activity,"carousel and system polling do not reset idle timer");
    d.focused=1;CHECK(desk_display_action(&d,"sleep",error),"manual sleep independent of enabled flag");event=dj_parse("{\"type\":\"back\"}");CHECK(desk_event(&d,event,error)&&d.focused==1&&d.display.state==DESK_DISPLAY_ACTIVE,"waking back event is consumed before focus action");CHECK(desk_event(&d,event,error)&&d.focused==0,"second back event acts normally");cJSON_Delete(event);
    after=desk_read(path,DESK_MAX_BODY);CHECK(before&&after&&!strcmp(before,after),"idle updates, drift and carousel do not persist frame state");free(before);free(after);
    CHECK(desk_display_action(&d,"off",error),"prepare off before restart");desk_close(&d);CHECK(desk_init(&d,argv[1],directory,error)&&d.display.state==DESK_DISPLAY_ACTIVE,"restart starts awake while preserving configuration");CHECK(dj_num(d.settings,"brightness",0)==47,"restart retains manual brightness");desk_close(&d);
    remove(path);snprintf(path,sizeof(path),"%s/packages",directory);remove_directory(path);remove_directory(directory);
    if(!failures)puts("Idle display passed: daily schedule, midnight, auto wake, manual off, migration, fake-time timeout/fade, no repeated PWM writes, wake consumption, independent clock, timezone/invalid clock, drift, legacy bypass, carousel isolation and restart.");return failures?1:0;
}
