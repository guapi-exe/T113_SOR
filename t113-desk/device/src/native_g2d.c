/* T113 UAPI adapter, based on the user's 2026-11-25 native LVGL validation kit.
 * The caller owns /tmp/lv-native-display.lock. Hardware access is opt-in.
 * Scanout and transition snapshots use DMA buffers. LVGL renders in cached RAM. */
#include "desk.h"
#include "native_g2d.h"
#include "motion_timing.h"
#include "expand_motion.h"
#include "touch_motion.h"
#include "home_layout.h"
#include <stdbool.h>
#include <pthread.h>
#include <math.h>
#include <fcntl.h>
#include <errno.h>
#include <linux/netlink.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>
#include "g2d_driver.h"
#include "ion.h"
/* This Tina display UAPI retains kernel aliases in a few public structures.
 * Match their exact ARM/Linux widths in userspace, including on LP64 hosts. */
typedef uint32_t u32;
typedef int32_t s32;
#include "sunxi_display2.h"
typedef struct Buffer {int fd;uint16_t *map;size_t bytes;} Buffer;
typedef struct RippleSpan {unsigned offset,count;} RippleSpan;
typedef struct Backend {
    int disp,engine,width,height,active,overlay_owned,vsync;
    int transformed,tv_compact,tv_parked;
    enum { EXPAND_IDLE, EXPAND_OPEN, EXPAND_CLOSE } expand_staged;
    int base_pending;
    int tab_layer_owned,drag_native,drag_preview,drag_sync,split_grid,grid_turn,first_pan;
    int margin_slot,margin_width,margin_height;
    int preview_slot[2];
    uint64_t preview_key[3]; /* Raster generation, or a solid margin tagged by ARGB + size. */
    DeskLayerRect preview_band[2];
    uint64_t drag_sync_ms;
    int ui_unsynced;
    DeskLayerRect drag_band;
    int drag_width,drag_height,drag_source,drag_pad;
    /* SET_CONFIG2 queues a layer; its predecessor can still be scanned until
     * the following blank. Do not start a fill on either side of that handoff. */
    uint64_t band_safe_at[3];
    unsigned drag_color;
    double tab_phase;
    struct disp_layer_config2 incoming_tab;
    int legacy_hidden;
    struct disp_layer_config legacy;
    Buffer screen,frozen,cast_panel;
    Buffer carousel[3];int carousel_width,carousel_height,carousel_front,band_count;
    struct disp_layer_config2 base,overlay;
    uint64_t spare_after;
    pthread_t player;
    pthread_mutex_t playback_lock;
    int player_valid,stop,finished,expedite,expand_reverse;
    int batch_disabled;
    unsigned long carousel_mapping;
    g2d_image_enh mapped_carousel[3],mapped_source[2];
    DeskLayerTransition transition;
    DeskLayerTiming timing;
    Buffer ripple[2];uint16_t *ripple_radius;
    struct disp_layer_config2 ripple_layer;
    uint64_t ripple_next;int ripple_active,ripple_front,ripple_disabled;
    unsigned ripple_frames,ripple_failures;int ripple_had_carousel;
    RippleSpan *ripple_spans;unsigned ripple_span_count;
    uint64_t ripple_generation,ripple_work_max;
} Backend;
static int allocate(int ion,Buffer *buffer,size_t bytes){
    struct ion_heap_data heaps[16];struct ion_heap_query query;unsigned i;int pass;memset(&query,0,sizeof(query));query.cnt=16;query.heaps=(uintptr_t)heaps;if(ioctl(ion,ION_IOC_HEAP_QUERY,&query))return 0;
    for(pass=0;pass<2;pass++)for(i=0;i<query.cnt&&i<16;i++){struct ion_allocation_data data;int system=heaps[i].type==ION_HEAP_TYPE_SYSTEM;if((pass==0)!=system||heaps[i].heap_id>=32)continue;memset(&data,0,sizeof(data));data.len=bytes;data.heap_id_mask=1u<<heaps[i].heap_id;data.flags=0;if(ioctl(ion,ION_IOC_ALLOC,&data))continue;buffer->fd=(int)data.fd;buffer->map=(uint16_t*)mmap(NULL,bytes,PROT_READ|PROT_WRITE,MAP_SHARED,buffer->fd,0);if(buffer->map==MAP_FAILED){buffer->map=NULL;close(buffer->fd);buffer->fd=-1;continue;}buffer->bytes=bytes;return 1;}return 0;
}
static void release_carousel(Backend *b){
    b->band_count=0;
    b->carousel_front=0;
    for(int i=0;i<3;i++){
        b->band_safe_at[i]=0;b->preview_key[i]=0;
        if(b->carousel[i].map)munmap(b->carousel[i].map,b->carousel[i].bytes);
        if(b->carousel[i].fd>=0)close(b->carousel[i].fd);
        b->carousel[i]=(Buffer){.fd=-1};
    }
}
static void allocate_carousel(Backend *b){
    if(b->tv_compact||(b->carousel[0].fd>=0&&b->carousel[1].fd>=0))return;
    release_carousel(b);int ion=open("/dev/ion",O_RDWR|O_CLOEXEC);if(ion<0)return;
    size_t regular=(size_t)b->carousel_width*b->carousel_height*2;
    size_t strip=(size_t)(b->width+b->width/2)*(HOME_DECK_HEIGHT*b->height/HOME_H)*2;
    int ok=allocate(ion,&b->carousel[0],strip)||allocate(ion,&b->carousel[0],regular);
    /* A second native grid band costs ~2.4 MiB on the 2K panel. It is
     * also a normal carousel target, freed on cast / alarm handover. */
    int band_h=home_grid_band(0,b->width,b->height).height;
    size_t neighbor=band_h>0?(size_t)b->width*band_h*2:0;
    if(ok&&!(neighbor>regular&&allocate(ion,&b->carousel[1],neighbor))&&
       !allocate(ion,&b->carousel[1],regular)){
        release_carousel(b);
        ok=allocate(ion,&b->carousel[0],regular)&&allocate(ion,&b->carousel[1],regular);
    }
    if(ok)b->band_count=allocate(ion,&b->carousel[2],regular)?3:2;
    close(ion);if(!ok)release_carousel(b);
}
static int layer_config(Backend *b,int command,struct disp_layer_config2 *layer){unsigned long args[4]={0,(unsigned long)layer,1,0};return ioctl(b->disp,command,args);}
/* The BSP walks slots starting at the first descriptor. Only submit a pair
 * of adjacent, owned slots, in increasing order (UI 2+3 or VI 0+1).
 * In particular, do not batch a non-adjacent base layer with VI. */
static int set_pan_pair(Backend *b,struct disp_layer_config2 a,struct disp_layer_config2 c){
    if(!b->tab_layer_owned||a.channel!=c.channel||a.layer_id!=(a.channel?2:0)||c.layer_id!=a.layer_id+1)return 0;
    struct disp_layer_config2 pair[2]={a,c};
    unsigned long args[4]={0,(unsigned long)pair,2,0};
    if(ioctl(b->disp,DISP_LAYER_SET_CONFIG2,args))return 0;
    b->overlay=a;b->incoming_tab=c;
    return 1;
}
/* Use all four UI slots for disjoint rectangles. 0 is borrowed only after
 * we have saved and hidden the fbdev layer. 1 is the normal desktop slot.
 * During motion only 2+3 change. No full-screen underlay is fetched behind
 * the moving cards, even when the device is upside down. */
static int grid_edges(Backend *b,int enable){
    DeskLayerRect r=b->drag_band;
    struct disp_layer_config2 v[4]={b->base,b->base,b->overlay,b->incoming_tab};
    v[0].layer_id=0;v[0].info.id=0x113dc;v[0].info.zorder=16;
    if(enable){
        struct disp_layer_config2 slot={.channel=1,.layer_id=0};
        int bottom=r.y+r.height;
        if(!b->legacy_hidden||b->overlay.channel!=1||r.x||r.width!=b->width||
           r.y<8||bottom>b->height-8||layer_config(b,DISP_LAYER_GET_CONFIG2,&slot)||slot.enable)return 0;
        v[0].info.screen_win.height=r.y;
        v[0].info.fb.crop.height=(int64_t)r.y<<32;
        v[1].info.screen_win.y=bottom;v[1].info.screen_win.height=b->height-bottom;
        v[1].info.fb.crop.y=(int64_t)bottom<<32;v[1].info.fb.crop.height=(int64_t)(b->height-bottom)<<32;
        if(!b->first_pan)v[3].enable=0;
    }else v[0].enable=v[2].enable=v[3].enable=0;
    unsigned long args[4]={0,(unsigned long)v,4,0};
    if(ioctl(b->disp,DISP_LAYER_SET_CONFIG2,args))return 0;
    b->split_grid=enable;
    return 1;
}
static int set_layers(Backend *b,struct disp_layer_config2 *layers,unsigned count){
    /* This Tina SDK's disp_mgr_set_layer_config2 maps DMA addresses by walking
     * lyr_cfg_using[0]++, not lyr_cfg_using[i]. A batch of non-adjacent layers
     * changes their geometry but leaves the second layer on its old buffer.
     * Submit each owned layer separately, backdrop first while it is covered. */
    for(unsigned i=0;i<count;i++)if(layer_config(b,DISP_LAYER_SET_CONFIG2,&layers[i]))return 0;
    return 1;
}
/* This Tina display driver does not reliably alpha-blend a scaled channel.
 * Scale a small opaque light texture with G2D, then composite only the native
 * text spans into the retired output. The displayed frame is never modified.
 * Reuse the transition spare; release carousel buffers before allocating the
 * other output. Static 2K text stays sharp without a 2K CPU background pass. */
enum { RIPPLE_W=320,RIPPLE_H=240,RIPPLE_DIST=1280,RIPPLE_SPANS=32768 };
static int spare_buffer(Backend *b);
/* The app owns fbdev suppression and the display lock throughout a cast.
 * Lend VI the carousel's memory; never free the two live UI buffers. */
