#include "side.h"
#include "../../../device/include/power_lease.h"
#include "../../../device/include/wheel_power.h"
#include "ui.inc"
static void touch_route_locked(void);
#include "transport.inc"

static int write_value(const char *path,const char *value){
    int f=open(path,O_WRONLY|O_CLOEXEC);if(f<0)return -1;
    size_t len=strlen(value);ssize_t n=write(f,value,len);close(f);return n==(ssize_t)len?0:-1;
}
#define PWM "/sys/class/pwm/pwmchip0"
static const unsigned backlight_period_ns = 50000u;

static int pwm_write_ns(const char *attribute, unsigned value) {
    char text[24];
    snprintf(text, sizeof(text), "%u", value);
    return write_value(attribute, text);
}

/* The controller still owns the user's preference, including during
 * a preview. Never save a battery cap in the legacy settings file. */
static int battery_v2, pwm_applied=-1;
static unsigned pwm_requested;
static int pwm_duty(unsigned percent) {
    if (battery_v2) {
        unsigned cap=(unsigned)dsc_energy_read(DSC_ENERGY_FILE,(uint64_t)millis());
        unsigned actual=percent>cap?cap:percent;
        if (pwm_applied!=(int)actual &&
            pwm_write_ns(PWM "/pwm7/duty_cycle",backlight_period_ns*actual/100u)) return -1;
        pwm_applied=(int)actual;
        pwm_requested=percent;
        return 0;
    }
    return pwm_write_ns(PWM "/pwm7/duty_cycle", backlight_period_ns * percent / 100u);
}

/* A boot handoff is only accepted after the first complete native frame
 * and with the exact descriptor opened by the verified display owner. */
static int boot_light(void){
    const char *raw=getenv("DSC_START_PWM_FD");if(!raw)return 0;
    char *end;long fd=strtol(raw,&end,10);
    int ok=*raw&&!*end&&fd>=3&&fd<65536;
    unsetenv("DSC_START_PWM_FD");
    struct stat saved,active;
    if(!ok||fstat((int)fd,&saved)||stat(PWM "/pwm7/duty_cycle",&active)||
       saved.st_dev!=active.st_dev||saved.st_ino!=active.st_ino||
       (fcntl((int)fd,F_GETFL)&O_ACCMODE)!=O_WRONLY)return 0;
    close((int)fd);pwm_owned=1;
    return 1;
}
static int pwm_start(void) {
    battery_v2=access("/etc/dsc-storage/battery-v2",F_OK)==0;
    if(boot_light()){
        if(pwm_duty(brightness))return -1;
        FILE *log=fopen("/tmp/t113-boot.log","a");
        if(log){fprintf(log,"%lld first-frame receiver\n",millis());fclose(log);}
        return 0;
    }
    if (access(PWM "/pwm7", F_OK) == 0) {
        fprintf(stderr, "PWM7 already owned\n");
        return -1;
    }
    if (write_value(PWM "/export", "7")) return -1;
    pwm_owned = 1;
    for (int i = 0; i < 50 && access(PWM "/pwm7/period", F_OK); ++i) usleep(10000);
    if (pwm_write_ns(PWM "/pwm7/period", backlight_period_ns)) {
        /* A previous owner's duty can exceed the new, shorter period. */
        if (pwm_duty(0) || pwm_write_ns(PWM "/pwm7/period", backlight_period_ns)) return -1;
    }
    if (write_value(PWM "/pwm7/polarity", "normal") || pwm_duty(brightness)) return -1;
    return write_value(PWM "/pwm7/enable", "1");
}

