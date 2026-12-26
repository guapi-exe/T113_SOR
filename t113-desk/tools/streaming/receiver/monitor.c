#include "monitor.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include "vdecoder.h"
#include "memoryAdapter.h"
#include "sunxi_display2.h"

/* The T113 mixer orders channels by zorder, but overlapping layers
 * on the same UI channel by slot. The full-size transparent fill must
 * stay below the HUD and cursor or it masks their pixels. Slot 0 is fb0. */
enum { UI_BOUNDS_LAYER=1, UI_HUD_LAYER=2, UI_CURSOR_LAYER=3 };
enum { WIDTH=384, HEIGHT=168, HISTORY=128 };
static struct ScMemOpsS *mem;
static int dev=-1,active,slot,owned,error_code;
static uint32_t *buf[2],*pixels;
static uint64_t last_frame,last_sample,total_bytes,old_bytes,last_paint,old_cpu,old_idle;
static unsigned frame_count,old_count,gaps[HISTORY],head,used,fps10,p95,rate10,cpu,mhz,ram,total_ram,updates;
static unsigned last_detail,last_alpha;
static int last_wifi;
static enum monitor_source last_video;
struct appearance { unsigned detail,alpha,fps,p95,cpu,mhz,ram,total,rate,wifi,video,graph; };
static struct appearance painted;
static unsigned rotation;static uint32_t logical_hud[WIDTH*HEIGHT];
void monitor_orientation(unsigned deg){if(deg!=rotation){monitor_hide();last_paint=0;rotation=deg;}}
static uint64_t ms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000+t.tv_nsec/1000000;}
void monitor_frame(size_t bytes){
    uint64_t now=ms();
    if(last_frame&&now-last_frame<500){gaps[head]=(unsigned)(now-last_frame);head=(head+1)%HISTORY;if(used<HISTORY)used++;}
    else {head=used=0;}
    last_frame=now;frame_count++;total_bytes+=bytes;
}
static int cmp_uint(const void *a,const void *b){unsigned x=*(const unsigned *)a,y=*(const unsigned *)b;return (x>y)-(x<y);}
static void sample(uint64_t now,int details){
    uint64_t span=now-last_sample;
    if(last_sample&&span<900)return;
    if(last_sample){
        fps10=(unsigned)((uint64_t)(frame_count-old_count)*10000/span);
        rate10=(unsigned)((total_bytes-old_bytes)*80/(span*1000));
    }
    unsigned values[HISTORY],n=0;
    for(unsigned i=0;i<used&&n<60&&now-last_frame<600;i++)values[n++]=gaps[(head+HISTORY-i-1)%HISTORY];
    if(n){qsort(values,n,sizeof(*values),cmp_uint);p95=values[(n*95-1)/100];}else p95=0;
    last_sample=now;old_count=frame_count;old_bytes=total_bytes;
    if(!details)return;
    FILE *f=fopen("/proc/stat","r");
    if(f){unsigned long long u=0,nice=0,s=0,id=0,io=0,irq=0,soft=0,st=0;
        if(fscanf(f,"cpu %llu %llu %llu %llu %llu %llu %llu %llu",&u,&nice,&s,&id,&io,&irq,&soft,&st)>=4){
            uint64_t sum=u+nice+s+id+io+irq+soft+st,idle=id+io;
            if(old_cpu&&sum>old_cpu)cpu=(unsigned)(100*(sum-old_cpu-(idle-old_idle))/(sum-old_cpu));
            old_cpu=sum;old_idle=idle;
        }fclose(f);}
    f=fopen("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq","r");
    if(f){unsigned k;if(fscanf(f,"%u",&k)==1)mhz=k/1000;fclose(f);}
    f=fopen("/proc/meminfo","r");
    if(f){char line[96];unsigned total=0,available=0;
        while(fgets(line,sizeof(line),f)&&!available){
            if(sscanf(line,"MemTotal: %u",&total)==1)continue;
            (void)sscanf(line,"MemAvailable: %u",&available);
        }
        if(total&&available&&available<=total){total_ram=total/1024;ram=(total-available)/1024;}fclose(f);}
}
/* Five columns; least significant bit is the top pixel. */
static const unsigned char font[][5]={
 {62,81,73,69,62},{0,66,127,64,0},{66,97,81,73,70},{33,65,69,75,49},{24,20,18,127,16},
 {39,69,69,69,57},{60,74,73,73,48},{1,113,9,5,3},{54,73,73,73,54},{6,73,73,41,30},
 {126,17,17,17,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},{127,73,73,73,65},
 {127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},{0,65,127,65,0},{32,64,65,63,1},
 {127,8,20,34,65},{127,64,64,64,64},{127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},
 {127,9,9,9,6},{62,65,81,33,94},{127,9,25,41,70},{70,73,73,73,49},{1,1,127,1,1},
 {63,64,64,64,63},{31,32,64,32,31},{63,64,56,64,63},{99,20,8,20,99},{3,4,120,4,3},{97,81,73,69,67},
 {0,96,96,0,0},{99,19,8,100,99},{32,16,8,4,2},{0,0,0,0,0}
};
static void rect(int x,int y,int w,int h,uint32_t color){
    for(int r=y;r<y+h;r++)for(int c=x;c<x+w;c++)pixels[r*WIDTH+c]=color;
}
static void text(int x,int y,const char *s,int scale,uint32_t color){
    while(*s&&x+5*scale<=WIDTH){
        char c=*s++;unsigned g=c>='0'&&c<='9'?c-'0':c>='A'&&c<='Z'?10+c-'A':c=='.'?36:c=='%'?37:c=='/'?38:39;
        for(int i=0;i<5;i++)for(int j=0;j<7;j++)if(font[g][i]&(1<<j))rect(x+i*scale,y+j*scale,scale,scale,color);
        x+=6*scale;
    }
}
static int config(int op,struct disp_layer_config2 *l){unsigned long a[4]={0,(unsigned long)l,1,0};return ioctl(dev,op,a);}
#include "cursor.inc"
#include "native_scanout.h"