int desk_g2d_phone(void *backend,int hold){
    Backend *b=backend;
    if(!b||!b->active)return 0;
    struct disp_layer_config2 base=b->base;
    /* PREPARE leaves a real RGB frame up while VI waits for its first IDR.
     * Free the idle carousel without allocating it again on decoder retries. */
    base.enable=hold!=DESK_PHONE_VISIBLE;
    if(layer_config(b,DISP_LAYER_SET_CONFIG2,&base))return 0;
    if(hold)release_carousel(b);else allocate_carousel(b);
    return 1;
}
static g2d_image_enh image(int fd,int width,int height,int x,int y,int w,int h);
static void ripple_release(Backend *b){
    if(b->ripple_active){
        struct disp_layer_config2 live=b->ripple_layer;
        if(!layer_config(b,DISP_LAYER_GET_CONFIG2,&live)&&live.info.id==0x113dc){live.enable=0;layer_config(b,DISP_LAYER_SET_CONFIG2,&live);}
        b->ripple_active=0;desk_sleep(34);
    }
    for(int i=0;i<2;i++){
        if(b->ripple[i].map){munmap(b->ripple[i].map,b->ripple[i].bytes);close(b->ripple[i].fd);}
        b->ripple[i]=(Buffer){.fd=-1};
    }
    free(b->ripple_radius);b->ripple_radius=NULL;b->ripple_next=0;
    free(b->ripple_spans);b->ripple_spans=NULL;b->ripple_span_count=0;
    if(b->ripple_had_carousel){b->ripple_had_carousel=0;allocate_carousel(b);}
}
int desk_g2d_ripple(void *backend,int enabled,uint64_t start_ms,const uint16_t *still,uint64_t generation){
    Backend *b=backend;if(!b)return 0;
    if(!enabled){ripple_release(b);b->ripple_disabled=0;return 1;}
    if(!b->active||!still||b->overlay_owned||b->player_valid||b->ripple_disabled)return 0;
    uint64_t now=desk_millis();if(now<b->ripple_next)return 1;
    if(!b->ripple_radius){
        struct disp_layer_config2 layer={0};layer.channel=0;layer.layer_id=0;
        for(int i=0;i<4;i++){struct disp_layer_config2 other={0};other.channel=0;other.layer_id=i;if(layer_config(b,DISP_LAYER_GET_CONFIG2,&other)||other.enable)goto failed;}
        b->ripple_had_carousel=b->carousel[0].fd>=0;release_carousel(b);
        if(!spare_buffer(b))goto failed;
        int ion=open("/dev/ion",O_RDWR|O_CLOEXEC);if(ion<0)goto failed;
        int ok=allocate(ion,&b->ripple[0],RIPPLE_W*RIPPLE_H*2)&&allocate(ion,&b->ripple[1],b->screen.bytes);close(ion);if(!ok)goto failed;
        b->ripple_radius=malloc(RIPPLE_W*RIPPLE_H*sizeof(uint16_t));if(!b->ripple_radius)goto failed;
        b->ripple_spans=malloc(RIPPLE_SPANS*sizeof(RippleSpan));if(!b->ripple_spans)goto failed;
        b->ripple_generation=UINT64_MAX;
        for(int y=0;y<RIPPLE_H;y++)for(int x=0;x<RIPPLE_W;x++){
            double dx=(x+.5-RIPPLE_W/2.)*1024/RIPPLE_W,dy=(y+.5-RIPPLE_H*.49)*768/RIPPLE_H;
            b->ripple_radius[y*RIPPLE_W+x]=(uint16_t)fmin(RIPPLE_DIST-1,sqrt(dx*dx+dy*dy));
        }
        layer.enable=1;layer.info.mode=LAYER_MODE_BUFFER;layer.info.zorder=19;layer.info.alpha_mode=1;layer.info.alpha_value=255;layer.info.id=0x113dc;
        layer.info.screen_win=(struct disp_rect){0,0,(unsigned)b->width,(unsigned)b->height};
        struct disp_fb_info2 *fb=&layer.info.fb;fb->format=DISP_FORMAT_RGB_565;fb->color_space=DISP_BT709_F;fb->trd_right_fd=fb->metadata_fd=-1;
        fb->crop.width=(int64_t)b->width<<32;fb->crop.height=(int64_t)b->height<<32;
        for(int i=0;i<3;i++)fb->size[i]=(struct disp_rectsz){(unsigned)b->width,(unsigned)b->height};b->ripple_layer=layer;
    }
    if(b->ripple_generation!=generation){
        unsigned count=0;uint16_t background=still[0];
        for(int y=0;y<b->height;y++)for(int x=0;x<b->width;){
            unsigned off=(unsigned)y*b->width+x;
            if(still[off]==background){x++;continue;}
            int first=x++;while(x<b->width&&still[(size_t)y*b->width+x]!=background)x++;
            if(count==RIPPLE_SPANS)goto failed;
            b->ripple_spans[count++]=(RippleSpan){off,(unsigned)(x-first)};
        }
        b->ripple_span_count=count;b->ripple_generation=generation;
    }
    uint16_t table[RIPPLE_DIST];unsigned char light[RIPPLE_DIST];double elapsed=now>=start_ms?(now-start_ms)/1000.:0;
    double radius[2],width[2],gain[2];
    for(int wave=0;wave<2;wave++){
        double age=fmod(elapsed+wave*2.4,4.8),t=age/4.8;
        radius[wave]=40+660*t;width[wave]=30+40*t;
        gain[wave]=80*fmin(1,age/.7)*pow(1-t,.75);
    }
    for(int d=0;d<RIPPLE_DIST;d++){
        double alpha=0;
        for(int wave=0;wave<2;wave++){
            double distance=fabs(d-radius[wave])/width[wave],soft=fmax(0,1-distance);
            alpha+=gain[wave]*soft*soft*(3-2*soft);
        }
        if(d<80)alpha*=fmax(0,(d-45)/35.);
        unsigned shade=(unsigned)fmin(84,lround(alpha));light[d]=(unsigned char)shade;
        unsigned gray=(16+239*shade/255)>>3,green=(gray<<1)|(gray>>4);
        table[d]=(uint16_t)((gray<<11)|(green<<5)|gray);
    }
    uint16_t *pixels=b->ripple[0].map;
    for(unsigned i=0;i<RIPPLE_W*RIPPLE_H;i++)pixels[i]=table[b->ripple_radius[i]];
    __sync_synchronize();
    Buffer *target=b->ripple_front?&b->ripple[1]:&b->frozen;
    g2d_blt_h scale={0};scale.flag_h=G2D_BLT_NONE_H;
    scale.src_image_h=image(b->ripple[0].fd,RIPPLE_W,RIPPLE_H,0,0,RIPPLE_W,RIPPLE_H);
    scale.dst_image_h=image(target->fd,b->width,b->height,0,0,b->width,b->height);
    if(ioctl(b->engine,G2D_CMD_BITBLT_H,&scale))goto failed;
    for(unsigned i=0;i<b->ripple_span_count;i++){
        RippleSpan span=b->ripple_spans[i];unsigned y=span.offset/b->width,x=span.offset%b->width;
        const uint16_t *radii=b->ripple_radius+(y*RIPPLE_H/b->height)*RIPPLE_W;
        for(unsigned p=0;p<span.count;p++){
            unsigned a=light[radii[(x+p)*RIPPLE_W/b->width]],v=still[span.offset+p];
            unsigned red=(v>>11)&31,green=(v>>5)&63,blue=v&31;
            red+=a*(31-red)/255;green+=a*(63-green)/255;blue+=a*(31-blue)/255;
            if(red==blue)green=(red<<1)|(red>>4);
            target->map[span.offset+p]=(uint16_t)((red<<11)|(green<<5)|blue);
        }
    }
    __sync_synchronize();b->ripple_layer.info.fb.fd=target->fd;
    if(layer_config(b,DISP_LAYER_SET_CONFIG2,&b->ripple_layer))goto failed;
    b->ripple_active=1;b->ripple_front^=1;b->ripple_next=b->drag_sync?0:now+33;b->ripple_frames++;
    uint64_t work=desk_millis()-now;if(work>b->ripple_work_max)b->ripple_work_max=work;return 1;
failed:
    ripple_release(b);b->ripple_failures++;b->ripple_disabled=1;return 0;
}
void desk_g2d_ripple_stats(void *backend,unsigned *frames,unsigned *failures,unsigned *bytes,uint64_t *max_work){Backend *b=backend;if(!b)return;*frames=b->ripple_frames;*failures=b->ripple_failures;*bytes=b->ripple_radius?RIPPLE_W*RIPPLE_H*4+RIPPLE_SPANS*sizeof(RippleSpan)+b->screen.bytes:0;*max_work=b->ripple_work_max;}
static void suppress_fbdev(Backend *b){
    /* An opaque native desktop covers the fbdev layer completely. Leaving it
     * enabled still fetches another 2048x1536 RGB565 image on every scanout. */
    if(b->legacy_hidden)return;
    struct disp_layer_config2 live={0};live.channel=1;live.layer_id=0;
    if(layer_config(b,DISP_LAYER_GET_CONFIG2,&live)||!live.enable||live.info.fb.fd!=-911||
       live.info.mode!=LAYER_MODE_BUFFER||live.info.fb.format!=DISP_FORMAT_RGB_565||
       live.info.zorder>=b->base.info.zorder||live.info.screen_win.x||live.info.screen_win.y||
       live.info.screen_win.width!=(unsigned)b->width||live.info.screen_win.height!=(unsigned)b->height)return;
    struct disp_layer_config saved={0};saved.channel=1;saved.layer_id=0;
    unsigned long args[4]={0,(unsigned long)&saved,1,0};
    if(ioctl(b->disp,DISP_LAYER_GET_CONFIG,args))return;
    live.enable=0;
    if(layer_config(b,DISP_LAYER_SET_CONFIG2,&live))return;
    b->legacy=saved;b->legacy_hidden=1;
}
static int restore_fbdev(Backend *b){
    if(!b->legacy_hidden)return 1;
    /* The fbdev buffer uses the legacy address API, not a userspace DMA fd.
     * Restore it before the native layer is hidden or hands off to video. */
    unsigned long args[4]={0,(unsigned long)&b->legacy,1,0};
    if(ioctl(b->disp,DISP_LAYER_SET_CONFIG,args))return 0;
    b->legacy_hidden=0;return 1;
}
int desk_g2d_background_suppressed(void *backend){Backend *b=backend;return b&&b->legacy_hidden;}
static int vsync_events(Backend *b,int enabled){
    unsigned long args[4]={0,(unsigned long)enabled,0,0};
    return b->vsync>=0&&ioctl(b->disp,DISP_VSYNC_EVENT_EN,args)==0;
}
static int open_vsync(void){
    int fd=socket(AF_NETLINK,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,NETLINK_KOBJECT_UEVENT);
    if(fd<0)return -1;
    struct sockaddr_nl address={.nl_family=AF_NETLINK,.nl_groups=1};
    if(bind(fd,(struct sockaddr*)&address,sizeof(address))){close(fd);return -1;}
    return fd;
}
/* Tina's fbdev WAITFORVSYNC is a no-op. Its display driver publishes the
 * corrected scanout timestamp as a kernel VSYNC0 uevent instead. */
static uint64_t read_vsync(Backend *b){
    uint64_t newest=0;
    for(int messages=0;messages<64;messages++){
        char buffer[8193];struct sockaddr_nl sender={0};socklen_t length=sizeof(sender);
        ssize_t n=recvfrom(b->vsync,buffer,sizeof(buffer)-1,0,(struct sockaddr*)&sender,&length);
        if(n<=0)break;
        if(sender.nl_pid)continue;
        buffer[n]=0;
        for(char *field=buffer;field<buffer+n;field+=strlen(field)+1){
            if(strncmp(field,"VSYNC0=",7))continue;
            uint64_t timestamp=strtoull(field+7,NULL,10);
            if(timestamp>newest)newest=timestamp;
        }
    }
    return newest;
}
/* Read without blocking GT928 delivery. Drop old ticks after a long poll,
 * and leave the renderer on its timer if events stop arriving. */
int desk_g2d_drag_tick(void *backend,uint64_t now,uint64_t *sample){
    Backend *b=backend;
    if(!b||!b->drag_sync)return -1;
    uint64_t stamp=read_vsync(b);
    if(stamp>b->drag_sync_ms*UINT64_C(1000000)){
        b->drag_sync_ms=stamp/1000000;
        /* Sample both finger motion and widgets at scanout time, not at
         * variable wake-up time. Do not replay a stale tick after a stall. */
        if(b->drag_sync_ms<=now&&now-b->drag_sync_ms<=8)*sample=b->drag_sync_ms;
        return 1;
    }
    if(now<=b->drag_sync_ms+24)return 0;
    vsync_events(b,0);b->drag_sync=0;return -1;
}
int desk_g2d_drag_fd(void *backend){
    Backend *b=backend;
    return b&&b->active&&b->drag_sync&&b->overlay_owned&&!b->player_valid?b->vsync:-1;
}
int desk_g2d_ui_fd(void *backend){
    Backend *b=backend;
    return b&&b->active&&b->drag_sync&&!b->overlay_owned&&!b->player_valid?b->vsync:-1;
}
/* Share the main-loop vsync listener only while the overlay is free. The
 * worker takes exclusive ownership during a layer transition, and freeze()
 * releases the listener before starting a drag. Never block the input loop. */
