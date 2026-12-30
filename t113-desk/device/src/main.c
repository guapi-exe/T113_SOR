#include "desk.h"
#include "desk_clock.h"
#include "desk_battery.h"
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __linux__
#include <errno.h>
#include <sys/wait.h>
#include <unistd.h>
#include "boot_protocol.h"
#ifdef DESK_WITH_G2D
#include "lcd_rebind.inc"
#endif

/* Step 1: release the display lock for a second, private scanout. The
 * splash may still draw into its original fb0 page. Step 2: only stop it
 * when a complete first frame is on screen (or before CPU fallback). */
static pid_t boot_child;
static void end_mark(void){
    if(boot_child<=1)return;
    pid_t pid=boot_child;boot_child=0;int status=0;
    pid_t rc;do rc=waitpid(pid,&status,WNOHANG);while(rc<0&&errno==EINTR);
    if(!rc){
        kill(pid,SIGUSR1);
        while(waitpid(pid,&status,0)<0&&errno==EINTR){}
    }
}
static int take_boot_frame(Desk *d){
    const char *raw=getenv("DSC_BOOT_CHILD");
    if(!raw||d->headless)return 0;
    char *end;long n=strtol(raw,&end,10);
    int valid=!*end&&n>1&&n<4194304;
    unsetenv("DSC_BOOT_CHILD");
    if(!valid)return 0;
    int status=0;pid_t pid=(pid_t)n,got;
    do got=waitpid(pid,&status,WNOHANG);while(got<0&&errno==EINTR);
    if(got!=0||kill(pid,SIGUSR2))return 0;
    /* The display lock release acknowledges that the animation is lit. */
    char err[DESK_ERR];
    for(int i=0;i<150;i++){
        if(desk_display_acquire(d,err)){
            got=waitpid(pid,&status,WNOHANG);
            int lit=got==0&&!access("/sys/class/pwm/pwmchip0/pwm7/enable",F_OK);
            desk_display_release(d);
            if(!lit){if(!got){kill(pid,SIGTERM);while(waitpid(pid,&status,0)<0&&errno==EINTR){}}return 0;}
            boot_child=pid;atexit(end_mark);
            d->backlight_owned=1;d->backlight_last=DSC_BOOT_BRIGHTNESS;
            return 1;
        }
        if(waitpid(pid,&status,WNOHANG)==pid)return 0;
        desk_sleep(4);
    }
    kill(pid,SIGTERM);while(waitpid(pid,&status,0)<0&&errno==EINTR){}
    return 0;
}
#endif
static volatile int stopping;
static void stop(int signal_number){(void)signal_number;stopping=1;}
static void usage(void){puts("DSC native card runtime\n  --cards DIR --state DIR --token-file FILE --bind IPv4 --port 17832\n  --headless [--home] | --fb /dev/fb0 [--gpio]\n  --width 1024 --height 768 (headless only)\n  --font FILE (requires DESK_WITH_FREETYPE)\n  --audio DEVICE (requires DESK_WITH_ALSA)\n  --legacy-helper /absolute/executable\n  --render CARD_ID --output FILE.ppm [--snapshot FILE.json]\n  --scene CARD_ID (print the actual Lua-produced CardScene and exit)");}
int main(int argc,char **argv){
#ifdef __linux__
#ifdef DESK_WITH_G2D
    /* Application-only updates can leave the original splash in UDISK.
     * Only the supervised display owner may probe or start this child. */
    if(argc==2&&(!strcmp(argv[1],"--supports-intermittent-recovery")||
                 !strcmp(argv[1],"--recover-intermittent"))){
        const char *supervised=getenv("DSC_SUPERVISED");
        if(!supervised||strcmp(supervised,"1")||!lcd_panel_owner(1)||
           flock(STDIN_FILENO,LOCK_EX|LOCK_NB))return 9;
        if(!strcmp(argv[1],"--supports-intermittent-recovery"))return 0;
        return recover_dsi(LCD_INTERMITTENT)?0:9;
    }
#endif
    if(argc==2&&!strcmp(argv[1],"--tv-player"))return desk_tv_player();
    if(argc==2&&!strcmp(argv[1],"--boot-protocol")){puts("DSC_SPLASH_V2");return 0;}
#endif
    if(argc==4&&!strcmp(argv[1],"--clock-tone"))return desk_clock_sound_helper(argv[2],argv[3]);
    if(argc==5&&!strcmp(argv[1],"--clock-tone-file"))return desk_clock_sound_file_helper(argv[2],argv[3],argv[4]);
    Desk d;char error[DESK_ERR]={0},requested_mode[16];const char *cards="cards",*state="device-state",*token_file=NULL,*framebuffer=NULL,*bind="127.0.0.1",*render=NULL,*output="frame.ppm",*snapshot=NULL,*font=NULL,*audio=NULL,*legacy=NULL;int port=17832,width=2048,height=1536,gpio=0,g2d=0,home=0,scene_only=0,i,ok;char *text;cJSON *v;
    for(i=1;i<argc;i++){
        const char *a=argv[i];if(!strcmp(a,"--help")){usage();return 0;}if(!strcmp(a,"--headless")){framebuffer=NULL;continue;}if(!strcmp(a,"--gpio")){gpio=1;continue;}if(!strcmp(a,"--home")){home=1;continue;}if(!strcmp(a,"--g2d")){g2d=1;continue;}
        if(i+1>=argc){usage();return 2;}
        if(!strcmp(a,"--cards"))cards=argv[++i];else if(!strcmp(a,"--state"))state=argv[++i];else if(!strcmp(a,"--token-file"))token_file=argv[++i];else if(!strcmp(a,"--bind"))bind=argv[++i];else if(!strcmp(a,"--port"))port=atoi(argv[++i]);else if(!strcmp(a,"--fb"))framebuffer=argv[++i];else if(!strcmp(a,"--width"))width=atoi(argv[++i]);else if(!strcmp(a,"--height"))height=atoi(argv[++i]);else if(!strcmp(a,"--font"))font=argv[++i];else if(!strcmp(a,"--audio"))audio=argv[++i];else if(!strcmp(a,"--legacy-helper"))legacy=argv[++i];else if(!strcmp(a,"--render"))render=argv[++i];else if(!strcmp(a,"--scene")){render=argv[++i];scene_only=1;}else if(!strcmp(a,"--output"))output=argv[++i];else if(!strcmp(a,"--snapshot"))snapshot=argv[++i];else{usage();return 2;}
    }
    if(width<64||height<64||width>4096||height>4096||port<1||port>65535){fprintf(stderr,"Invalid dimensions or port\n");return 2;}
#ifdef __linux__
    /* Physical display runs have local reminders enabled by default; one-shot
     * renderers and headless test servers never opt into hardware playback. */
    if(framebuffer&&!render&&!getenv("DSC_CLOCK_SOUND"))setenv("DSC_CLOCK_SOUND","1",0);
#endif
    if(!desk_init(&d,cards,state,error)){fprintf(stderr,"%s\n",error);return 1;}d.width=width;d.height=height;d.port=port;d.headless=framebuffer==NULL;d.use_g2d=g2d;d.home.enabled=home||(framebuffer&&!render);snprintf(d.bind,sizeof(d.bind),"%s",bind);if(gpio){d.gpio_requested=1;d.gpio_fd=-2;}if(font)snprintf(d.font_path,sizeof(d.font_path),"%s",font);if(audio){snprintf(d.audio_device,sizeof(d.audio_device),"%s",audio);d.audio_enabled=1;d.audio_revision++;}if(legacy)snprintf(d.legacy,sizeof(d.legacy),"%s",legacy);
    if(!d.headless&&!render&&!scene_only){
        int level;char ignored[DESK_ERR];
        if(desk_speaker_level((int)dj_num(d.settings,"speakerVolume",-1),&level,ignored))
            dj_set(d.settings,"speakerVolume",cJSON_CreateNumber(level));
    }
    if(token_file){size_t n;text=desk_read(token_file,258);if(!text){fprintf(stderr,"Cannot read pairing token file\n");desk_close(&d);return 2;}n=strlen(text);while(n&&(text[n-1]=='\r'||text[n-1]=='\n'))text[--n]=0;if(n<16||n>256||strchr(text,' ')||strchr(text,'\r')||strchr(text,'\n')){free(text);fprintf(stderr,"Pairing token must contain 16..256 non-whitespace characters\n");desk_close(&d);return 2;}memcpy(d.token,text,n+1);free(text);}
    if(!render&&!*d.token){fprintf(stderr,"--token-file is required for the management server\n");desk_close(&d);return 2;}
    int boot_frame=0;
#ifdef __linux__
    if(!render&&!scene_only)boot_frame=take_boot_frame(&d);
#endif
    if(!render&&d.home.enabled&&desk_ui_begin(&d))dj_set(d.settings,"mode",cJSON_CreateString("cards"));
    snprintf(requested_mode,sizeof(requested_mode),"%s",dj_str(d.settings,"mode","cards"));
    if(boot_frame&&strcmp(requested_mode,"cards")&&!snapshot){
        if(desk_boot_secondary(&d,framebuffer,error))goto display_ready;
        /* A failed receiver must leave the local home usable. Keep the
         * saved preference intact for a future retry. */
        boot_frame=d.backlight_owned;
        fprintf(stderr,"Direct receiver startup failed: %s\n",error);
        error[0]=0;snprintf(requested_mode,sizeof(requested_mode),"cards");
        dj_set(d.settings,"mode",cJSON_CreateString("cards"));
    }
    if(!render&&strcmp(requested_mode,"cards")){if(!desk_set_mode(&d,"cards",error)){fprintf(stderr,"Cannot restore configured display mode: %s\n",error);desk_close(&d);return 1;}dj_set(d.settings,"mode",cJSON_CreateString("cards"));}
    if(snapshot){text=desk_read(snapshot,DESK_MAX_BODY);v=text?dj_parse(text):NULL;free(text);if(!v||!desk_data_valid(v,error)){cJSON_Delete(v);fprintf(stderr,"Snapshot invalid: %s\n",error);desk_close(&d);return 2;}cJSON_Delete(d.data);d.data=v;}
    if(render){if(!desk_find(&d,render)){fprintf(stderr,"Card not found: %s\n",render);desk_close(&d);return 2;}dj_set(d.settings,"activeCardId",cJSON_CreateString(render));dj_set(d.settings,"mode",cJSON_CreateString("cards"));dj_set(d.settings,"layout",cJSON_CreateString("single"));}
    if(!scene_only&&!desk_renderer_init(&d,framebuffer,error)){fprintf(stderr,"%s\n",error);desk_close(&d);return 1;}
#ifdef __linux__
    /* CPU fallback draws directly to the active page. */
    if(boot_frame&&!desk_renderer_boot_buffered(&d))end_mark();
#endif
    desk_display_poll(&d);
    if(!desk_render(&d,error)){fprintf(stderr,"%s\n",error);desk_close(&d);return 1;}
    if(!render&&!d.headless&&!desk_backlight_start(&d,error)){fprintf(stderr,"%s\n",error);desk_close(&d);return 1;}
    if(boot_frame){
#ifdef __linux__
        end_mark();
#endif
        if(!desk_backlight_level(&d,(unsigned)d.display.effective,error)){
            fprintf(stderr,"%s\n",error);desk_close(&d);return 1;
        }
        FILE *log=fopen("/tmp/t113-boot.log","a");
        if(log){fprintf(log,"%llu first-frame %s\n",(unsigned long long)desk_millis(),requested_mode);fclose(log);}
    }
    if(!render&&strcmp(requested_mode,"cards")){v=dj_clone(d.settings);dj_set(v,"mode",cJSON_CreateString(requested_mode));ok=desk_save_settings(&d,v,error);cJSON_Delete(v);if(!ok){fprintf(stderr,"%s\n",error);desk_close(&d);return 1;}}
    if(render){if(scene_only){text=cJSON_PrintUnformatted(d.frame);puts(text?text:"{}");free(text);ok=1;}else ok=desk_renderer_ppm(&d,output,error);if(!ok)fprintf(stderr,"%s\n",error);desk_close(&d);return ok?0:1;}
display_ready:
#ifdef __linux__
    end_mark();
#endif
    signal(SIGINT,stop);signal(SIGTERM,stop);
#ifdef SIGPIPE
    signal(SIGPIPE,SIG_IGN);
#endif
    if(framebuffer && gpio)desk_battery_start();
    ok=desk_http_run(&d,&stopping,error);
    desk_battery_stop();
    if(!ok)fprintf(stderr,"%s\n",error);desk_close(&d);return ok?0:1;
}
