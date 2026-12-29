/* The CUR1 worker only stages the newest hotspot and shape. Video can take
 * pointer_lock under mx, but the cursor thread never needs the decoder lock. */
#include <pthread.h>
#include "video.h"
#include "native_scanout.h"
#include "cursor_geometry.h"
static pthread_mutex_t pointer_lock=PTHREAD_MUTEX_INITIALIZER;
enum { SIDE=CURSOR_MAX, BUFFER_COUNT=3, CURSOR_PERIOD_US=16667, VIDEO_GRACE_US=21000 };
static struct {
    uint32_t *buf[BUFFER_COUNT],shape[SIDE*SIDE];
    uintptr_t address[BUFFER_COUNT];
    int active,granted,visible,ready,slot,deg,dirty,error,direct,pending,anchored,video_bound;
    unsigned width,height,hx,hy,x,y,updates,shapes,rx,batch,timer,merged,lag;
    uint64_t video_us,present_us,received_us,deadline_us;
} pointer;

static uint64_t pointer_us(void){
    struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);
    return (uint64_t)t.tv_sec*1000000+t.tv_nsec/1000;
}
/* Only buffers allocated here and pinned until monitor_close are eligible.
 * Reject fb0's reserved range, wraparound and non-roundtripping mappings. */
static uintptr_t scanout_iova(void *buf,size_t bytes){
    const size_t last=bytes-1;
    if(!mem->ve_get_phyaddr||!mem->ve_get_viraddr)return 0;
    uintptr_t addr=(uintptr_t)CdcMemGetPhysicAddress(mem,buf);
    if((addr&15)||addr<2048u*1536u*4u||addr>UINT32_MAX-last)return 0;
    if(CdcMemGetVirtualAddress(mem,(void*)addr)!=buf||
       CdcMemGetVirtualAddress(mem,(void*)(addr+last))!=(uint8_t*)buf+last)return 0;
    return addr;
}
static int set_layers(int fd,struct disp_layer_config *layers,unsigned count){
    unsigned long args[4]={0,(unsigned long)layers,count,0};
    return ioctl(fd,DISP_LAYER_SET_CONFIG,args);
}

/* DE2 expands the UI pipe to the union of the HUD and sprite on every
 * move. Large changes of that rectangle underrun the 2048x1536 output even
 * when video is healthy. A transparent constant fixes the pipe at native
 * size only over VI video. Never stack it over fb0: the T113 mixer
 * replaces the entire RGB565 menu/desktop with black in that combination. */
static struct disp_layer_config cursor_bounds_config(void){
    struct disp_layer_config layer={.channel=1,.layer_id=UI_BOUNDS_LAYER,.enable=1};
    layer.info.id=0x113e1;layer.info.zorder=21;
    layer.info.mode=LAYER_MODE_COLOR;layer.info.color=0;
    layer.info.alpha_mode=1;layer.info.alpha_value=0;
    layer.info.screen_win=(struct disp_rect){0,0,2048,1536};
    layer.info.fb.size[0]=(struct disp_rectsz){2048,1536};
    layer.info.fb.crop.width=(int64_t)2048<<32;
    layer.info.fb.crop.height=(int64_t)1536<<32;
    return layer;
}
static int cursor_bounds_valid(void){
    struct disp_layer_config check={.channel=1,.layer_id=UI_BOUNDS_LAYER};
    unsigned long args[4]={0,(unsigned long)&check,1,0};
    return ioctl(dev,DISP_LAYER_GET_CONFIG,args)==0&&check.enable&&
        check.info.id==0x113e1&&check.info.mode==LAYER_MODE_COLOR&&
        !check.info.alpha_value&&check.info.screen_win.width==2048&&
        check.info.screen_win.height==1536;
}
static int pointer_bounds_layer(int enable){
    if(pointer.anchored==enable)return 1;
    struct disp_layer_config layer={.channel=1,.layer_id=UI_BOUNDS_LAYER,.enable=enable};
    struct disp_layer_config check={.channel=1,.layer_id=UI_BOUNDS_LAYER};
    unsigned long args[4]={0,(unsigned long)&check,1,0};
    if(ioctl(dev,DISP_LAYER_GET_CONFIG,args)<0)return 0;
    if(!enable){
        if(check.enable&&check.info.id==0x113e1){
            if(set_layers(dev,&layer,1)<0||ioctl(dev,DISP_LAYER_GET_CONFIG,args)<0||
               (check.enable&&check.info.id==0x113e1))return 0;
        }
        pointer.anchored=0;return 1;
    }
    if(check.enable)return 0;
    layer=cursor_bounds_config();
    if(set_layers(dev,&layer,1)<0)return 0;
    pointer.anchored=1;
    return cursor_bounds_valid();
}