/* Use the same verified VE/DE IOMMU mapping as the hardware cursor. fb0
 * remains available for both menu pages and for legacy RGB565 sessions. */
enum { DESKTOP_BYTES=2048*1536*3 };
static uint8_t *desktop;
static uintptr_t desktop_addr;
uint8_t *desktop_rgb_open(void){
    if(!video_shared_domain()||desktop)return NULL;
    if(!mem){mem=MemAdapterGetOpsS();if(!mem||CdcMemOpen(mem)<0){mem=NULL;return NULL;}}
    desktop=CdcMemPalloc(mem,DESKTOP_BYTES,NULL,NULL);
    if(!desktop)return NULL;
    desktop_addr=scanout_iova(desktop,DESKTOP_BYTES);
    if(!desktop_addr){CdcMemPfree(mem,desktop,NULL,NULL);desktop=NULL;}
    return desktop;
}
int desktop_rgb_show(void){return desktop_addr?native_scanout_rgb888(desktop_addr):-1;}
void desktop_rgb_flush(size_t offset,size_t bytes){
    if(desktop&&offset<DESKTOP_BYTES&&bytes<=DESKTOP_BYTES-offset)
        CdcMemFlushCache(mem,desktop+offset,bytes);
}
void desktop_rgb_release(void){
    if(!desktop)return;
    /* Caller has already restored the menu or disabled scanout. */
    usleep(35000);
    CdcMemPfree(mem,desktop,NULL,NULL);desktop=NULL;desktop_addr=0;
}
static int open_layer(void){
    if(owned)return 0;
    if(dev<0)dev=open("/dev/disp",O_RDWR|O_CLOEXEC);
    if(dev<0)return -1;
    struct disp_layer_config2 l={.channel=1,.layer_id=UI_HUD_LAYER};
    if(config(DISP_LAYER_GET_CONFIG2,&l)<0||l.enable)return -2;
    if(!mem){mem=MemAdapterGetOpsS();if(!mem||CdcMemOpen(mem)<0){mem=NULL;return -3;}}
    for(int i=0;i<2;i++)if(!buf[i]&&!(buf[i]=CdcMemPalloc(mem,WIDTH*HEIGHT*4,NULL,NULL)))return -4;
    owned=1;return 0;
}
void monitor_hide(void){
    if(active){struct disp_layer_config2 l={.channel=1,.layer_id=UI_HUD_LAYER};
        if(config(DISP_LAYER_SET_CONFIG2,&l)==0){active=0;last_paint=last_sample=0;fps10=p95=rate10=0;head=used=0;}}
}
void monitor_tick(unsigned detail,unsigned transparency,int wifi,enum monitor_source video,int visible){
    uint64_t now=ms();
    if(!detail||!visible){monitor_hide();return;}
    sample(now,detail==2);
    if(now-last_paint<=(error_code?3000:480)&&detail==last_detail&&transparency==last_alpha&&wifi==last_wifi&&video==last_video)return;
    last_paint=now;last_detail=detail;last_alpha=transparency;last_wifi=wifi;last_video=video;
    struct appearance pic={detail,transparency,fps10,p95};
    if(detail==2){
        pic.cpu=cpu;pic.mhz=mhz;pic.ram=ram;pic.total=total_ram;pic.rate=rate10;
        pic.wifi=wifi;pic.video=video;pic.graph=(used&&now-last_frame<900)?frame_count:0;
    }
    if(active&&!memcmp(&pic,&painted,sizeof(pic)))return;
    error_code=open_layer();if(error_code)return;
    int h=detail==1?48:HEIGHT;
    pixels=rotation?logical_hud:buf[1-slot];uint32_t bg=((255*(100-transparency)/100)<<24)|0x0e1823u, fg=0xffe7f4f8, green=0xff78efab;
    rect(0,0,WIDTH,h,bg);
    for(int y=0;y<5;y++){int cut=5-y;rect(0,y,cut,1,0);rect(WIDTH-cut,y,cut,1,0);rect(0,h-1-y,cut,1,0);rect(WIDTH-cut,h-1-y,cut,1,0);}
    char str[64];snprintf(str,sizeof(str),"%u.%u FPS",fps10/10,fps10%10);text(12,12,str,3,green);
    snprintf(str,sizeof(str),"P95 %u MS",p95);text(205,16,str,2,fg);
    if(detail==2){
        snprintf(str,sizeof(str),"CPU %u%%  %u MHZ",cpu,mhz);text(12,51,str,2,fg);
        snprintf(str,sizeof(str),"%s %u.%u MBPS  %s",wifi?"WIFI":"USB",rate10/10,rate10%10,video==MONITOR_HEVC?"H265":video==MONITOR_AVC?"H264":"RGB");text(12,76,str,2,fg);
        snprintf(str,sizeof(str),"RAM %u/%u MB",ram,total_ram);text(12,101,str,2,fg);
        rect(12,147,360,1,0xff546972);
        for(unsigned i=0;i<used&&i<90&&now-last_frame<900;i++){
            unsigned g=gaps[(head+HISTORY-1-i)%HISTORY];unsigned bar=g>54?27:(g+1)/2;
            rect(369-4*i,147-bar,3,bar,g>33?0xfff8bc69:green);
        }
    }
    int ww=WIDTH,hh=h,x0=24,y0=24;
    if(rotation){
        int quarter=rotation!=180;ww=quarter?h:WIDTH;hh=quarter?WIDTH:h;
        for(int y=0;y<h;y++)for(int x=0;x<WIDTH;x++){
            int dx=rotation==90?h-1-y:rotation==180?WIDTH-1-x:y;
            int dy=rotation==90?x:rotation==180?h-1-y:WIDTH-1-x;
            buf[1-slot][dy*ww+dx]=pixels[y*WIDTH+x];
        }
        x0=rotation==90?448+1152-24-ww:rotation==180?2048-24-ww:448+24;
        y0=rotation==90?24:1536-24-hh;pixels=buf[1-slot];
    }
    CdcMemFlushCache(mem,pixels,WIDTH*h*4);
    struct disp_layer_config2 layer={.channel=1,.layer_id=UI_HUD_LAYER,.enable=1};
    layer.info.mode=LAYER_MODE_BUFFER;layer.info.zorder=22;layer.info.alpha_mode=0;layer.info.alpha_value=255;
    layer.info.screen_win=(struct disp_rect){x0,y0,ww,hh};
    struct disp_fb_info2 *fb=&layer.info.fb;fb->fd=CdcGetBufferFd(mem,pixels);fb->trd_right_fd=fb->metadata_fd=-1;
    fb->format=DISP_FORMAT_ARGB_8888;fb->size[0]=(struct disp_rectsz){ww,hh};
    fb->crop.width=(int64_t)ww<<32;fb->crop.height=(int64_t)hh<<32;
    if(fb->fd<0||config(DISP_LAYER_SET_CONFIG2,&layer)<0){error_code=-5;return;}
    slot=1-slot;active=1;painted=pic;updates++;
}
int monitor_visible(void){return active;}
unsigned monitor_fps10(void){return fps10;}
unsigned monitor_p95(void){return p95;}
unsigned monitor_updates(void){return updates;}
int monitor_error(void){return error_code;}
void monitor_close(void){
    cursor_end();monitor_hide();if(mem){usleep(35000);pointer_free();}
    if(mem){for(int i=0;i<2;i++)if(buf[i])CdcMemPfree(mem,buf[i],NULL,NULL);CdcMemClose(mem);}
    if(dev>=0)close(dev);
}
