/* Launched by start-panel.sh only after the LT8911 link has been verified.
 * Parent execs into the desk; no polling for process names on the happy path. */
#include "boot_mark.h"
#include "boot_protocol.h"
#include "native_scanout.h"
#include <stdbool.h>
typedef uint32_t u32;
typedef int32_t s32;
#include "sunxi_display2.h"
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/stat.h>
#include "lcd_watch.h"
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define PWM "/sys/class/pwm/pwmchip0/"
#include "boot_inherit.h"
#ifdef DSC_LEGACY_RGB565_SPLASH
#include "legacy_rgb565.h"
#endif
enum { WIDTH=2048, HEIGHT=1536, MAX_WAIT_MS=20000 };
static volatile sig_atomic_t request,transfer;
static void finish(int sig){if(sig==SIGUSR2)transfer=1;else request=sig;}
static uint64_t millis(void){
    struct timespec ts;clock_gettime(CLOCK_MONOTONIC,&ts);
    return (uint64_t)ts.tv_sec*1000+ts.tv_nsec/1000000;
}
static int number(const char *path,int value){
    char s[24];int n=snprintf(s,sizeof(s),"%d",value);
    int fd=open(path,O_WRONLY|O_CLOEXEC);if(fd<0)return 0;
    ssize_t count=write(fd,s,n);close(fd);return count==n;
}
/* Tina's pwm-sunxi get_state reads polarity only. The first period write
 * can program a zero duty. Open all three attributes and format both
 * values first so the two config writes run back-to-back. */
static int inherit_lamp(void){
    if(!exact_value(PWM "pwm7/polarity","normal\n",7))return 0;
    char period[24],duty[24];
    int n=snprintf(period,sizeof(period),"%d",DSC_PWM_PERIOD_NS);
    int m=snprintf(duty,sizeof(duty),"%d",DSC_PWM_PERIOD_NS*DSC_BOOT_BRIGHTNESS/100);
    int p=open(PWM "pwm7/period",O_WRONLY|O_CLOEXEC);
    int d=open(PWM "pwm7/duty_cycle",O_WRONLY|O_CLOEXEC);
    int e=open(PWM "pwm7/enable",O_WRONLY|O_CLOEXEC);
    int ok=p>=0&&d>=0&&e>=0&&!request&&write(p,period,n)==n&&
           write(d,duty,m)==m&&write(e,"1",1)==1;
    if(p>=0)close(p);
    if(d>=0)close(d);
    if(e>=0)close(e);
    return ok;
}
static int lamp_init(int warm){
    /* Never adopt a previously exported PWM. Only the exporter may clean up. */
    if(!number(PWM "export",7))return 0;
    for(int i=0;i<30&&access(PWM "pwm7/period",F_OK)&&!request;i++)usleep(5000);
    if(request)return -1;
    if(warm&&inherit_lamp())return 1;
    if(request)return -1;
    if(!number(PWM "pwm7/period",DSC_PWM_PERIOD_NS)&&
       (!number(PWM "pwm7/duty_cycle",0)||!number(PWM "pwm7/period",DSC_PWM_PERIOD_NS)))return -1;
    int fd=open(PWM "pwm7/polarity",O_WRONLY|O_CLOEXEC);if(fd<0)return -1;
    ssize_t n=write(fd,"normal",6);close(fd);
    if(n!=6||!number(PWM "pwm7/duty_cycle",DSC_PWM_PERIOD_NS*DSC_BOOT_BRIGHTNESS/100)||
       !number(PWM "pwm7/enable",1))return -1;
    return 1;
}
static void paint(uint8_t *screen,size_t stride,unsigned ms){
    draw_mark(ms);
    uint8_t *row=screen+((HEIGHT-MARK_H)/2)*stride+(WIDTH-MARK_W);
    for(int y=0;y<MARK_H;y++,row+=stride)memcpy(row,tile[y],sizeof(tile[y]));
    __sync_synchronize();
}
static int valid(const struct fb_var_screeninfo *v,const struct fb_fix_screeninfo *f){
    return v->xres==WIDTH&&v->yres==HEIGHT&&v->bits_per_pixel==16&&
        v->red.offset==11&&v->red.length==5&&v->green.offset==5&&v->green.length==6&&
        v->blue.offset==0&&v->blue.length==5&&v->xoffset==0&&
        (v->yoffset==0||v->yoffset==HEIGHT)&&v->yres_virtual>=v->yoffset+HEIGHT&&
        f->line_length==WIDTH*2&&f->smem_len>=f->line_length*(v->yoffset+HEIGHT);
}
/* A terminated GT928/IMU read may leave a slave driving SDA across a warm
 * reboot. This entry point is used only by the panel worker after an SDA-low
 * failure. All outputs are open-drain. Never clock a busy or stuck-low SCL. */
