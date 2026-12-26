#include "desk_clock.h"
#include "time_zones.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#define make_directory(p) _mkdir(p)
#define remove_directory(p) _rmdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define make_directory(p) mkdir(p,0700)
#define remove_directory(p) rmdir(p)
#endif

static int failures,checks;
static const int64_t SUNDAY=INT64_C(1796515200); /* 2026-12-06 00:00 UTC */
static char root_path[1000];static unsigned directory_sequence;
typedef struct {DeskClock *clock;char directory[1200];uint64_t mono;int64_t wall;const char *zone;unsigned tones,stops;unsigned last_volume;} Fixture;
#define CHECK(x) do { checks++;if(!(x)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x);failures++;}} while(0)
static const cJSON *get(const cJSON *o,const char *key){return cJSON_GetObjectItemCaseSensitive(o,key);}
static double number(const cJSON *o,const char *key){const cJSON *v=get(o,key);return cJSON_IsNumber(v)?v->valuedouble:-999;}
static int equals(const cJSON *o,const char *key,const char *expected){const cJSON *v=get(o,key);return cJSON_IsString(v)&&!strcmp(v->valuestring,expected);}
static void mock_sound(void *user,const char *sound,unsigned volume,int stop){Fixture *f=user;if(stop)f->stops++;else{CHECK(!strcmp(sound,"beep")||!strcmp(sound,"chime"));CHECK(volume>0&&volume<=100);f->tones++;f->last_volume=volume;}}
static void reopen(Fixture *f){char error[DESK_CLOCK_ERROR_BYTES]={0};DeskClockOptions options={f->directory,f->zone,1,mock_sound,f};f->clock=desk_clock_init(&options,f->mono,f->wall,error);if(!f->clock){fprintf(stderr,"Clock init: %s\n",error);failures++;}}
static void begin(Fixture *f,const char *name,int64_t wall){memset(f,0,sizeof(*f));f->mono=1000;f->wall=wall;f->zone="UTC";snprintf(f->directory,sizeof(f->directory),"%s/%s-%u",root_path,name,++directory_sequence);CHECK(!make_directory(f->directory));reopen(f);}
static void finish(Fixture *f){desk_clock_free(f->clock);f->clock=NULL;}
static unsigned step(Fixture *f,uint64_t milliseconds){f->mono+=milliseconds;f->wall+=(int64_t)(milliseconds/1000);return desk_clock_tick(f->clock,f->mono,f->wall,f->zone);}
static cJSON *snapshot(Fixture *f){cJSON *v=desk_clock_snapshot(f->clock,f->mono,f->wall,f->zone);CHECK(v!=NULL);return v;}
static cJSON *command(Fixture *f,const char *json,int expected){cJSON *a=cJSON_Parse(json),*r=NULL;char error[DESK_CLOCK_ERROR_BYTES]={0};int status=desk_clock_action(f->clock,a,f->mono,f->wall,f->zone,&r,error);CHECK(status==expected);if(status!=expected)fprintf(stderr,"Command %s returned %d: %s\n",json,status,error);cJSON_Delete(a);return r;}
static void act(Fixture *f,const char *json,int expected){cJSON *r=command(f,json,expected);cJSON_Delete(r);}
static void ring_action(Fixture *f,const char *type){cJSON *r=desk_clock_first_ring(f->clock);char json[180];const cJSON *id=get(r,"id");CHECK(cJSON_IsString(id));if(cJSON_IsString(id)){snprintf(json,sizeof(json),"{\"type\":\"%s\",\"ringId\":\"%s\"}",type,id->valuestring);act(f,json,200);}cJSON_Delete(r);}
static void alarm(Fixture *f,const char *id,int hour,int minute,const char *days,int enabled,const char *sound){char json[600];snprintf(json,sizeof(json),"{\"type\":\"alarm.upsert\",\"alarm\":{\"id\":\"%s\",\"hour\":%d,\"minute\":%d,\"weekdays\":%s,\"label\":\"起床\",\"enabled\":%s,\"sound\":\"%s\",\"volume\":37,\"snoozeMinutes\":1}}",id,hour,minute,days,enabled?"true":"false",sound);act(f,json,200);}