static int pointer_build(struct disp_layer_config2 *layer){
    if(!pointer.granted||!pointer.ready||!pointer.visible||!pointer.width)return 0;
    const int deg=pointer.deg,w=pointer.width,h=pointer.height;
    if(pointer.dirty){
        pointer.slot=(pointer.slot+1)%BUFFER_COUNT;
        uint32_t *dst=pointer.buf[pointer.slot];
        for(int y=0;y<h;y++)for(int x=0;x<w;x++){
            int u,v;pointer_rotate(deg,w,h,x,y,&u,&v);
            dst[v*SIDE+u]=pointer.shape[y*w+x];
        }
        CdcMemFlushCache(mem,dst,SIDE*SIDE*4);
        pointer.dirty=0;
    }
    struct pointer_rect r=pointer_bounds(deg,pointer.x,pointer.y,w,h,pointer.hx,pointer.hy);
    if(pointer.direct)pointer_scanout_guard(&r,deg,w,h,pointer.hx,pointer.hy);
    if(r.w<=0||r.h<=0)return 0;
    layer->enable=1;layer->info.mode=LAYER_MODE_BUFFER;layer->info.zorder=24;
    layer->info.alpha_mode=0;layer->info.alpha_value=255;
    layer->info.screen_win=(struct disp_rect){r.x,r.y,r.w,r.h};
    struct disp_fb_info2 *fb=&layer->info.fb;
    fb->trd_right_fd=fb->metadata_fd=-1;fb->format=DISP_FORMAT_ARGB_8888;
    fb->size[0]=(struct disp_rectsz){SIDE,SIDE};
    fb->crop.x=(int64_t)r.u<<32;fb->crop.y=(int64_t)r.v<<32;
    fb->crop.width=(int64_t)r.w<<32;fb->crop.height=(int64_t)r.h<<32;
    return 1;
}

/* One apply for both planes. This BSP remaps the fd for *every* CONFIG2
 * even if only X/Y changed. Moving a pinned sprite needs no new mapping. */
static int pointer_commit(int fd,struct disp_layer_config *video){
    struct disp_layer_config2 src={.channel=1,.layer_id=UI_CURSOR_LAYER};
    int show=pointer_build(&src);
    if(!show&&!pointer.active){
        pointer.pending=0;
        return !video||set_layers(fd,video,1)>=0;
    }
    if(pointer.direct){
        struct disp_layer_config pair[2]={0},*layer=&pair[video!=NULL];
        if(video)pair[0]=*video;
        layer->channel=1;layer->layer_id=UI_CURSOR_LAYER;layer->enable=show;
        if(show){
            layer->info.mode=src.info.mode;layer->info.zorder=src.info.zorder;
            layer->info.alpha_mode=src.info.alpha_mode;layer->info.alpha_value=src.info.alpha_value;
            layer->info.screen_win=src.info.screen_win;
            layer->info.fb.addr[0]=pointer.address[pointer.slot];
            layer->info.fb.format=src.info.fb.format;
            layer->info.fb.size[0]=src.info.fb.size[0];
            layer->info.fb.crop=src.info.fb.crop;
        }
        if(set_layers(fd,pair,video?2:1)<0)return 0;
    }else{
        if(show&&(src.info.fb.fd=CdcGetBufferFd(mem,pointer.buf[pointer.slot]))<0)return 0;
        if(config(DISP_LAYER_SET_CONFIG2,&src)<0)return 0;
    }
    pointer.active=show;
    if(show)pointer.updates++;
    pointer.present_us=pointer_us();
    if(pointer.pending){
        pointer.lag=(unsigned)(pointer.present_us-pointer.received_us);
        if(video)pointer.batch++;else pointer.timer++;
        pointer.pending=0;
    }
    return 1;
}
/* Serialize RGB and the anchor with the cursor worker. Neither the 9 MiB
 * RGB scanout nor the fb0 menu may coexist with the transparent plane. */
