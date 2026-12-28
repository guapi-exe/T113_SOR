#include "desk.h"
#include "desk_battery.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <io.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <signal.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/gpio.h>
#include <poll.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#endif
#endif

uint64_t desk_micros(void){
#ifdef _WIN32
    LARGE_INTEGER counter, freq;
    QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&counter);
    return (uint64_t)(counter.QuadPart/freq.QuadPart)*1000000u+
           (uint64_t)(counter.QuadPart%freq.QuadPart)*1000000u/freq.QuadPart;
#else
    struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000000u+(uint64_t)t.tv_nsec/1000u;
#endif
}

uint64_t desk_millis(void){
#ifdef _WIN32
    return (uint64_t)GetTickCount64();
#else
    struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000+(uint64_t)t.tv_nsec/1000000;
#endif
}
void desk_sleep(unsigned ms){
#ifdef _WIN32
    Sleep(ms);
#else
    struct timespec t={ms/1000,(long)(ms%1000)*1000000};while(nanosleep(&t,&t)&&errno==EINTR){}
#endif
}
void desk_iso(time_t value,char out[32]){struct tm *tm=gmtime(&value);if(tm)strftime(out,32,"%Y-%m-%dT%H:%M:%SZ",tm);else snprintf(out,32,"1970-01-01T00:00:00Z");}
int desk_mkdir(const char *path){
#ifdef _WIN32
    return !_mkdir(path)||errno==EEXIST;
#else
    return !mkdir(path,0700)||errno==EEXIST;
#endif
}
char *desk_read(const char *path,size_t limit){
    FILE *file=fopen(path,"rb");long length;char *text;if(!file)return NULL;
    if(fseek(file,0,SEEK_END)||(length=ftell(file))<0||(size_t)length>limit||fseek(file,0,SEEK_SET)){fclose(file);return NULL;}
    text=(char*)malloc((size_t)length+1);if(!text){fclose(file);return NULL;}
    if(fread(text,1,(size_t)length,file)!=(size_t)length){free(text);fclose(file);return NULL;}text[length]=0;fclose(file);return text;
}
int desk_write_atomic(const char *path,const char *text,char *error){
    return desk_write_bytes_atomic(path,text,strlen(text),error);
}
int desk_write_bytes_atomic(const char *path,const void *text,size_t length,char *error){
    char temp[DESK_PATH],parent[DESK_PATH],*slash;FILE *file;int ok;
    if(snprintf(temp,sizeof(temp),"%s.new",path)>=(int)sizeof(temp)){snprintf(error,DESK_ERR,"Path too long");return 0;}
#ifdef _WIN32
    file=fopen(temp,"wb");
#else
    {int fd=open(temp,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0600);file=fd<0?NULL:fdopen(fd,"wb");if(fd>=0&&!file)close(fd);}
#endif
    if(!file){snprintf(error,DESK_ERR,"Cannot open atomic state file: %s",strerror(errno));return 0;}
    ok=fwrite(text,1,length,file)==length&&!fflush(file);
#ifdef _WIN32
    if(ok)ok=_commit(_fileno(file))==0;
#else
    if(ok)ok=fsync(fileno(file))==0;
#endif
    if(fclose(file))ok=0;
#ifdef _WIN32
    if(ok)ok=MoveFileExA(temp,path,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
#else
    if(ok)ok=rename(temp,path)==0;
    if(ok){snprintf(parent,sizeof(parent),"%s",path);slash=strrchr(parent,'/');if(slash){int fd;*slash=0;fd=open(parent,O_RDONLY|O_DIRECTORY);if(fd>=0){fsync(fd);close(fd);}}}
#endif
    if(!ok){remove(temp);snprintf(error,DESK_ERR,"Atomic save failed: %s",strerror(errno));}return ok;
}
int desk_write_json(const char *path,const cJSON *json,char *error){char *text=cJSON_PrintUnformatted(json);int ok;if(!text){snprintf(error,DESK_ERR,"JSON serialization failed");return 0;}ok=desk_write_atomic(path,text,error);free(text);return ok;}
int desk_visit_dirs(const char *path,int (*visit)(const char *,void *),void *arg){
#ifdef _WIN32
    char pattern[DESK_PATH];WIN32_FIND_DATAA data;HANDLE h;snprintf(pattern,sizeof(pattern),"%s/*",path);h=FindFirstFileA(pattern,&data);if(h==INVALID_HANDLE_VALUE)return 0;
    do{if((data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)&&!(data.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)&&desk_id_valid(data.cFileName))if(!visit(data.cFileName,arg)){FindClose(h);return 0;}}while(FindNextFileA(h,&data));FindClose(h);
#else
    DIR *dir=opendir(path);struct dirent *entry;char full[DESK_PATH];struct stat st;if(!dir)return 0;
    while((entry=readdir(dir))){if(!desk_id_valid(entry->d_name))continue;snprintf(full,sizeof(full),"%s/%s",path,entry->d_name);if(!lstat(full,&st)&&S_ISDIR(st.st_mode)&&!visit(entry->d_name,arg)){closedir(dir);return 0;}}closedir(dir);
#endif
    return 1;
}
int desk_display_acquire(Desk *d,char *error){
    if(d->headless)return 1;
#ifdef _WIN32
    snprintf(error,DESK_ERR,"Native fbdev is only available on Linux; use --headless");return 0;
#else
    if(d->display_lock>=0)return 1;
    d->display_lock=open("/tmp/lv-native-display.lock",O_CREAT|O_RDWR|O_CLOEXEC,0600);
    if(d->display_lock<0||flock(d->display_lock,LOCK_EX|LOCK_NB)){if(d->display_lock>=0)close(d->display_lock);d->display_lock=-1;snprintf(error,DESK_ERR,"Display busy: stop the legacy side-screen service before starting cards");return 0;}return 1;
#endif
}
void desk_display_release(Desk *d){
#ifndef _WIN32
    if(d->display_lock>=0){flock(d->display_lock,LOCK_UN);close(d->display_lock);}
#endif
    d->display_lock=-1;
}
#if defined(__linux__)
#include "boot_protocol.h"
enum { BACKLIGHT_PERIOD_NS = DSC_PWM_PERIOD_NS }; /* PD22 / PWM7, TPS61187 direct dimming at 20 kHz. */
static int pwm_write(const char *suffix,const char *value){char path[256];int fd;ssize_t bytes;snprintf(path,sizeof(path),"/sys/class/pwm/pwmchip0/%s",suffix);fd=open(path,O_WRONLY|O_CLOEXEC);if(fd<0)return 0;bytes=write(fd,value,strlen(value));close(fd);return bytes==(ssize_t)strlen(value);}
static int pwm_write_ns(const char *suffix,unsigned ns){
    char value[24];snprintf(value,sizeof(value),"%u",ns);return pwm_write(suffix,value);
}
/* /tmp is cleared on every kernel boot. A peer's PWM is never claimed
 * solely because it has the expected frequency. Require the display lock,
 * this service's lease and a dead owner, even during recovery. */
static const char *pwm_lease(void){
    const char *supervised=getenv("DSC_SUPERVISED");
    return supervised&&!strcmp(supervised,"1")?"/tmp/dsc-screen-pwm7.owner":NULL;
}
static void mark_pwm(Desk *d){
    const char *path=pwm_lease();if(!path||d->display_lock<0)return;
    char value[32],error[DESK_ERR];snprintf(value,sizeof(value),"%ld",(long)getpid());
    if(!desk_write_atomic(path,value,error))fprintf(stderr,"Cannot track PWM owner\n");
}
static int reclaim_pwm(Desk *d){
    const char *path=pwm_lease();if(!path||d->display_lock<0)return 0;
    char *prior=desk_read(path,24);if(!prior)return 0;
    char *end;long owner=strtol(prior,&end,10);int valid=!*end&&owner>1&&owner<4194304;free(prior);
    if(!valid||kill((pid_t)owner,0)==0||errno!=ESRCH)return 0;
    FILE *f=fopen("/sys/class/pwm/pwmchip0/pwm7/period","r");if(!f)return 0;
    unsigned period=0;int ok=fscanf(f,"%u",&period)==1&&period==BACKLIGHT_PERIOD_NS;fclose(f);
    if(!ok)return 0;
    if(!pwm_write("pwm7/duty_cycle","0")||!pwm_write("pwm7/enable","0")||!pwm_write("unexport","7"))return 0;
    unlink(path);fprintf(stderr,"Released abandoned DSC backlight after exit\n");return 1;
}
#endif
int desk_backlight_level(Desk *d,unsigned brightness,char *error){
    if(brightness>100){snprintf(error,DESK_ERR,"Backlight percentage exceeds 100");return 0;}
    unsigned cap=(unsigned)desk_battery_cap();
    if(brightness>cap)brightness=cap;
    if(d->backlight_last==(int)brightness)return 1;
#if defined(__linux__)
    if(!d->headless&&!d->backlight_owned)return 1;
    if(!d->headless&&!pwm_write_ns("pwm7/duty_cycle",BACKLIGHT_PERIOD_NS*brightness/100u)){
        snprintf(error,DESK_ERR,"Backlight PWM update failed");return 0;
    }
#else
    (void)error;
#endif
    d->backlight_last=(int)brightness;d->backlight_writes++;
    desk_battery_brightness(-1,(int)brightness);
    return 1;
}
int desk_backlight_start(Desk *d,char *error){
#if defined(__linux__)
    int i;if(d->headless)return 1;
    if(d->backlight_owned){mark_pwm(d);return 1;}
    if(!access("/sys/class/pwm/pwmchip0/pwm7",F_OK)&&!reclaim_pwm(d)){snprintf(error,DESK_ERR,"Backlight PWM7 already owned; stop the legacy screen first");return 0;}
    if(!pwm_write("export","7")){snprintf(error,DESK_ERR,"Cannot claim backlight PWM7");return 0;}d->backlight_owned=1;d->backlight_last=-1;mark_pwm(d);
    for(i=0;i<50&&access("/sys/class/pwm/pwmchip0/pwm7/period",F_OK);i++)desk_sleep(10);
    /* Re-export can retain an older duty longer than the requested period. */
    int period_ok=pwm_write_ns("pwm7/period",BACKLIGHT_PERIOD_NS);
    if(!period_ok&&pwm_write_ns("pwm7/duty_cycle",0))period_ok=pwm_write_ns("pwm7/period",BACKLIGHT_PERIOD_NS);
    if(!period_ok||!pwm_write("pwm7/polarity","normal")||!desk_backlight_level(d,(unsigned)(d->display.initialized?d->display.effective:dj_num(d->settings,"brightness",35)),error)||!pwm_write("pwm7/enable","1")){desk_backlight_close(d);snprintf(error,DESK_ERR,"Backlight initialization failed");return 0;}
#else
    (void)d;(void)error;
#endif
    return 1;
}
void desk_backlight_close(Desk *d){
#if defined(__linux__)
    if(d->backlight_owned){
        pwm_write("pwm7/duty_cycle","0");pwm_write("pwm7/enable","0");
        const char *lease=pwm_lease();if(pwm_write("unexport","7")&&lease)unlink(lease);
    }
#endif
    d->backlight_owned=0;d->backlight_last=-1;
}
static int legacy_call(Desk *d,const char *mode,const cJSON *settings,char *error,int boot){
#ifdef _WIN32
    (void)boot;(void)d;(void)mode;(void)settings;snprintf(error,DESK_ERR,"unsupported: legacy display adapter requires Linux");return 0;
#else
    pid_t pid;int status;uint64_t until;
    if(d->legacy[0]!='/'||access(d->legacy,X_OK)){snprintf(error,DESK_ERR,"unsupported: configure an executable --legacy-helper");return 0;}
    const cJSON *stream=dj_get(settings,"secondaryDisplay");char fps[16];
    snprintf(fps,sizeof(fps),"%d",(int)dj_num(stream,"fpsLimit",60));
    pid=fork();if(pid==0){
        char level[12];snprintf(level,sizeof(level),"%d",(int)dj_num(settings,"brightness",35));
        if(setenv("DSC_NORMAL_BRIGHTNESS",level,1))_exit(127);
        /* Pass only the interface name to the receiver. Never its passphrase. */
        if(d->direct.phase==DIRECT_READY){
            if(setenv("DSC_DIRECT_IFACE",d->direct.iface,1))_exit(127);
        }else unsetenv("DSC_DIRECT_IFACE");
        if(boot){
            /* The receiver must inherit a real handle, not a stale file or PID. */
            int fd=open("/sys/class/pwm/pwmchip0/pwm7/duty_cycle",O_WRONLY);
            char number[20];snprintf(number,sizeof(number),"%d",fd);
            if(fd<3||setenv("DSC_START_PWM_FD",number,1))_exit(127);
        }
        execl(d->legacy,d->legacy,mode,dj_str(stream,"profile","balanced"),fps,(char*)NULL);_exit(127);
    }
    if(pid<0){snprintf(error,DESK_ERR,"Cannot start legacy adapter");return 0;}
    until=desk_millis()+5000;
    while(waitpid(pid,&status,WNOHANG)==0){if(desk_millis()>until){kill(pid,SIGTERM);waitpid(pid,&status,0);snprintf(error,DESK_ERR,"Legacy adapter timeout");return 0;}desk_sleep(10);}
    if(!WIFEXITED(status)||WEXITSTATUS(status)){snprintf(error,DESK_ERR,"Legacy adapter failed");return 0;}return 1;
#endif
}
/* A saved wired/wireless mode does not need a transient card desktop.
 * Called only from a verified splash. A legacy receiver will refuse an
 * already-exported PWM: stop the failed attempt and use the normal path. */
int desk_boot_secondary(Desk *d,const char *framebuffer,char *error){
#ifdef __linux__
    const char *mode=dj_str(d->settings,"mode","cards");
    if(!d->backlight_owned||d->renderer||!framebuffer||!*d->legacy||
       (strcmp(mode,"wired")&&strcmp(mode,"wireless")))return 0;
    if(!legacy_call(d,mode,d->settings,error,1)){
        char ignored[DESK_ERR];legacy_call(d,"cards",d->settings,ignored,0);
        desk_backlight_close(d);return 0;
    }
    d->backlight_owned=0;d->backlight_last=-1;
    desk_input_close(d);
    snprintf(d->renderer_framebuffer,sizeof(d->renderer_framebuffer),"%s",framebuffer);
    d->renderer_suspended=1;
    return 1;
#else
    (void)d;(void)framebuffer;(void)error;return 0;
#endif
}
static void restore_input_request(Desk *d){
    /* A fresh descriptor must start from a fresh quadrature/button sample.
     * Actual GPIO acquisition happens on the next card-mode input poll. */
    d->gpio_prev=-1;d->gpio_sum=0;memset(&d->wheel,0,sizeof d->wheel);
    d->gpio_fd=d->gpio_requested?-2:-1;
}
void desk_legacy_watch_close(Desk *d){
    d->legacy_rotation=0;
#ifdef __linux__
    if(d->legacy_watch_socket)close(d->legacy_watch_socket-1);
#endif
    d->legacy_watch_socket=0;d->legacy_multi=0;d->legacy_hold_baseline=0;d->legacy_first_hold=0;
}
static int legacy_field(const char *reply,const char *key,char *out,size_t size){
    size_t wanted=strlen(key);int found=0;
    for(const char *p=reply;*p;){
        while(*p==' '||*p=='\r'||*p=='\n'||*p=='\t')p++;
        const char *end=p;while(*end&&*end!=' '&&*end!='\r'&&*end!='\n'&&*end!='\t')end++;
        if((size_t)(end-p)>wanted&&p[wanted]=='='&&!strncmp(p,key,wanted)){
            size_t n=(size_t)(end-p)-wanted-1;
            if(found||!n||n>=size)return 0;
            memcpy(out,p+wanted+1,n);out[n]=0;found=1;
        }
        p=end;
    }
    return found;
}
int desk_legacy_home_requested(const char *status){
    char value[8];
    return legacy_field(status,"exit_requested",value,sizeof(value))&&!strcmp(value,"1");
}
#ifdef __linux__
static int legacy_return_home(Desk *d,char *error){
    cJSON *settings=dj_clone(d->settings);DeskHome previous_home=d->home;
    DeskDisplay previous_display=d->display;int previous_focus=d->focused;
    dj_set(settings,"mode",cJSON_CreateString("cards"));
    d->focused=0;d->home.dock=d->home.panel=d->home.pressed=d->home.gesture=d->home.brightness=0;
    desk_display_input_at(d,desk_millis(),time(NULL));
    int ok=desk_save_settings(d,settings,error);cJSON_Delete(settings);
    if(!ok&&strcmp(dj_str(d->settings,"mode","cards"),"cards")){
        d->focused=previous_focus;d->home=previous_home;d->display=previous_display;
    }
    return ok;
}
#endif
/* A menu in the video receiver has already applied these controls. Mirror its
 * acknowledged state without calling the helper again (which would close the
 * menu, reset the socket and undo the user's choice). */
int desk_legacy_observe(Desk *d,const char *status,char *error){
    const char *current=dj_str(d->settings,"mode","cards");
    char lane[16],profile_text[16],cap_text[16],path[DESK_PATH];
    const char *mode,*profile;int fps;
    if(!strcmp(current,"cards"))return 1;
    if(!legacy_field(status,"mode",lane,sizeof(lane))||
       !legacy_field(status,"profile",profile_text,sizeof(profile_text))||
       !legacy_field(status,"cap",cap_text,sizeof(cap_text)))return 0;
    if(!strcmp(lane,"usb"))mode="wired";else if(!strcmp(lane,"wifi"))mode="wireless";else return 0;
    if(!strcmp(profile_text,"0"))profile="quality";else if(!strcmp(profile_text,"1"))profile="balanced";else if(!strcmp(profile_text,"2"))profile="fast";else if(!strcmp(profile_text,"3"))profile="original";else return 0;
    if(!strcmp(cap_text,"30"))fps=30;else if(!strcmp(cap_text,"45"))fps=45;else if(!strcmp(cap_text,"60"))fps=60;else return 0;
    const cJSON *old=dj_get(d->settings,"secondaryDisplay");
    int level=(int)dj_num(d->settings,"brightness",35);
    char shared[8],value[8];
    if(legacy_field(status,"shared_brightness",shared,sizeof(shared))&&!strcmp(shared,"1")){
        if(!legacy_field(status,"brightness",value,sizeof(value))||strspn(value,"0123456789")!=strlen(value))return 0;
        level=atoi(value);if(level<5||level>100)return 0;
    }
    if(level==dj_num(d->settings,"brightness",35)&&!strcmp(current,mode)&&!strcmp(dj_str(old,"mode",""),mode)&&
       !strcmp(dj_str(old,"profile",""),profile)&&dj_num(old,"fpsLimit",0)==fps)return 1;
    cJSON *next=dj_clone(d->settings),*stream=dj_get(next,"secondaryDisplay");
    if(!cJSON_IsObject(stream)){cJSON_Delete(next);return 0;}
    dj_set(next,"brightness",cJSON_CreateNumber(level));
    dj_set(next,"mode",cJSON_CreateString(mode));dj_set(stream,"mode",cJSON_CreateString(mode));
    dj_set(stream,"profile",cJSON_CreateString(profile));dj_set(stream,"fpsLimit",cJSON_CreateNumber(fps));
    snprintf(path,sizeof(path),"%s/settings.json",d->state_dir);
    if(!desk_settings_valid(next,error)||!desk_write_json(path,next,error)){cJSON_Delete(next);return 0;}
    cJSON_Delete(d->settings);d->settings=next;return 1;
}
/* The receiver owns the GPIO lines in video mode. Observe its explicit menu
 * exit request and physical hold counter without opening the GPIO twice. */
void desk_legacy_watch_poll(Desk *d){
#ifdef __linux__
    char reply[2048],error[DESK_ERR];struct sockaddr_un addr;unsigned holds;
    uint64_t now=desk_millis();int fd,n;
    if(!d->home.enabled||d->headless||!d->legacy[0]||!strcmp(dj_str(d->settings,"mode","cards"),"cards"))return;
    if(!d->legacy_watch_socket){
        if(now<d->legacy_poll_at)return;
        d->legacy_poll_at=now+1000;
        fd=socket(AF_UNIX,SOCK_DGRAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
        if(fd<0)return;
        memset(&addr,0,sizeof(addr));addr.sun_family=AF_UNIX;
        if(bind(fd,(struct sockaddr *)&addr,sizeof(addr.sun_family))<0){close(fd);return;}
        snprintf(addr.sun_path,sizeof(addr.sun_path),"/tmp/t113-side-screen.sock");
        if(connect(fd,(struct sockaddr *)&addr,sizeof(addr))<0){close(fd);return;}
        d->legacy_watch_socket=fd+1;d->legacy_poll_at=0;
    }
    fd=d->legacy_watch_socket-1;
    if(now>=d->legacy_poll_at){
        d->legacy_poll_at=now+650;
        if(d->home.pressed&&d->home.gesture==3&&
           send(fd,"touch 6 0 0",11,MSG_NOSIGNAL)<0&&errno!=EAGAIN){desk_legacy_watch_close(d);return;}
        int desired=d->orientation.secondary?desk_rotation(d):0;
        if(d->legacy_rotation!=desired&&!d->orientation_contact&&!d->home.pressed){char cmd[24];int len=snprintf(cmd,sizeof(cmd),"orientation %d",desired);send(fd,cmd,len,MSG_NOSIGNAL);}
        if(send(fd,"status",6,MSG_NOSIGNAL)<0&&errno!=EAGAIN){desk_legacy_watch_close(d);return;}
    }
    n=(int)recv(fd,reply,sizeof(reply)-1,0);
    if(n<=0)return;
    reply[n]=0;error[0]=0;
    if(strstr(reply," touch_mt="))d->legacy_multi=strstr(reply," touch_mt=1")!=NULL;
    char *rot=strstr(reply," orientation=");int degrees;
    if(rot&&sscanf(rot," orientation=%d",&degrees)==1&&(degrees==0||degrees==90||degrees==180||degrees==270))d->legacy_rotation=degrees;
    if(!desk_legacy_observe(d,reply,error)&&*error)fprintf(stderr,"Receiver settings: %s\n",error);
    char power[8];
    if(legacy_field(reply,"standby_requested",power,sizeof power)&&!strcmp(power,"1")){
        if(legacy_return_home(d,error)){
            desk_input_poll(d);
            if(!desk_display_action(d,"standby",error))fprintf(stderr,"Power: %s\n",error);
        }else fprintf(stderr,"Return before standby: %s\n",error);
        return;
    }
    if(desk_legacy_home_requested(reply)){
        if(!legacy_return_home(d,error))fprintf(stderr,"Exit secondary display: %s\n",error);
        return;
    }
    char *field=strstr(reply," holds=");
    if(!field||sscanf(field," holds=%u",&holds)!=1)return;
    if(d->legacy_hold_baseline&&holds>d->legacy_holds){
        int return_home=holds-d->legacy_holds>=2||(d->legacy_first_hold&&now-d->legacy_first_hold<=4000);
        d->legacy_first_hold=now;
        if(return_home){
            if(!legacy_return_home(d,error))fprintf(stderr,"Return to home: %s\n",error);
            return;
        }
    }else if(holds<d->legacy_holds)d->legacy_first_hold=0;
    d->legacy_holds=holds;d->legacy_hold_baseline=1;
#else
    (void)d;
#endif
}
void desk_legacy_touch(Desk *d,int phase,double x,double y){
#ifdef __linux__
    char command[96];
    if(!d->legacy_watch_socket)desk_legacy_watch_poll(d);
    if(!d->legacy_watch_socket)return;
    int n=snprintf(command,sizeof(command),"touch %d %u %u",phase,
                   (unsigned)lround(x*65535.),(unsigned)lround(y*65535.));
    if(phase>=1&&phase<=3){
        int extra=desk_touch_snapshot(d,(unsigned char *)command+n+1,(int)sizeof(command)-n-1);
        if(extra>0)n+=1+extra;
        else if(extra<0)n=snprintf(command,sizeof(command),"touch 4 0 0");
    }
    if(send(d->legacy_watch_socket-1,command,n,MSG_NOSIGNAL)<0&&errno!=EAGAIN)
        desk_legacy_watch_close(d);
#else
    (void)d;(void)phase;(void)x;(void)y;
#endif
}
/* Use a separate reply queue: the watcher may have an older status in flight. */
static int receiver_brightness(Desk *d,int level,char *error){
#ifdef __linux__
    if(d->headless)return 1;
    struct sockaddr_un a={.sun_family=AF_UNIX};
    int fd=socket(AF_UNIX,SOCK_DGRAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0),ok=0;
    if(fd>=0){
        char cmd[32],reply[48],expected[32];
        int len=snprintf(cmd,sizeof(cmd),"brightness %d",level);
        snprintf(expected,sizeof(expected),"brightness=%d",level);
        snprintf(a.sun_path,sizeof(a.sun_path),"/tmp/t113-side-screen.sock");
        struct pollfd wait={fd,POLLIN,0};
        if(bind(fd,(struct sockaddr*)&a,sizeof(a.sun_family))==0&&connect(fd,(struct sockaddr*)&a,sizeof(a))==0&&
           send(fd,cmd,len,MSG_NOSIGNAL)==len&&poll(&wait,1,350)>0){
            ssize_t n=recv(fd,reply,sizeof(reply)-1,0);
            if(n>0){reply[n]=0;ok=!strcmp(reply,expected);}
        }
        close(fd);
    }
    if(ok){desk_legacy_watch_close(d);d->legacy_poll_at=0;return 1;}
    snprintf(error,DESK_ERR,"Receiver did not acknowledge brightness");return 0;
#else
    (void)d;(void)level;(void)error;return 1;
#endif
}
int desk_set_mode(Desk *d,const char *mode,char *error){
    return desk_set_mode_config(d,mode,d->settings,error);
}
int desk_set_mode_config(Desk *d,const char *mode,const cJSON *settings,char *error){
    const char *old=dj_str(d->settings,"mode","cards");int ok;
    int level=(int)dj_num(settings,"brightness",35);
    int change_level=level!=(int)dj_num(d->settings,"brightness",35);
    if(!strcmp(old,mode)){
        if(!strcmp(mode,"cards"))return 1;
        if(cJSON_Compare(dj_get(settings,"secondaryDisplay"),dj_get(d->settings,"secondaryDisplay"),1))
            return !change_level||receiver_brightness(d,level,error);
    }
    if(strcmp(mode,"cards")&&strcmp(mode,"wired")&&strcmp(mode,"wireless")){snprintf(error,DESK_ERR,"Invalid mode");return 0;}
    if(!*d->legacy){snprintf(error,DESK_ERR,"unsupported: legacy display integration is not configured");return 0;}
    desk_legacy_watch_close(d);d->legacy_poll_at=0;d->home.pressed=0;d->home.brightness=0;
    /* The bridge helper uses the same GPIO I2C bus as the GT928 reader. */
    desk_touch_close(d);
    if(!strcmp(old,"cards")){
        desk_renderer_handoff(d);
        if(!desk_renderer_activate(d,0,error))return 0;
        desk_input_close(d);desk_backlight_close(d);desk_display_release(d);
        desk_display_init(d,desk_millis(),time(NULL));
    }
    ok=legacy_call(d,mode,settings,error,0);
    if(ok&&change_level&&strcmp(old,"cards")&&strcmp(mode,"cards"))ok=receiver_brightness(d,level,error);
    if(ok&&!strcmp(mode,"cards"))ok=desk_display_acquire(d,error)&&desk_renderer_activate(d,1,error)&&desk_backlight_start(d,error);
    if(ok&&!strcmp(mode,"cards"))restore_input_request(d);
    if(!ok){
        char ignored[DESK_ERR];
        /* A helper may have partially switched before reporting failure.
         * Release our resources before asking it to restore the old mode. */
        desk_input_close(d);desk_renderer_activate(d,0,ignored);
        desk_backlight_close(d);desk_display_release(d);
        legacy_call(d,old,d->settings,ignored,0);
        if(!strcmp(old,"cards")&&desk_display_acquire(d,ignored)&&
           desk_renderer_activate(d,1,ignored)&&desk_backlight_start(d,ignored))
            restore_input_request(d);
    }
    return ok;
}
#ifdef __linux__
typedef struct {signed char turns;unsigned char button;} EncoderEvent;
typedef struct {
    Desk *desk;
    int events[2],stop[2],standby;
    pthread_t thread;
} EncoderReader;

static EncoderEvent sample_encoder(Desk *d){
    static const signed char steps[16]={0,-1,1,0,1,0,0,-1,-1,0,0,1,0,1,-1,0};
    struct gpiohandle_data sample={0};EncoderEvent event={0};
    if(ioctl(d->gpio_fd,GPIOHANDLE_GET_LINE_VALUES_IOCTL,&sample))return event;
    int ab=(sample.values[0]<<1)|sample.values[1],button=sample.values[2];
    uint64_t now=desk_millis();
    if(d->gpio_prev>=0&&ab!=d->gpio_prev){
        if((ab^d->gpio_prev)==3)d->gpio_sum=0;
        else d->gpio_sum+=steps[(d->gpio_prev<<2)|ab];
        if(abs(d->gpio_sum)>=4){event.turns=d->gpio_sum>0?1:-1;d->gpio_sum=0;}
    }
    d->gpio_prev=ab;
    event.button=wheel_sample(&d->wheel,button,now);
    return event;
}
/* Only this reader touches the decoder while it runs. The UI thread alone
 * changes settings and renders; it joins the reader before releasing GPIO. */
static void *watch_encoder(void *arg){
    EncoderReader *r=arg;struct pollfd stop={r->stop[0],POLLIN,0};
    for(;;){
        int rc=poll(&stop,1,__atomic_load_n(&r->standby,__ATOMIC_RELAXED)?12:1);
        if(rc<0&&errno==EINTR)continue;
        if(rc!=0)break;
        EncoderEvent event=sample_encoder(r->desk);
        if(event.turns||event.button){
            ssize_t written;
            do{written=write(r->events[1],&event,sizeof(event));}while(written<0&&errno==EINTR);
        }
    }
    return NULL;
}
static int encoder_pipe(int fds[2],int nonblocking){
    int pair[2];if(pipe(pair))return 0;
    for(int i=0;i<2;i++){
        if(fcntl(pair[i],F_SETFD,FD_CLOEXEC)<0||
           (nonblocking&&fcntl(pair[i],F_SETFL,O_NONBLOCK)<0)){
            close(pair[0]);close(pair[1]);return 0;
        }
    }
    fds[0]=pair[0];fds[1]=pair[1];return 1;
}
static EncoderReader *start_encoder_reader(Desk *d){
    EncoderReader *r=calloc(1,sizeof(*r));if(!r)return NULL;
    r->desk=d;r->standby=d->display.standby;
    if(!encoder_pipe(r->events,1)){free(r);return NULL;}
    if(encoder_pipe(r->stop,0)){
        if(pthread_create(&r->thread,NULL,watch_encoder,r)==0)return r;
        close(r->stop[0]);close(r->stop[1]);
    }
    close(r->events[0]);close(r->events[1]);free(r);return NULL;
}
static void encoder_event(Desk *d,const char *type,int delta){
    cJSON *event=cJSON_CreateObject();char error[DESK_ERR];
    cJSON_AddStringToObject(event,"type",type);
    if(delta)cJSON_AddNumberToObject(event,"delta",delta);
    desk_local_event(d,event,error);cJSON_Delete(event);
}
#endif
void desk_input_standby(Desk *d,int enabled){
#ifdef __linux__
    EncoderReader *r=d->encoder_reader;
    if(r)__atomic_store_n(&r->standby,enabled,__ATOMIC_RELAXED);
#else
    (void)d;(void)enabled;
#endif
}
void desk_input_poll(Desk *d){
#ifdef __linux__
    if(strcmp(dj_str(d->settings,"mode","cards"),"cards"))return;
    if(d->gpio_fd==-2&&d->gpio_requested){
        int chip=open("/dev/gpiochip0",O_RDONLY|O_CLOEXEC);
        struct gpiohandle_request req={0};
        req.lines=3;req.flags=GPIOHANDLE_REQUEST_INPUT;
        req.lineoffsets[0]=138;req.lineoffsets[1]=130;req.lineoffsets[2]=139;
        strcpy(req.consumer_label,"t113-desk");
        d->gpio_fd=chip<0||ioctl(chip,GPIO_GET_LINEHANDLE_IOCTL,&req)?-1:req.fd;
        if(chip>=0)close(chip);
        if(d->gpio_fd>=0)d->encoder_reader=start_encoder_reader(d);
        else fprintf(stderr,"GPIO unavailable; HTTP input remains enabled\n");
    }
    if(d->gpio_fd<0)return;
    EncoderReader *reader=d->encoder_reader;EncoderEvent batch[24];int count=1;
    if(reader){
        ssize_t bytes=read(reader->events[0],batch,sizeof(batch));
        if(bytes<=0)return;
        count=(int)((size_t)bytes/sizeof(batch[0]));
    }else batch[0]=sample_encoder(d);
    for(int i=0;i<count;i++){
        int turns=batch[i].turns;
        /* Skip obsolete intermediate pages, preserving button order and the
         * per-detent input contract of focused third-party cards. */
        if(turns&&d->home.enabled&&!d->focused&&!d->home.panel){
            while(i+1<count&&!batch[i].button&&batch[i+1].turns)turns+=batch[++i].turns;
        }
        if(d->display.standby||batch[i].button==WHEEL_STANDBY){
            const char *action=d->display.standby?"wake":"standby";char error[DESK_ERR];
            if(d->display.standby&&batch[i].button!=WHEEL_CLICK)continue;
            if(!desk_display_action(d,action,error))fprintf(stderr,"Power: %s\n",error);
            break;
        }
        if(turns)encoder_event(d,"rotate",turns);
        if(batch[i].button)encoder_event(d,batch[i].button==WHEEL_CLICK?"click":"back",0);
        if(strcmp(dj_str(d->settings,"mode","cards"),"cards"))break;
    }
#else
    (void)d;
#endif
}
int desk_input_notify_fd(const Desk *d){
#ifdef __linux__
    const EncoderReader *r=d->encoder_reader;
    if(r)return r->events[0];
#else
    (void)d;
#endif
    return -1;
}
void desk_input_close(Desk *d){
#ifdef __linux__
    EncoderReader *r=d->encoder_reader;
    if(r){
        close(r->stop[1]);pthread_join(r->thread,NULL);
        close(r->stop[0]);close(r->events[0]);close(r->events[1]);
        free(r);d->encoder_reader=NULL;
    }
    if(d->gpio_fd>=0)close(d->gpio_fd);
#endif
    d->gpio_fd=-1;
}