static void timer_and_sound(void){
    Fixture f;cJSON *s,*r;uint64_t revision;begin(&f,"timer",SUNDAY);
    act(&f,"{\"type\":\"timer.start\",\"durationSeconds\":4,\"label\":\"茶\",\"sound\":\"chime\",\"volume\":27}",200);revision=desk_clock_revision(f.clock);
    step(&f,1000);CHECK(desk_clock_revision(f.clock)==revision);s=snapshot(&f);CHECK(number(get(s,"timer"),"remainingMs")==3000);cJSON_Delete(s);
    f.wall+=3600;step(&f,1000);s=snapshot(&f);CHECK(number(get(s,"timer"),"remainingMs")==2000);cJSON_Delete(s);
    act(&f,"{\"type\":\"timer.pause\"}",200);step(&f,5000);s=snapshot(&f);CHECK(number(get(s,"timer"),"remainingMs")==2000);cJSON_Delete(s);
    act(&f,"{\"type\":\"timer.resume\"}",200);CHECK(step(&f,2000)&DESK_CLOCK_RING_STARTED);CHECK(desk_clock_has_ring(f.clock));CHECK(f.tones==1&&f.last_volume==27);
    r=desk_clock_first_ring(f.clock);CHECK(equals(r,"source","timer"));CHECK(!cJSON_IsTrue(get(r,"canSnooze")));CHECK(number(r,"remainingMs")==60000);cJSON_Delete(r);
    for(int i=0;i<100;i++)desk_clock_tick(f.clock,f.mono,f.wall,f.zone);CHECK(f.tones==1);
    step(&f,59000);CHECK(desk_clock_has_ring(f.clock));CHECK(f.tones<=2);step(&f,1000);CHECK(!desk_clock_has_ring(f.clock));CHECK(f.stops==1);
    act(&f,"{\"type\":\"timer.reset\"}",200);s=snapshot(&f);CHECK(equals(get(s,"timer"),"state","paused"));CHECK(number(get(s,"timer"),"remainingMs")==4000);cJSON_Delete(s);
    act(&f,"{\"type\":\"timer.cancel\"}",200);act(&f,"{\"type\":\"timer.resume\"}",409);
    act(&f,"{\"type\":\"timer.start\",\"durationSeconds\":1,\"sound\":\"silent\"}",200);step(&f,1000);CHECK(desk_clock_has_ring(f.clock));CHECK(f.tones==2);ring_action(&f,"ring.dismiss");CHECK(!desk_clock_has_ring(f.clock));
    finish(&f);
}
static void stopwatch_and_idempotency(void){
    Fixture f;cJSON *s,*r;char json[256];begin(&f,"stopwatch",SUNDAY);
    act(&f,"{\"id\":\"start-0001\",\"expectedRevision\":0,\"type\":\"stopwatch.start\"}",200);CHECK(desk_clock_stopwatch_running(f.clock));step(&f,1500);
    r=command(&f,"{\"type\":\"stopwatch.start\",\"expectedRevision\":0,\"id\":\"start-0001\"}",200);CHECK(cJSON_IsTrue(get(r,"duplicate")));CHECK(number(get(get(r,"snapshot"),"stopwatch"),"elapsedMs")==1500);cJSON_Delete(r);
    act(&f,"{\"id\":\"start-0001\",\"type\":\"stopwatch.reset\"}",409);act(&f,"{\"type\":\"stopwatch.lap\",\"expectedRevision\":0}",409);
    act(&f,"{\"type\":\"stopwatch.lap\"}",200);act(&f,"{\"type\":\"stopwatch.pause\"}",200);CHECK(!desk_clock_stopwatch_running(f.clock));step(&f,9000);
    act(&f,"{\"type\":\"stopwatch.resume\"}",200);step(&f,500);act(&f,"{\"type\":\"stopwatch.lap\"}",200);s=snapshot(&f);const cJSON *laps=get(get(s,"stopwatch"),"laps");CHECK(number(get(s,"stopwatch"),"elapsedMs")==2000);CHECK(number(cJSON_GetArrayItem(laps,0),"splitMs")==1500);CHECK(number(cJSON_GetArrayItem(laps,1),"splitMs")==500);cJSON_Delete(s);
    for(int i=2;i<50;i++){snprintf(json,sizeof(json),"{\"type\":\"stopwatch.lap\",\"id\":\"lap-key-%04d\"}",i);act(&f,json,200);}act(&f,"{\"type\":\"stopwatch.lap\"}",409);
    step(&f,UINT64_C(604800000));CHECK(!desk_clock_stopwatch_running(f.clock));s=snapshot(&f);CHECK(number(get(s,"stopwatch"),"elapsedMs")==604800000);cJSON_Delete(s);act(&f,"{\"type\":\"stopwatch.resume\"}",409);act(&f,"{\"type\":\"stopwatch.reset\"}",200);finish(&f);
}
static void alarm_schedule_and_snooze(void){
    Fixture f;cJSON *s;begin(&f,"alarm",SUNDAY+59);
    alarm(&f,"morning",0,1,"[0]",1,"beep");alarm(&f,"once",0,1,"[]",1,"silent");CHECK(step(&f,1000)&DESK_CLOCK_RING_STARTED);s=snapshot(&f);CHECK(cJSON_GetArraySize(get(s,"ringing"))==2);CHECK(!cJSON_IsTrue(get(cJSON_GetArrayItem(get(s,"alarms"),1),"enabled")));CHECK(equals(cJSON_GetArrayItem(get(s,"alarms"),0),"lastFiredAt","2026-12-06T00:01:00Z"));cJSON_Delete(s);CHECK(f.tones==1);
    ring_action(&f,"ring.snooze");ring_action(&f,"ring.dismiss");CHECK(!desk_clock_has_ring(f.clock));step(&f,59000);CHECK(!desk_clock_has_ring(f.clock));step(&f,1000);CHECK(desk_clock_has_ring(f.clock));CHECK(f.tones==2);ring_action(&f,"ring.snooze");
    act(&f,"{\"type\":\"alarm.set-enabled\",\"alarmId\":\"morning\",\"enabled\":false}",200);step(&f,60000);CHECK(!desk_clock_has_ring(f.clock));
    act(&f,"{\"type\":\"alarm.set-enabled\",\"alarmId\":\"morning\",\"enabled\":true}",200);
    f.wall=SUNDAY+59;step(&f,0);step(&f,1000);CHECK(!desk_clock_has_ring(f.clock));
    f.wall=SUNDAY+7*86400+59;step(&f,0);step(&f,1000);CHECK(desk_clock_has_ring(f.clock));
    act(&f,"{\"type\":\"alarm.remove\",\"alarmId\":\"morning\"}",200);CHECK(!desk_clock_has_ring(f.clock));finish(&f);
}
static void invalid_wall_and_timezone(void){
    Fixture f;cJSON *s;begin(&f,"wall",0);alarm(&f,"clock-fix",0,1,"[0]",1,"beep");step(&f,60000);CHECK(!desk_clock_has_ring(f.clock));s=snapshot(&f);CHECK(cJSON_IsFalse(get(s,"clockValid")));CHECK(cJSON_IsNull(get(s,"now")));cJSON_Delete(s);
    f.wall=INT64_C(1672531200);step(&f,0);s=snapshot(&f);CHECK(cJSON_IsFalse(get(s,"clockValid")));cJSON_Delete(s); /* Tina's old 2023 boot value */
    f.wall=SUNDAY+60;step(&f,0);CHECK(!desk_clock_has_ring(f.clock));step(&f,1000);CHECK(!desk_clock_has_ring(f.clock));
    f.wall=SUNDAY+7*86400+61;step(&f,0);CHECK(!desk_clock_has_ring(f.clock));
    alarm(&f,"midnight",0,0,"[1]",1,"silent");f.wall=SUNDAY+15*3600-1;f.zone="Asia/Tokyo";step(&f,0);step(&f,1000);CHECK(desk_clock_has_ring(f.clock));s=snapshot(&f);CHECK(equals(s,"now","2026-12-07T00:00:00+09:00"));cJSON_Delete(s);ring_action(&f,"ring.dismiss");
    f.zone="Asia/Shanghai";step(&f,0);s=snapshot(&f);CHECK(equals(s,"now","2026-12-06T23:00:00+08:00"));cJSON_Delete(s);
    f.wall=INT64_C(1709164800);f.zone="UTC";step(&f,0);s=snapshot(&f);CHECK(equals(s,"now","2024-02-29T00:00:00Z"));cJSON_Delete(s);finish(&f);
}
static void region_transitions(void){
    Fixture f;cJSON *s;
    begin(&f,"offsets",SUNDAY);
    f.zone="Asia/Kathmandu";s=snapshot(&f);
    CHECK(equals(s,"now","2026-12-06T05:45:00+05:45"));cJSON_Delete(s);
    f.zone="America/St_Johns";s=snapshot(&f);
    CHECK(equals(s,"now","2026-12-05T20:30:00-03:30"));cJSON_Delete(s);
    f.zone="Asia/Shanghai";step(&f,0);f.zone="Asia/Singapore";s=snapshot(&f);
    CHECK(equals(s,"timeZone","Asia/Singapore"));cJSON_Delete(s);finish(&f);
    CHECK(!desk_zone_find("Europe/Invalid"));
    CHECK(desk_zone_offset(desk_zone_find("Australia/Sydney"),SUNDAY)==39600);
    /* Spring: 02:30 does not exist. The 03:00 alarm is due at the jump. */
    begin(&f,"spring",INT64_C(1772953199));f.zone="America/New_York";step(&f,0);
    alarm(&f,"gap",2,30,"[0]",1,"silent");alarm(&f,"three",3,0,"[0]",1,"silent");
    s=snapshot(&f);CHECK(equals(cJSON_GetArrayItem(get(s,"alarms"),0),"nextAt","2026-03-15T02:30:00-04:00"));
    CHECK(equals(cJSON_GetArrayItem(get(s,"alarms"),1),"nextAt","2026-03-08T03:00:00-04:00"));cJSON_Delete(s);
    step(&f,1000);CHECK(desk_clock_has_ring(f.clock));ring_action(&f,"ring.dismiss");finish(&f);
    /* Autumn: a recurring 01:30 reminder may fire at most once, even on restart. */
    begin(&f,"fold",INT64_C(1793510999));f.zone="America/New_York";step(&f,0);
    alarm(&f,"once",1,30,"[0]",1,"silent");step(&f,1000);CHECK(desk_clock_has_ring(f.clock));
    ring_action(&f,"ring.dismiss");finish(&f);reopen(&f);step(&f,3599000);CHECK(!desk_clock_has_ring(f.clock));
    alarm(&f,"second",1,30,"[]",1,"silent");s=snapshot(&f);
    CHECK(equals(cJSON_GetArrayItem(get(s,"alarms"),0),"lastFiredAt","2026-11-01T01:30:00-04:00"));
    CHECK(equals(cJSON_GetArrayItem(get(s,"alarms"),1),"nextAt","2026-11-01T01:30:00-05:00"));cJSON_Delete(s);
    step(&f,1000);s=snapshot(&f);CHECK(cJSON_GetArraySize(get(s,"ringing"))==1);cJSON_Delete(s);finish(&f);
}
static void atomic_replace_and_validation(void){
    Fixture f;cJSON *s;uint64_t revision;begin(&f,"validation",SUNDAY);
    alarm(&f,"keep",0,1,"[]",1,"silent");revision=desk_clock_revision(f.clock);
    act(&f,"{\"type\":\"alarms.replace\",\"alarms\":[{\"id\":\"good\",\"hour\":4,\"minute\":4,\"weekdays\":[],\"label\":\"x\",\"enabled\":true,\"sound\":\"beep\",\"volume\":10,\"snoozeMinutes\":5},{\"id\":\"bad\"}]}",400);CHECK(desk_clock_revision(f.clock)==revision);s=snapshot(&f);CHECK(cJSON_GetArraySize(get(s,"alarms"))==1);CHECK(equals(cJSON_GetArrayItem(get(s,"alarms"),0),"id","keep"));cJSON_Delete(s);
    act(&f,"{\"type\":\"timer.start\",\"durationSeconds\":0}",400);act(&f,"{\"type\":\"timer.start\",\"durationSeconds\":1.5}",400);act(&f,"{\"type\":\"timer.start\",\"durationSeconds\":604801}",400);
    act(&f,"{\"type\":\"timer.start\",\"durationSeconds\":1,\"volume\":101}",400);act(&f,"{\"type\":\"timer.start\",\"durationSeconds\":1,\"sound\":\"shell\"}",400);act(&f,"{\"type\":\"timer.start\",\"durationSeconds\":1,\"label\":\"x\\ny\"}",400);
    act(&f,"{\"type\":\"stopwatch.start\",\"type\":\"stopwatch.start\"}",400);act(&f,"{\"type\":\"stopwatch.start\",\"unknown\":true}",400);act(&f,"{\"type\":\"stopwatch.start\",\"id\":\"short\"}",400);
    step(&f,60000);CHECK(desk_clock_has_ring(f.clock));
    act(&f,"{\"type\":\"alarms.replace\",\"alarms\":[{\"id\":\"keep\",\"hour\":0,\"minute\":1,\"weekdays\":[0],\"label\":\"edited\",\"enabled\":true,\"sound\":\"silent\",\"volume\":10,\"snoozeMinutes\":5}]}",200);ring_action(&f,"ring.dismiss");f.wall=SUNDAY+59;step(&f,0);step(&f,1000);CHECK(!desk_clock_has_ring(f.clock));
    act(&f,"{\"type\":\"alarms.replace\",\"alarms\":[]}",200);s=snapshot(&f);CHECK(cJSON_GetArraySize(get(s,"alarms"))==0);cJSON_Delete(s);finish(&f);
}
static void recovery_and_storage_failure(void){
    Fixture f;cJSON *s,*r;char path[1400],json[256];uint64_t revision;begin(&f,"recovery",SUNDAY);
    act(&f,"{\"id\":\"recover-timer\",\"type\":\"timer.start\",\"durationSeconds\":100}",200);act(&f,"{\"type\":\"stopwatch.start\"}",200);step(&f,30000);step(&f,12000);finish(&f);f.mono=4;f.wall+=3*86400;reopen(&f);
    s=snapshot(&f);CHECK(equals(get(s,"timer"),"state","paused"));CHECK(number(get(s,"timer"),"remainingMs")==70000);CHECK(cJSON_IsTrue(get(get(s,"timer"),"recoveredPaused")));CHECK(equals(get(s,"stopwatch"),"state","paused"));CHECK(number(get(s,"stopwatch"),"elapsedMs")==30000);CHECK(cJSON_GetArraySize(get(s,"warnings"))>0);cJSON_Delete(s);
    r=command(&f,"{\"type\":\"timer.start\",\"durationSeconds\":100,\"id\":\"recover-timer\"}",200);CHECK(cJSON_IsTrue(get(r,"duplicate")));CHECK(equals(get(get(r,"snapshot"),"timer"),"state","paused"));cJSON_Delete(r);
    snprintf(path,sizeof(path),"%s/clock-state.new",f.directory);CHECK(!make_directory(path));revision=desk_clock_revision(f.clock);act(&f,"{\"type\":\"timer.start\",\"durationSeconds\":2}",500);CHECK(desk_clock_revision(f.clock)==revision);s=snapshot(&f);CHECK(number(get(s,"timer"),"remainingMs")==70000);cJSON_Delete(s);CHECK(!remove_directory(path));
    step(&f,1000);act(&f,"{\"type\":\"timer.start\",\"durationSeconds\":1}",200);CHECK(!make_directory(path));step(&f,1000);CHECK(!desk_clock_has_ring(f.clock));CHECK(f.tones==0);for(int i=0;i<100;i++)desk_clock_tick(f.clock,f.mono,f.wall,f.zone);CHECK(f.tones==0);CHECK(!remove_directory(path));step(&f,1000);CHECK(desk_clock_has_ring(f.clock));CHECK(f.tones==1);finish(&f);f.mono=0;reopen(&f);CHECK(!desk_clock_has_ring(f.clock));CHECK(f.tones==1);s=snapshot(&f);CHECK(cJSON_GetArraySize(get(s,"warnings"))>0);cJSON_Delete(s);
    f.wall=SUNDAY+59;step(&f,0);alarm(&f,"snooze",0,1,"[]",1,"silent");step(&f,1000);ring_action(&f,"ring.snooze");finish(&f);f.mono=0;reopen(&f);step(&f,60000);CHECK(!desk_clock_has_ring(f.clock));
    for(int i=0;i<33;i++){snprintf(json,sizeof(json),"{\"type\":\"stopwatch.reset\",\"id\":\"cache-reset-%03d\"}",i);act(&f,json,200);}finish(&f);reopen(&f);r=command(&f,"{\"id\":\"cache-reset-032\",\"type\":\"stopwatch.reset\"}",200);CHECK(cJSON_IsTrue(get(r,"duplicate")));cJSON_Delete(r);finish(&f);
}
static void monotonic_rollback_and_lock(void){
    Fixture f;char error[DESK_CLOCK_ERROR_BYTES];DeskClockOptions options;cJSON *s;begin(&f,"monotonic",SUNDAY);options.state_directory=f.directory;options.time_zone="UTC";options.enable_sound=0;options.sound=NULL;options.sound_user=NULL;DeskClock *second=desk_clock_init(&options,f.mono,f.wall,error);CHECK(!second);desk_clock_free(second);
    act(&f,"{\"type\":\"timer.start\",\"durationSeconds\":60}",200);act(&f,"{\"type\":\"stopwatch.start\"}",200);step(&f,10000);f.mono=1;desk_clock_tick(f.clock,f.mono,f.wall,f.zone);s=snapshot(&f);CHECK(equals(get(s,"timer"),"state","paused"));CHECK(number(get(s,"timer"),"remainingMs")==50000);CHECK(equals(get(s,"stopwatch"),"state","paused"));CHECK(number(get(s,"stopwatch"),"elapsedMs")==10000);CHECK(!desk_clock_has_ring(f.clock));cJSON_Delete(s);finish(&f);
}
static void bounded_alarms_and_late_poll(void){
    Fixture f;cJSON *s;char id[32],json[600];begin(&f,"bounded",SUNDAY);
    for(int i=0;i<16;i++){snprintf(id,sizeof(id),"alarm-%02d",i);alarm(&f,id,0,1,"[0]",1,"silent");}
    snprintf(json,sizeof(json),"{\"type\":\"alarm.upsert\",\"alarm\":{\"id\":\"overflow\",\"hour\":0,\"minute\":1,\"weekdays\":[],\"label\":\"x\",\"enabled\":true,\"sound\":\"beep\",\"volume\":1,\"snoozeMinutes\":1}}");act(&f,json,409);
    act(&f,"{\"type\":\"timer.start\",\"durationSeconds\":60,\"sound\":\"silent\"}",200);step(&f,61000);s=snapshot(&f);CHECK(cJSON_GetArraySize(get(s,"ringing"))==17);CHECK(number(get(s,"limits"),"alarms")==16);CHECK(f.tones==0);cJSON_Delete(s);
    act(&f,"{\"type\":\"alarms.replace\",\"alarms\":[]}",200);s=snapshot(&f);CHECK(cJSON_GetArraySize(get(s,"ringing"))==1);cJSON_Delete(s);act(&f,"{\"type\":\"timer.cancel\"}",200);CHECK(!desk_clock_has_ring(f.clock));
    act(&f,"{\"type\":\"alarm.upsert\",\"alarm\":{\"id\":\"duplicate\",\"hour\":0,\"minute\":3,\"weekdays\":[0,0],\"label\":\"x\",\"enabled\":true,\"sound\":\"beep\",\"volume\":1,\"snoozeMinutes\":1}}",400);
    alarm(&f,"missed",0,3,"[0]",1,"beep");step(&f,180000);CHECK(!desk_clock_has_ring(f.clock)); /* At 00:04, never replay 00:03. */
    s=snapshot(&f);CHECK(equals(cJSON_GetArrayItem(get(s,"alarms"),0),"nextAt","2026-12-13T00:03:00Z"));cJSON_Delete(s);finish(&f);
}
int main(int argc,char **argv){
    char directory[1000];if(argc!=2)return 2;if(strlen(argv[1])>800)return 2;make_directory(argv[1]);
#ifdef _WIN32
    snprintf(directory,sizeof(directory),"%s/run-%lu-%llu",argv[1],(unsigned long)GetCurrentProcessId(),(unsigned long long)GetTickCount64());
#else
    snprintf(directory,sizeof(directory),"%s/run-%lu",argv[1],(unsigned long)getpid());
#endif
    CHECK(!make_directory(directory));strcpy(root_path,directory);
    timer_and_sound();stopwatch_and_idempotency();alarm_schedule_and_snooze();invalid_wall_and_timezone();region_transitions();atomic_replace_and_validation();recovery_and_storage_failure();monotonic_rollback_and_lock();bounded_alarms_and_late_poll();
    CHECK(desk_clock_sound_helper("invalid","40")==2);CHECK(desk_clock_sound_helper("silent","80")==0);CHECK(desk_clock_sound_helper("beep","101")==2);
    printf("Clock service: %d checks, %d failures (fake clocks and mock audio only)\n",checks,failures);return failures?1:0;
}
