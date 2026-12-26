#define _GNU_SOURCE
#include "desk_clock.h"
#include "time_zones.h"
#include "clock_sounds.h"
#include "update_sha256.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#endif
#if defined(__linux__) && defined(DESK_WITH_ALSA)
#include <alsa/asoundlib.h>
#endif

#define CLOCK_ALARMS 16
#define CLOCK_LAPS 50
#define CLOCK_RINGS 17
#define CLOCK_REQUESTS 32
#define CLOCK_PATH 1024
#define CLOCK_FILE_LIMIT 65536
#define CLOCK_MAX_MS UINT64_C(604800000)
#define CLOCK_SAFE_INT UINT64_C(9007199254740991)
enum { IDLE=0, RUNNING=1, PAUSED=2, FINISHED=3 };
enum { BEEP=0, CHIME=1, SILENT=2, CUSTOM=3, NOTIFICATION=4 };
#include "notification_pcm.h"
typedef struct {int state,sound,volume,recovered;unsigned duration;uint64_t remaining;char label[97],custom[72];} ClockTimer;
typedef struct {uint64_t elapsed,split;} ClockLap;
typedef struct {int state,recovered;uint64_t elapsed;unsigned count;ClockLap laps[CLOCK_LAPS];} ClockStopwatch;
typedef struct {
    char id[49],label[97],custom[72];int hour,minute,enabled,sound,volume,snooze_minutes;unsigned days;
    int64_t last_key,last_fired;int snoozed;uint64_t snooze_due;
} ClockAlarm;
typedef struct {
    char id[32],alarm_id[49],label[97],custom[72];int source,sound,volume;
    int64_t started;uint64_t expires;
} ClockRing;
typedef struct {char id[65],hash[65];} ClockRequest;
typedef struct {
    uint64_t revision,sequence;ClockTimer timer;ClockStopwatch stopwatch;
    unsigned alarm_count,ring_count,request_count,request_next;
    ClockAlarm alarms[CLOCK_ALARMS];ClockRing rings[CLOCK_RINGS];ClockRequest requests[CLOCK_REQUESTS];
} ClockData;
struct DeskClock {
    ClockData data;
    const DeskZone *zone;
    char directory[CLOCK_PATH],storage_error[DESK_CLOCK_ERROR_BYTES],sound_error[128];
    int offset,valid,initialized,enable_sound,recovered_snooze,recovered_ring,monotonic_warning;
    uint64_t mono,last_mono,last_save,retry_save,next_tone;
    int64_t wall,last_wall,scanned_minute;
    int (*acquire)(void *,int);void *focus_user;
    DeskClockSoundFn sound;void *sound_user;int audio_active;
    DeskSoundLibrary *sounds;char preview_sound[72];unsigned preview_volume;uint64_t preview_until;
#ifdef _WIN32
    HANDLE lock;
#else
    int directory_fd,lock_fd;pid_t sound_pid;uint64_t sound_started,sound_terminated;
#endif
};

static int error_set(char *error,const char *text){if(error)snprintf(error,DESK_CLOCK_ERROR_BYTES,"%s",text);return 0;}
static const cJSON *item(const cJSON *o,const char *name){return cJSON_GetObjectItemCaseSensitive(o,name);}
static const char *string(const cJSON *o,const char *name){const cJSON *v=item(o,name);return cJSON_IsString(v)?v->valuestring:NULL;}
static int natural(const cJSON *o,const char *name,uint64_t max,uint64_t *out){const cJSON *v=item(o,name);if(!cJSON_IsNumber(v)||!isfinite(v->valuedouble)||v->valuedouble<0||v->valuedouble>(double)max||floor(v->valuedouble)!=v->valuedouble)return 0;*out=(uint64_t)v->valuedouble;return 1;}
static int clock_boolean(const cJSON *o,const char *name,int *out){const cJSON *v=item(o,name);if(!cJSON_IsBool(v))return 0;*out=cJSON_IsTrue(v);return 1;}
static int identifier(const char *s,int request){size_t i,n=s?strlen(s):0;if(n<(request?8u:2u)||n>(request?64u:48u))return 0;if(!request&&(s[0]<'a'||s[0]>'z'))return 0;for(i=0;i<n;i++)if(!((s[i]>='a'&&s[i]<='z')||(s[i]>='0'&&s[i]<='9')||s[i]=='-'||(request&&((s[i]>='A'&&s[i]<='Z')||s[i]=='_'))))return 0;return 1;}
static int label_valid(const char *s){
    size_t i=0,n=s?strlen(s):SIZE_MAX;if(n>96)return 0;
    while(i<n){uint32_t code;unsigned count;unsigned char c=(unsigned char)s[i++];
        if(c<0x80){code=c;count=0;}else if(c>=0xc2&&c<=0xdf){code=c&31;count=1;}else if(c>=0xe0&&c<=0xef){code=c&15;count=2;}else if(c>=0xf0&&c<=0xf4){code=c&7;count=3;}else return 0;
        if(i+count>n)return 0;for(unsigned j=0;j<count;j++){unsigned char b=(unsigned char)s[i++];if((b&0xc0)!=0x80)return 0;code=(code<<6)|(b&63);}
        if((count==1&&code<0x80)||(count==2&&code<0x800)||(count==3&&code<0x10000)||code>0x10ffff||(code>=0xd800&&code<=0xdfff)||code<32||(code>=127&&code<=159))return 0;
    }return 1;
}
static int sound_value(const char *s){return !s?-1:!strcmp(s,"beep")?BEEP:!strcmp(s,"chime")?CHIME:!strcmp(s,"silent")?SILENT:desk_sound_id_valid(s)?CUSTOM:-1;}
static const char *sound_name(int sound){static const char *names[]={"beep","chime","silent"};return sound==NOTIFICATION?"notification":names[sound>=0&&sound<=2?sound:SILENT];}
static const char *state_name(int state){static const char *names[]={"idle","running","paused","finished"};return names[state>=0&&state<=3?state:IDLE];}
static int state_value(const char *s,int timer){if(!s)return -1;for(int i=0;i<(timer?4:3);i++)if(!strcmp(s,state_name(i)))return i;return -1;}
static uint64_t add_ms(uint64_t now,uint64_t amount){return UINT64_MAX-now<amount?UINT64_MAX:now+amount;}
static uint64_t left_ms(uint64_t due,uint64_t now){return due>now?due-now:0;}
static int wall_valid(int64_t wall,int offset){return wall>=INT64_C(1704067200)&&wall<=INT64_C(4102444799)&&wall<=INT64_C(4102444799)-offset;}
static int leap(int year){return year%4==0&&(year%100!=0||year%400==0);}
static void iso(int64_t wall,int offset,char result[40]){
    static const int months[]={31,28,31,30,31,30,31,31,30,31,30,31};int year=1970,month=0,day;int64_t local=wall+offset,days=local/86400;int seconds=(int)(local%86400);
    while(days>=(leap(year)?366:365)){days-=leap(year)?366:365;year++;}
    while(month<11&&(day=months[month]+(month==1&&leap(year)),days>=day)){days-=day;month++;}
    char suffix[8];desk_zone_suffix(offset,suffix);
    snprintf(result,40,"%04d-%02d-%02dT%02d:%02d:%02d%s",year,month+1,(int)days+1,seconds/3600,seconds/60%60,seconds%60,suffix);
}
static void add_time(cJSON *o,const char *name,int64_t wall,const DeskZone *zone){int offset=desk_zone_offset(zone,wall);if(wall_valid(wall,offset)){char value[40];iso(wall,offset,value);cJSON_AddStringToObject(o,name,value);}else cJSON_AddNullToObject(o,name);}
static int fields(const cJSON *o,const char *const *allowed,unsigned count){
    if(!cJSON_IsObject(o))return 0;for(const cJSON *v=o->child;v;v=v->next){int found=0;if(!v->string)return 0;for(unsigned i=0;i<count;i++)if(!strcmp(v->string,allowed[i]))found=1;if(!found)return 0;for(const cJSON *p=o->child;p!=v;p=p->next)if(!strcmp(p->string,v->string))return 0;}return 1;
}
static int hash_order(const void *a,const void *b){return strcmp((*(const cJSON *const*)a)->string,(*(const cJSON *const*)b)->string);}
static void hash_bytes(DscSha256 *hash,const char *text){uint64_t n=strlen(text);unsigned char size[8];for(unsigned i=0;i<8;i++)size[i]=(unsigned char)(n>>(i*8));dsc_sha_update(hash,size,8);dsc_sha_update(hash,text,(size_t)n);}
static int hash_json(DscSha256 *hash,const cJSON *value,unsigned depth){
    const cJSON *entries[64],*v;unsigned count=0;char number[64],tag;
    if(depth>8||!value)return 0;
    if(cJSON_IsObject(value)){tag='o';dsc_sha_update(hash,&tag,1);for(v=value->child;v;v=v->next){if(!v->string)return 0;if(depth==0&&(!strcmp(v->string,"id")||!strcmp(v->string,"expectedRevision")))continue;if(count>=64)return 0;entries[count++]=v;}qsort((void*)entries,count,sizeof(*entries),hash_order);for(unsigned i=0;i<count;i++){hash_bytes(hash,entries[i]->string);if(!hash_json(hash,entries[i],depth+1))return 0;}tag='O';dsc_sha_update(hash,&tag,1);}
    else if(cJSON_IsArray(value)){tag='a';dsc_sha_update(hash,&tag,1);for(v=value->child;v;v=v->next){if(++count>64||!hash_json(hash,v,depth+1))return 0;}tag='A';dsc_sha_update(hash,&tag,1);}
    else if(cJSON_IsString(value)){tag='s';dsc_sha_update(hash,&tag,1);hash_bytes(hash,value->valuestring);}
    else if(cJSON_IsNumber(value)){if(!isfinite(value->valuedouble))return 0;tag='n';dsc_sha_update(hash,&tag,1);snprintf(number,sizeof(number),"%.17g",value->valuedouble==0?0:value->valuedouble);hash_bytes(hash,number);}
    else {tag=cJSON_IsTrue(value)?'t':cJSON_IsFalse(value)?'f':cJSON_IsNull(value)?'z':0;if(!tag)return 0;dsc_sha_update(hash,&tag,1);}return 1;
}
static int fingerprint(const cJSON *value,char result[65]){DscSha256 h;unsigned char digest[32];dsc_sha_init(&h);if(!hash_json(&h,value,0))return 0;dsc_sha_final(&h,digest);dsc_sha_hex(digest,result);return 1;}