int cursor_present_native(int fd,const struct disp_layer_config *rgb){
    struct disp_layer_config layers[3]={*rgb};
    unsigned n=1;
    int direct=video_direct_visible();
    pthread_mutex_lock(&pointer_lock);
    if(direct)layers[n++]=(struct disp_layer_config){.channel=0,.layer_id=0};
    if(pointer.anchored)layers[n++]=(struct disp_layer_config){.channel=1,.layer_id=UI_BOUNDS_LAYER};
    int rc=set_layers(fd,layers,n);
    if(rc>=0){
        if(direct){
            struct disp_layer_config vi={0};
            unsigned long args[4]={0,(unsigned long)&vi,1,0};
            if(ioctl(fd,DISP_LAYER_GET_CONFIG,args)<0||vi.enable)rc=-1;
            else video_direct_retired();
        }
        pointer.video_bound=0;
        if(pointer.anchored&&!pointer_bounds_layer(0))rc=-1;
    }
    pthread_mutex_unlock(&pointer_lock);
    return rc;
}
void cursor_video_released(void){
    pthread_mutex_lock(&pointer_lock);
    pointer.video_bound=0;
    if(!pointer_bounds_layer(0))pointer.error=1;
    pthread_mutex_unlock(&pointer_lock);
}
int cursor_present_video(int fd,struct disp_layer_config *video){
    int submitted=0;
    pthread_mutex_lock(&pointer_lock);
    pointer.video_us=pointer_us();
    /* On the first frame do not briefly expand/shrink the DE pipe in
     * successive commits. A pending pointer can use the next video tick
     * or its regular flush deadline, without blocking the first picture. */
    if(native_scanout_visible()){
        struct disp_layer_config bounds=cursor_bounds_config();
        /* Preserve the UI pipe extent even without a CUR1 connection. */
        if(dev<0)dev=open("/dev/disp",O_RDWR|O_CLOEXEC);
        int anchor=dev>=0&&!pointer.anchored;
        if(anchor){
            struct disp_layer_config got={.channel=1,.layer_id=UI_BOUNDS_LAYER};
            unsigned long args[4]={0,(unsigned long)&got,1,0};
            anchor=ioctl(dev,DISP_LAYER_GET_CONFIG,args)==0&&!got.enable;
        }
        int rc=native_scanout_to_video(fd,video,anchor?&bounds:NULL);
        if(rc==0){
            /* Own the submitted bounds even if a subsequent readback fails.
             * The mapped fallback and the menu both have to retire them. */
            pointer.video_bound=1;
            if(anchor)pointer.anchored=1;
            rc=native_scanout_validate();
            if(anchor&&!cursor_bounds_valid())pointer.error=1;
        }
        pthread_mutex_unlock(&pointer_lock);
        return rc;
    }
    /* Avoid cycling the three bitmaps in a burst of late video frames. */
    if(pointer.pending&&pointer.direct&&!pointer.error&&
       (!pointer.dirty||pointer.video_us-pointer.present_us>=12000)){
        submitted=pointer_commit(fd,video);
        if(!submitted)pointer.error=1;
    }
    pthread_mutex_unlock(&pointer_lock);
    /* An overlay failure is never a reason to discard a good video frame. */
    return submitted?0:set_layers(fd,video,1);
}
int cursor_flush_timeout(void){
    int timeout=0;
    pthread_mutex_lock(&pointer_lock);
    if(!pointer.granted||pointer.error)timeout=-1;
    else if(pointer.pending){
        uint64_t now=pointer_us();
        if(now<pointer.deadline_us)timeout=(int)((pointer.deadline_us-now+999)/1000);
        else if(!pointer_commit(dev,NULL)){pointer.error=1;timeout=-1;}
    }
    pthread_mutex_unlock(&pointer_lock);
    return timeout;
}

static int pointer_verified(void){
    if(pointer.direct){
        struct disp_layer_config layer={.channel=1,.layer_id=UI_CURSOR_LAYER};
        unsigned long args[4]={0,(unsigned long)&layer,1,0};
        return ioctl(dev,DISP_LAYER_GET_CONFIG,args)==0&&layer.enable&&
            layer.info.fb.addr[0]==pointer.address[pointer.slot]&&
            layer.info.fb.format==DISP_FORMAT_ARGB_8888&&layer.info.screen_win.width==8;
    }
    struct disp_layer_config2 layer={.channel=1,.layer_id=UI_CURSOR_LAYER};
    return config(DISP_LAYER_GET_CONFIG2,&layer)==0&&layer.enable;
}

