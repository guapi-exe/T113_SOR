/* Card mode only. Hold the desktop's flock throughout the handoff. No
 * command, pathname, or fault counter comes from the network or a card. */
#include "management.h"
#include <fcntl.h>
#include <sys/wait.h>
#include <signal.h>
#define PANEL_DIR "/mnt/UDISK/side-screen/"
#define PANEL_SPLASH PANEL_DIR "dsc-splash"
#define PANEL_BRIDGE PANEL_DIR "lvgl-bridge"

static int panel_can_recover(const Desk *d){
    const char *safe=getenv("DSC_SAFE_MODE");
    const char *supervised=getenv("DSC_SUPERVISED");
    return supervised && !strcmp(supervised,"1") && (!safe||strcmp(safe,"1")) && !d->headless &&
        d->display_lock>=3 && d->renderer && !d->renderer_suspended &&
        d->width==2048 && d->height==1536 && d->backlight_owned && d->backlight_last>0 &&
        !d->display.standby && d->display.state!=DESK_DISPLAY_OFF &&
        !d->pocket && !d->tv && !d->tv_backend && !*d->cast_session && !d->cast_sequence &&
        !d->clock_notice_visible && !d->maintenance_requested && !d->home.pressed &&
        !d->orientation_contact && !strcmp(dj_str(d->settings,"mode",""),"cards") &&
        !access("/tmp/dsc-ui-ready",F_OK);
}
/* A partial fault leaves the UI usable. Don't park it while the user is
 * navigating, editing or awaiting a notification. An invalid sample or a
 * change of display owner discards the rolling evidence in lcd_watch_tick. */
static int panel_idle(Desk *d,uint64_t now){
    const char *id=dj_str(d->settings,"activeCardId","");
    int passive=!d->focused||!strcmp(id,"pc-monitor")||!strcmp(id,"system")||
        !strcmp(id,"weather")||!strcmp(id,"ai-usage");
    return passive && d->display.initialized && now>=d->display.last_activity &&
        now-d->display.last_activity>=10000 && !d->home.panel && !desk_management_pairing_active() &&
        !d->settings_ui && !d->screen_terminal && !d->printer_editor && !d->notice_count &&
        !desk_renderer_animating(d);
}
static int panel_child_status(int input,const char *path,const char *argument,int log_fd,unsigned limit){
    pid_t pid=fork();
    if(pid==0){
        if(dup2(input,STDIN_FILENO)<0 || (log_fd>=0 &&
           (dup2(log_fd,STDOUT_FILENO)<0 || dup2(log_fd,STDERR_FILENO)<0)))_exit(126);
        execl(path,path,argument,(char*)NULL);_exit(127);
    }
    if(pid<0)return -1;
    uint64_t limit_at=desk_millis()+limit;
    for(;;){
        int status=0;pid_t r=waitpid(pid,&status,WNOHANG);
        if(r==pid)return WIFEXITED(status)?WEXITSTATUS(status):-1;
        if(r<0 && errno!=EINTR)return -1;
        if(desk_millis()>=limit_at){
            kill(pid,SIGKILL);
            while(waitpid(pid,&status,0)<0&&errno==EINTR){}
            return -1;
        }
        desk_sleep(20);
    }
}
static int panel_child(int input,const char *path,const char *argument,int log_fd,unsigned limit){
    return panel_child_status(input,path,argument,log_fd,limit)==0;
}
static int panel_ready(const Desk *d){
    return panel_can_recover(d)&&!access(PANEL_BRIDGE,X_OK)&&
        access("/mnt/UDISK/dsc-apps/.maintenance",F_OK)<0&&errno==ENOENT&&
        access("/mnt/UDISK/dsc-apps/state/updates/activating.json",F_OK)<0&&errno==ENOENT;
}
static const char *panel_helper(int lock,LcdAction reason){
    const int partial=reason==LCD_INTERMITTENT;
    const char *check=partial?"--supports-intermittent-recovery":"--supports-output-recovery";
    int status=panel_child_status(lock,PANEL_SPLASH,check,-1,1000);
    if(!status)return PANEL_SPLASH;
#ifdef DESK_WITH_G2D
    /* Exit 2 is an unknown argument on the previous output-only helper.
     * Never fall back on a timeout, a missing binary or a runtime error. */
    if(partial&&status==2&&panel_child(lock,PANEL_SPLASH,"--supports-output-recovery",-1,1000)&&
       panel_child(lock,"/proc/self/exe",check,-1,1000)){
        fprintf(stderr,"LCD recovery: output-only splash; using desktop helper\n");
        return "/proc/self/exe";
    }
#endif
    fprintf(stderr,"LCD recovery skipped: %s returned %d\n",check,status);
    return NULL;
}
static int panel_train(int lock){
    char path[]="/tmp/dsc-retrain-XXXXXX";
    int fd=mkstemp(path);if(fd<0)return 0;
    int ok=panel_child(lock,PANEL_BRIDGE,"dsi",fd,12000);
    close(fd);
    char *s=desk_read(path,16384);
    int samples=0;
    if(s)for(char *p=s;(p=strstr(p,"word_bytes=4096 dtype=47 active_lines=1536 "));p++){
        char *bit=strstr(p,"pcr="), *end=strchr(p,'\n');unsigned value;
        if(bit&&(!end||bit<end)&&sscanf(bit,"pcr=%x",&value)==1&&(value&16))samples++;
    }
    ok=ok&&s&&strstr(s,"LINK_VERIFIED=1 RBR=06 lanes=4 lane01=77 lane23=77 align=01")&&samples==3;
    free(s);
    if(rename(path,ok?"/tmp/t113-side-link.log":"/tmp/dsc-last-link-failure.log"))unlink(path);
    return ok;
}
static int panel_restore(Desk *d,LcdAction reason){
    const int partial=reason==LCD_INTERMITTENT;
    const char *recover=partial?"--recover-intermittent":"--recover-output";
    char error[DESK_ERR]={0};
    if(!panel_ready(d))return 0;
    const char *helper=panel_helper(d->display_lock,reason);
    if(!helper||!panel_ready(d)||(partial&&!panel_idle(d,desk_millis())))return 0;
    /* Hide the fbdev handoff: a failing DSI stream may become invalid on
     * every scan when we return to fb0. Keep the PWM lease until parked. */
    unsigned level=(unsigned)d->backlight_last;
    if(!desk_backlight_level(d,0,error))return 0;
    if(!desk_renderer_activate(d,0,error)){
        if(!desk_backlight_level(d,level,error))d->panel_reopen_failed=1;
        return 0;
    }
    /* The GT928 shares the bit-banged bus with the bridge. Join its
     * reader before retraining; discovery resumes on the next desk tick. */
    desk_touch_close(d);d->touch_retry=0;
    desk_backlight_close(d);
    int attached=panel_child(d->display_lock,helper,recover,-1,5000);
    int link=attached&&panel_train(d->display_lock);
    int renderer=desk_renderer_activate(d,1,error);
    int frame=renderer&&desk_render(d,error);
    int lamp=desk_backlight_start(d,error);
    fprintf(stderr,"LCD recovery at %llu ms: dsi=%d link=%d renderer=%d frame=%d light=%d %s\n",
        (unsigned long long)desk_millis(),attached,link,renderer,frame,lamp,error);
    /* Fall back to the existing supervised startup only if the owner
     * could not re-open local resources. Never loop on a panel fault. */
    if(!renderer||!lamp)d->panel_reopen_failed=1;
    return link&&frame&&lamp;
}