int desk_g2d_ui_tick(void *backend,int enabled,uint64_t now,uint64_t *sample){
    Backend *b=backend;
    if(!b||!b->active||b->overlay_owned||b->player_valid)return -1;
    if(!enabled){
        if(b->drag_sync){vsync_events(b,0);b->drag_sync=0;}
        b->ui_unsynced=0;return -1;
    }
    if(b->ui_unsynced)return -1;
    if(!b->drag_sync){
        b->drag_sync_ms=now;
        b->drag_sync=vsync_events(b,1);
    }
    int tick=desk_g2d_drag_tick(b,now,sample);
    if(tick<0)b->ui_unsynced=1;
    return tick;
}
static uint64_t wait_vsync(Backend *b,uint64_t after_ns){
    uint64_t deadline=desk_millis()+25;
    while(desk_millis()<deadline){
        int remaining=(int)(deadline-desk_millis());
        if(remaining<=0)break;
        struct pollfd p={b->vsync,POLLIN,0};
        int ready=poll(&p,1,remaining);
        if(ready<0&&errno==EINTR)continue;
        if(ready<=0||!(p.revents&POLLIN))break;
        uint64_t newest=read_vsync(b);
        if(newest>after_ns)return newest;
    }
    return 0;
}
#include "cast_overlay.inc"
static int release_stale_overlay(Backend *b,unsigned channel,unsigned slot){
    struct disp_layer_config2 layer={0};layer.channel=channel;layer.layer_id=slot;
    if(layer_config(b,DISP_LAYER_GET_CONFIG2,&layer)||!layer.enable)return 1;
    if(cast_panel_layer(b,&layer))return cast_hide_layer(b);
    if(layer.info.id!=0x113df&&layer.info.id!=0x113dc&&layer.info.id!=0x113e0)return 1;
    layer.enable=0;return layer_config(b,DISP_LAYER_SET_CONFIG2,&layer)==0;
}
static int free_mixer_channel(Backend *b){
    /* Layers on the same channel share a mixer input. Use a separate input for
     * alpha, and leave channel zero to an existing video producer if occupied. */
    for(unsigned i=0;i<4;i++){
        struct disp_layer_config2 layer={0};layer.channel=0;layer.layer_id=i;
        if(layer_config(b,DISP_LAYER_GET_CONFIG2,&layer)||layer.enable)return 1;
    }
    return 0;
}
static void retire_tab_layer(Backend *b){
    if(!b->tab_layer_owned)return;
    struct disp_layer_config2 layer=b->incoming_tab;layer.enable=0;
    if(!layer_config(b,DISP_LAYER_SET_CONFIG2,&layer)){
        if(b->drag_native){
            for(int i=0;i<2;i++)if(b->preview_slot[i]>=0)b->band_safe_at[b->preview_slot[i]]=desk_millis()+19;
            if(b->margin_width)b->band_safe_at[b->margin_slot]=desk_millis()+19;
        }
        b->tab_layer_owned=0;
    }
}
int desk_g2d_activate(void *backend,int active){
    Backend *b=(Backend*)backend;struct disp_layer_config2 layer;struct disp_fb_info2 *fb;int i;if(!b||b->active==active)return 1;memset(&layer,0,sizeof(layer));layer.channel=1;layer.layer_id=1;
    if(!active){if(b->cast_panel.map)desk_g2d_cast_menu(b,NULL);ripple_release(b);desk_g2d_thaw(b);}
    if(layer_config(b,DISP_LAYER_GET_CONFIG2,&layer))return 0;
    if(active){
        if(!release_stale_overlay(b,0,1))return 0;
        /* The native-display flock is held. A killed client can leave the DE
         * holding its last DMA buffer after Linux closes the client's fds. */
        if(layer.enable&&layer.info.id!=0x113de)return 0;
        if(!release_stale_overlay(b,1,0)||!release_stale_overlay(b,1,3)||!release_stale_overlay(b,1,2)||!release_stale_overlay(b,0,0))return 0;
        memset(&layer,0,sizeof(layer));layer.channel=1;layer.layer_id=1;layer.enable=1;layer.info.mode=LAYER_MODE_BUFFER;layer.info.zorder=17;layer.info.alpha_mode=1;layer.info.alpha_value=255;layer.info.id=0x113de;layer.info.screen_win=(struct disp_rect){0,0,(unsigned)b->width,(unsigned)b->height};fb=&layer.info.fb;fb->fd=b->screen.fd;fb->format=DISP_FORMAT_RGB_565;fb->color_space=DISP_BT709_F;fb->trd_right_fd=-1;fb->metadata_fd=-1;fb->crop.width=(int64_t)b->width<<32;fb->crop.height=(int64_t)b->height<<32;for(i=0;i<3;i++)fb->size[i]=(struct disp_rectsz){(unsigned)b->width,(unsigned)b->height};}
    else{if(layer.info.id!=0x113de||!restore_fbdev(b))return 0;layer.enable=0;}
    if(layer_config(b,DISP_LAYER_SET_CONFIG2,&layer))return 0;
    if(active)b->base=layer;
    b->active=active;
    if(active){suppress_fbdev(b);allocate_carousel(b);}else release_carousel(b);
    return 1;
}
static g2d_image_enh image(int fd,int width,int height,int x,int y,int w,int h){g2d_image_enh v;memset(&v,0,sizeof(v));v.fd=fd;v.format=G2D_FORMAT_RGB565;v.width=width;v.height=height;v.clip_rect=(g2d_rect){x,y,w,h};v.gamut=G2D_BT709;v.alpha=255;v.mode=G2D_PIXEL_ALPHA;return v;}
static DeskLayerRect mix_rect(DeskLayerRect a,DeskLayerRect c,double t){
    return (DeskLayerRect){(int)lround(a.x+(c.x-a.x)*t),(int)lround(a.y+(c.y-a.y)*t),
        (int)lround(a.width+(c.width-a.width)*t),(int)lround(a.height+(c.height-a.height)*t)};
}
static int card_copy(Backend *b,Buffer *target,int source_fd,DeskLayerRect source,DeskLayerRect dest,int band_y,struct mixer_para *jobs,unsigned *count){
    dest.y-=band_y;DeskLayerRect clipped=dest;
    int band_height=HOME_DECK_HEIGHT*b->height/HOME_H;
    if(clipped.x<0){clipped.width+=clipped.x;clipped.x=0;}
    if(clipped.y<0){clipped.height+=clipped.y;clipped.y=0;}
    if(clipped.x+clipped.width>b->width)clipped.width=b->width-clipped.x;
    if(clipped.y+clipped.height>band_height)clipped.height=band_height-clipped.y;
    /* Edge previews leaving the screen can become a 1-pixel scaler job.
     * Skip that invisible sliver instead of asking the hardware to scale it. */
    if(clipped.width<8||clipped.height<8||dest.width<=0||dest.height<=0)return 1;
    double sx=(double)source.width/dest.width,sy=(double)source.height/dest.height;
    source.x+=(int)lround((clipped.x-dest.x)*sx);source.y+=(int)lround((clipped.y-dest.y)*sy);
    source.width=(int)lround(clipped.width*sx);source.height=(int)lround(clipped.height*sy);
    if(source.x+source.width>b->width)source.width=b->width-source.x;
    if(source.y+source.height>b->height)source.height=b->height-source.y;
    if(source.width<8||source.height<8)return 1;
    if(*count>=5)return 0;
    struct mixer_para *copy=&jobs[(*count)++];copy->op_flag=OP_BITBLT;copy->flag_h=G2D_BLT_NONE_H;
    copy->src_image_h=image(source_fd,b->width,b->height,source.x,source.y,source.width,source.height);
    int x=(int)lround((double)clipped.x*b->carousel_width/b->width),y=(int)lround((double)clipped.y*b->carousel_height/band_height);
    int right=(int)lround((double)(clipped.x+clipped.width)*b->carousel_width/b->width),bottom=(int)lround((double)(clipped.y+clipped.height)*b->carousel_height/band_height);
    if(right<=x||bottom<=y){(*count)--;return 1;}
    copy->dst_image_h=image(target->fd,b->carousel_width,b->carousel_height,x,y,right-x,bottom-y);
    return 1;
}
static int submit_cards(Backend *b,struct mixer_para *jobs,unsigned count,DeskLayerTiming *timing){
    /* SUN8IW20 uses g2d_rcq/g2d.c: MIXER_TASK takes two native words,
     * {mixer_para pointer, count}. The RCQ executes these ordered jobs and
     * waits once, rather than importing/submitting/waiting for every card.
     * Keep the one-shot task: it releases DMA mappings before we return. */
    if(!b->batch_disabled){
        if(b->carousel_mapping)for(unsigned i=0;i<count;i++){
            g2d_image_enh *dst=&jobs[i].dst_image_h,*src=&jobs[i].src_image_h;
            for(int j=0;j<b->band_count;j++){
                if(dst->fd==b->mapped_carousel[j].fd){
                    memcpy(dst->laddr,b->mapped_carousel[j].laddr,sizeof(dst->laddr));
                    memcpy(dst->haddr,b->mapped_carousel[j].haddr,sizeof(dst->haddr));dst->use_phy_addr=1;
                }
                if(j<2&&jobs[i].op_flag==OP_BITBLT&&src->fd==b->mapped_source[j].fd){
                    memcpy(src->laddr,b->mapped_source[j].laddr,sizeof(src->laddr));
                    memcpy(src->haddr,b->mapped_source[j].haddr,sizeof(src->haddr));src->use_phy_addr=1;
                }
            }
        }
        unsigned long args[2]={(unsigned long)jobs,count};
        timing->submit_calls++;
        if(!ioctl(b->engine,G2D_CMD_MIXER_TASK,args)){timing->batch_frames++;if(b->carousel_mapping)timing->mapped_batch_frames++;return 1;}
        timing->batch_failures++;timing->submit_errno=errno;b->batch_disabled=1;
        fprintf(stderr,"Carousel batch failed: %d; using serial submission\n",errno);
        /* A failed task may have written part of this retired buffer. Replay
         * the entire sequence, beginning with its fill, before presenting. */
    }
    timing->serial_frames++;
    for(unsigned i=0;i<count;i++){
        jobs[i].src_image_h.use_phy_addr=jobs[i].dst_image_h.use_phy_addr=0;
        timing->submit_calls++;
        if(jobs[i].op_flag==OP_FILLRECT){g2d_fillrect_h f={.dst_image_h=jobs[i].dst_image_h};if(ioctl(b->engine,G2D_CMD_FILLRECT_H,&f)){fprintf(stderr,"Carousel fill failed: %d\n",errno);return 0;}}
        else{g2d_blt_h blt={.flag_h=jobs[i].flag_h,.src_image_h=jobs[i].src_image_h,.dst_image_h=jobs[i].dst_image_h};if(ioctl(b->engine,G2D_CMD_BITBLT_H,&blt)){fprintf(stderr,"Carousel scale failed: %d (%dx%d to %dx%d)\n",errno,blt.src_image_h.clip_rect.w,blt.src_image_h.clip_rect.h,blt.dst_image_h.clip_rect.w,blt.dst_image_h.clip_rect.h);return 0;}}
    }
    return 1;
}
/* Deck buffers are shared by finger tracking, snap-back and the independent
 * cards animation. A single layer update exposes only complete, opaque
 * frames, including the margin uncovered by the user's finger. */