static int clear_panel_bus(void){
    static const char model[]="T113-S3 custom board, UART3 SPI NAND bring-up";
    if(!exact_value("/proc/device-tree/model",model,sizeof(model))||
       !exact_value("/proc/device-tree/soc@3000000/twi@2502800/status","disabled",9))return 0;
    int lock=open("/tmp/lv-native-display.lock",O_CREAT|O_RDWR|O_CLOEXEC,0600);
    if(lock<0)return 0;
    int fd=-1,ok=0;
    struct gpiochip_info chip={0};GoodixBus bus;
    if(flock(lock,LOCK_EX|LOCK_NB))goto done;
    fd=open("/dev/gpiochip0",O_RDONLY|O_CLOEXEC);
    if(fd<0||ioctl(fd,GPIO_GET_CHIPINFO_IOCTL,&chip)<0||strcmp(chip.label,"2000000.pinctrl")||
       chip.lines<=GOODIX_SDA||!panel_bus_open(fd,&bus,"dsc-panel-clear"))goto done;
    if(!clock_high(&bus))goto release;
    int data=bus_level(&bus,1);
    if(data!=0){ok=data==1;goto release;}
    usleep(1000);
    if(bus_level(&bus,0)!=1||bus_level(&bus,1)!=0)goto release;
    for(int i=1;i<=9;i++){
        if(!bus_line(&bus,0,0))break;
        bit_delay();
        if(!clock_high(&bus))break;
        bit_delay();data=bus_level(&bus,1);
        if(data<0)break;
        if(data){
            if(!bus_line(&bus,0,0))break;
            bit_delay();
            ok=bus_stop(&bus)&&bus_level(&bus,0)==1&&bus_level(&bus,1)==1;
            if(ok)printf("DSC panel bus released after %d clocks\n",i);
            break;
        }
    }
release:
    bus_close(&bus);
done:
    if(fd>=0)close(fd);
    close(lock);return ok;
}
static int panel_counters(LcdSample *sample){
    FILE *f=fopen("/sys/class/disp/disp/attr/sys","r");
    if(!f)return 0;
    char line[512];int mgr=0,ok=0;
    while(fgets(line,sizeof(line),f)){
        if(strstr(line,"mgr0: 2048x1536 ")&&strstr(line," unblank "))mgr=1;
        if(mgr&&strstr(line,"lcd output")&&strstr(line,"2048x1536")){
            if(fgets(line,sizeof(line),f))
                ok=sscanf(line," err:%u skip:%*u irq:%llu",&sample->err,&sample->irq)==2;
            break;
        }
    }
    fclose(f);return ok;
}
/* The startup path is for a zero-IRQ handoff only. During operation the
 * desktop passes its *locked* file description on stdin after parking the
 * renderer, releasing the shared I2C bus and unexporting the backlight. */
