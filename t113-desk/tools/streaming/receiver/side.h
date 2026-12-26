#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/gpio.h>
#include <net/if.h>
#include <netinet/tcp.h>
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/crypto.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <zlib.h>
#include <lz4.h>
#include "video.h"
#include "../../../device/include/stream_projection.h"
#include "../../../device/include/desk_direct.h"
#include "monitor.h"
#include "native_scanout.h"
#ifdef __ARM_NEON
#include <arm_neon.h>
#endif
enum { W=2048,H=1536,NPIX=W*H,MAX_BODY=8*1024*1024,MAX_RECTS=384,USB_PORT=49351,WIFI_PORT=49350,CONTROL_PORT=49352 };
enum { BRIGHT_MIN=5, BRIGHT_MAX=100, BRIGHT_STEP=5 };
static pthread_mutex_t mx=PTHREAD_MUTEX_INITIALIZER;
static volatile sig_atomic_t stopping;
static uint8_t *framebase;
static size_t stride,fbbytes,offset;
static struct fb_var_screeninfo fbvar;
static int double_buffer,front,ui_error;
static unsigned flips,partial_menus,scroll_frames;
static unsigned video_content,video_frames,video_faults;
static uint16_t *shadow,*canvas;
static uint8_t *rgb888;
static int staging888,content888,showing888;
static unsigned usb_version;
static int shadow_top;
static uint16_t *desktop_row(int y){return shadow+(size_t)((shadow_top+y)%H)*W;}
static unsigned orientation;
static unsigned page,focus,mode,brightness=10,invert,edit,connected,have_frame,exit_requested;
/* Default for new boards and the original three-field settings file. */
enum { PROFILE_ORIGINAL=3 };
static unsigned profile=2,cap_index=2,hud=1,alpha_index=1;
/* Keep 0/1/2 stable in storage and on the wire. Original comes first on both links. */
static unsigned choice_count(unsigned p){return p==3?2:p==4?4:3;}
static unsigned choice_value(unsigned p,unsigned i){return p==4?(i+3)%4:i;}
static unsigned choice_index(unsigned p,unsigned v){return p==4?(v+1)%4:v;}
static const unsigned rate_caps[]={30,45,60},transparency[]={30,60,85};
enum { MENU_CONTINUE=8, MENU_EXIT=9, MENU_ITEMS=10, ROW_Y=384, ROW_STEP=90, ROW_HEIGHT=80 };
static unsigned frames,keyframes,connections,physical_steps,physical_clicks,physical_backs,invalid_steps,raw_edges;
static int client_fd=-1,listener[2]={-1,-1},pwm_owned,ctl_fd=-1,fb_fd=-1,lines_fd=-1;
static const char *state_dir,*ctl_path="/tmp/t113-side-screen.sock";
static long long millis(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (long long)t.tv_sec*1000+t.tv_nsec/1000000;}
static uint16_t *display_row(int y){return (uint16_t*)(framebase+offset+(size_t)y*stride);}
static const char *stream_wifi_iface(void){
    const char *iface=getenv("DSC_DIRECT_IFACE");
    if(!iface)return "wlan0";
    if(!strcmp(iface,"wlan0"))return iface;
    if(strlen(iface)<IFNAMSIZ&&!strncmp(iface,"p2p-wlan0-",10)&&iface[10]&&
       strspn(iface+10,"0123456789")==strlen(iface+10))return iface;
    return NULL;
}
static void wifi_address(char *dst,size_t n){
    const char *iface=stream_wifi_iface();
    if(!iface){snprintf(dst,n,"P2P   ...");return;}
    int fd=socket(AF_INET,SOCK_DGRAM,0);struct ifreq q={0};snprintf(q.ifr_name,sizeof(q.ifr_name),"%s",iface);
    if(fd>=0 && ioctl(fd,SIOCGIFADDR,&q)==0)snprintf(dst,n,getenv("DSC_DIRECT_IFACE")?"P2P   %s":"Wi-Fi   %s",inet_ntoa(((struct sockaddr_in*)&q.ifr_addr)->sin_addr));
    else snprintf(dst,n,"Wi-Fi   ...");if(fd>=0)close(fd);
}