static unsigned rgb565_argb(uint16_t bg){
    return 0xff000000u|(((bg>>11)&31)*255/31)<<16|(((bg>>5)&63)*255/63)<<8|(bg&31)*255/31;
}
/* The DE can latch the new address one refresh after the ioctl. Wait on
 * retirement as well as rotating the targets. Low-memory two-buffer builds
 * take the same path and hold the completed frame a little longer. */
static void retire_band(Backend *b){
    if(!b->band_count||b->overlay.info.mode!=LAYER_MODE_BUFFER)return;
    int i=b->carousel_front;
    if(b->overlay.info.fb.fd==b->carousel[i].fd)b->band_safe_at[i]=desk_millis()+19;
}
static Buffer *next_band(Backend *b){
    int i=(b->carousel_front+1)%b->band_count;
    uint64_t now=desk_millis();
    if(now<b->band_safe_at[i])desk_sleep((unsigned)(b->band_safe_at[i]-now));
    b->preview_key[i]=0;
    return &b->carousel[i];
}
static int show_band(Backend *b,Buffer *target,DeskLayerRect dest,int width,int height,unsigned alpha){
    struct disp_layer_config2 layer=b->overlay;layer.info.alpha_value=(unsigned char)alpha;
    layer.info.fb.fd=target->fd;layer.info.fb.crop=(struct disp_rect64){0,0,(int64_t)width<<32,(int64_t)height<<32};
    for(int i=0;i<3;i++)layer.info.fb.size[i]=(struct disp_rectsz){(unsigned)width,(unsigned)height};
    layer.info.screen_win=(struct disp_rect){dest.x,dest.y,(unsigned)dest.width,(unsigned)dest.height};
    if(layer_config(b,DISP_LAYER_SET_CONFIG2,&layer))return 0;
    retire_band(b);
    b->overlay=layer;b->carousel_front=(int)(target-b->carousel);return 1;
}
/* For 0/180 degrees the moving band needs a quarter width on each side:
 * The single-card gesture stays inside the 256/1024 pad.
 * Borrow the larger carousel allocation and do one native G2D copy; only
 * change the DE crop afterwards, including reversals and snap-back. */
static int prepare_strip(Backend *b){
    DeskLayerRect band=b->drag_band;
    int pad=band.width/4,stride=band.width+2*pad;
    Buffer *target=&b->carousel[0];
    if(band.width!=b->width||target->bytes<(size_t)stride*band.height*2||
       desk_millis()<b->band_safe_at[0])return 0;
    b->preview_key[0]=0;
    struct mixer_para jobs[2]={0};
    jobs[0].op_flag=OP_FILLRECT;
    jobs[0].dst_image_h=image(target->fd,stride,band.height,0,0,stride,band.height);
    jobs[0].dst_image_h.color=b->drag_color;
    jobs[1].op_flag=OP_BITBLT;jobs[1].flag_h=G2D_BLT_NONE_H;
    jobs[1].src_image_h=image(b->drag_source,b->width,b->height,band.x,band.y,band.width,band.height);
    jobs[1].dst_image_h=image(target->fd,stride,band.height,pad,0,band.width,band.height);
    DeskLayerTiming timing={0};
    if(!submit_cards(b,jobs,2,&timing))return 0;
    b->carousel_front=0;
    return pad;
}
static int move_strip(Backend *b,int dx,unsigned alpha){
    int pad=b->drag_pad;
    if(dx<-pad)dx=-pad;
    if(dx>pad)dx=pad;
    DeskLayerRect band=b->drag_band;
    struct disp_layer_config2 layer=b->overlay;
    layer.info.alpha_value=(unsigned char)alpha;
    layer.info.fb.fd=b->carousel[0].fd;
    layer.info.fb.crop=(struct disp_rect64){(int64_t)(pad-dx)<<32,0,(int64_t)band.width<<32,(int64_t)band.height<<32};
    for(int i=0;i<3;i++)layer.info.fb.size[i]=(struct disp_rectsz){(unsigned)(band.width+2*pad),(unsigned)band.height};
    if(layer_config(b,DISP_LAYER_SET_CONFIG2,&layer))return 0;
    b->overlay=layer;return 1;
}
/* One clipped copy plus one fill per frame. The source stays at the native
 * resolution until the new base has been presented. Portrait uses the same
 * two allocations with the axes exchanged. */
static int drag_frame(Backend *b,int dx,int dy,unsigned alpha){
    if(b->drag_pad)return move_strip(b,dx,alpha);
    DeskLayerRect band=b->drag_band;
    int w=b->drag_width,h=b->drag_height;
    int shift_x=(int)lround((double)dx*w/band.width),shift_y=(int)lround((double)dy*h/band.height);
    int skip_x=abs(dx),skip_y=abs(dy);
    if(skip_x>=band.width||skip_y>=band.height)return 0;
    Buffer *target=next_band(b);
    struct mixer_para jobs[2]={0};unsigned count=0;
    if(shift_x||shift_y){
        jobs[0].op_flag=OP_FILLRECT;
        /* Very narrow G2D fills can time out at the tail of a snap. Round
         * the backing strip inward; the following opaque copy covers the
         * overlap, preserving the exact finger position down to one pixel. */
        int fw=shift_x?(abs(shift_x)+31)&~31:w,fh=shift_y?(abs(shift_y)+31)&~31:h;
        if(fw>w)fw=w;
        if(fh>h)fh=h;
        jobs[0].dst_image_h=image(target->fd,w,h,shift_x<0?w-fw:0,shift_y<0?h-fh:0,fw,fh);
        jobs[0].dst_image_h.color=b->drag_color;count++;
    }
    struct mixer_para *copy=&jobs[count++];copy->op_flag=OP_BITBLT;copy->flag_h=G2D_BLT_NONE_H;
    copy->src_image_h=image(b->drag_source,b->width,b->height,band.x+(dx<0?skip_x:0),band.y+(dy<0?skip_y:0),
                            band.width-skip_x,band.height-skip_y);
    copy->dst_image_h=image(target->fd,w,h,shift_x>0?shift_x:0,shift_y>0?shift_y:0,w-abs(shift_x),h-abs(shift_y));
    DeskLayerTiming timing={0};
    return submit_cards(b,jobs,count,&timing)&&show_band(b,target,band,w,h,alpha);
}
/* Compose four opaque card surfaces into alternating band buffers. This avoids
 * crossfading two sets of text and never writes the buffer currently scanned out. */
static int carousel_frame(Backend *b,const DeskLayerTransition *t,double amount,DeskLayerTiming *timing){
    if(b->carousel[0].fd<0||b->carousel[1].fd<0||t->height!=HOME_DECK_HEIGHT*b->height/HOME_H)return 0;
    Buffer *target=next_band(b);
    uint16_t bg=b->screen.map[(size_t)t->y*b->width];
    unsigned color=rgb565_argb(bg);
    struct mixer_para jobs[5]={0};unsigned count=1;jobs[0].op_flag=OP_FILLRECT;
    jobs[0].dst_image_h=image(target->fd,b->carousel_width,b->carousel_height,0,0,b->carousel_width,b->carousel_height);jobs[0].dst_image_h.color=color;
    int direction=t->direction<0?-1:1,travel=360*b->width/1024;
    DeskLayerRect left=home_scale_rect(home_side_rect(0,1),b->width,b->height);
    DeskLayerRect right=home_scale_rect(home_side_rect(1,1),b->width,b->height);
    DeskLayerRect old_edge=home_scale_rect(home_side_rect(direction<0,0),b->width,b->height);
    DeskLayerRect new_edge=home_scale_rect(home_side_rect(direction>0,0),b->width,b->height);
    /* Direction is already in physical coordinates. Both side surfaces
     * are symmetric about X, but the deck is above the logical midpoint. */
    if(t->inverted){
        left.y=right.y=b->height-left.y-left.height;
        old_edge.y=new_edge.y=b->height-old_edge.y-old_edge.height;
    }
    DeskLayerRect old_dest=old_edge,new_dest=new_edge;
    old_dest.x+=(int)lround(t->from_x*(1-amount)-direction*travel*amount);
    new_dest.x+=(int)lround(direction*travel*(1-amount));
    if(!card_copy(b,target,b->frozen.fd,old_edge,old_dest,t->y,jobs,&count)||!card_copy(b,target,b->screen.fd,new_edge,new_dest,t->y,jobs,&count))return 0;
    DeskLayerRect from=t->old_center,to=direction>0?left:right,incoming=direction>0?right:left;
    from.x+=t->from_x;incoming.x+=t->from_x;
    old_dest=mix_rect(from,to,amount);new_dest=mix_rect(incoming,t->new_center,amount);
    if(amount<.5){
        if(!card_copy(b,target,b->screen.fd,t->new_center,new_dest,t->y,jobs,&count)||!card_copy(b,target,b->frozen.fd,t->old_center,old_dest,t->y,jobs,&count))return 0;
    }else if(!card_copy(b,target,b->frozen.fd,t->old_center,old_dest,t->y,jobs,&count)||!card_copy(b,target,b->screen.fd,t->new_center,new_dest,t->y,jobs,&count))return 0;
    return submit_cards(b,jobs,count,timing)&&show_band(b,target,(DeskLayerRect){0,t->y,b->width,t->height},b->carousel_width,b->carousel_height,255);
}
/* The display engine blends the saved frame at scanout. Animation ticks
 * only change layer geometry/alpha; they never copy the full screen. */