static void pwm_level(unsigned percent) {
    if (pwm_owned) pwm_duty(percent);
}
static void load_settings(void){
    char p[512];snprintf(p,sizeof(p),"%s/settings",state_dir);FILE *f=fopen(p,"r");if(!f)return;
    unsigned m,b,i;if(fscanf(f,"%u %u %u",&m,&b,&i)==3&&m<=1&&b>=BRIGHT_MIN&&b<=BRIGHT_MAX&&i<=1){mode=m;brightness=b;invert=i;}
    unsigned p0,c,h,a;
    if(fscanf(f,"%u %u %u %u",&p0,&c,&h,&a)==4&&p0<=PROFILE_ORIGINAL&&c<3&&h<3&&a<3){profile=p0;cap_index=c;hud=h;alpha_index=a;}
    fclose(f);
}
static int save_settings(void){
    char path[512],temp[520];snprintf(path,sizeof(path),"%s/settings",state_dir);snprintf(temp,sizeof(temp),"%s.new",path);
    FILE *f=fopen(temp,"w");if(!f)return -1;
    int ok=fprintf(f,"%u %u %u %u %u %u %u\n",mode,brightness,invert,profile,cap_index,hud,alpha_index)>0 && !fflush(f) && !fsync(fileno(f));int closed=fclose(f);
    if(!ok||closed||rename(temp,path))return -1;
    int dir=open(state_dir,O_RDONLY|O_DIRECTORY);if(dir>=0){fsync(dir);close(dir);}return 0;
}
enum action {LEFT, RIGHT, CLICK, BACK, POWER_HOLD, OPEN_MENU};
static unsigned standby_requested;
static void touch_reset_locked(void);
static int set_option(unsigned item,unsigned value){
    unsigned *value_ptr;
    switch(item){case 2:value_ptr=&brightness;break;case 3:value_ptr=&invert;break;
        case 4:value_ptr=&profile;break;case 5:value_ptr=&cap_index;break;case 6:value_ptr=&hud;break;
        case 7:value_ptr=&alpha_index;break;default:return -1;}
    unsigned old=*value_ptr;if(old==value)return 0;
    *value_ptr=value;
    if(save_settings()){*value_ptr=old;if(item==2)pwm_level(old);return -1;}
    if((item==4||item==5)&&client_fd>=0)shutdown(client_fd,SHUT_RDWR);
    if(item==6&&!hud)monitor_hide();
    return 0;
}
static int wheel_pipe[2];
static void wheel_enqueue(enum action action){uint8_t v=(uint8_t)action;if(write(wheel_pipe[1],&v,1)!=1)perror("wheel queue");}
static void action_do(enum action a,int physical){
    pthread_mutex_lock(&mx);
    if(a==OPEN_MENU&&(page||exit_requested||!connected||!have_frame)){pthread_mutex_unlock(&mx);return;}
    touch_reset_locked();
    if(physical&&a==POWER_HOLD){
        standby_requested=1;
        pthread_mutex_unlock(&mx);return;
    }
    if(physical){
        if(a==CLICK)physical_clicks++;else if(a==BACK)physical_backs++;else physical_steps++;
        printf("wheel %s\n",a==LEFT?"left":a==RIGHT?"right":a==CLICK?"click":"back");
    }
    int changed=0;
    /* Keep the request latched until the manager takes ownership of the display.
     * A disconnected video sender must not prevent returning to local cards. */
    if(exit_requested){
        if(a!=BACK){pthread_mutex_unlock(&mx);return;}
        exit_requested=0;
    }
    if(a==LEFT||a==RIGHT){
        int inc=a==RIGHT?1:-1;if(invert)inc=-inc;
        if(page==1)focus=(focus+MENU_ITEMS+inc)%MENU_ITEMS;
        else if(page==2){int b=(int)edit+inc*BRIGHT_STEP;edit=b<BRIGHT_MIN?BRIGHT_MIN:b>BRIGHT_MAX?BRIGHT_MAX:b;pwm_level(edit);}
        else if(page==3)edit=!edit;
        else if(page>=4&&page<=7){
            unsigned n=choice_count(page);
            edit=choice_value(page,(choice_index(page,edit)+n+inc)%n);
        }
        else{pthread_mutex_unlock(&mx);return;}
    }else if(a==BACK){
        if(page>=2){if(page==2)pwm_level(brightness);page=1;}else if(page==1)page=0;
        else{page=1;focus=mode;}
    }else if(page==0){page=1;focus=mode;}
    else if(page==1){
        if(focus<=1){
            if(mode!=focus){mode=focus;connected=have_frame=0;if(client_fd>=0)shutdown(client_fd,SHUT_RDWR);changed=1;}
            page=0;
        }else if(focus<=7){page=focus;edit=option_value(page);}
        else if(focus==MENU_EXIT)exit_requested=1;
        else page=0;
    }else{if(set_option(page,edit))perror("save option");page=1;}
    touch_route_locked();
    if(changed&&save_settings())perror("save settings");draw_ui();pthread_mutex_unlock(&mx);
}
static int input_open(void){
    int chip=open("/dev/gpiochip0",O_RDONLY|O_CLOEXEC);if(chip<0)return -1;
    struct gpiohandle_request q={0};q.lines=3;q.flags=GPIOHANDLE_REQUEST_INPUT;
    q.lineoffsets[0]=138;q.lineoffsets[1]=130;q.lineoffsets[2]=139;strcpy(q.consumer_label,"t113-side-wheel");
    int rc=ioctl(chip,GPIO_GET_LINEHANDLE_IOCTL,&q);close(chip);return rc?-1:q.fd;
}
static void *input_thread(void *unused){
    (void)unused;
    static const int step[16]={0,-1,1,0,1,0,0,-1,-1,0,0,1,0,1,-1,0};
    int prev=-1,sum=0;WheelSwitch key={0};
    while(!stopping){struct gpiohandle_data v={0};if(ioctl(lines_fd,GPIOHANDLE_GET_LINE_VALUES_IOCTL,&v)<0){perror("GPIO input");break;}
        long long now=millis();int ab=(v.values[0]<<1)|v.values[1],button=v.values[2];
        if(prev>=0 && ab!=prev){
            __atomic_fetch_add(&raw_edges,1,__ATOMIC_RELAXED);
            if((ab^prev)==3)__atomic_fetch_add(&invalid_steps,1,__ATOMIC_RELAXED);
            if((ab^prev)==3)sum=0;else sum+=step[(prev<<2)|ab];
            if(sum>=4||sum<=-4){wheel_enqueue(sum>0?RIGHT:LEFT);sum=0;}
        }
        prev=ab;
        switch(wheel_sample(&key,button,now)){
        case WHEEL_CLICK:wheel_enqueue(CLICK);break;
        case WHEEL_BACK:wheel_enqueue(BACK);break;
        case WHEEL_STANDBY:wheel_enqueue(POWER_HOLD);break;
        }
        usleep(1000);
    }return NULL;
}
static int init_fb(void){
    struct fb_var_screeninfo v;struct fb_fix_screeninfo f;
    fb_fd=open("/dev/fb0",O_RDWR|O_CLOEXEC);
    if(fb_fd<0||ioctl(fb_fd,FBIOGET_VSCREENINFO,&v)||ioctl(fb_fd,FBIOGET_FSCREENINFO,&f))return -1;
    if(v.xres!=W||v.yres!=H||v.bits_per_pixel!=16||v.red.offset!=11||v.red.length!=5||v.green.offset!=5||v.green.length!=6||v.blue.offset!=0||v.blue.length!=5)return -1;
    stride=f.line_length;fbbytes=f.smem_len;offset=(size_t)v.yoffset*stride+v.xoffset*2;
    if(stride<W*2||offset+(H-1)*stride+W*2>fbbytes)return -1;
    if(native_scanout_init(fb_fd,&v,&f)<0){fprintf(stderr,"fb0 scanout initialization failed stage=%d\n",native_scanout_error());return -1;}
    fbvar=v;
    double_buffer=v.yres_virtual>=2*H && (v.yoffset==0||v.yoffset==H) && (size_t)(2*H-1)*stride+v.xoffset*2+W*2<=fbbytes;
    front=double_buffer&&v.yoffset==H;
    framebase=mmap(NULL,fbbytes,PROT_READ|PROT_WRITE,MAP_SHARED,fb_fd,0);return framebase==MAP_FAILED?-1:0;
}
static void clean(void){
    monitor_close();native_scanout_close();
    if(pwm_owned){write_value(PWM "/pwm7/duty_cycle","0");write_value(PWM "/pwm7/enable","0");write_value(PWM "/unexport","7");}
    if(ctl_fd>=0){close(ctl_fd);unlink(ctl_path);}
}
static void stop_signal(int sig){(void)sig;stopping=1;}
static void select_input(unsigned next){
    pthread_mutex_lock(&mx);
    touch_reset_locked();
    if(page==2)pwm_level(brightness);
    if(mode!=next){
        mode=next;connected=have_frame=0;if(client_fd>=0)shutdown(client_fd,SHUT_RDWR);
        if(save_settings())perror("save settings");
    }
    page=0;focus=mode;touch_route_locked();draw_ui();pthread_mutex_unlock(&mx);
}
static int make_control(void){
    struct sockaddr_un a={.sun_family=AF_UNIX};strncpy(a.sun_path,ctl_path,sizeof(a.sun_path)-1);
    int f=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC,0);if(f<0)return -1;unlink(ctl_path);
    if(bind(f,(struct sockaddr*)&a,sizeof(a))||chmod(ctl_path,0600)){close(f);return -1;}return f;
}
static int ctl_client(const char *cmd){
    struct sockaddr_un a={.sun_family=AF_UNIX},b={.sun_family=AF_UNIX};
    snprintf(a.sun_path,sizeof(a.sun_path),"/tmp/t113-side-client-%ld",(long)getpid());strcpy(b.sun_path,ctl_path);
    int f=socket(AF_UNIX,SOCK_DGRAM,0);if(f<0)return 1;
    if(bind(f,(struct sockaddr*)&a,sizeof(a))<0){close(f);return 1;}
    struct timeval tv={4,0};setsockopt(f,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));
    char out[1400];ssize_t n=-1;if(sendto(f,cmd,strlen(cmd),0,(struct sockaddr*)&b,sizeof(b))>=0)n=recv(f,out,sizeof(out)-1,0);
    if(n>0){out[n]=0;puts(out);}close(f);unlink(a.sun_path);return n>0&&strncmp(out,"ERR",3)?0:1;
}
static const char *knobs[]={"profile-quality","profile-balanced","profile-fast","cap-30","cap-45","cap-60","hud-off","hud-compact","hud-detail","alpha-30","alpha-60","alpha-85","profile-original"};
static int control_option(unsigned k){
    if(k>=sizeof(knobs)/sizeof(knobs[0]))return -1;
    /* Append CTL2 id 19, preserving all existing profile/cap/HUD codes. */
    unsigned item=k==12?4:4+k/3;
    pthread_mutex_lock(&mx);int rc=set_option(item,k==12?PROFILE_ORIGINAL:k%3);
    if(page==item)edit=option_value(item);
    if(page)draw_ui();
    pthread_mutex_unlock(&mx);return rc;
}
#include "touch.inc"
static void serve_control(void){
    char command[96],result[1400]="OK";struct sockaddr_un from;socklen_t l=sizeof(from);
    ssize_t n=recvfrom(ctl_fd,command,sizeof(command)-1,0,(struct sockaddr*)&from,&l);if(n<=0)return;command[n]=0;
    unsigned phase,x,y;char extra;
    if(sscanf(command,"touch %u %u %u %c",&phase,&x,&y,&extra)==3){
        if(phase<1||phase>6||x>65535||y>65535)strcpy(result,"ERR touch");
        else {
            size_t offset=strlen(command)+1;
            size_t bytes=offset<(size_t)n?(size_t)n-offset:0;
            touch_event(phase,x,y,bytes?(const uint8_t *)command+offset:NULL,bytes);
        }
        /* Input ACKs do not require a scanout check or a decoder fence. */
        sendto(ctl_fd,result,strlen(result),MSG_DONTWAIT,(struct sockaddr*)&from,l);return;
    }
    else if(sscanf(command,"brightness %u %c",&x,&extra)==1){
        pthread_mutex_lock(&mx);
        if(x<BRIGHT_MIN||x>BRIGHT_MAX||!pwm_owned)strcpy(result,"ERR level");
        else if(page==2&&edit!=brightness)strcpy(result,"ERR editing");
        else if(pwm_duty(x))strcpy(result,"ERR backlight");
        else {
            /* The controller persists remote changes. A slider adjustment must
             * not restart video, rewrite the receiver config or tear down input. */
            brightness=x;
            if(page==2)edit=x;
            if(page==1||page==2)draw_ui();
            snprintf(result,sizeof(result),"brightness=%u",brightness);
        }
        pthread_mutex_unlock(&mx);
        sendto(ctl_fd,result,strlen(result),MSG_DONTWAIT,(struct sockaddr*)&from,l);return;
    }
    else if(sscanf(command,"orientation %u %c",&x,&extra)==1&&(x==0||x==90||x==180||x==270)){
        pthread_mutex_lock(&mx);
        if(x!=orientation){touch_reset_locked();orientation=x;touch_route_locked();video_orientation(x);monitor_orientation(x);
            cached_menu.valid=buffer_menu[0].valid=buffer_menu[1].valid=0;
            if(profile==PROFILE_ORIGINAL&&client_fd>=0){
                /* Re-negotiate pre-rotation or portrait fallback; no native G2D pool. */
                shutdown(client_fd,SHUT_RDWR);
            }else draw_ui();}
        pthread_mutex_unlock(&mx);
    }
    else if(!strcmp(command,"click"))action_do(CLICK,0);else if(!strcmp(command,"back"))action_do(BACK,0);
    else if(!strcmp(command,"left"))action_do(LEFT,0);else if(!strcmp(command,"right"))action_do(RIGHT,0);
    else if(!strcmp(command,"usb"))select_input(0);else if(!strcmp(command,"wifi"))select_input(1);
    else if(!strcmp(command,"stop"))stopping=1;
    else if(!strcmp(command,"cadence")){
        pthread_mutex_lock(&mx);video_cadence(result,sizeof(result));
        snprintf(result+strlen(result),sizeof(result)-strlen(result)," usb_lanes=%u bulk=%u avc_ahead=%u",usb_lanes,usb_bulk,converted_ahead);pthread_mutex_unlock(&mx);
        sendto(ctl_fd,result,strlen(result),MSG_DONTWAIT,(struct sockaddr*)&from,l);return;
    }
    else if(!strcmp(command,"status")||!strcmp(command,"crc")){
        pthread_mutex_lock(&mx);uint32_t crc=0;
        if(!strcmp(command,"crc")){
            if(video_visible())crc=video_crc();
            else crc=desktop_crc();
        }
        snprintf(result,sizeof(result),"mode=%s page=%u focus=%u brightness=%u invert=%u edit=%u connected=%u visible=%u frames=%u keys=%u sessions=%u edges=%u invalid=%u steps=%u clicks=%u holds=%u exit_requested=%u standby_requested=%u crc=%08x",mode?"wifi":"usb",page,focus,brightness,invert,edit,connected,have_frame,frames,keyframes,connections,__atomic_load_n(&raw_edges,__ATOMIC_RELAXED),__atomic_load_n(&invalid_steps,__ATOMIC_RELAXED),physical_steps,physical_clicks,physical_backs,exit_requested,standby_requested,crc);
        size_t used=strlen(result);
        snprintf(result+used,sizeof(result)-used," double=%d front=%d flips=%u partial=%u scrolls=%u ve=%u overlay=%d verrors=%u crc_surface=%s",double_buffer,front,flips,partial_menus,scroll_frames,video_frames,video_visible(),video_faults,video_visible()?"decoded_yuv420":showing888?"native_rgb888":"native_rgb565");
        used=strlen(result);
        snprintf(result+used,sizeof(result)-used," shared_brightness=1 profile=%u cap=%u hud=%u transparency=%u hud_visible=%d hud_error=%d hud_updates=%u fps10=%u p95=%u",profile,rate_caps[cap_index],hud,transparency[alpha_index],monitor_visible(),monitor_error(),monitor_updates(),monitor_fps10(),monitor_p95());
        used=strlen(result);
        native_scanout_validate();
        snprintf(result+used,sizeof(result)-used," fb_valid=%d fb_error=%d fb_failures=%u fb_restores=%u ui_error=%d fb_visible=%d menu_buffer_bytes=%u",native_scanout_valid(),native_scanout_error(),native_scanout_failures(),native_scanout_restores(),ui_error,native_scanout_visible(),canvas?NPIX*2:0);
        used=strlen(result);
        snprintf(result+used,sizeof(result)-used," refine_rows=%u refine_chunks=%u refine_commits=%u refine_cancels=%u stream_version=%u desktop_bpp=%d",refine_rows,refine_chunks,refine_commits,refine_cancels,usb_version,rgb888?24:16);
        used=strlen(result);unsigned scan[3];video_scanout_stats(scan);
        snprintf(result+used,sizeof(result)-used," vdirect=%u vmapped=%u vfallback=%u",scan[0],scan[1],scan[2]);
        used=strlen(result);unsigned vp[11];video_get_profile(vp);
        snprintf(result+used,sizeof(result)-used," vdec_us=%u/%u vret_us=%u/%u vshow_us=%u/%u",vp[0],vp[1],vp[2],vp[3],vp[4],vp[5]);
        used=strlen(result);
        pthread_mutex_lock(&touch_mx);
        snprintf(result+used,sizeof(result)-used," vwidth=%u vheight=%u touch=%u touch_sent=%u touch_client=%u touch_down=%u orientation=%u vrot=%d touch_mt=%u",video_width(),video_height(),touch_events,touch_sent,touch_subscribed,touch_remote_down,orientation,video_rotation_backend(),(unsigned)(touch_multi&&touch_route>=0));
        pthread_mutex_unlock(&touch_mx);
        used=strlen(result);
        snprintf(result+used,sizeof(result)-used," vengine_us=%u vpush_us=%u vrequest_us=%u vsleep_us=%u vloops100=%u",vp[6],vp[7],vp[8],vp[9],vp[10]);
        used=strlen(result);
        snprintf(result+used,sizeof(result)-used," ahead=%u/%u apct=%u",ahead_full,ahead_frames,video_bytes?(unsigned)(100*ahead_bytes/video_bytes):0);
        used=strlen(result);
        snprintf(result+used,sizeof(result)-used," native_kb=%u native_rechecks=%u native_fallback=%s",native_kb,native_rechecks,native_fallback);
        used=strlen(result);cursor_status(result+used,sizeof(result)-used);
        pthread_mutex_unlock(&mx);
    }else{unsigned k=0;while(k<sizeof(knobs)/sizeof(knobs[0])&&strcmp(command,knobs[k]))k++;
        if(control_option(k))strcpy(result,"ERR setting");}
    pthread_mutex_lock(&mx);
    if(strcmp(command,"status")&&strcmp(command,"crc")&&(!native_scanout_valid()||ui_error))snprintf(result,sizeof(result),"ERR framebuffer stage=%d ui=%d",native_scanout_error(),ui_error);
    pthread_mutex_unlock(&mx);
    sendto(ctl_fd,result,strlen(result),MSG_DONTWAIT,(struct sockaddr*)&from,l);
}
#include "cursor_peer.inc"
/* A paired computer can operate the menu even when the selected cable is absent. */
static void *remote_control(void *arg){
    SSL_CTX *ctx=arg;int sock=-1;struct touch_peer input={0};
    struct cursor_peer pointer={0};
    while(!stopping){
        if(sock<0){sock=make_listener(-1,CONTROL_PORT);if(sock<0){usleep(250000);continue;}}
        struct pollfd p={sock,POLLIN,0};if(poll(&p,1,250)<=0)continue;
        int fd=accept4(sock,NULL,NULL,SOCK_CLOEXEC);if(fd<0)continue;
        struct timeval tv={2,0};setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));
        SSL *s=paired_accept(ctx,fd);
        if(s){
            unsigned char q[5],answer[13]={'S','C','O','K'};
            if(ssl_read_all(s,q,sizeof(q))){
              if(!memcmp(q,"CUR1",4)&&!q[4]){
                if(cursor_accept(&pointer,s,fd)){s=NULL;fd=-1;}
              }else if((!memcmp(q,"TCH1",4)||!memcmp(q,"TCH2",4))&&!q[4]){
                if(touch_accept(&input,s,fd,q[3]=='2')){s=NULL;fd=-1;}
              }else if((!memcmp(q,"CTL1",4)&&q[4]<=6)||(!memcmp(q,"CTL2",4)&&q[4]<=19)){
                if(q[4]<4)action_do((enum action)q[4],0);
                else if(q[4]<6)select_input(q[4]-4);
                int ok=q[4]<=6||control_option(q[4]-7)==0;
                if(ok){
                    pthread_mutex_lock(&mx);answer[4]=mode;answer[5]=page;answer[6]=focus;answer[7]=brightness;
                    answer[8]=profile;answer[9]=rate_caps[cap_index];answer[10]=hud;answer[11]=transparency[alpha_index];answer[12]=invert;
                    pthread_mutex_unlock(&mx);ssl_write_all(s,answer,q[3]=='2'?sizeof(answer):8);
                }
              }
            }
            if(s)SSL_free(s);
        }
        if(fd>=0)close(fd);
    }
    touch_stop(&input);
    cursor_stop(&pointer);
    if(sock>=0)close(sock);return NULL;
}
int main(int argc,char **argv){
    if(argc==3&&!strcmp(argv[1],"ctl"))return ctl_client(argv[2]);
    if(argc!=2){fprintf(stderr,"Usage: %s STATE_DIR | ctl status\n",argv[0]);return 2;}
    state_dir=argv[1];umask(0077);setvbuf(stdout,NULL,_IOLBF,0);
    int lock=open("/tmp/t113-side-screen.lock",O_CREAT|O_RDWR,0600);
    int display_lock=open("/tmp/lv-native-display.lock",O_CREAT|O_RDWR,0600);
    if(lock<0||display_lock<0||flock(lock,LOCK_EX|LOCK_NB)||flock(display_lock,LOCK_EX|LOCK_NB)){fprintf(stderr,"display in use\n");return 3;}
    signal(SIGPIPE,SIG_IGN);signal(SIGTERM,stop_signal);signal(SIGINT,stop_signal);atexit(clean);
    load_settings();
    /* Only a standalone launch uses the receiver's legacy saved level. */
    const char *level=getenv("DSC_NORMAL_BRIGHTNESS");
    if(level){
        char *end=NULL;long v=strtol(level,&end,10);
        if(*level&&!*end&&v>=BRIGHT_MIN&&v<=BRIGHT_MAX)brightness=(unsigned)v;
        unsetenv("DSC_NORMAL_BRIGHTNESS");
    }
    if(init_fb()){fprintf(stderr,"native framebuffer required\n");return 4;}
    lines_fd=input_open();if(lines_fd<0){perror("wheel GPIO");return 5;}
    shadow=calloc(NPIX,2);uLongf size=(size_t)FONT_COUNT*FONT_W*FONT_H;glyphs=malloc(size);
    if(!shadow||!glyphs||uncompress(glyphs,&size,font_zip,sizeof(font_zip))!=Z_OK)return 6;
    SSL_CTX *ctx=transport_init();if(!ctx){ERR_print_errors_fp(stderr);return 7;}
    listener[0]=make_listener(0,USB_PORT);listener[1]=make_listener(1,WIFI_PORT);ctl_fd=make_control();
    if(listener[0]<0||ctl_fd<0||touch_init()||pipe2(wheel_pipe,O_NONBLOCK|O_CLOEXEC)){perror("listeners");return 8;}
    draw_ui();if(ui_error||!native_scanout_valid()){fprintf(stderr,"Initial native scanout invalid\n");return 9;}if(pwm_start()){perror("backlight");return 9;}
    pthread_t input,network,controls;
    if(pthread_create(&input,NULL,input_thread,NULL)||pthread_create(&network,NULL,network_thread,ctx)||pthread_create(&controls,NULL,remote_control,ctx))return 10;
    printf("READY 2048x1536 GPIO PE10/PE2/PE11 USB %d WIFI %d\n",USB_PORT,WIFI_PORT);
    long long next=millis()+5000, check_power=0;
    while(!stopping){
        struct pollfd p[2]={{ctl_fd,POLLIN,0},{wheel_pipe[0],POLLIN,0}};
        if(poll(p,2,battery_v2?120:250)>0){
            if(p[1].revents&POLLIN){uint8_t ev;while(read(wheel_pipe[0],&ev,1)==1)action_do((enum action)ev,1);}
            if(p[0].revents&POLLIN)serve_control();
        }
        /* Don't strand incoming coordinates behind a VE frame. */
        if(!pthread_mutex_trylock(&mx)){
            if (battery_v2 && pwm_owned && millis()>=check_power) {
                pwm_duty(pwm_requested);
                check_power=millis()+100;
            }
            monitor_tick(hud,transparency[alpha_index],mode,
                !video_visible()?MONITOR_RGB:(usb_version==13?MONITOR_HEVC:MONITOR_AVC),
                !page&&connected&&have_frame);
            if(millis()>=next){if(!page&&!connected&&mode)draw_ui();next=millis()+5000;}
            pthread_mutex_unlock(&mx);
        }
    }
    pthread_mutex_lock(&mx);if(client_fd>=0)shutdown(client_fd,SHUT_RDWR);pthread_mutex_unlock(&mx);
    pthread_join(network,NULL);pthread_join(input,NULL);pthread_join(controls,NULL);close(lines_fd);close(listener[0]);if(listener[1]>=0)close(listener[1]);
    SSL_CTX_free(ctx);munmap(framebase,fbbytes);close(fb_fd);free(shadow);free(canvas);free(glyphs);return 0;
}