static int recover_dsi(LcdAction reason){
    int running=reason!=LCD_OK;
    static const char model[]="T113-S3 custom board, UART3 SPI NAND bring-up";
    static const char path[]="/tmp/lv-native-display.lock";
    if(!exact_value("/proc/device-tree/model",model,sizeof(model)))return 0;
    if(running){
        struct stat a,b;
        if(fstat(STDIN_FILENO,&a)||lstat(path,&b)||!S_ISREG(b.st_mode)||
           a.st_dev!=b.st_dev||a.st_ino!=b.st_ino)return 0;
    }
    int lock=running?dup(STDIN_FILENO):open(path,O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);
    if(lock<0)return 0;
    int fd=-1,ok=0;
    LcdSample first={0},last={0};
    unsigned long args[4]={0};
    if(flock(lock,LOCK_EX|LOCK_NB)||!panel_counters(&first)||(!running&&first.irq))goto done;
    fd=open("/dev/disp",O_RDWR|O_CLOEXEC);
    if(fd<0||ioctl(fd,DISP_GET_OUTPUT_TYPE,args)!=DISP_OUTPUT_TYPE_LCD||
       ioctl(fd,DISP_GET_SCN_WIDTH,args)!=WIDTH||ioctl(fd,DISP_GET_SCN_HEIGHT,args)!=HEIGHT)goto done;
    for(int n=0;n<(reason==LCD_STALLED?2:1);n++){
        usleep(running?620000:120000);
        if(!panel_counters(&last)||(running?!lcd_recheck(reason,first,last):last.irq!=0)||
           access(PWM "pwm7",F_OK)==0||errno!=ENOENT)goto done;
        first=last;
    }
    /* Finish reattaching the LCD even if the worker is stopped mid-switch. */
    sigset_t block,old;
    sigemptyset(&block);
    sigaddset(&block,SIGHUP);sigaddset(&block,SIGTERM);sigaddset(&block,SIGINT);
    if(sigprocmask(SIG_BLOCK,&block,&old))goto done;
    /* A switch to the already enabled LCD is a no-op in this BSP. */
    args[1]=DISP_OUTPUT_TYPE_NONE;
    int off=ioctl(fd,DISP_DEVICE_SWITCH,args);
    usleep(60000);
    args[1]=DISP_OUTPUT_TYPE_LCD;
    int on=ioctl(fd,DISP_DEVICE_SWITCH,args);
    sigprocmask(SIG_SETMASK,&old,NULL);
    for(int i=0;i<10;i++){
        usleep(50000);
        if(panel_counters(&last)&&last.irq>=3&&(!running||last.irq!=first.irq)){ok=on==0;break;}
    }
    if(running&&ok){
        usleep(250000);
#ifdef DSC_LEGACY_RGB565_SPLASH
        fprintf(stderr,"DSC reattach FRM: %s\n",legacy_rgb565()?"RGB565":"skipped");
#endif
        ok=panel_counters(&first);
        usleep(620000);
        /* A live reattached DSI still needs bridge training. Confirm quality
         * on the actual desktop after training, not only on the parked fb. */
        ok=ok&&panel_counters(&last)&&last.irq>=first.irq+30&&
           (reason==LCD_INTERMITTENT||last.err==first.err);
    }
    printf("DSC DSI restart: off=%d on=%d irq=%llu err=%u verified=%d\n",off,on,last.irq,last.err,ok);
done:
    if(fd>=0)close(fd);
    close(lock);return ok;
}
int main(int argc,char **argv){
    if(argc==2&&!strcmp(argv[1],"--recover-dsi"))return recover_dsi(LCD_OK)?0:9;
    if(argc==2&&!strcmp(argv[1],"--supports-output-recovery"))return 0;
    if(argc==2&&!strcmp(argv[1],"--recover-output"))return recover_dsi(LCD_STALLED)?0:9;
    if(argc==2&&!strcmp(argv[1],"--supports-intermittent-recovery"))return 0;
    if(argc==2&&!strcmp(argv[1],"--recover-intermittent"))return recover_dsi(LCD_INTERMITTENT)?0:9;
    if(argc==2&&!strcmp(argv[1],"--clear-panel-bus"))return clear_panel_bus()?0:9;
    if(argc==2&&!strcmp(argv[1],"--boot-protocol")){puts("DSC_SPLASH_V2");return 0;}
    if(argc==2&&!strcmp(argv[1],"--frames")){
        /* Offline render: no devices, state, or framebuffer reads. */
        prepare_mark();
        for(unsigned i=0;i<82;i++){
            draw_mark(i*20);
            if(fwrite(tile,1,sizeof(tile),stdout)!=sizeof(tile))return 1;
        }
        return 0;
    }
    if(argc==2&&!strcmp(argv[1],"--check-uboot"))return inherited_panel()?0:8;
    int warm=argc==2&&!strcmp(argv[1],"--inherit");
    if(argc!=2||(!warm&&strcmp(argv[1],"--panel-ready")))return 2;
    pid_t parent=getppid();if(parent<=1)return 3;
    signal(SIGUSR2,finish);signal(SIGUSR1,finish);signal(SIGTERM,finish);signal(SIGINT,finish);signal(SIGHUP,finish);
    int lock=open("/tmp/lv-native-display.lock",O_CREAT|O_RDWR|O_CLOEXEC,0600);
    if(lock<0||flock(lock,LOCK_EX|LOCK_NB)||!access(PWM "pwm7",F_OK))return 4;
    int fd=open("/dev/fb0",O_RDWR|O_CLOEXEC);
    struct fb_var_screeninfo v;struct fb_fix_screeninfo f;
    if(fd<0||ioctl(fd,FBIOGET_VSCREENINFO,&v)||ioctl(fd,FBIOGET_FSCREENINFO,&f)||!valid(&v,&f))return 5;
    uint8_t *mem=mmap(NULL,f.smem_len,PROT_WRITE|PROT_READ,MAP_SHARED,fd,0);
    if(mem==MAP_FAILED)return 6;
#ifdef DSC_LEGACY_RGB565_SPLASH
    fprintf(stderr,"DSC legacy panel FRM: %s\n",legacy_rgb565()?"RGB565":"skipped");
#endif
    /* Leave a live U-Boot frame untouched until the matching mark is complete. */
    if(warm){
        if(v.yres_virtual!=HEIGHT*2||f.smem_len<HEIGHT*2*f.line_length)return 5;
        v.yoffset=v.yoffset?0:HEIGHT;
    }
    uint8_t *screen=mem+v.yoffset*f.line_length;
    prepare_mark();
    if(warm){
        draw_mark(0);const uint8_t *front=mem+(HEIGHT-v.yoffset)*f.line_length;
        unsigned match=0;
        for(int y=0;y<MARK_H;y++)if(!memcmp(front+(668+y)*f.line_length+1792,tile[y],sizeof(tile[y])))match++;
        fprintf(stderr,"%llu uboot-frame matching-rows=%u/200\n",(unsigned long long)millis(),match);
    }
    uint16_t row[WIDTH];for(int i=0;i<WIDTH;i++)row[i]=BOOT_BG;
    for(int i=0;i<HEIGHT;i++)memcpy(screen+i*f.line_length,row,sizeof(row));
    paint(screen,f.line_length,0);
    /* The streaming service deliberately hides fb0. Restoring only its
     * pixels leaves a black panel on service restart. Use the same verified
     * V1 geometry and page as the receiver, before enabling the backlight. */
    if(native_scanout_init(fd,&v,&f)<0||!native_scanout_visible()){
        fprintf(stderr,"%llu splash-scanout-error %d\n",(unsigned long long)millis(),native_scanout_error());
        native_scanout_close();return 7;
    }
    native_scanout_close();
    fprintf(stderr,"%llu splash-scanout-ok page=%u\n",(unsigned long long)millis(),v.yoffset/HEIGHT);
    int lamp=lamp_init(warm);
    uint64_t start=millis(),last=start,next=start;unsigned frames=0,gap=0;
    int given=0;
    if(lamp==1){
        fprintf(stderr,"%llu splash-visible %u%%\n",(unsigned long long)start,DSC_BOOT_BRIGHTNESS);
        frames=1;
        while(!request&&getppid()==parent){
            uint64_t now=millis();if(now-start>=MAX_WAIT_MS)break;
            if(transfer&&!given){
                given=1;
                fprintf(stderr,"%llu splash-transfer\n",(unsigned long long)now);
                close(lock);lock=-1;
                /* With one page, wait for the acknowledgment without drawing. */
            }
            if(given&&v.yres_virtual<HEIGHT*2){usleep(8000);continue;}
            if(now>=next+25){
                if(given){
                    struct fb_var_screeninfo live;
                    if(ioctl(fd,FBIOGET_VSCREENINFO,&live)||live.yoffset!=v.yoffset)break;
                }
                if(now-last>gap)gap=(unsigned)(now-last);
                paint(screen,f.line_length,(unsigned)(now-start));frames++;last=now;
                next=start+((now-start)/25)*25;
            }
            now=millis();if(now<next+25)usleep((unsigned)(next+25-now)*1000);
        }
    }
    int give=lamp==1&&given&&request!=SIGTERM&&getppid()==parent;
    if(lamp&&!give){
        number(PWM "pwm7/duty_cycle",0);number(PWM "pwm7/enable",0);number(PWM "unexport",7);
    }
    fprintf(stderr,"%llu splash-%s frames=%u max-gap=%ums pwm=%d\n",
        (unsigned long long)millis(),give?"handoff":"exit",frames,gap,lamp);
    munmap(mem,f.smem_len);close(fd);if(lock>=0)close(lock);
    return give?DSC_BOOT_LIT:0;
}