void desk_g2d_thaw(void *backend){
    Backend *b=backend;
    if(!b)return;
    desk_g2d_stop(b);
    if(b->overlay_owned&&b->tab_layer_owned&&!b->transformed){
        struct disp_layer_config2 a=b->overlay,c=b->incoming_tab;
        a.enable=c.enable=0;
        int split=b->split_grid;
        if(split&&!grid_edges(b,0))return;
        if(split||set_pan_pair(b,a,c)){
            b->overlay_owned=0;b->tab_layer_owned=0;
            uint64_t after=desk_millis()+35;
            if(b->drag_native)for(int i=0;i<2;i++)if(b->preview_slot[i]>=0)b->band_safe_at[b->preview_slot[i]]=after;
            if(b->margin_width)b->band_safe_at[b->margin_slot]=after;
            b->spare_after=after;
        }
    }
    retire_tab_layer(b);
    if(b->drag_sync){vsync_events(b,0);b->drag_sync=0;}
    b->drag_width=b->drag_pad=b->drag_native=b->drag_preview=b->grid_turn=b->first_pan=0;
    b->margin_width=b->margin_height=0;
    if(!b->overlay_owned)return;
    /* On expansion the original home stays on UI1 until the new detail is
     * opaque. Publish even if the worker failed before its first frame. */
    if(b->base_pending){
        if(layer_config(b,DISP_LAYER_SET_CONFIG2,&b->base))return;
        b->base_pending=0;b->spare_after=desk_millis()+34;
    }
    struct disp_layer_config2 live={0};live.channel=b->overlay.channel;live.layer_id=b->overlay.layer_id;
    if(layer_config(b,DISP_LAYER_GET_CONFIG2,&live))return;
    if(live.enable&&live.info.id==0x113df){
        live.enable=0;
        /* Restore the incoming native page before retiring the floating
         * surface. Reversing this order would expose the saved old backdrop. */
        if(b->transformed&&!b->expand_staged){
            struct disp_layer_config2 layers[2]={b->base,live};
            if(!set_layers(b,layers,2))return;
            b->spare_after=desk_millis()+34;
        }else if(layer_config(b,DISP_LAYER_SET_CONFIG2,&live))return;
    }
    retire_band(b);
    if(b->expand_staged)b->spare_after=desk_millis()+34;
    b->overlay_owned=b->transformed=0;b->expand_staged=EXPAND_IDLE;
}
static int grid_frame(Backend *b,int travel,int vertical,int live);
int desk_g2d_overlay(void *backend,int x,int y,int w,int h,int dx,int dy,unsigned alpha){
    Backend *b=backend;if(!b||!b->overlay_owned)return 0;
    struct disp_layer_config2 *layer=&b->overlay;
    if(b->drag_native)return grid_frame(b,dx?dx:dy,b->drag_band.height==b->height,
        b->grid_turn||b->drag_source!=b->screen.fd);
    if(b->drag_width)return drag_frame(b,dx,dy,alpha);
    int left=x+dx,top=y+dy;
    if(left<0){x-=left;w+=left;left=0;}if(top<0){y-=top;h+=top;top=0;}
    if(left+w>b->width)w=b->width-left;if(top+h>b->height)h=b->height-top;
    if(w<1||h<1)return 0;
    layer->info.alpha_value=(unsigned char)alpha;
    layer->info.screen_win=(struct disp_rect){left,top,(unsigned)w,(unsigned)h};
    if(layer->info.mode==LAYER_MODE_BUFFER){
        layer->info.fb.crop=(struct disp_rect64){(int64_t)x<<32,(int64_t)y<<32,(int64_t)w<<32,(int64_t)h<<32};
    }
    return layer_config(b,DISP_LAYER_SET_CONFIG2,layer)==0;
}
/* Two opaque, adjoining crops pan the outgoing and incoming native snapshots.
 * Their shared edge lands on the same pixel. The live base owns the footer. */
static void tab_slice(struct disp_layer_config2 *layer,int fd,const DeskLayerTransition *t,
                      int source,int dest,int span){
    int v=t->to_y!=0,w=v?t->width:span,h=v?span:t->height;
    int sx=t->x+(v?0:source),sy=t->y+(v?source:0);
    layer->enable=1;layer->info.alpha_value=255;layer->info.fb.fd=fd;
    layer->info.fb.crop=(struct disp_rect64){(int64_t)sx<<32,(int64_t)sy<<32,(int64_t)w<<32,(int64_t)h<<32};
    layer->info.screen_win=(struct disp_rect){t->x+(v?0:dest),t->y+(v?dest:0),(unsigned)w,(unsigned)h};
}
static void use_adjacent(Backend *b){
    b->incoming_tab=b->overlay;b->incoming_tab.layer_id=b->overlay.layer_id+1;
    b->incoming_tab.info.id=0x113e0;b->incoming_tab.info.zorder=19;
    b->tab_layer_owned=1;
}
static int claim_adjacent(Backend *b){
    if(!b->tab_layer_owned){
        struct disp_layer_config2 free_slot={0};free_slot.channel=b->overlay.channel;free_slot.layer_id=b->overlay.layer_id+1;
        if(!layer_config(b,DISP_LAYER_GET_CONFIG2,&free_slot)&&!free_slot.enable){
            use_adjacent(b);
        }
    }
    return b->tab_layer_owned;
}
/* Only the central band moves. A drag borrows the undisturbed front and a
 * read-only neighbouring tile sheet. Once staged, use the actual front/back
 * pair. Never scale the text or copy the full band on a motion tick. */
static int grid_frame(Backend *b,int travel,int vertical,int live){
    DeskLayerRect band=b->drag_band;
    int size=vertical?band.height:band.width,forward=travel<0;
    DeskPanSlices cuts=desk_pan_slices(size,travel);
    int n=cuts.neighbor_span;
    DeskLayerTransition t={.x=band.x,.y=band.y,.width=band.width,.height=band.height,.to_y=vertical};
    struct disp_layer_config2 outgoing=b->overlay,adjacent=b->incoming_tab;
    if(n==size)outgoing.enable=0;
    /* The borrowed source stays immutable across the staging swap. A
     * committed turn can expose its own blank margin before the swap. */
    else tab_slice(&outgoing,b->drag_source,&t,cuts.source,cuts.dest,cuts.span);
    int slot=b->preview_slot[!forward],preview=slot>=0;
    if(!n)adjacent.enable=0;
    else{
        int fd=live?b->screen.fd:b->carousel[preview?slot:b->margin_slot].fd;
        adjacent.info.fb=outgoing.info.fb;
        tab_slice(&adjacent,fd,&t,cuts.neighbor_source,cuts.neighbor_dest,n);
        if(!live){
            int w=preview?band.width:b->margin_width,h=preview?band.height:b->margin_height;
            if((vertical?h:w)<n)return 0;
            for(int i=0;i<3;i++)adjacent.info.fb.size[i]=(struct disp_rectsz){(unsigned)w,(unsigned)h};
            adjacent.info.fb.crop.x=preview?adjacent.info.fb.crop.x-((int64_t)band.x<<32):0;
            adjacent.info.fb.crop.y=preview?adjacent.info.fb.crop.y-((int64_t)band.y<<32):0;
        }
    }
    if(b->first_pan){
        /* Install both edges and the already displaced pair in one commit.
         * The previous front remains visible if fbdev owns the edge slot. */
        b->overlay=outgoing;b->incoming_tab=adjacent;
        int split=grid_edges(b,1);b->first_pan=0;
        if(split)return 1;
    }
    return set_pan_pair(b,outgoing,adjacent);
}
static void publish_phase(Backend *b,double phase){
    pthread_mutex_lock(&b->playback_lock);
    b->tab_phase=phase;
    pthread_mutex_unlock(&b->playback_lock);
}
static int tab_frame(Backend *b,const DeskLayerTransition *t,double phase){
    int v=t->to_y!=0,w=v?t->height:t->width,n=(int)lround(w*phase),forward=(v?t->to_y:t->to_x)<0;
    n=(n+1)&~1;
    if(n<8)return 1;
    if(n>w-8)n=w-8;
    claim_adjacent(b);
    tab_slice(&b->overlay,b->frozen.fd,t,forward?n:0,forward?0:n,w-n);
    if(b->tab_layer_owned){
        tab_slice(&b->incoming_tab,b->screen.fd,t,forward?0:w-n,forward?w-n:0,n);
        if(!set_pan_pair(b,b->overlay,b->incoming_tab))return 0;
    }else if(layer_config(b,DISP_LAYER_SET_CONFIG2,&b->overlay))return 0;
    publish_phase(b,phase);
    return 1;
}
/* The foreground is sampled from a complete native snapshot. Scaling and
 * blending happen in the DE's independent video channel; no per-frame LVGL
 * layout, new framebuffer allocation or fullscreen G2D composition is needed. */
static int transformed_frame(Backend *b,const DeskLayerTransition *t,double progress){
    DeskLayerRect source={t->x,t->y,t->width,t->height},dest;
    double ease=t->opening?1.0-pow(1.0-progress,3.0):progress*progress;
    double amount=t->opening?ease:1.0-ease,opacity;
    struct disp_layer_config2 layers[2]={b->base,b->overlay};
    if(t->effect==DESK_LAYER_PRESS){
        /* The renderer is drawing into cached RAM. Only crop the immutable
         * front, never the incomplete spare or any adjacent cards. */
        struct disp_layer_config2 tile=b->overlay;
        double lift=.005*motion_press(progress);
        int dx=(int)lround(t->anchor.width*lift),dy=(int)lround(t->anchor.height*lift);
        tile.info.fb.crop=(struct disp_rect64){(int64_t)t->anchor.x<<32,(int64_t)t->anchor.y<<32,
            (int64_t)t->anchor.width<<32,(int64_t)t->anchor.height<<32};
        tile.info.screen_win=(struct disp_rect){t->anchor.x-dx,t->anchor.y-dy,
            (unsigned)(t->anchor.width+2*dx),(unsigned)(t->anchor.height+2*dy)};
        tile.info.alpha_value=255;
        if(layer_config(b,DISP_LAYER_SET_CONFIG2,&tile))return 0;
        b->overlay=tile;return 1;
    }
    if(t->effect==DESK_LAYER_TABS)return tab_frame(b,t,motion_glide(progress,0));
    if(t->effect==DESK_LAYER_CONTENT){
        /* The new scene is already the live base. Fade the held old body above
         * it, clipped to its original viewport. Header and tabs stay live. */
        double phase=motion_glide(progress,0);
        int dx=(int)lround(t->to_x*phase),dy=(int)lround(t->to_y*phase);
        if(dx<0)source.x-=dx;
        if(dy<0)source.y-=dy;
        source.width-=abs(dx);source.height-=abs(dy);
        if(!desk_g2d_overlay(b,source.x,source.y,source.width,source.height,
                             dx,dy,(unsigned)lround(255*(1.0-phase))))return 0;
        publish_phase(b,phase);
        return 1;
    }else if(t->effect==DESK_LAYER_POPOVER){
        /* Both endpoints were computed towards the logical dock and then
         * rotated into scanout coordinates, including portrait side edges. */
        dest=mix_rect(t->anchor,source,amount);
        opacity=amount;
    }else{
        source=(DeskLayerRect){0,0,b->width,b->height};
        amount=motion_expand(progress,t->opening);
        dest=mix_rect(t->anchor,source,amount);
        /* Crossfade at the same physical size in both directions. */
        opacity=motion_detail_alpha(amount);
    }
    layers[0].info.fb.fd=t->opening?b->frozen.fd:b->screen.fd;
    struct disp_layer_config2 *floating=&layers[1];
    floating->enable=1;floating->info.mode=LAYER_MODE_BUFFER;
    floating->info.alpha_mode=1;floating->info.alpha_value=(unsigned char)lround(opacity*255);
    floating->info.fb.fd=t->opening?b->screen.fd:b->frozen.fd;
    floating->info.fb.format=DISP_FORMAT_RGB_565;
    for(int i=0;i<3;i++)floating->info.fb.size[i]=(struct disp_rectsz){(unsigned)b->width,(unsigned)b->height};
    floating->info.fb.crop=(struct disp_rect64){(int64_t)source.x<<32,(int64_t)source.y<<32,(int64_t)source.width<<32,(int64_t)source.height<<32};
    floating->info.screen_win=(struct disp_rect){dest.x,dest.y,(unsigned)dest.width,(unsigned)dest.height};
    if(t->effect==DESK_LAYER_EXPAND&&b->expand_staged){
        /* The backdrop is already correct in both directions. Submitting it
         * again here can stall the first scale step for a whole scanout. */
        if(layer_config(b,DISP_LAYER_SET_CONFIG2,floating))return 0;
        b->transformed=1;
    }else if(!b->transformed){
        b->transformed=1;
        if(!set_layers(b,layers,2))return 0;
    }else if(layer_config(b,DISP_LAYER_SET_CONFIG2,floating))return 0;
    b->overlay=*floating;return 1;
}
/* No LVGL or card state is accessed here. Synchronous glyph rendering and
 * other UI work can run on the other Cortex-A7 while scanout continues. */