static int full_path(const DeskClock *clock,const char *name,char out[CLOCK_PATH]){int n=snprintf(out,CLOCK_PATH,"%s/%s",clock->directory,name);return n>0&&n<CLOCK_PATH;}
static int storage_open(DeskClock *clock,char *error){
#ifdef _WIN32
    char path[CLOCK_PATH];DWORD attributes=GetFileAttributesA(clock->directory);if(attributes==INVALID_FILE_ATTRIBUTES||!(attributes&FILE_ATTRIBUTE_DIRECTORY)||(attributes&FILE_ATTRIBUTE_REPARSE_POINT))return error_set(error,"Clock state directory is unavailable or linked");
    if(!full_path(clock,"clock.lock",path))return error_set(error,"Clock state path too long");clock->lock=CreateFileA(path,GENERIC_READ|GENERIC_WRITE,0,NULL,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if(clock->lock==INVALID_HANDLE_VALUE)return error_set(error,"Clock service state is already in use");
#else
    struct stat info;clock->directory_fd=open(clock->directory,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(clock->directory_fd<0)return error_set(error,"Clock state directory is unavailable or linked");
    clock->lock_fd=openat(clock->directory_fd,"clock.lock",O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
    if(clock->lock_fd<0||fstat(clock->lock_fd,&info)||!S_ISREG(info.st_mode)||info.st_uid!=geteuid()||(info.st_mode&0077)||info.st_nlink!=1||flock(clock->lock_fd,LOCK_EX|LOCK_NB))return error_set(error,"Clock service state is already in use or unsafe");
#endif
    return 1;
}
static cJSON *read_state(DeskClock *clock,int *missing,char *error){
    FILE *file=NULL;char *text;long size;cJSON *value;*missing=0;
#ifdef _WIN32
    char path[CLOCK_PATH];DWORD attributes;if(!full_path(clock,"clock-state.json",path))return NULL;attributes=GetFileAttributesA(path);if(attributes==INVALID_FILE_ATTRIBUTES){if(GetLastError()==ERROR_FILE_NOT_FOUND){*missing=1;return NULL;}return NULL;}
    if(attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)){error_set(error,"Clock state file is unsafe");return NULL;}file=fopen(path,"rb");
#else
    struct stat info;int fd=openat(clock->directory_fd,"clock-state.json",O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(fd<0){if(errno==ENOENT)*missing=1;else error_set(error,"Cannot read clock state");return NULL;}
    if(fstat(fd,&info)||!S_ISREG(info.st_mode)||info.st_uid!=geteuid()||(info.st_mode&0077)||info.st_nlink!=1){close(fd);error_set(error,"Clock state file is unsafe");return NULL;}file=fdopen(fd,"rb");if(!file)close(fd);
#endif
    if(!file){error_set(error,"Cannot read clock state");return NULL;}
    if(fseek(file,0,SEEK_END)||(size=ftell(file))<=0||size>CLOCK_FILE_LIMIT||fseek(file,0,SEEK_SET)){fclose(file);error_set(error,"Clock state size is invalid");return NULL;}
    text=malloc((size_t)size+1);if(!text){fclose(file);error_set(error,"Not enough memory for clock state");return NULL;}
    if(fread(text,1,(size_t)size,file)!=(size_t)size||memchr(text,0,(size_t)size)){fclose(file);free(text);error_set(error,"Invalid clock state contents");return NULL;}fclose(file);text[size]=0;
    value=cJSON_ParseWithOpts(text,NULL,1);free(text);if(!value)error_set(error,"Invalid clock state JSON; original file retained");return value;
}
static int atomic_state(DeskClock *clock,const cJSON *value,char *error){
    char *text=cJSON_PrintUnformatted(value);FILE *file=NULL;int ok=0;size_t size;if(!text)return error_set(error,"Cannot serialize clock state");size=strlen(text);if(size>CLOCK_FILE_LIMIT){free(text);return error_set(error,"Clock state exceeds its bounded size");}
#ifdef _WIN32
    char temporary[CLOCK_PATH],destination[CLOCK_PATH];DWORD attributes;
    if(!full_path(clock,"clock-state.new",temporary)||!full_path(clock,"clock-state.json",destination))goto done;
    attributes=GetFileAttributesA(temporary);if(attributes!=INVALID_FILE_ATTRIBUTES){if(attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)||!DeleteFileA(temporary))goto done;}
    {HANDLE handle=CreateFileA(temporary,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);int fd;if(handle==INVALID_HANDLE_VALUE)goto done;fd=_open_osfhandle((intptr_t)handle,_O_BINARY|_O_WRONLY);if(fd<0){CloseHandle(handle);goto done;}file=_fdopen(fd,"wb");if(!file)_close(fd);}
#else
    struct stat info;int fd;
    if(!fstatat(clock->directory_fd,"clock-state.new",&info,AT_SYMLINK_NOFOLLOW)){if(!S_ISREG(info.st_mode)||info.st_uid!=geteuid()||(info.st_mode&0077)||info.st_nlink!=1||unlinkat(clock->directory_fd,"clock-state.new",0))goto done;}else if(errno!=ENOENT)goto done;
    if(!fstatat(clock->directory_fd,"clock-state.json",&info,AT_SYMLINK_NOFOLLOW)){if(!S_ISREG(info.st_mode)||info.st_uid!=geteuid()||(info.st_mode&0077)||info.st_nlink!=1)goto done;}else if(errno!=ENOENT)goto done;
    fd=openat(clock->directory_fd,"clock-state.new",O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);if(fd<0)goto done;file=fdopen(fd,"wb");if(!file)close(fd);
#endif
    if(!file)goto done;ok=fwrite(text,1,size,file)==size&&!fflush(file);
#ifdef _WIN32
    if(ok)ok=_commit(_fileno(file))==0;
#else
    if(ok)ok=fsync(fileno(file))==0;
#endif
    if(fclose(file))ok=0;file=NULL;
#ifdef _WIN32
    if(ok)ok=MoveFileExA(temporary,destination,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
#else
    if(ok)ok=renameat(clock->directory_fd,"clock-state.new",clock->directory_fd,"clock-state.json")==0;
    /* rename is the commit point: never report an uncommitted action after it.
     * A directory-fsync failure is reported separately as uncertain durability. */
    if(ok&&fsync(clock->directory_fd)){ok=2;error_set(error,"Clock state saved, but directory durability could not be confirmed");}
#endif
done:if(file)fclose(file);free(text);if(!ok)return error_set(error,"Cannot atomically save clock state; action not committed");return ok;
}

static cJSON *alarm_json(const ClockAlarm *a,int persistent,const DeskClock *clock){
    cJSON *value=cJSON_CreateObject(),*days=cJSON_AddArrayToObject(value,"weekdays");
    cJSON_AddStringToObject(value,"id",a->id);cJSON_AddNumberToObject(value,"hour",a->hour);cJSON_AddNumberToObject(value,"minute",a->minute);
    for(int i=0;i<7;i++)if(a->days&(1u<<i))cJSON_AddItemToArray(days,cJSON_CreateNumber(i));
    cJSON_AddStringToObject(value,"label",a->label);cJSON_AddBoolToObject(value,"enabled",a->enabled);cJSON_AddStringToObject(value,"sound",a->sound==CUSTOM?a->custom:sound_name(a->sound));
    cJSON_AddNumberToObject(value,"volume",a->volume);cJSON_AddNumberToObject(value,"snoozeMinutes",a->snooze_minutes);
    if(persistent){
        if(a->last_key>=0)cJSON_AddNumberToObject(value,"lastKey",(double)a->last_key);else cJSON_AddNullToObject(value,"lastKey");
        cJSON_AddNumberToObject(value,"lastFiredEpoch",(double)a->last_fired);cJSON_AddBoolToObject(value,"snoozed",a->snoozed);
    }else{
        int64_t next=0;
        if(clock->valid&&a->enabled){
            int64_t local=clock->wall+clock->offset,day=local/86400;
            if(a->last_key>=0&&a->last_key/1440>day)day=a->last_key/1440;
            for(int i=0;i<15;i++,day++){
                int weekday=(int)((day+4)%7);int64_t candidate=day*86400+a->hour*3600+a->minute*60;
                if(candidate/60>a->last_key&&(!a->days||(a->days&(1u<<weekday)))){
                    next=desk_zone_future(clock->zone,candidate,clock->wall);
                    if(next)break; /* Skip missing spring minutes, even for weekly alarms. */
                }
            }
        }
        add_time(value,"nextAt",next,clock->zone);add_time(value,"lastFiredAt",a->last_fired,clock->zone);
        if(a->snoozed)cJSON_AddNumberToObject(value,"snoozeRemainingMs",(double)left_ms(a->snooze_due,clock->mono));else cJSON_AddNullToObject(value,"snoozeRemainingMs");
    }return value;
}
static int parse_alarm(const cJSON *value,ClockAlarm *alarm,int persistent){
    static const char *const keys[]={"id","hour","minute","weekdays","label","enabled","sound","volume","snoozeMinutes","nextAt","lastFiredAt","snoozeRemainingMs","lastKey","lastFiredEpoch","snoozed"};
    const char *id=string(value,"id"),*label=string(value,"label");const cJSON *days,*day,*last;uint64_t number;unsigned mask=0;int enabled;
    if(!fields(value,keys,persistent?15:12)||!identifier(id,0)||!label_valid(label)||!clock_boolean(value,"enabled",&enabled))return 0;
    memset(alarm,0,sizeof(*alarm));strcpy(alarm->id,id);strcpy(alarm->label,label);alarm->enabled=enabled;alarm->last_key=-1;
    if(!natural(value,"hour",23,&number))return 0;alarm->hour=(int)number;
    if(!natural(value,"minute",59,&number))return 0;alarm->minute=(int)number;
    if(!natural(value,"volume",100,&number))return 0;alarm->volume=(int)number;
    if(!natural(value,"snoozeMinutes",30,&number)||!number)return 0;alarm->snooze_minutes=(int)number;
    alarm->sound=sound_value(string(value,"sound"));if(alarm->sound<0)return 0;if(alarm->sound==CUSTOM)strcpy(alarm->custom,string(value,"sound"));
    days=item(value,"weekdays");if(!cJSON_IsArray(days)||cJSON_GetArraySize(days)>7)return 0;
    for(day=days->child;day;day=day->next){if(!cJSON_IsNumber(day)||!isfinite(day->valuedouble)||day->valuedouble<0||day->valuedouble>6||floor(day->valuedouble)!=day->valuedouble||(mask&(1u<<(unsigned)day->valuedouble)))return 0;mask|=1u<<(unsigned)day->valuedouble;}alarm->days=mask;
    if(persistent){
        last=item(value,"lastKey");if(!cJSON_IsNull(last)){if(!natural(value,"lastKey",UINT64_C(68374499),&number))return 0;alarm->last_key=(int64_t)number;}
        if(!natural(value,"lastFiredEpoch",UINT64_C(4102444799),&number)||!clock_boolean(value,"snoozed",&alarm->snoozed))return 0;alarm->last_fired=(int64_t)number;
    }return 1;
}
static cJSON *timer_json(const ClockTimer *timer){
    cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"state",state_name(timer->state));cJSON_AddNumberToObject(v,"durationSeconds",timer->duration);cJSON_AddNumberToObject(v,"remainingMs",(double)timer->remaining);
    cJSON_AddStringToObject(v,"label",timer->label);cJSON_AddStringToObject(v,"sound",timer->sound==CUSTOM?timer->custom:sound_name(timer->sound));cJSON_AddNumberToObject(v,"volume",timer->volume);cJSON_AddBoolToObject(v,"recoveredPaused",timer->recovered);return v;
}
cJSON *desk_clock_glance(const DeskClock *clock){
    if(!clock)return NULL;
    cJSON *v=cJSON_CreateObject(),*alarms=cJSON_AddArrayToObject(v,"alarms");
    cJSON_AddItemToObject(v,"timer",timer_json(&clock->data.timer));
    for(unsigned i=0;i<clock->data.alarm_count;i++)
        if(clock->data.alarms[i].enabled)cJSON_AddItemToArray(alarms,alarm_json(clock->data.alarms+i,0,clock));
    return v;
}
static cJSON *stopwatch_json(const ClockStopwatch *stopwatch){
    cJSON *v=cJSON_CreateObject(),*laps=cJSON_AddArrayToObject(v,"laps");cJSON_AddStringToObject(v,"state",state_name(stopwatch->state));cJSON_AddNumberToObject(v,"elapsedMs",(double)stopwatch->elapsed);cJSON_AddBoolToObject(v,"recoveredPaused",stopwatch->recovered);
    for(unsigned i=0;i<stopwatch->count;i++){cJSON *lap=cJSON_CreateObject();cJSON_AddNumberToObject(lap,"index",i+1);cJSON_AddNumberToObject(lap,"elapsedMs",(double)stopwatch->laps[i].elapsed);cJSON_AddNumberToObject(lap,"splitMs",(double)stopwatch->laps[i].split);cJSON_AddItemToArray(laps,lap);}return v;
}
static cJSON *state_json(const DeskClock *clock,const ClockData *data){
    cJSON *v=cJSON_CreateObject(),*alarms=cJSON_AddArrayToObject(v,"alarms"),*requests=cJSON_AddArrayToObject(v,"requests");
    cJSON_AddNumberToObject(v,"schemaVersion",1);cJSON_AddNumberToObject(v,"revision",(double)data->revision);cJSON_AddNumberToObject(v,"sequence",(double)data->sequence);
    cJSON_AddStringToObject(v,"timeZone",clock->zone->id);cJSON_AddNumberToObject(v,"savedAtEpoch",clock->valid?(double)clock->wall:0);
    cJSON_AddItemToObject(v,"timer",timer_json(&data->timer));cJSON_AddItemToObject(v,"stopwatch",stopwatch_json(&data->stopwatch));
    cJSON_AddBoolToObject(v,"hadRinging",data->ring_count!=0);cJSON_AddNumberToObject(v,"requestNext",data->request_next);
    for(unsigned i=0;i<data->alarm_count;i++)cJSON_AddItemToArray(alarms,alarm_json(data->alarms+i,1,clock));
    for(unsigned i=0;i<data->request_count;i++){cJSON *request=cJSON_CreateObject();cJSON_AddStringToObject(request,"id",data->requests[i].id);cJSON_AddStringToObject(request,"hash",data->requests[i].hash);cJSON_AddItemToArray(requests,request);}return v;
}
static int save_data(DeskClock *clock,const ClockData *data){
    cJSON *value=state_json(clock,data);int ok;if(!value)return error_set(clock->storage_error,"Cannot allocate clock state JSON");
    ok=atomic_state(clock,value,clock->storage_error);cJSON_Delete(value);
    if(ok){if(ok==1)clock->storage_error[0]=0;clock->last_save=clock->mono;clock->retry_save=0;}
    else clock->retry_save=add_ms(clock->mono,1000);return ok;
}
static int parse_data(DeskClock *clock,const cJSON *value){
    ClockData *d=&clock->data;const cJSON *t=item(value,"timer"),*s=item(value,"stopwatch"),*list,*v;const char *label,*hash;uint64_t number;unsigned index=0;int had_ring;
    if(!natural(value,"schemaVersion",1,&number)||number!=1||!natural(value,"revision",CLOCK_SAFE_INT,&d->revision)||!natural(value,"sequence",CLOCK_SAFE_INT,&d->sequence)||!clock_boolean(value,"hadRinging",&had_ring))return 0;
    d->timer.state=state_value(string(t,"state"),1);label=string(t,"label");d->timer.sound=sound_value(string(t,"sound"));if(d->timer.sound==CUSTOM)strcpy(d->timer.custom,string(t,"sound"));
    if(d->timer.state<0||d->timer.sound<0||!label_valid(label)||!natural(t,"durationSeconds",604800,&number)||!number)return 0;d->timer.duration=(unsigned)number;strcpy(d->timer.label,label);
    if(!natural(t,"remainingMs",(uint64_t)d->timer.duration*1000,&d->timer.remaining)||!natural(t,"volume",100,&number))return 0;d->timer.volume=(int)number;
    d->timer.recovered=cJSON_IsTrue(item(t,"recoveredPaused"));
    if((d->timer.state==RUNNING&&!d->timer.remaining)||(d->timer.state==FINISHED&&d->timer.remaining))return 0;
    d->stopwatch.state=state_value(string(s,"state"),0);if(d->stopwatch.state<0||!natural(s,"elapsedMs",CLOCK_MAX_MS,&d->stopwatch.elapsed))return 0;
    d->stopwatch.recovered=cJSON_IsTrue(item(s,"recoveredPaused"));list=item(s,"laps");if(!cJSON_IsArray(list)||cJSON_GetArraySize(list)>CLOCK_LAPS)return 0;
    for(v=list->child;v;v=v->next,index++){
        ClockLap *lap=d->stopwatch.laps+index;uint64_t previous=index?d->stopwatch.laps[index-1].elapsed:0;
        if(!natural(v,"index",CLOCK_LAPS,&number)||number!=index+1||!natural(v,"elapsedMs",d->stopwatch.elapsed,&lap->elapsed)||!natural(v,"splitMs",CLOCK_MAX_MS,&lap->split)||lap->elapsed<previous||lap->elapsed-previous!=lap->split)return 0;
    }d->stopwatch.count=index;if(d->stopwatch.state==IDLE&&(d->stopwatch.elapsed||index))return 0;
    list=item(value,"alarms");if(!cJSON_IsArray(list)||cJSON_GetArraySize(list)>CLOCK_ALARMS)return 0;index=0;
    for(v=list->child;v;v=v->next,index++){ClockAlarm *alarm=d->alarms+index;if(!parse_alarm(v,alarm,1))return 0;for(unsigned j=0;j<index;j++)if(!strcmp(d->alarms[j].id,alarm->id))return 0;if(alarm->snoozed)clock->recovered_snooze=1;alarm->snoozed=0;alarm->snooze_due=0;}d->alarm_count=index;
    list=item(value,"requests");if(!cJSON_IsArray(list)||cJSON_GetArraySize(list)>CLOCK_REQUESTS)return 0;index=0;
    for(v=list->child;v;v=v->next,index++){
        const char *id=string(v,"id");hash=string(v,"hash");if(!identifier(id,1)||!hash||strlen(hash)!=64)return 0;
        for(unsigned j=0;j<64;j++)if(!((hash[j]>='0'&&hash[j]<='9')||(hash[j]>='a'&&hash[j]<='f')))return 0;
        for(unsigned j=0;j<index;j++)if(!strcmp(d->requests[j].id,id))return 0;
        strcpy(d->requests[index].id,id);strcpy(d->requests[index].hash,hash);
    }d->request_count=index;
    if(!natural(value,"requestNext",CLOCK_REQUESTS-1,&number)||(index<CLOCK_REQUESTS&&number!=index))return 0;d->request_next=(unsigned)number;
    if(d->timer.state==RUNNING){d->timer.state=PAUSED;d->timer.recovered=1;}
    if(d->stopwatch.state==RUNNING){d->stopwatch.state=PAUSED;d->stopwatch.recovered=1;}
    clock->recovered_ring=had_ring;return 1;
}
static int alarm_index(const ClockData *data,const char *id){if(!id)return -1;for(unsigned i=0;i<data->alarm_count;i++)if(!strcmp(data->alarms[i].id,id))return (int)i;return -1;}
static int ring_index(const ClockData *data,const char *id){if(!id)return -1;for(unsigned i=0;i<data->ring_count;i++)if(!strcmp(data->rings[i].id,id))return (int)i;return -1;}
static void remove_ring(ClockData *data,unsigned index){if(index<data->ring_count){memmove(data->rings+index,data->rings+index+1,(data->ring_count-index-1)*sizeof(*data->rings));data->ring_count--;}}
static void cancel_rings(ClockData *data,const char *alarm_id){for(unsigned i=0;i<data->ring_count;)if(alarm_id?!strcmp(data->rings[i].alarm_id,alarm_id):data->rings[i].source==0)remove_ring(data,i);else i++;}
static int add_ring(DeskClock *clock,ClockData *data,const ClockAlarm *alarm){
    ClockRing *ring;if(data->ring_count>=CLOCK_RINGS||data->sequence>=CLOCK_SAFE_INT)return 0;
    ring=data->rings+data->ring_count++;memset(ring,0,sizeof(*ring));snprintf(ring->id,sizeof(ring->id),"ring-%llu",(unsigned long long)++data->sequence);
    ring->source=alarm!=NULL;if(alarm)strcpy(ring->alarm_id,alarm->id);
    strcpy(ring->label,alarm?alarm->label:data->timer.label);ring->sound=alarm?alarm->sound:data->timer.sound;ring->volume=alarm?alarm->volume:data->timer.volume;
    if(ring->sound==CUSTOM)strcpy(ring->custom,alarm?alarm->custom:data->timer.custom);
    ring->started=clock->valid?clock->wall:0;ring->expires=add_ms(clock->mono,60000);return 1;
}
static cJSON *ring_json(const DeskClock *clock,const ClockRing *ring){
    cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"id",ring->id);cJSON_AddStringToObject(v,"source",ring->source?"alarm":"timer");
    if(ring->source)cJSON_AddStringToObject(v,"alarmId",ring->alarm_id);else cJSON_AddNullToObject(v,"alarmId");
    cJSON_AddStringToObject(v,"label",ring->label);cJSON_AddStringToObject(v,"sound",ring->sound==CUSTOM?ring->custom:sound_name(ring->sound));cJSON_AddNumberToObject(v,"volume",ring->volume);
    add_time(v,"startedAt",ring->started,clock->zone);cJSON_AddNumberToObject(v,"remainingMs",(double)left_ms(ring->expires,clock->mono));cJSON_AddBoolToObject(v,"canSnooze",ring->source&&alarm_index(&clock->data,ring->alarm_id)>=0);return v;
}

static int sound_available(const DeskClock *clock){
    if(!clock->enable_sound)return 0;
    if(clock->sound)return 1;
#if defined(__linux__) && defined(DESK_WITH_ALSA)
    return access("/dev/snd/pcmC0D0p",W_OK)==0;
#else
    return 0;
#endif
}
static void sound_stop(DeskClock *clock){
    if(clock->sound&&clock->audio_active)clock->sound(clock->sound_user,"silent",0,1);
#ifndef _WIN32
    if(clock->sound_pid>0&&!clock->sound_terminated){
        int status;pid_t result=waitpid(clock->sound_pid,&status,WNOHANG);
        if(result==clock->sound_pid||(result<0&&errno==ECHILD))clock->sound_pid=0;
        else if(!result){kill(clock->sound_pid,SIGTERM);clock->sound_terminated=clock->mono?clock->mono:1;}
    }
#endif
    clock->audio_active=0;clock->next_tone=0;
}
void desk_clock_audio_focus(DeskClock *clock,int (*acquire)(void *,int),void *user){
    clock->acquire=acquire;clock->focus_user=user;
}
static void sound_step(DeskClock *clock){
    int selected=-1,volume=0;const char *custom=NULL;unsigned duration=1000;int preview=0;
#ifndef _WIN32
    if(clock->sound_pid>0){
        int status;pid_t result=waitpid(clock->sound_pid,&status,WNOHANG);
        if(result==clock->sound_pid){if((!WIFEXITED(status)||WEXITSTATUS(status))&&!clock->sound_terminated)snprintf(clock->sound_error,sizeof(clock->sound_error),"音效播放失败，请检查扬声器或重新导入文件");clock->sound_pid=0;clock->sound_terminated=0;}
        else if(result<0&&errno==ECHILD){clock->sound_pid=0;clock->sound_terminated=0;}
        else if(!result&&clock->sound_terminated&&left_ms(clock->mono,clock->sound_terminated)>=500)kill(clock->sound_pid,SIGKILL);
        else if(!result&&!clock->sound_terminated&&left_ms(clock->mono,clock->sound_started)>=17000){kill(clock->sound_pid,SIGTERM);clock->sound_terminated=clock->mono?clock->mono:1;}
    }
#endif
    if(clock->data.ring_count&&clock->preview_until){clock->preview_until=0;sound_stop(clock);}
    for(unsigned i=0;i<clock->data.ring_count;i++){const ClockRing *r=clock->data.rings+i;if(r->expires>clock->mono&&r->sound!=SILENT&&r->volume>volume){selected=r->sound;volume=r->volume;custom=r->custom;}}
    if(selected<0&&clock->preview_until>clock->mono){selected=!strcmp(clock->preview_sound,"notification")?NOTIFICATION:sound_value(clock->preview_sound);custom=clock->preview_sound;volume=(int)clock->preview_volume;preview=1;}
    if(selected<0||selected==SILENT||!volume||!sound_available(clock)){sound_stop(clock);return;}
    if(clock->next_tone&&clock->mono<clock->next_tone)return;
#ifndef _WIN32
    if(clock->sound_pid>0)return;
#endif
    if(selected==CUSTOM&&!desk_sounds_resolve(clock->sounds,custom,&duration)){
        selected=BEEP;duration=1000;snprintf(clock->sound_error,sizeof(clock->sound_error),"自定义音效不可用，已改用提示音");
    }
    if(clock->acquire&&!clock->acquire(clock->focus_user,selected==NOTIFICATION)){
        clock->preview_until=0;return;
    }
    clock->next_tone=preview?clock->preview_until+1000:add_ms(clock->mono,duration+700);clock->audio_active=1;
    if(clock->sound){clock->sound(clock->sound_user,selected==CUSTOM?custom:sound_name(selected),(unsigned)volume,0);return;}
#if defined(__linux__) && defined(DESK_WITH_ALSA)
    {char text[8];pid_t child;snprintf(text,sizeof(text),"%d",volume);child=fork();
        if(child==0){int null_fd=open("/dev/null",O_RDWR);if(null_fd>=0){dup2(null_fd,0);dup2(null_fd,1);dup2(null_fd,2);if(null_fd>2)close(null_fd);}for(int fd=3;fd<1024;fd++)close(fd);
            if(selected==CUSTOM)execl("/proc/self/exe","t113-desk","--clock-tone-file",custom,text,clock->directory,(char*)NULL);
            else execl("/proc/self/exe","t113-desk","--clock-tone",sound_name(selected),text,(char*)NULL);_exit(127);}
        if(child>0){clock->sound_pid=child;clock->sound_started=clock->mono;clock->sound_terminated=0;}
        else snprintf(clock->sound_error,sizeof(clock->sound_error),"无法启动提示音播放");
    }
#endif
}

static void revise(ClockData *data){if(data->revision<CLOCK_SAFE_INT)data->revision++;}
unsigned desk_clock_tick(DeskClock *clock,uint64_t monotonic_ms,int64_t utc_seconds,const char *time_zone){
    ClockData candidate;uint64_t elapsed;unsigned flags=0,old_rings;int next_offset,valid,jump,changed=0,started=0;int64_t minute=-1;
    if(!clock)return 0;
    const DeskZone *zone=desk_zone_find(time_zone);if(!zone)zone=clock->zone;
    next_offset=desk_zone_offset(zone,utc_seconds);
    elapsed=monotonic_ms>=clock->last_mono?monotonic_ms-clock->last_mono:0;
    valid=wall_valid(utc_seconds,next_offset);
    jump=!clock->initialized||!clock->valid||!valid||zone!=clock->zone||monotonic_ms<clock->last_mono;
    if(!jump){long double drift=((long double)utc_seconds-clock->last_wall)*1000-(long double)elapsed;if(drift>5000||drift< -5000)jump=1;}
    clock->mono=monotonic_ms;clock->wall=utc_seconds;clock->valid=valid;
    /* A natural DST transition is not a manual clock jump. Evaluate its
       first valid local minute and deduplicate a fold via last_key. */
    clock->zone=zone;clock->offset=next_offset;
    if(valid)minute=(utc_seconds+clock->offset)/60;
    if(monotonic_ms<clock->last_mono){
        clock->monotonic_warning=1;clock->last_save=monotonic_ms;clock->retry_save=0;
        if(clock->data.timer.state==RUNNING){clock->data.timer.state=PAUSED;clock->data.timer.recovered=1;}
        if(clock->data.stopwatch.state==RUNNING){clock->data.stopwatch.state=PAUSED;clock->data.stopwatch.recovered=1;}
        for(unsigned i=0;i<clock->data.alarm_count;i++)clock->data.alarms[i].snoozed=0;
        if(clock->data.ring_count)flags|=DESK_CLOCK_RING_STOPPED;
        clock->data.ring_count=0;revise(&clock->data);changed=1;flags|=DESK_CLOCK_CHANGED|DESK_CLOCK_WARNING;
    }
    clock->last_mono=monotonic_ms;clock->last_wall=utc_seconds;clock->initialized=1;
    if(clock->data.timer.state==RUNNING)clock->data.timer.remaining=elapsed>=clock->data.timer.remaining?0:clock->data.timer.remaining-elapsed;
    if(clock->data.stopwatch.state==RUNNING)clock->data.stopwatch.elapsed=elapsed>=CLOCK_MAX_MS-clock->data.stopwatch.elapsed?CLOCK_MAX_MS:clock->data.stopwatch.elapsed+elapsed;
    /* Expiration must stop sound even if storage is unavailable. Ring state is
     * never restored after restart, so this cannot resurrect an old reminder. */
    for(unsigned i=0;i<clock->data.ring_count;)if(clock->data.rings[i].expires<=monotonic_ms){remove_ring(&clock->data,i);changed=1;flags|=DESK_CLOCK_RING_STOPPED|DESK_CLOCK_CHANGED;}else i++;
    if(jump)clock->scanned_minute=minute;
    if(clock->retry_save&&monotonic_ms<clock->retry_save){if(clock->data.timer.state==RUNNING&&!clock->data.timer.remaining)clock->data.timer.remaining=1;sound_step(clock);return flags|DESK_CLOCK_WARNING;}
    candidate=clock->data;old_rings=candidate.ring_count;
    if(candidate.timer.state==RUNNING&&!candidate.timer.remaining){candidate.timer.state=FINISHED;cancel_rings(&candidate,NULL);started|=add_ring(clock,&candidate,NULL);changed=1;}
    if(candidate.stopwatch.state==RUNNING&&candidate.stopwatch.elapsed>=CLOCK_MAX_MS){candidate.stopwatch.state=PAUSED;changed=1;}
    for(unsigned i=0;i<candidate.alarm_count;i++){
        ClockAlarm *alarm=candidate.alarms+i;int due=0;
        if(alarm->snoozed&&alarm->snooze_due<=monotonic_ms){alarm->snoozed=0;due=1;}
        if(!jump&&valid&&minute!=clock->scanned_minute&&alarm->enabled&&minute>alarm->last_key){
            int64_t day=minute/1440;int weekday=(int)((day+4)%7);
            if(minute%1440==alarm->hour*60+alarm->minute&&(!alarm->days||(alarm->days&(1u<<weekday)))){
                alarm->last_key=minute;alarm->last_fired=utc_seconds;alarm->snoozed=0;if(!alarm->days)alarm->enabled=0;due=1;
            }
        }
        if(due){cancel_rings(&candidate,alarm->id);started|=add_ring(clock,&candidate,alarm);changed=1;}
    }
    if(changed){
        revise(&candidate);
        if(save_data(clock,&candidate)){clock->data=candidate;clock->scanned_minute=minute;flags|=DESK_CLOCK_CHANGED;if(started)flags|=DESK_CLOCK_RING_STARTED;if(old_rings&&!candidate.ring_count)flags|=DESK_CLOCK_RING_STOPPED;}
        else {flags|=DESK_CLOCK_WARNING;if(clock->data.timer.state==RUNNING&&!clock->data.timer.remaining)clock->data.timer.remaining=1;}
    }else{
        clock->scanned_minute=minute;
        if((clock->data.timer.state==RUNNING||clock->data.stopwatch.state==RUNNING||clock->storage_error[0])&&left_ms(monotonic_ms,clock->last_save)>=30000){if(!save_data(clock,&clock->data))flags|=DESK_CLOCK_WARNING;}
    }
    sound_step(clock);return flags;
}

static cJSON *snapshot_now(DeskClock *clock){
    cJSON *v=cJSON_CreateObject(),*alarms=cJSON_AddArrayToObject(v,"alarms"),*rings=cJSON_AddArrayToObject(v,"ringing"),*warnings=cJSON_AddArrayToObject(v,"warnings"),*limits=cJSON_AddObjectToObject(v,"limits");
    if(!v)return NULL;
    cJSON_AddNumberToObject(v,"schemaVersion",1);cJSON_AddNumberToObject(v,"revision",(double)clock->data.revision);cJSON_AddBoolToObject(v,"clockValid",clock->valid);cJSON_AddStringToObject(v,"timeZone",clock->zone->id);add_time(v,"now",clock->wall,clock->zone);
    cJSON_AddItemToObject(v,"timer",timer_json(&clock->data.timer));cJSON_AddItemToObject(v,"stopwatch",stopwatch_json(&clock->data.stopwatch));cJSON_AddBoolToObject(v,"soundAvailable",sound_available(clock));
    for(unsigned i=0;i<clock->data.alarm_count;i++)cJSON_AddItemToArray(alarms,alarm_json(clock->data.alarms+i,0,clock));
    for(unsigned i=0;i<clock->data.ring_count;i++)cJSON_AddItemToArray(rings,ring_json(clock,clock->data.rings+i));
    if(!clock->valid)cJSON_AddItemToArray(warnings,cJSON_CreateString("Device wall time is invalid; scheduled alarms are suspended"));
    if(clock->data.timer.recovered||clock->data.stopwatch.recovered)cJSON_AddItemToArray(warnings,cJSON_CreateString("Running timer or stopwatch recovered paused at its saved checkpoint; downtime was not counted"));
    if(clock->recovered_snooze)cJSON_AddItemToArray(warnings,cJSON_CreateString("Pending snooze was cancelled after restart"));
    if(clock->recovered_ring)cJSON_AddItemToArray(warnings,cJSON_CreateString("Active reminder was cancelled after restart"));
    if(clock->monotonic_warning)cJSON_AddItemToArray(warnings,cJSON_CreateString("Monotonic clock moved backwards; running measurements were paused"));
    if(clock->storage_error[0])cJSON_AddItemToArray(warnings,cJSON_CreateString(clock->storage_error));
    if(clock->sound_error[0])cJSON_AddItemToArray(warnings,cJSON_CreateString(clock->sound_error));
    const char *library_warning=desk_sounds_warning(clock->sounds);if(library_warning&&*library_warning)cJSON_AddItemToArray(warnings,cJSON_CreateString(library_warning));
    cJSON *sounds=cJSON_AddArrayToObject(v,"sounds");for(unsigned i=0;i<desk_sounds_count(clock->sounds);i++)cJSON_AddItemToArray(sounds,desk_sound_json(desk_sounds_at(clock->sounds,i),0));
    cJSON_AddNumberToObject(limits,"alarms",CLOCK_ALARMS);cJSON_AddNumberToObject(limits,"laps",CLOCK_LAPS);cJSON_AddNumberToObject(limits,"timerSeconds",604800);cJSON_AddNumberToObject(limits,"stopwatchMs",(double)CLOCK_MAX_MS);cJSON_AddNumberToObject(limits,"ringSeconds",60);return v;
}
cJSON *desk_clock_snapshot(DeskClock *clock,uint64_t monotonic_ms,int64_t utc_seconds,const char *time_zone){if(!clock)return NULL;desk_clock_tick(clock,monotonic_ms,utc_seconds,time_zone);return snapshot_now(clock);}
int desk_clock_has_ring(const DeskClock *clock){return clock&&clock->data.ring_count!=0;}
cJSON *desk_clock_first_ring(DeskClock *clock){return desk_clock_has_ring(clock)?ring_json(clock,clock->data.rings):NULL;}
uint64_t desk_clock_revision(const DeskClock *clock){return clock?clock->data.revision:0;}
int desk_clock_stopwatch_running(const DeskClock *clock){return clock&&clock->data.stopwatch.state==RUNNING;}
uint64_t desk_clock_elapsed(const DeskClock *clock){return clock?clock->data.stopwatch.elapsed:0;}
void desk_clock_notification_sound(DeskClock *clock){
    if(!clock||clock->data.ring_count||clock->preview_until>clock->mono||!sound_available(clock))return;
    strcpy(clock->preview_sound,"notification");
    clock->preview_volume=55;clock->preview_until=add_ms(clock->mono,1500);clock->next_tone=0;
    sound_step(clock);
}

static int action_fields(const cJSON *action,const char *const *extra,unsigned count){
    const char *allowed[12]={"type","id","expectedRevision"};for(unsigned i=0;i<count;i++)allowed[i+3]=extra[i];return fields(action,allowed,count+3);
}
static void preserve_alarm(ClockAlarm *replacement,const ClockAlarm *old){replacement->last_key=old->last_key;replacement->last_fired=old->last_fired;if(replacement->enabled){replacement->snoozed=old->snoozed;replacement->snooze_due=old->snooze_due;}}
static int action_apply(DeskClock *clock,ClockData *data,const cJSON *action,char *error){
    const char *type=string(action,"type");uint64_t n;int index;
    if(!type)return error_set(error,"Clock action type is required"),400;
    if(!strcmp(type,"timer.start")){
        const char *const keys[]={"durationSeconds","label","sound","volume"};const char *label=string(action,"label"),*sound=string(action,"sound");
        if(!action_fields(action,keys,4)||!natural(action,"durationSeconds",604800,&n)||!n)return error_set(error,"Timer duration must be an integer from 1 to 604800 seconds"),400;
        data->timer.duration=(unsigned)n;data->timer.remaining=n*1000;data->timer.state=RUNNING;data->timer.recovered=0;
        if(item(action,"label")){if(!label_valid(label))return error_set(error,"Timer label must be valid UTF-8, at most 96 bytes, without controls"),400;strcpy(data->timer.label,label);}
        if(item(action,"sound")){int sound_id=sound_value(sound);if(sound_id<0)return error_set(error,"Unsupported clock sound"),400;data->timer.sound=sound_id;data->timer.custom[0]=0;if(sound_id==CUSTOM)strcpy(data->timer.custom,sound);}
        if(item(action,"volume")){if(!natural(action,"volume",100,&n))return error_set(error,"Sound volume must be an integer from 0 to 100"),400;data->timer.volume=(int)n;}
        cancel_rings(data,NULL);return 200;
    }
    if(!strncmp(type,"timer.",6)){
        if(!action_fields(action,NULL,0))return error_set(error,"Unexpected timer action field"),400;
        if(!strcmp(type,"timer.pause")){if(data->timer.state!=RUNNING&&data->timer.state!=PAUSED)return error_set(error,"Timer is not running"),409;data->timer.state=PAUSED;}
        else if(!strcmp(type,"timer.resume")){if(data->timer.state!=PAUSED||!data->timer.remaining)return error_set(error,"Timer cannot be resumed"),409;data->timer.state=RUNNING;}
        else if(!strcmp(type,"timer.cancel")||!strcmp(type,"timer.reset")){data->timer.state=!strcmp(type,"timer.cancel")?IDLE:PAUSED;data->timer.remaining=(uint64_t)data->timer.duration*1000;cancel_rings(data,NULL);}
        else return error_set(error,"Unknown timer action"),400;
        data->timer.recovered=0;return 200;
    }
    if(!strncmp(type,"stopwatch.",10)){
        if(!action_fields(action,NULL,0))return error_set(error,"Unexpected stopwatch action field"),400;
        if(!strcmp(type,"stopwatch.start")){memset(&data->stopwatch,0,sizeof(data->stopwatch));data->stopwatch.state=RUNNING;}
        else if(!strcmp(type,"stopwatch.pause")){if(data->stopwatch.state!=RUNNING&&data->stopwatch.state!=PAUSED)return error_set(error,"Stopwatch is not running"),409;data->stopwatch.state=PAUSED;}
        else if(!strcmp(type,"stopwatch.resume")){if(data->stopwatch.state!=PAUSED||data->stopwatch.elapsed>=CLOCK_MAX_MS)return error_set(error,"Stopwatch cannot be resumed"),409;data->stopwatch.state=RUNNING;}
        else if(!strcmp(type,"stopwatch.reset"))memset(&data->stopwatch,0,sizeof(data->stopwatch));
        else if(!strcmp(type,"stopwatch.lap")){ClockLap *lap;uint64_t previous;if(data->stopwatch.state!=RUNNING)return error_set(error,"A lap requires a running stopwatch"),409;if(data->stopwatch.count>=CLOCK_LAPS)return error_set(error,"Stopwatch already has 50 laps"),409;previous=data->stopwatch.count?data->stopwatch.laps[data->stopwatch.count-1].elapsed:0;lap=data->stopwatch.laps+data->stopwatch.count++;lap->elapsed=data->stopwatch.elapsed;lap->split=lap->elapsed-previous;}
        else return error_set(error,"Unknown stopwatch action"),400;
        data->stopwatch.recovered=0;return 200;
    }
    if(!strcmp(type,"alarm.upsert")){
        const char *const keys[]={"alarm"};ClockAlarm alarm;
        if(!action_fields(action,keys,1)||!parse_alarm(item(action,"alarm"),&alarm,0))return error_set(error,"Invalid alarm: check id, time, unique weekdays, label, sound, volume and snoozeMinutes"),400;
        index=alarm_index(data,alarm.id);if(index<0){if(data->alarm_count>=CLOCK_ALARMS)return error_set(error,"At most 16 alarms are allowed"),409;index=(int)data->alarm_count++;}else preserve_alarm(&alarm,data->alarms+index);
        data->alarms[index]=alarm;if(!alarm.enabled)cancel_rings(data,alarm.id);return 200;
    }
    if(!strcmp(type,"alarms.replace")){
        const char *const keys[]={"alarms"};ClockAlarm alarms[CLOCK_ALARMS];const cJSON *values=item(action,"alarms"),*v;unsigned count=0;
        if(!action_fields(action,keys,1)||!cJSON_IsArray(values)||cJSON_GetArraySize(values)>CLOCK_ALARMS)return error_set(error,"Alarms must be an array with at most 16 entries"),400;
        for(v=values->child;v;v=v->next,count++){
            if(!parse_alarm(v,alarms+count,0))return error_set(error,"Invalid alarm in replacement; no alarms changed"),400;
            for(unsigned j=0;j<count;j++)if(!strcmp(alarms[j].id,alarms[count].id))return error_set(error,"Alarm ids must be unique"),400;
            index=alarm_index(data,alarms[count].id);if(index>=0)preserve_alarm(alarms+count,data->alarms+index);
        }
        for(unsigned i=0;i<data->alarm_count;i++){unsigned j;for(j=0;j<count;j++)if(!strcmp(data->alarms[i].id,alarms[j].id)&&alarms[j].enabled)break;if(j==count)cancel_rings(data,data->alarms[i].id);}
        memcpy(data->alarms,alarms,count*sizeof(*alarms));data->alarm_count=count;return 200;
    }
    if(!strcmp(type,"alarm.remove")||!strcmp(type,"alarm.set-enabled")){
        const char *const keys[]={"alarmId","enabled"};const char *id=string(action,"alarmId");int enabled=0,remove=!strcmp(type,"alarm.remove");
        if(!action_fields(action,keys,remove?1:2)||!identifier(id,0)||(!remove&&!clock_boolean(action,"enabled",&enabled)))return error_set(error,"Invalid alarm action"),400;
        index=alarm_index(data,id);if(index<0)return error_set(error,"Alarm not found"),404;
        if(remove||!enabled){cancel_rings(data,id);data->alarms[index].snoozed=0;}
        if(remove){memmove(data->alarms+index,data->alarms+index+1,(data->alarm_count-(unsigned)index-1)*sizeof(*data->alarms));data->alarm_count--;}
        else data->alarms[index].enabled=enabled;return 200;
    }
    if(!strcmp(type,"ring.dismiss-all")){if(!action_fields(action,NULL,0))return 400;data->ring_count=0;clock->preview_until=0;return 200;}
    if(!strcmp(type,"ring.dismiss")||!strcmp(type,"ring.snooze")){
        const char *const keys[]={"ringId"};const char *id=string(action,"ringId");
        if(!action_fields(action,keys,1)||!id||strlen(id)>31)return error_set(error,"Invalid reminder id"),400;
        index=ring_index(data,id);if(index<0)return error_set(error,"Reminder is no longer active"),404;
        if(!strcmp(type,"ring.snooze")){int alarm=alarm_index(data,data->rings[index].alarm_id);if(!data->rings[index].source||alarm<0)return error_set(error,"Only an alarm reminder can be snoozed"),409;data->alarms[alarm].snoozed=1;data->alarms[alarm].snooze_due=add_ms(clock->mono,(uint64_t)data->alarms[alarm].snooze_minutes*60000);}
        remove_ring(data,(unsigned)index);return 200;
    }
    return error_set(error,"Unknown clock action"),400;
}
int desk_clock_action(DeskClock *clock,const cJSON *action,uint64_t monotonic_ms,int64_t utc_seconds,const char *time_zone,cJSON **reply,char error[DESK_CLOCK_ERROR_BYTES]){
    ClockData candidate;const char *id;char hash[65];uint64_t revision;int status;char *encoded;size_t size;
    if(reply)*reply=NULL;if(error)error[0]=0;if(!clock||!reply)return error_set(error,"Clock service unavailable"),500;
    desk_clock_tick(clock,monotonic_ms,utc_seconds,time_zone);
    if(!cJSON_IsObject(action))return error_set(error,"Clock action must be an object"),400;
    encoded=cJSON_PrintUnformatted(action);if(!encoded)return error_set(error,"Cannot allocate clock action"),500;size=strlen(encoded);free(encoded);if(size>16384)return error_set(error,"Clock action exceeds 16384 bytes"),400;
    id=string(action,"id");if(item(action,"id")&&!identifier(id,1))return error_set(error,"Action id must contain 8 to 64 ASCII letters, digits, hyphens or underscores"),400;
    if(!fingerprint(action,hash))return error_set(error,"Invalid or excessively nested clock action"),400;
    if(id)for(unsigned i=0;i<clock->data.request_count;i++)if(!strcmp(clock->data.requests[i].id,id)){
        if(strcmp(clock->data.requests[i].hash,hash))return error_set(error,"Action id was already used for another command"),409;
        *reply=cJSON_CreateObject();cJSON_AddBoolToObject(*reply,"duplicate",1);cJSON_AddItemToObject(*reply,"snapshot",snapshot_now(clock));return 200;
    }
    if(item(action,"expectedRevision")){if(!natural(action,"expectedRevision",CLOCK_SAFE_INT,&revision))return error_set(error,"Invalid expectedRevision"),400;if(revision!=clock->data.revision)return error_set(error,"Clock changed; refresh its state before retrying"),409;}
    if(clock->data.revision>=CLOCK_SAFE_INT)return error_set(error,"Clock revision capacity reached"),409;
    candidate=clock->data;status=action_apply(clock,&candidate,action,error);if(status!=200)return status;
    revise(&candidate);if(id){ClockRequest *request=candidate.requests+candidate.request_next;strcpy(request->id,id);strcpy(request->hash,hash);candidate.request_next=(candidate.request_next+1)%CLOCK_REQUESTS;if(candidate.request_count<CLOCK_REQUESTS)candidate.request_count++;}
    if(!save_data(clock,&candidate))return error_set(error,clock->storage_error),500;
    clock->data=candidate;if(!candidate.ring_count&&(!strncmp(string(action,"type"),"ring.",5)||!strcmp(string(action,"type"),"timer.cancel")))sound_stop(clock);sound_step(clock);*reply=cJSON_CreateObject();cJSON_AddBoolToObject(*reply,"duplicate",0);cJSON_AddItemToObject(*reply,"snapshot",snapshot_now(clock));return 200;
}

DeskClock *desk_clock_init(const DeskClockOptions *options,uint64_t monotonic_ms,int64_t utc_seconds,char error[DESK_CLOCK_ERROR_BYTES]){
    DeskClock *clock;cJSON *saved;int missing=0,recovered=0,offset;
    const DeskZone *zone=options?desk_zone_find(options->time_zone):NULL;
    offset=desk_zone_offset(zone,utc_seconds);
    if(error)error[0]=0;if(!options||!options->state_directory||strlen(options->state_directory)>CLOCK_PATH-32||!zone){error_set(error,"Clock requires a state directory and supported time zone");return NULL;}
    clock=calloc(1,sizeof(*clock));if(!clock){error_set(error,"Cannot allocate clock service");return NULL;}
#ifdef _WIN32
    clock->lock=INVALID_HANDLE_VALUE;
#else
    clock->directory_fd=-1;clock->lock_fd=-1;
#endif
    strcpy(clock->directory,options->state_directory);clock->zone=zone;clock->offset=offset;clock->enable_sound=options->enable_sound;clock->sound=options->sound;clock->sound_user=options->sound_user;
    clock->mono=clock->last_mono=clock->last_save=monotonic_ms;clock->wall=clock->last_wall=utc_seconds;clock->valid=wall_valid(utc_seconds,offset);clock->scanned_minute=clock->valid?(utc_seconds+offset)/60:-1;clock->initialized=1;
    clock->data.timer.duration=1500;clock->data.timer.remaining=1500000;clock->data.timer.volume=50;strcpy(clock->data.timer.label,"倒计时");
    if(!storage_open(clock,error))goto failed;saved=read_state(clock,&missing,error);
    if(!saved&&!missing){if(error&&!error[0])error_set(error,"Cannot read saved clock state");goto failed;}
    if(saved){int timer_running=!strcmp(string(item(saved,"timer"),"state")?string(item(saved,"timer"),"state"):"","running"),sw_running=!strcmp(string(item(saved,"stopwatch"),"state")?string(item(saved,"stopwatch"),"state"):"","running");
        if(!parse_data(clock,saved)){cJSON_Delete(saved);error_set(error,"Invalid saved clock state; original file retained");goto failed;}cJSON_Delete(saved);recovered=timer_running||sw_running||clock->recovered_ring||clock->recovered_snooze;
    }
    if(recovered){revise(&clock->data);if(!save_data(clock,&clock->data)){error_set(error,clock->storage_error);goto failed;}}
    clock->sounds=desk_sounds_open(clock->directory);return clock;
failed:desk_clock_free(clock);return NULL;
}
void desk_clock_free(DeskClock *clock){
    if(!clock)return;desk_sounds_close(clock->sounds);clock->sounds=NULL;sound_stop(clock);
#ifdef _WIN32
    if(clock->lock!=INVALID_HANDLE_VALUE)CloseHandle(clock->lock);
#else
    if(clock->sound_pid>0){int status;waitpid(clock->sound_pid,&status,WNOHANG);}
    if(clock->lock_fd>=0)close(clock->lock_fd);if(clock->directory_fd>=0)close(clock->directory_fd);
#endif
    free(clock);
}

#if defined(__linux__) && defined(DESK_WITH_ALSA)
static volatile sig_atomic_t tone_stopped;
static void tone_signal(int signal_number){(void)signal_number;tone_stopped=1;}
static uint64_t tone_millis(void){struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;return (uint64_t)t.tv_sec*1000+(uint64_t)t.tv_nsec/1000000;}
typedef struct {snd_mixer_elem_t *element;int channels[2],valid[2];} ToneGate;
static void gate_enable(snd_mixer_t *mixer,const char *name,ToneGate *gate){
    snd_mixer_selem_id_t *id;snd_mixer_selem_id_alloca(&id);snd_mixer_selem_id_set_index(id,0);snd_mixer_selem_id_set_name(id,name);gate->element=snd_mixer_find_selem(mixer,id);if(!gate->element||!snd_mixer_selem_has_playback_switch(gate->element))return;
    for(int i=0;i<2;i++)if(snd_mixer_selem_has_playback_channel(gate->element,(snd_mixer_selem_channel_id_t)i)&&!snd_mixer_selem_get_playback_switch(gate->element,(snd_mixer_selem_channel_id_t)i,gate->channels+i)){gate->valid[i]=1;snd_mixer_selem_set_playback_switch(gate->element,(snd_mixer_selem_channel_id_t)i,1);}
}
static void gate_restore(ToneGate *gate){if(gate->element)for(int i=0;i<2;i++)if(gate->valid[i])snd_mixer_selem_set_playback_switch(gate->element,(snd_mixer_selem_channel_id_t)i,gate->channels[i]);}
typedef struct {const char *name;long previous[2],applied;unsigned count;int valid;} ToneLevel;
static int tone_level_set(snd_ctl_t *ctl,const char *name,long level,ToneLevel *saved){
    snd_ctl_elem_id_t *id;snd_ctl_elem_info_t *info;snd_ctl_elem_value_t *value;
    snd_ctl_elem_id_alloca(&id);snd_ctl_elem_info_alloca(&info);snd_ctl_elem_value_alloca(&value);
    snd_ctl_elem_id_set_interface(id,SND_CTL_ELEM_IFACE_MIXER);snd_ctl_elem_id_set_name(id,name);
    snd_ctl_elem_info_set_id(info,id);snd_ctl_elem_value_set_id(value,id);
    if(snd_ctl_elem_info(ctl,info)<0||snd_ctl_elem_info_get_type(info)!=SND_CTL_ELEM_TYPE_INTEGER||
       level<snd_ctl_elem_info_get_min(info)||level>snd_ctl_elem_info_get_max(info)||snd_ctl_elem_read(ctl,value)<0)return 0;
    unsigned count=snd_ctl_elem_info_get_count(info);if(!count||count>2)return 0;
    saved->name=name;saved->count=count;saved->applied=level;
    for(unsigned i=0;i<count;i++){saved->previous[i]=snd_ctl_elem_value_get_integer(value,i);snd_ctl_elem_value_set_integer(value,i,level);}
    if(snd_ctl_elem_write(ctl,value)<0)return 0;saved->valid=1;return 1;
}
static void tone_level_restore(snd_ctl_t *ctl,ToneLevel *saved){
    if(!ctl||!saved->valid)return;
    snd_ctl_elem_id_t *id;snd_ctl_elem_value_t *value;snd_ctl_elem_id_alloca(&id);snd_ctl_elem_value_alloca(&value);
    snd_ctl_elem_id_set_interface(id,SND_CTL_ELEM_IFACE_MIXER);snd_ctl_elem_id_set_name(id,saved->name);snd_ctl_elem_value_set_id(value,id);
    if(snd_ctl_elem_read(ctl,value)<0)return;
    /* A simultaneous user volume change wins over our saved media level. */
    for(unsigned i=0;i<saved->count;i++)if(snd_ctl_elem_value_get_integer(value,i)!=saved->applied)return;
    for(unsigned i=0;i<saved->count;i++)snd_ctl_elem_value_set_integer(value,i,saved->previous[i]);
    (void)snd_ctl_elem_write(ctl,value);
}
/* The screen process owns the amplifier gates even if a network player stalls.
 * Do not write the user's DAC level or touch capture. */
typedef struct { snd_mixer_t *mixer; snd_ctl_t *ctl; ToneGate gates[2]; ToneLevel levels[2]; } TVSound;
void desk_tv_sound_end(void *handle){
    TVSound *s=handle;if(!s)return;
    gate_restore(&s->gates[1]);gate_restore(&s->gates[0]);
    if(s->mixer)snd_mixer_close(s->mixer);
    for(int i=1;i>=0;i--)tone_level_restore(s->ctl,&s->levels[i]);
    if(s->ctl)snd_ctl_close(s->ctl);
    free(s);
}
void *desk_tv_sound_begin(void){
    TVSound *s=calloc(1,sizeof *s);if(!s)return NULL;
    if(snd_ctl_open(&s->ctl,"hw:0",0)<0||!tone_level_set(s->ctl,"Headphone volume",7,s->levels)||
       !tone_level_set(s->ctl,"digital volume",61,s->levels+1)||snd_mixer_open(&s->mixer,0)<0||
       snd_mixer_attach(s->mixer,"hw:0")||snd_mixer_selem_register(s->mixer,NULL,NULL)||snd_mixer_load(s->mixer)){
        desk_tv_sound_end(s);return NULL;
    }
    gate_enable(s->mixer,"Headphone",s->gates);gate_enable(s->mixer,"HpSpeaker",s->gates+1);
    return s;
}
#endif
static int play_sound(const char *sound,const char *volume,const char *state_directory){
    char *end;long gain;int kind=sound&&!strcmp(sound,"notification")?NOTIFICATION:sound_value(sound);if(kind<0||!volume||!volume[0])return 2;errno=0;gain=strtol(volume,&end,10);if(errno||*end||gain<0||gain>100)return 2;if(!gain||kind==SILENT)return 0;
#if defined(__linux__) && defined(DESK_WITH_ALSA)
    {snd_pcm_t *pcm=NULL;snd_mixer_t *mixer=NULL;snd_ctl_t *ctl=NULL;ToneGate gates[2]={{0},{0}};ToneLevel levels[3]={{0},{0},{0}};int result=1;uint64_t started=tone_millis();unsigned frame=0;unsigned total=48000;FILE *source=NULL;int16_t buffer[512*2],mono[256];unsigned budget=1800;struct sigaction handler;
        memset(&handler,0,sizeof(handler));handler.sa_handler=tone_signal;sigemptyset(&handler.sa_mask);sigaction(SIGTERM,&handler,NULL);sigaction(SIGINT,&handler,NULL);tone_stopped=0;
        /* The T113 codec accepts 48 kHz S16 stereo directly. Tina's plug/rate
         * plugin can remain DRAINING forever for this nonblocking short stream.
         * Match the hardware parameters verified with aplay: 24000-frame
         * buffer, approximately 6000-frame periods; no resampling plugin. */
        if(kind==CUSTOM){unsigned samples=0;source=desk_sound_file_open(state_directory,sound,&samples);if(!source)goto done;total=samples*2;budget=total/48+1000;}
        if(snd_pcm_open(&pcm,"hw:0,0",SND_PCM_STREAM_PLAYBACK,SND_PCM_NONBLOCK)<0)goto done;
        if(snd_pcm_set_params(pcm,SND_PCM_FORMAT_S16_LE,SND_PCM_ACCESS_RW_INTERLEAVED,2,48000,0,500000)<0)goto done;
        /* Alarm volume is independent of muted media. Use this board's verified
         * unity DAC/headphone and digital baseline only while owning its PCM;
         * restore all prior playback levels afterwards. Never touch MIC/ADC. */
        if(kind==NOTIFICATION)total=(unsigned)sizeof(notification_pcm)*4;
        if(snd_ctl_open(&ctl,"hw:0",0)<0||(kind!=NOTIFICATION&&!tone_level_set(ctl,"DAC volume",159,levels))||
           !tone_level_set(ctl,"Headphone volume",7,levels+1)||!tone_level_set(ctl,"digital volume",61,levels+2))goto done;
        if(!snd_mixer_open(&mixer,0)&&!snd_mixer_attach(mixer,"hw:0")&&!snd_mixer_selem_register(mixer,NULL,NULL)&&!snd_mixer_load(mixer)){gate_enable(mixer,"Headphone",gates);gate_enable(mixer,"HpSpeaker",gates+1);}
        while(frame<total&&!tone_stopped&&tone_millis()-started<budget){
            unsigned count=total-frame;if(count>512)count=512;
            if(source){if(fread(mono,sizeof(int16_t),count/2,source)!=count/2)goto done;for(unsigned i=0;i<count;i++){double fade=fmin(1.0,fmin((frame+i)/960.0,(total-frame-i)/960.0));double a=mono[i/2],b=mono[(i/2+1<count/2)?i/2+1:i/2];int16_t sample=(int16_t)((i%2?(a+b)/2:a)*gain/100.0*fade*0.8);buffer[2*i]=buffer[2*i+1]=sample;}}
            else if(kind==NOTIFICATION){
                for(unsigned i=0;i<count;i++){
                    unsigned n=(frame+i)/4,part=(frame+i)%4;
                    int a=notification_pcm[n],b=n+1<sizeof(notification_pcm)?notification_pcm[n+1]:0;
                    int16_t sample=(int16_t)(((4-(int)part)*a+(int)part*b)*64*(int)gain/100);
                    buffer[i*2]=buffer[i*2+1]=sample;
                }
            }else for(unsigned i=0;i<count;i++){
                double time=(frame+i)/48000.0,active=time-0.12,amp=0,frequency=880;
                if(kind==BEEP){double part=fmod(active,0.34);if(active>=0&&part<0.22){amp=fmin(1.0,fmin(part/0.015,(0.22-part)/0.03));}}
                else if(active>=0&&active<0.8){frequency=active<0.26?659.255:active<0.52?830.609:987.767;double part=fmod(active,0.26);amp=fmin(1.0,part/0.012)*exp(-4.0*part);}
                if(time>0.94)amp*=fmax(0.0,(1.0-time)/0.06);
                int16_t sample=(int16_t)(sin(6.283185307179586*frequency*time)*amp*16384.0*gain/100.0);buffer[i*2]=sample;buffer[i*2+1]=sample;
            }
            unsigned written=0;while(written<count&&!tone_stopped&&tone_millis()-started<budget){snd_pcm_sframes_t n=snd_pcm_writei(pcm,buffer+written*2,count-written);if(n>0)written+=(unsigned)n;else if(n==-EAGAIN)snd_pcm_wait(pcm,15);else if(n<0){if(snd_pcm_recover(pcm,(int)n,1)<0)goto done;}else snd_pcm_wait(pcm,15);}frame+=written;
        }
        if(frame==total&&!tone_stopped){
            int drain=snd_pcm_drain(pcm);
            /* Nonblocking drain starts a state transition. Reissuing drain on
             * Tina ALSA can restart it; POLLOUT also does not mean the last
             * sample has played. Observe its terminal state without reentry.
             * This short wait is confined to the owned audio child process. */
            while(drain==-EAGAIN&&!tone_stopped&&tone_millis()-started<budget){
                snd_pcm_state_t state=snd_pcm_state(pcm);
                if(state==SND_PCM_STATE_SETUP){drain=0;break;}
                if(state!=SND_PCM_STATE_DRAINING){drain=-EIO;break;}
                struct timespec delay={0,10000000};nanosleep(&delay,NULL);
            }
            result=drain>=0?0:1;
        }
done:if(source)fclose(source);if(result&&!tone_stopped)fprintf(stderr,"clock-tone: incomplete PCM playback (%u/%u frames, state=%s)\n",frame,total,pcm?snd_pcm_state_name(snd_pcm_state(pcm)):"unopened");if(pcm){snd_pcm_drop(pcm);snd_pcm_close(pcm);}gate_restore(gates+1);gate_restore(gates);if(mixer)snd_mixer_close(mixer);for(int i=2;i>=0;i--)tone_level_restore(ctl,levels+i);if(ctl)snd_ctl_close(ctl);return tone_stopped?0:result;
    }
#else
    return 3;
#endif
}

int desk_clock_sound_helper(const char *sound,const char *volume){if(sound_value(sound)==CUSTOM)return 2;return play_sound(sound,volume,NULL);}
int desk_clock_sound_file_helper(const char *sound,const char *volume,const char *directory){if(!desk_sound_id_valid(sound))return 2;return play_sound(sound,volume,directory);}
static int sound_referenced(const DeskClock *c,const char *id){
    if(c->data.timer.sound==CUSTOM&&!strcmp(c->data.timer.custom,id))return 1;
    for(unsigned i=0;i<c->data.alarm_count;i++)if(c->data.alarms[i].sound==CUSTOM&&!strcmp(c->data.alarms[i].custom,id))return 1;
    for(unsigned i=0;i<c->data.ring_count;i++)if(c->data.rings[i].sound==CUSTOM&&!strcmp(c->data.rings[i].custom,id))return 1;
    return c->preview_until>c->mono&&!strcmp(c->preview_sound,id);
}
static cJSON *preview_status(DeskClock *c){cJSON *v=cJSON_CreateObject();int playing=c->preview_until>c->mono;cJSON_AddBoolToObject(v,"playing",playing);if(playing)cJSON_AddStringToObject(v,"sound",c->preview_sound);else cJSON_AddNullToObject(v,"sound");cJSON_AddNumberToObject(v,"volume",c->preview_volume);cJSON_AddNumberToObject(v,"remainingMs",playing?c->preview_until-c->mono:0);return v;}
static cJSON *library_json(DeskClock *c){
    cJSON *v=cJSON_CreateObject(),*list=cJSON_AddArrayToObject(v,"sounds"),*warnings=cJSON_AddArrayToObject(v,"warnings"),*limits=cJSON_AddObjectToObject(v,"limits");unsigned used=0;
    for(unsigned i=0;i<desk_sounds_count(c->sounds);i++){const DeskSoundInfo *info=desk_sounds_at(c->sounds,i);used+=info->bytes;cJSON_AddItemToArray(list,desk_sound_json(info,sound_referenced(c,info->id)));}
    cJSON_AddNumberToObject(v,"usedBytes",used);cJSON_AddNumberToObject(v,"availableBytes",(double)desk_sounds_free_bytes(c->sounds));
    cJSON_AddNumberToObject(limits,"maxFiles",4);cJSON_AddNumberToObject(limits,"maxBytes",DESK_SOUND_LIBRARY_BYTES);cJSON_AddNumberToObject(limits,"maxFileBytes",DESK_SOUND_MAX_BYTES);cJSON_AddNumberToObject(limits,"maxDurationMs",15000);
    cJSON_AddItemToObject(v,"preview",preview_status(c));const char *w=desk_sounds_warning(c->sounds);if(w&&*w)cJSON_AddItemToArray(warnings,cJSON_CreateString(w));return v;
}
static void sound_error_reply(cJSON **v,int *status,int code,const char *message){*status=code;*v=cJSON_CreateObject();cJSON_AddStringToObject(*v,"code","clock_sound_error");cJSON_AddStringToObject(*v,"message",message);}
int desk_clock_sounds_route(DeskClock *c,const char *method,const char *path,const cJSON *body,uint64_t mono,int64_t utc,const char *zone,cJSON **result,int *status){
    if(strncmp(path,"/v1/clock/sounds",16))return 0;*result=NULL;*status=200;if(!c){sound_error_reply(result,status,503,"时钟服务不可用");return 1;}
    desk_clock_tick(c,mono,utc,zone);
    if(!strcmp(method,"GET")&&!strcmp(path,"/v1/clock/sounds")){desk_sounds_refresh(c->sounds);*result=library_json(c);return 1;}
    if(!strcmp(method,"POST")&&!strcmp(path,"/v1/clock/sounds")){
        cJSON *sound=NULL;*status=desk_sounds_upload(c->sounds,body,utc,&sound);
        if(*status==200||*status==201){*result=cJSON_CreateObject();cJSON_AddItemToObject(*result,"sound",sound);cJSON_AddItemToObject(*result,"library",library_json(c));}else *result=sound;return 1;
    }
    if(!strcmp(method,"DELETE")&&!strncmp(path,"/v1/clock/sounds/",17)){
        *status=desk_sounds_delete(c->sounds,path+17,sound_referenced(c,path+17),result);if(*status==200)cJSON_AddItemToObject(*result,"library",library_json(c));return 1;
    }
    if(!strcmp(method,"POST")&&!strcmp(path,"/v1/clock/sounds/preview/stop")){c->preview_until=0;if(!c->data.ring_count)sound_stop(c);*result=preview_status(c);return 1;}
    if(!strcmp(method,"POST")&&!strcmp(path,"/v1/clock/sounds/preview")){
        const char *sound=string(body,"sound");uint64_t volume;int kind=sound_value(sound);unsigned duration=1000;
        if(kind<0||!natural(body,"volume",100,&volume)){sound_error_reply(result,status,400,"试听参数无效");return 1;}
        if(c->data.ring_count){sound_error_reply(result,status,409,"正在响铃，请先关闭提醒");return 1;}
        if(!sound_available(c)){sound_error_reply(result,status,503,"设备扬声器不可用");return 1;}
        if(kind==CUSTOM&&!desk_sounds_resolve(c->sounds,sound,&duration)){sound_error_reply(result,status,404,"自定义音效不可用，请重新导入");return 1;}
        sound_stop(c);c->sound_error[0]=0;strcpy(c->preview_sound,sound);c->preview_volume=(unsigned)volume;c->preview_until=kind==SILENT||!volume?0:add_ms(mono,duration+150);sound_step(c);*result=preview_status(c);return 1;
    }
    return 0;
}