/* Probe an invisible sprite before the sender disables WGC cursor capture. */
int cursor_begin(enum cursor_surface surface,unsigned degrees){
    int ok=0;
    pthread_mutex_lock(&pointer_lock);
    if(dev<0)dev=open("/dev/disp",O_RDWR|O_CLOEXEC);
    struct disp_layer_config2 layer={.channel=1,.layer_id=UI_CURSOR_LAYER};
    if(dev<0||config(DISP_LAYER_GET_CONFIG2,&layer)<0||layer.enable)goto done;
    if(!mem){mem=MemAdapterGetOpsS();if(!mem||CdcMemOpen(mem)<0){mem=NULL;goto done;}}
    pointer.direct=video_shared_domain();
    for(int i=0;i<BUFFER_COUNT;i++){
        if(!pointer.buf[i]&&!(pointer.buf[i]=CdcMemPalloc(mem,SIDE*SIDE*4,NULL,NULL)))goto done;
        if(pointer.direct&&!(pointer.address[i]=scanout_iova(pointer.buf[i],SIDE*SIDE*4)))goto done;
    }
    if(pointer.direct){
        if(surface==CURSOR_VIDEO){
            if(!pointer_bounds_layer(1))goto done;
        }else{
            /* A CUR1 handshake can precede the first frame or overlap a
             * menu. Check availability without covering the native layer. */
            struct disp_layer_config bounds={.channel=1,.layer_id=UI_BOUNDS_LAYER};
            unsigned long args[4]={0,(unsigned long)&bounds,1,0};
            if(ioctl(dev,DISP_LAYER_GET_CONFIG,args)<0||bounds.enable)goto done;
        }
    }
    pointer.pending=0;pointer.deg=degrees;pointer.width=pointer.height=8;
    pointer.x=pointer.y=pointer.hx=pointer.hy=0;
    memset(pointer.shape,0,8*8*4);
    pointer.ready=pointer.visible=pointer.granted=pointer.dirty=1;
    ok=pointer_commit(dev,NULL)&&pointer_verified();
    pointer.visible=0;pointer.width=0;pointer.ready=surface!=CURSOR_OFF;
    if(!pointer_commit(dev,NULL))ok=0;
done:
    if(!ok&&!pointer.video_bound)pointer_bounds_layer(0);
    pointer.granted=ok;pointer.error=!ok;
    pthread_mutex_unlock(&pointer_lock);return ok;
}
void cursor_end(void){
    pthread_mutex_lock(&pointer_lock);
    pointer.pending=pointer.granted=pointer.visible=0;
    if(!pointer_commit(dev,NULL))pointer.error=1;
    if(!pointer.video_bound&&!pointer_bounds_layer(0))pointer.error=1;
    pthread_mutex_unlock(&pointer_lock);
}
void cursor_gate(enum cursor_surface surface,unsigned degrees){
    int ready=surface!=CURSOR_OFF;
    pthread_mutex_lock(&pointer_lock);
    int anchor=surface==CURSOR_VIDEO&&(pointer.video_bound||
        (pointer.granted&&pointer.direct&&!pointer.error));
    if(anchor&&!pointer_bounds_layer(1))pointer.error=1;
    if(pointer.ready!=ready||pointer.deg!=degrees){
        if(pointer.deg!=degrees){pointer.dirty=1;pointer.deg=degrees;}
        pointer.pending=0;pointer.ready=ready;
        if(!pointer_commit(dev,NULL))pointer.error=1;
    }
    /* Keep the last shape and position across a menu, but release both
     * hardware planes before the RGB565 page is presented. */
    if(!pointer.video_bound&&(!anchor||pointer.error)&&!pointer_bounds_layer(0))pointer.error=1;
    pthread_mutex_unlock(&pointer_lock);
}
int cursor_update(unsigned x,unsigned y,unsigned w,unsigned h,unsigned hx,unsigned hy,const uint8_t *pixels){
    int show=x!=65535,ok=0;
    pthread_mutex_lock(&pointer_lock);
    if(!pointer.granted||pointer.error)goto done;
    if(w){
        pointer.width=w;pointer.height=h;pointer.hx=hx;pointer.hy=hy;
        memcpy(pointer.shape,pixels,w*h*4);pointer.dirty=1;pointer.shapes++;
    }
    if(show&&!pointer.width)goto done;
    int same=!w&&show==pointer.visible&&x==pointer.x&&y==pointer.y;
    pointer.visible=show;pointer.x=x;pointer.y=y;
    if(!same&&pointer.ready){
        pointer.rx++;pointer.received_us=pointer_us();
        /* Newer samples replace the payload but never extend the deadline. */
        if(pointer.pending)pointer.merged++;
        else{
            pointer.pending=1;
            pointer.deadline_us=pointer.present_us+CURSOR_PERIOD_US;
            if(pointer.direct&&pointer.video_us+VIDEO_GRACE_US>pointer.deadline_us)
                pointer.deadline_us=pointer.video_us+VIDEO_GRACE_US;
        }
    }
    ok=1;
done:
    pthread_mutex_unlock(&pointer_lock);return ok;
}
void cursor_status(char *s,size_t n){
    pthread_mutex_lock(&pointer_lock);
    snprintf(s,n," cursor_client=%d cursor_visible=%d cursor_updates=%u cursor_shapes=%u cursor_error=%d"
        " cursor_direct=%d cursor_rx=%u cursor_batch=%u cursor_timer=%u cursor_merged=%u cursor_pending=%d cursor_lag_us=%u cursor_fixed=%d",
        pointer.granted,pointer.active,pointer.updates,pointer.shapes,pointer.error,
        pointer.direct,pointer.rx,pointer.batch,pointer.timer,pointer.merged,pointer.pending,pointer.lag,pointer.anchored);
    pthread_mutex_unlock(&pointer_lock);
}
static void pointer_free(void){
    for(int i=0;i<BUFFER_COUNT;i++)if(pointer.buf[i])CdcMemPfree(mem,pointer.buf[i],NULL,NULL);
}