static void *play_frames(void *context){
    Backend *b=context;
    DeskLayerTransition t=b->transition;
    DeskLayerTiming result={0};result.carousel=t.carousel;result.effect=t.effect;result.opening=t.opening;
    /* CREATE_TASK imports DMA buffers and copies resolved addresses back.
     * Keep those references for this animation only. No pixels are rendered
     * by CREATE, and APPLY is unnecessary: subsequent one-shot RCQs use these
     * pinned addresses instead of mapping the same multi-megabyte fd per job.
     * All buffers already exist and remain owned until this thread joins.
     * Their ION maps are uncached (allocation flags=0); the sources are static. */
    if(t.carousel&&!b->batch_disabled){
        uint64_t begin=desk_millis();struct mixer_para mapping[3]={0};
        for(int i=0;i<b->band_count;i++){
            mapping[i].op_flag=OP_BITBLT;
            mapping[i].src_image_h=image(i?b->frozen.fd:b->screen.fd,b->width,b->height,0,0,8,8);
            mapping[i].dst_image_h=image(b->carousel[i].fd,b->carousel_width,b->carousel_height,0,0,8,8);
        }
        unsigned long args[2]={(unsigned long)mapping,(unsigned long)b->band_count};
        int id=ioctl(b->engine,G2D_CMD_CREATE_TASK,args);
        if(id>0){
            b->carousel_mapping=(unsigned long)id;
            for(int i=0;i<2;i++)b->mapped_source[i]=mapping[i].src_image_h;
            for(int i=0;i<b->band_count;i++)b->mapped_carousel[i]=mapping[i].dst_image_h;
        }else result.map_failures++;
        result.map_prepare_ms=desk_millis()-begin;
    }
    uint64_t previous=t.start,due=t.start;
    uint64_t previous_sync=t.start*UINT64_C(1000000);
    int synchronized=vsync_events(b,1);
    uint64_t accelerated_at=0;
    double initial_phase=0,initial_slope=0,launch_offset=0;
    double expand_phase=0,expand_time=0;
    const unsigned finish_ms=b->drag_native?22:50;
    for(;;){
        uint64_t timestamp=0;
        if(synchronized){
            timestamp=wait_vsync(b,previous_sync);
            if(timestamp){previous_sync=timestamp;result.vsync_frames++;}
            else{result.sync_timeouts++;vsync_events(b,0);synchronized=0;}
        }
        uint64_t now=desk_millis();
        if(!timestamp&&now<due){desk_sleep((unsigned)(due-now));continue;}
        pthread_mutex_lock(&b->playback_lock);
        int stopping=b->stop,shorten=b->expedite,reverse=b->expand_reverse;
        pthread_mutex_unlock(&b->playback_lock);
        if(stopping)break;
        double elapsed=timestamp?(double)(timestamp-t.start*UINT64_C(1000000))/1000000.0:(double)(now-t.start);
        /* A first vblank 0.2 ms after staging used to submit an essentially
         * invisible copy of the starting pose. Start on a full sample and
         * preserve actual scanout deltas, including missed deadlines. */
        if(t.effect==DESK_LAYER_EXPAND||t.effect==DESK_LAYER_PRESS||t.carousel||
           (t.effect==DESK_LAYER_GRID&&!t.linear)||t.effect==DESK_LAYER_TABS){
            if(!result.frames&&elapsed<1000./DSC_PANEL_HZ)launch_offset=1000./DSC_PANEL_HZ-elapsed;
            elapsed+=launch_offset;
        }
        double progress=fmin(1.0,elapsed/t.duration);
        if(shorten&&!accelerated_at&&elapsed+finish_ms<(unsigned)t.duration){
            accelerated_at=now;initial_phase=progress;
            initial_slope=(double)finish_ms/(t.duration-elapsed);
        }
        if(accelerated_at){
            double u=fmin(1.0,(double)(now-accelerated_at)/finish_ms);
            progress=initial_phase+(1-initial_phase)*u*(initial_slope+(1-initial_slope)*u);
        }
        /* The layer bindings remain fixed. Walk the very same crop and alpha
         * curve backwards, starting at the last successfully submitted pose. */
        if(t.effect==DESK_LAYER_EXPAND&&b->expand_staged){
            progress=motion_expand_step(expand_phase,elapsed-expand_time,t.duration,t.opening,reverse,shorten?finish_ms:0);
            expand_time=elapsed;
        }
        double left=1.0-progress,mix=t.linear?progress:1.0-left*left;
        /* Follow a slow drag without launching at twice the mean speed.
         * The cold-page gutter lead is linear and is handed off below. */
        if(t.effect==DESK_LAYER_GRID&&!t.linear)mix=motion_glide(progress,t.launch);
        int x=(int)lround(t.from_x+(t.to_x-t.from_x)*mix);
        int y=(int)lround(t.from_y+(t.to_y-t.from_y)*mix);
        unsigned alpha=t.opaque?255u:(unsigned)lround(255*left*left);
        int placed;uint64_t compose_start=desk_millis();
        if(t.effect==DESK_LAYER_GRID){
            placed=grid_frame(b,t.to_y?y:x,t.to_y!=0,!t.opaque);
        }else if(t.effect){
            placed=transformed_frame(b,&t,progress);
        }else if(t.carousel){
            double eased=motion_glide(progress,t.launch);
            placed=carousel_frame(b,&t,eased,&result);
        }else if(!t.opaque&&b->overlay.channel==1){
            /* Two layers on one input cannot crossfade independently. Uncover
             * the incoming frame with an opaque slide and release the last pixel. */
            alpha=255;
            double s=progress*progress*(3-2*progress);
            if(t.to_x!=t.from_x)x=(int)lround(t.from_x+((t.to_x<t.from_x?-b->width:b->width)-t.from_x)*s);
            else y=(int)lround(t.from_y+((t.to_y>t.from_y?t.height:-t.height)-t.from_y)*s);
            if(progress>=1.0){
                struct disp_layer_config2 hidden=b->overlay;hidden.enable=0;
                placed=layer_config(b,DISP_LAYER_SET_CONFIG2,&hidden)==0;
            }else if(t.to_x==t.from_x&&t.to_y==t.from_y){
                int remaining=(int)ceil(t.height*(1.0-s));
                placed=desk_g2d_overlay(b,t.x,t.y,t.width,remaining,0,0,255);
            }else{
                if(x<=-b->width)x=1-b->width;if(x>=b->width)x=b->width-1;
                int crop=abs(y);if(crop>=t.height)crop=t.height-1;
                int src_y=t.y+(y<0?crop:0);
                placed=desk_g2d_overlay(b,t.x,src_y,t.width,t.height-crop,x,y<0?-crop:crop,255);
            }
        }else placed=desk_g2d_overlay(b,t.x,t.y,t.width,t.height,x,y,alpha);
        if(!placed){result.failed=1;break;}
        now=desk_millis();
        uint64_t compose=now-compose_start;result.compose_total+=compose;if(compose>result.compose_max)result.compose_max=compose;
        if(!result.first_change&&(t.effect||x!=t.from_x||y!=t.from_y||alpha!=255))result.first_change=now;
        if(now-previous>result.max_gap)result.max_gap=now-previous;
        if(t.effect==DESK_LAYER_GRID&&now>previous){
            int last=result.frames?result.x+result.y:t.from_x+t.from_y;
            result.pan_speed=(double)(x+y-last)/(now-previous);
        }
        result.frames++;result.x=x;result.y=y;result.end=previous=now;
        if(t.effect==DESK_LAYER_EXPAND&&b->expand_staged){
            expand_phase=progress;
            result.opening=reverse?!t.opening:t.opening;
            if(reverse?progress<=0:progress>=1)break;
        }else if(progress>=1.0)break;
        due=motion_next(t.start,now);
    }
    if(synchronized)vsync_events(b,0);
    if(b->carousel_mapping){
        unsigned long args[1]={b->carousel_mapping};
        if(ioctl(b->engine,G2D_CMD_TASK_DESTROY,args))result.map_failures++;
        b->carousel_mapping=0;
    }
    pthread_mutex_lock(&b->playback_lock);
    b->timing=result;b->finished=1;
    pthread_mutex_unlock(&b->playback_lock);
    return NULL;
}
int desk_g2d_play(void *backend,const DeskLayerTransition *transition){
    Backend *b=backend;
    if(!b||!b->overlay_owned||b->player_valid)return 0;
    if(transition->effect==DESK_LAYER_PRESS){
        DeskLayerRect a=transition->anchor;
        if(b->expand_staged!=EXPAND_OPEN||b->base_pending||a.width<32||a.height<32||
           (a.x&1)||a.x<12||a.y<12||a.x+a.width>b->width-12||a.y+a.height>b->height-12)return 0;
    }
    b->transition=*transition;b->finished=b->stop=b->expedite=b->expand_reverse=0;b->tab_phase=0;
    if(b->drag_sync){vsync_events(b,0);b->drag_sync=0;}
    if(b->transition.carousel&&(b->carousel[0].fd<0||b->carousel[1].fd<0||b->overlay.channel!=0))b->transition.carousel=0;
    if(b->transition.effect==DESK_LAYER_GRID&&!b->drag_native)b->transition.effect=DESK_LAYER_FADE;
    if(b->transition.effect&&b->transition.effect!=DESK_LAYER_TABS&&b->transition.effect!=DESK_LAYER_GRID&&b->overlay.channel!=0)b->transition.effect=DESK_LAYER_FADE;
    if(b->transition.carousel)b->drag_width=0;
    if(pthread_create(&b->player,NULL,play_frames,b))return 0;
    b->player_valid=1;return 1;
}
/* An opening sheet uses the old frame as its background. Copy only the
 * changed highlight spans from cached RGB565, on the LVGL thread. The frame
 * player only changes overlay geometry and never reads the CPU mapping. */
void desk_g2d_sync_dock(void *backend,const uint16_t *pixels,DeskLayerRect dirty){
    Backend *b=backend;
    if(!b||!b->player_valid||!pixels||!b->frozen.map||
       b->transition.effect!=DESK_LAYER_POPOVER||!b->transition.opening)return;
    DeskLayerRect dock=b->transition.dock;
    int x0=dirty.x,y0=dirty.y,x1=x0+dirty.width,y1=y0+dirty.height;
    if(x0<dock.x)x0=dock.x;
    if(y0<dock.y)y0=dock.y;
    if(x1>dock.x+dock.width)x1=dock.x+dock.width;
    if(y1>dock.y+dock.height)y1=dock.y+dock.height;
    if(x1<=x0||y1<=y0||x0<0||y0<0||x1>b->width||y1>b->height)return;
    for(int y=y0;y<y1;y++){
        size_t at=(size_t)y*b->width+x0;
        memcpy(b->frozen.map+at,pixels+at,(size_t)(x1-x0)*sizeof(*pixels));
    }
}
double desk_g2d_tab_phase(void *backend){
    Backend *b=backend;
    pthread_mutex_lock(&b->playback_lock);
    double phase=b->tab_phase;
    pthread_mutex_unlock(&b->playback_lock);
    return phase;
}
int desk_g2d_target_expand(void *backend,int opening){
    Backend *b=backend;
    if(!b||!b->player_valid||!b->expand_staged||b->transition.effect!=DESK_LAYER_EXPAND)return 0;
    pthread_mutex_lock(&b->playback_lock);
    int active=!b->finished&&!b->stop;
    if(active){b->expand_reverse=opening!=b->transition.opening;b->expedite=0;}
    pthread_mutex_unlock(&b->playback_lock);
    return active;
}
/* Called only after the final frame. Restore the original front as the
 * scanout owner before thaw retires the floating layer. No pixel copy. */
