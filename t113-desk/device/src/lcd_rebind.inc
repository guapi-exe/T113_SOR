/* Shared by the boot helper and the G2D desktop's private recovery child.
 * This code never runs inside the multi-threaded rendering process. */
#include "panel_value.h"
#include "lcd_watch.h"
#include <stdbool.h>
#include <errno.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
typedef uint32_t u32;
typedef int32_t s32;
#include "sunxi_display2.h"
#ifdef DSC_LEGACY_RGB565_SPLASH
#include "legacy_rgb565.h"
#endif

static const char lcd_lock_path[]="/tmp/lv-native-display.lock";
static int lcd_panel_owner(int running){
    static const char model[]="T113-S3 custom board, UART3 SPI NAND bring-up";
    if(!exact_value("/proc/device-tree/model",model,sizeof(model)))return 0;
    if(!running)return 1;
    struct stat a,b;
    return !fstat(STDIN_FILENO,&a)&&!lstat(lcd_lock_path,&b)&&S_ISREG(b.st_mode)&&
        a.st_dev==b.st_dev&&a.st_ino==b.st_ino;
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
    if(!lcd_panel_owner(running))return 0;
    int lock=running?dup(STDIN_FILENO):open(lcd_lock_path,O_CREAT|O_RDWR|O_CLOEXEC|O_NOFOLLOW,0600);
    if(lock<0)return 0;
    int fd=-1,ok=0;
    LcdSample first={0},last={0};
    unsigned long args[4]={0};
    if(flock(lock,LOCK_EX|LOCK_NB)||!panel_counters(&first)||(!running&&first.irq))goto done;
    fd=open("/dev/disp",O_RDWR|O_CLOEXEC);
    if(fd<0||ioctl(fd,DISP_GET_OUTPUT_TYPE,args)!=DISP_OUTPUT_TYPE_LCD||
       ioctl(fd,DISP_GET_SCN_WIDTH,args)!=2048||ioctl(fd,DISP_GET_SCN_HEIGHT,args)!=1536)goto done;
    for(int n=0;n<(reason==LCD_STALLED?2:1);n++){
        usleep(running?620000:120000);
        if(!panel_counters(&last)||(running?!lcd_recheck(reason,first,last):last.irq!=0)||
           access("/sys/class/pwm/pwmchip0/pwm7",F_OK)==0||errno!=ENOENT)goto done;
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