int desk_g2d_rebase_expand(void *backend,uint16_t **scanout){
    Backend *b=backend;
    if(!b||!b->player_valid||!b->expand_staged||b->transition.effect!=DESK_LAYER_EXPAND)return 0;
    desk_g2d_stop(b);
    if(b->timing.failed||b->timing.opening==b->transition.opening)return 0;
    Buffer retired=b->screen;b->screen=b->frozen;b->frozen=retired;
    b->base.info.fb.fd=b->screen.fd;b->base_pending=1;*scanout=b->screen.map;
    return 1;
}
void desk_g2d_expedite(void *backend){
    Backend *b=backend;if(!b||!b->player_valid)return;
    pthread_mutex_lock(&b->playback_lock);
    b->expedite=1;
    pthread_mutex_unlock(&b->playback_lock);
}
int desk_g2d_finished(void *backend,DeskLayerTiming *timing){
    Backend *b=backend;
    if(!b||!b->player_valid)return 0;
    pthread_mutex_lock(&b->playback_lock);
    int finished=b->finished;
    if(finished)*timing=b->timing;
    pthread_mutex_unlock(&b->playback_lock);
    return finished;
}
void desk_g2d_stop(void *backend){
    Backend *b=backend;
    if(!b||!b->player_valid)return;
    pthread_mutex_lock(&b->playback_lock);
    b->stop=1;
    pthread_mutex_unlock(&b->playback_lock);
    pthread_join(b->player,NULL);b->player_valid=0;
}
void desk_g2d_end_lead(void *backend,DeskLayerTiming *timing){
    Backend *b=backend;
    desk_g2d_stop(b);
    *timing=b->timing;
}
static int spare_buffer(Backend *b){
    if(b->tv_compact)return 0;
    if(b->frozen.fd>=0)return 1;
    int ion=open("/dev/ion",O_RDWR|O_CLOEXEC);if(ion<0)return 0;
    int ok=allocate(ion,&b->frozen,b->screen.bytes);
    close(ion);return ok;
}
static void wait_for_retired_frame(Backend *b){
    uint64_t now=desk_millis();
    if(now<b->spare_after)desk_sleep((unsigned)(b->spare_after-now));
}
/* During Prepare the waiting page is static. Scan out a small copy on UI1
 * so VI can allocate reference pictures before its first frame. The caller
 * suspends LVGL until the original surface has been restored after waitpid. */
int desk_g2d_tv_park(void *backend,int park,uint16_t **pixels){
    Backend *b=backend;
    if(!b||!b->active||!b->tv_compact||!pixels||!b->screen.map)return 0;
    if(park==b->tv_parked)return 1;
    if(b->width%4||b->height%4)return 0;
    int w=park?b->width/4:b->width,h=park?b->height/4:b->height;
    Buffer next={.fd=-1};
    int ion=open("/dev/ion",O_RDWR|O_CLOEXEC);
    if(ion<0)return 0;
    int ok=allocate(ion,&next,(size_t)w*h*2);close(ion);
    if(!ok)return 0;
    if(park){
        for(int y=0;y<h;y++)for(int x=0;x<w;x++)
            next.map[y*w+x]=b->screen.map[(4*y+2)*b->width+4*x+2];
    }else{
        for(int y=0;y<h;y++)for(int x=0;x<w;x++)
            next.map[y*w+x]=b->screen.map[(y/4)*(w/4)+x/4];
    }
    __sync_synchronize();
    struct disp_layer_config2 layer=b->base;
    layer.enable=1;layer.info.fb.fd=next.fd;
    for(int i=0;i<3;i++)layer.info.fb.size[i]=(struct disp_rectsz){w,h};
    layer.info.fb.crop=(struct disp_rect64){0,0,(int64_t)w<<32,(int64_t)h<<32};
    if(layer_config(b,DISP_LAYER_SET_CONFIG2,&layer)){
        munmap(next.map,next.bytes);close(next.fd);return 0;
    }
    desk_sleep(42);
    munmap(b->screen.map,b->screen.bytes);close(b->screen.fd);
    b->screen=next;b->base=layer;b->tv_parked=park;
    /* Tina retires the previous dma-buf on the next commit after vblank,
     * not on close(). Retire the large UI before budgeting the decoder.
     * On failure the first commit still owns the valid waiting surface. */
    if(park)layer_config(b,DISP_LAYER_SET_CONFIG2,&layer);
    *pixels=park?NULL:next.map;
    return 1;
}
/* The receiver needs one static RGB plane until VI delivers a frame.
 * Retire only unused buffers, after the animation worker and scanout finish. */
int desk_g2d_tv(void *backend,int compact){
    Backend *b=backend;
    if(!b||!b->active)return 0;
    if(b->tv_compact==compact)return 1;
    if(compact){
        desk_g2d_thaw(b);
        if(b->player_valid||b->overlay_owned||b->split_grid||b->tab_layer_owned||b->ripple_radius)return 0;
        wait_for_retired_frame(b);
        b->tv_compact=1;
        release_carousel(b);
        if(b->frozen.map)munmap(b->frozen.map,b->frozen.bytes);
        if(b->frozen.fd>=0)close(b->frozen.fd);
        b->frozen=(Buffer){.fd=-1};
    }else{
        b->tv_compact=0;
        allocate_carousel(b);
    }
    return 1;
}
enum { COPY_FRONT, HOLD_FRONT, HOLD_GRID, HOLD_LAUNCH };
static int freeze(Backend *b,int solid,int borrow_front,int x,int y,int width,int height){
    if(!b||!b->active)return 0;
    struct disp_layer_config2 *layer=&b->overlay;
    desk_g2d_thaw(b);
    /* Unscaled native drags use the RGB UI channel. Never send RGB page
     * crops through the decoder's VI scaler when these two slots are free. */
    int pair_free=0;
    if(borrow_front==HOLD_GRID){
        struct disp_layer_config2 a={.channel=1,.layer_id=2},c={.channel=1,.layer_id=3};
        pair_free=!layer_config(b,DISP_LAYER_GET_CONFIG2,&a)&&!a.enable&&
                  !layer_config(b,DISP_LAYER_GET_CONFIG2,&c)&&!c.enable;
    }
    /* A native grid already has two verified adjacent UI slots. Avoid
     * querying all four video slots and re-reading the same UI slots. */
    int channel=pair_free?1:free_mixer_channel(b);
    int slot=channel==0?0:2;
    if(borrow_front==HOLD_LAUNCH&&channel!=0)return 0;
    if(!pair_free){
        memset(layer,0,sizeof(*layer));layer->channel=channel;layer->layer_id=slot;
        if(layer_config(b,DISP_LAYER_GET_CONFIG2,layer)||layer->enable)return 0;
    }
    memset(layer,0,sizeof(*layer));layer->channel=channel;layer->layer_id=slot;layer->enable=1;
    layer->info.id=0x113df;layer->info.zorder=18;layer->info.alpha_mode=1;
    if(solid){layer->info.mode=LAYER_MODE_COLOR;layer->info.color=0xff000000;}
    else{
        if(!spare_buffer(b))return 0;
        if(!borrow_front){
            wait_for_retired_frame(b);
            g2d_blt_h copy={0};copy.flag_h=G2D_BLT_NONE_H;
            copy.src_image_h=image(b->screen.fd,b->width,b->height,0,0,b->width,b->height);
            copy.dst_image_h=image(b->frozen.fd,b->width,b->height,0,0,b->width,b->height);
            if(ioctl(b->engine,G2D_CMD_BITBLT_H,&copy))return 0;
        }
        layer->info.mode=LAYER_MODE_BUFFER;struct disp_fb_info2 *fb=&layer->info.fb;
        fb->fd=borrow_front?b->screen.fd:b->frozen.fd;fb->format=DISP_FORMAT_RGB_565;fb->color_space=DISP_BT709_F;
        fb->trd_right_fd=fb->metadata_fd=-1;
        for(int i=0;i<3;i++)fb->size[i]=(struct disp_rectsz){(unsigned)b->width,(unsigned)b->height};
    }
    b->overlay_owned=1;
    /* For opening, reserve VI without presenting the home twice. For
     * closing it must already cover the base before we publish home. */
    if(borrow_front==HOLD_LAUNCH)return 1;
    /* Borrowed grid: the source is already the live front. Stage its crop
     * in memory; submitting it above the same front would read the entire
     * band twice before grid_edges installs the disjoint rectangles. */
    if(borrow_front==HOLD_GRID&&channel==1){
        layer->info.alpha_value=255;
        layer->info.screen_win=(struct disp_rect){x,y,(unsigned)width,(unsigned)height};
        layer->info.fb.crop=(struct disp_rect64){(int64_t)x<<32,(int64_t)y<<32,(int64_t)width<<32,(int64_t)height<<32};
        if(pair_free)use_adjacent(b);
        return 1;
    }
    if(!desk_g2d_overlay(b,x,y,width,height,0,0,solid==2?0:255)){desk_g2d_thaw(b);return 0;}
    return 1;
}
int desk_g2d_freeze(void *backend,int solid){
    Backend *b=backend;return b?freeze(b,solid,COPY_FRONT,0,0,b->width,b->height):0;
}
int desk_g2d_hold_page(void *backend,int x,int y,int width,int height){
    Backend *b=backend;
    if(!b||!b->active)return 0;
    if(!b->overlay_owned)return freeze(b,0,HOLD_FRONT,x,y,width,height);
    /* While dragging, the source is still the intact native front. */
    return !b->player_valid&&b->overlay.info.mode==LAYER_MODE_BUFFER&&
        (b->drag_width?b->drag_source==b->screen.fd:b->overlay.info.fb.fd==b->screen.fd);
}
int desk_g2d_hold_expand(void *backend,int opening){
    Backend *b=backend;
    if(!b||b->overlay_owned||!freeze(b,0,opening?HOLD_LAUNCH:HOLD_FRONT,0,0,b->width,b->height))return 0;
    if(!b->overlay.channel)b->expand_staged=opening?EXPAND_OPEN:EXPAND_CLOSE;
    return 1;
}
static int start_grid(Backend *b){
    /* VI was submitted by freeze. Portrait or busy fbdev: publish just the
     * staged UI crop if the four-slot layout cannot be used. */
    if(b->overlay.channel!=1||grid_edges(b,1)||!layer_config(b,DISP_LAYER_SET_CONFIG2,&b->overlay))return 1;
    desk_g2d_thaw(b);
    return 0;
}
/* Wheel, pager and timer have a committed destination. Borrow the native
 * front/back pair directly; no gesture, RLE preview or margin is needed. */
int desk_g2d_hold_grid(void *backend,int x,int y,int width,int height){
    Backend *b=backend;
    if(!b||b->overlay_owned||!freeze(b,0,HOLD_GRID,x,y,width,height))return 0;
    if(!claim_adjacent(b)){desk_g2d_thaw(b);return 0;}
    b->drag_band=(DeskLayerRect){x,y,width,height};
    b->preview_slot[0]=b->preview_slot[1]=-1;
    b->drag_source=b->screen.fd;b->drag_native=b->grid_turn=1;
    return start_grid(b);
}
int desk_g2d_present(void *backend,const uint16_t *pixels,uint16_t **scanout){
    Backend *b=backend;
    if(!b||!b->active||!spare_buffer(b))return 0;
    /* During a reminder the native frame is the static foreground source and
     * the transition spare belongs to the ripple compositor. */
    if(b->ripple_radius){memcpy(b->screen.map,pixels,b->screen.bytes);__sync_synchronize();*scanout=b->screen.map;return 1;}
    /* The continuous drag worker owns both overlay structs. It reads only
     * drag_source (the old front) and the independent preview, never the spare. */
    if(b->drag_native){if(b->drag_source!=b->screen.fd)return 0;}
    else if(b->overlay_owned&&b->overlay.info.mode==LAYER_MODE_BUFFER&&b->overlay.info.fb.fd==b->frozen.fd)return 0;
    wait_for_retired_frame(b);
    memcpy(b->frozen.map,pixels,b->screen.bytes);
    __sync_synchronize();
    struct disp_layer_config2 base=b->base;base.info.fb.fd=b->frozen.fd;
    /* Keep both edges pinned to the old front until the four-slot handoff. */
    /* An opening holds only a descriptor; its first configured crop is
     * already moving. A close holds a full-size visible snapshot. */
    b->base_pending=b->expand_staged==EXPAND_OPEN;
    if(!b->base_pending&&!b->split_grid&&layer_config(b,DISP_LAYER_SET_CONFIG2,&base))return 0;
    Buffer retired=b->screen;b->screen=b->frozen;b->frozen=retired;
    b->base=base;b->spare_after=desk_millis()+34;*scanout=b->screen.map;
    return 1;
}
/* Decode just the visible rows into the spare strip once per snapshot. A
 * portrait band does not fit that allocation: it uses the theme backdrop. */
static int prepare_neighbor(Backend *b,DeskLayerRect r,const DeskDragPage *preview,int slot){
    Buffer *dst=&b->carousel[slot];
    if(!preview->runs||!dst->map||r.x||r.width!=b->width||r.y<0||r.y+r.height>b->height||
       dst->bytes<(size_t)r.width*r.height*2||desk_millis()<b->band_safe_at[slot])return 0;
    b->preview_key[slot]=0;
    size_t first=(size_t)r.width*r.y,last=first+(size_t)r.width*r.height,at=0;
    for(unsigned i=0;i<preview->count&&at<last;i++){
        uint32_t run=preview->runs[i];size_t end=at+(run>>16);
        if(end>first){
            size_t begin=at>first?at:first,n=(end<last?end:last)-begin;
            uint16_t *p=dst->map+(begin-first),value=(uint16_t)run;
            for(size_t j=0;j<n;j++)p[j]=value;
        }
        at=end;
    }
    __sync_synchronize();
    if(at<last)return 0;
    b->preview_band[slot]=r;
    b->preview_key[slot]=preview->key;
    return 1;
}
static int resident(const Backend *b,DeskLayerRect band,uint64_t key){
    /* A page generation identifies the full raster, not the rows decoded into
     * this slot. Never expose untouched rows or reuse a different crop. */
    if(key)for(int i=0;i<2;i++)if(b->preview_key[i]==key){
        DeskLayerRect p=b->preview_band[i];
        if(p.x==band.x&&p.y==band.y&&p.width==band.width&&p.height==band.height)return i;
    }
    return -1;
}
/* Do not hold RLE pointers: saving a new snapshot can free one at any time.
 * Only decode one missing side per idle pass; keep the opposite side intact. */
static int load_side(Backend *b,DeskLayerRect band,const DeskDragPreview *grid,int side){
    const DeskDragPage *page=&grid->side[side];
    if(!page->key||resident(b,band,page->key)>=0)return 0;
    int keep=resident(b,band,grid->side[!side].key);
    for(int i=0;i<2;i++)if(i!=keep&&prepare_neighbor(b,band,page,i))return 1;
    return 0;
}
static int prepare_margin(Backend *b);
void desk_g2d_warm_grid(void *backend,DeskLayerRect band,const DeskDragPreview *grid,uint16_t bg){
    Backend *b=backend;
    if(!b||!b->active||b->overlay_owned||b->player_valid||b->ripple_radius||b->band_count<2)return;
    if(load_side(b,band,grid,0)||load_side(b,band,grid,1))return;
    for(int i=0;i<2;i++)b->preview_slot[i]=resident(b,band,grid->side[i].key);
    if(b->preview_slot[0]<0||b->preview_slot[1]<0){
        b->drag_band=band;b->drag_color=rgb565_argb(bg);
        prepare_margin(b);
    }
}
/* On this display mixer, mixing a COLOR layer with a cropped RGB layer on
 * channel zero produces scanout errors. Fill an unused RGB strip just once. */
static int prepare_margin(Backend *b){
    DeskLayerRect band=b->drag_band;
    int vertical=band.height==b->height;
    int size=vertical?band.height:band.width,cross=vertical?band.width:band.height;
    int slot=-1,span=0;uint64_t now=desk_millis();
    for(int i=0;i<b->band_count;i++){
        if(i==b->preview_slot[0]||i==b->preview_slot[1]||now<b->band_safe_at[i])continue;
        int fit=(int)(b->carousel[i].bytes/(2*cross));
        if(fit>size/2)fit=size/2;
        fit&=~7;
        if(fit>span){slot=i;span=fit;}
    }
    if(slot<0||span<size*5/16)return 0;
    int w=vertical?band.width:span,h=vertical?span:band.height;
    /* ARGB is opaque (high byte FF). Raster generations start at one.
     * This slot is invalidated by every other writer, including single mode. */
    uint64_t key=((uint64_t)b->drag_color<<32)|((uint64_t)w<<16)|(unsigned)h;
    if(b->preview_key[slot]!=key){
        b->preview_key[slot]=0;
        g2d_fillrect_h fill={.dst_image_h=image(b->carousel[slot].fd,w,h,0,0,w,h)};
        fill.dst_image_h.color=b->drag_color;
        if(ioctl(b->engine,G2D_CMD_FILLRECT_H,&fill))return 0;
        b->preview_key[slot]=key;
    }
    b->margin_slot=slot;b->margin_width=w;b->margin_height=h;return 1;
}
int desk_g2d_begin_drag(void *backend,int x,int y,int width,int height,uint16_t bg,DeskDragPreview *grid){
    Backend *b=backend;
    uint64_t begin=desk_millis();
    if(!b||b->overlay_owned||!freeze(b,0,grid?HOLD_GRID:HOLD_FRONT,x,y,width,height))return 0;
    if(grid)grid->claim_ms=(unsigned)(desk_millis()-begin);
    if(!grid&&b->overlay.channel!=0){desk_g2d_thaw(b);return 0;}
    b->drag_band=(DeskLayerRect){x,y,width,height};
    /* The landscape deck fits the carousel exactly. For a quarter turn,
     * fit both dimensions into the same allocation, preserving the aspect. */
    double scale=fmin(.75,sqrt((double)b->carousel_width*b->carousel_height/((double)width*height)));
    b->drag_width=(int)(width*scale)&~1;b->drag_height=(int)(height*scale)&~1;
    b->drag_source=b->screen.fd;b->drag_color=rgb565_argb(bg);
    if(grid&&claim_adjacent(b)){
        b->margin_width=b->margin_height=0;
        int side=grid->direction>0;
        grid->warm=resident(b,b->drag_band,grid->side[side].key)>=0;
        if(!grid->warm)load_side(b,b->drag_band,grid,side);
        for(int i=0;i<2;i++)b->preview_slot[i]=resident(b,b->drag_band,grid->side[i].key);
        b->drag_preview=b->preview_slot[0]>=0?(b->preview_slot[1]>=0?2:-1):(b->preview_slot[1]>=0?1:0);
        if(b->drag_preview==2||prepare_margin(b)){
            grid->direction=b->drag_preview;
            grid->margin=height==b->height?b->margin_height:b->margin_width;
            b->drag_native=1;
            uint64_t ready=desk_millis();
            grid->preview_ms=(unsigned)(ready-begin)-grid->claim_ms;
            if(b->overlay.channel==1)b->first_pan=1;
            else if(!start_grid(b))return 0;
            grid->commit_ms=(unsigned)(desk_millis()-ready);
        }
        else{retire_tab_layer(b);b->drag_preview=0;}
    }
    if(!b->drag_native){
        if(b->overlay.channel){
            desk_g2d_thaw(b);
            if(!freeze(b,0,HOLD_FRONT,x,y,width,height)||b->overlay.channel){desk_g2d_thaw(b);return 0;}
            b->drag_width=(int)(width*scale)&~1;b->drag_height=(int)(height*scale)&~1;
        }
        if(b->carousel[0].fd<0||b->carousel[1].fd<0){desk_g2d_thaw(b);return 0;}
        b->drag_pad=prepare_strip(b);
    }
    b->drag_sync_ms=desk_millis();b->drag_sync=vsync_events(b,1);
    return b->drag_preview?DESK_DRAG_PREVIEW:b->drag_native?DESK_DRAG_NATIVE:DESK_DRAG_BUFFER;
}
void *desk_g2d_open(int width,int height,uint16_t **screen,int defer,char *error){
    Backend *b=calloc(1,sizeof(*b));
    if(!b)return NULL;
    if(pthread_mutex_init(&b->playback_lock,NULL)){free(b);return NULL;}
    b->disp=b->engine=b->screen.fd=b->frozen.fd=b->carousel[0].fd=b->carousel[1].fd=b->carousel[2].fd=-1;
    b->vsync=-1;
    b->width=width;b->height=height;
    int ion=open("/dev/ion",O_RDWR|O_CLOEXEC);
    b->disp=open("/dev/disp",O_RDWR|O_CLOEXEC);
    b->engine=open("/dev/g2d",O_RDWR|O_CLOEXEC);
    if(ion<0||b->disp<0||b->engine<0||!allocate(ion,&b->screen,(size_t)width*height*2))goto fail;
    memset(b->screen.map,0,b->screen.bytes);
    /* Only moving card previews use 3/4-size textures. The settled screen,
     * dock, text and live card updates retain the full native resolution. */
    b->carousel_width=width*3/4;b->carousel_height=(HOME_DECK_HEIGHT*height/HOME_H)*3/4;
    /* A verified boot frame is already visible on fb0. Keep the new buffer
     * private until the first full LVGL draw has finished. */
    if(!defer&&!desk_g2d_activate(b,1))goto fail;
    b->vsync=open_vsync();
    close(ion);*screen=b->screen.map;return b;
fail:
    if(ion>=0)close(ion);
    snprintf(error,DESK_ERR,"G2D/ION unavailable or display layer occupied; using fbdev CPU flush");
    desk_g2d_close(b);return NULL;
}
void desk_g2d_close(void *backend){
    Backend *b=backend;if(!b)return;
    ripple_release(b);
    if(b->active)desk_g2d_activate(b,0);
    cast_release(&b->cast_panel);
    release_carousel(b);
    if(b->frozen.map)munmap(b->frozen.map,b->frozen.bytes);
    if(b->frozen.fd>=0)close(b->frozen.fd);
    if(b->screen.map)munmap(b->screen.map,b->screen.bytes);
    if(b->screen.fd>=0)close(b->screen.fd);
    if(b->engine>=0)close(b->engine);
    if(b->vsync>=0)close(b->vsync);
    if(b->disp>=0)close(b->disp);
    pthread_mutex_destroy(&b->playback_lock);free(b);
}
