/* CedarX owns the decoded DMA buffers. The VI layer scales the selected one to the panel. */
#include "video.h"
#include "native_scanout.h"
#ifndef DSC_PHONE_VIDEO
#include "monitor.h"
#endif
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <linux/fb.h>
#include <semaphore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <sys/utsname.h>
#include <zlib.h>
#include "vdecoder.h"
#include "memoryAdapter.h"
#include "sunxi_display2.h"
#include "g2d_driver.h"
#include "../../../device/include/stream_projection.h"

/* Tina CedarC (ARM EABI): libsbm waits for each new packet through
 * SemTimedWait(sem_t *, int64_t milliseconds). The SDK polling version
 * doubles its sleep on each retry, missing arrivals by several ms at 60 Hz.
 * Export only this SDK callback from the receiver. Use the timed semaphore
 * path from CdcMessageQueue's contract; never patch the system library. */
int SemTimedWait(sem_t *sem,int64_t timeout_ms){
    int rc;
    if(timeout_ms==-1){
        do rc=sem_wait(sem);while(rc<0&&errno==EINTR);
        return rc;
    }
    if(timeout_ms<=0)return sem_trywait(sem);
    if(sem_trywait(sem)==0)return 0;
    if(errno!=EAGAIN)return -1;
    struct timespec deadline;
    if(clock_gettime(CLOCK_REALTIME,&deadline))return -1;
    deadline.tv_sec+=timeout_ms/1000;
    deadline.tv_nsec+=(timeout_ms%1000)*1000000L;
    if(deadline.tv_nsec>=1000000000L){deadline.tv_nsec-=1000000000L;deadline.tv_sec++;}
    do rc=sem_timedwait(sem,&deadline);while(rc<0&&errno==EINTR);
    return rc;
}

static struct ScMemOpsS *memory;
static VideoDecoder *decoder;
enum { RETIRED_FRAMES=3 };
static VideoPicture *current,*previous[RETIRED_FRAMES];
static int display=-1,shown,plugins_ready,hevc;
#ifdef DSC_PHONE_VIDEO
int video_hevc_available(void){return access("/usr/lib/libawh265.so",R_OK)==0;}
#endif
void video_set_hevc(int enabled){hevc=!!enabled;}
static int width=VIDEO_W,height_px=VIDEO_H,allow_direct;
#ifdef DSC_PHONE_VIDEO
#include "../../../device/include/wfd_portrait.h"
#include "wfd_alloc.inc"
enum { PHONE_NONE,PHONE_WFD,PHONE_APP };
static int phone_layout,phone_view;
int video_phone_view(void){return phone_view;}
int video_cycle_view(void){
    if(!phone_layout||!shown)return -1;
    int old=phone_view;
    phone_view=(old+1)%DSC_VIEW_COUNT;
    if(video_show()==0)return 0;
    phone_view=old;
    video_show();
    return -1;
}
static DscWfdPortrait wfd_bars;
static DscWfdProjection wfd_presented;
static uint32_t wfd_sampled;
int video_wfd_projection(DscWfdProjection *out){
    if(!out||!shown||!phone_layout||!wfd_presented.w)return 0;
    *out=wfd_presented;return 1;
}
static int set_phone_mode(unsigned w,unsigned h,int mode,int use_hevc){
    if(decoder)return -1;
    wfd_bars=(DscWfdPortrait){0};wfd_presented=(DscWfdProjection){0};wfd_sampled=0;
    width=(int)w;height_px=(int)h;hevc=!!use_hevc;allow_direct=0;phone_layout=mode;
    video_source_orientation(0);
    return 0;
}
int video_set_wfd_mode(unsigned w,unsigned h){
    return dsc_wfd_resolution(w,h)?set_phone_mode(w,h,PHONE_WFD,0):-1;
}
int video_set_mobile_mode(unsigned w,unsigned h,int use_hevc){
    return dsc_mobile_resolution(w,h)?set_phone_mode(w,h,PHONE_APP,use_hevc):-1;
}
#endif
void video_set_mode(unsigned profile,int fbfd,int wide){
#ifdef DSC_PHONE_VIDEO
    phone_layout=PHONE_NONE;
#endif
    /* A mapped 1080p session can leave seven old DMA buffers pinned while
     * the menu is visible. Use the same checked VI path on either link. */
    allow_direct=wide&&(profile==0||profile==3);
    static const int widths[]={1440,1280,1024},heights[]={1080,960,768};
    (void)fbfd; /* fb0 ownership belongs to native_scanout, never BLANK here. */
    /* Full 4:3 capture with non-square video samples. The display engine
     * restores the complete rectangle, including on 180 degree rotation. */
    if(profile==3&&wide){width=2048;height_px=1536;return;}
    if(profile>=3)profile=0;
    width=wide&&profile==0?1920:widths[profile];height_px=heights[profile];
}
unsigned video_width(void){return width;}
unsigned video_height(void){return height_px;}
static uint32_t current_sequence;
enum { NATIVE_MIN_FRAME_US=16500, DISPLAY_HOLD_US=34000 };
static int64_t retire_us[RETIRED_FRAMES],hide_fence_us,last_present_us;
static unsigned decode_samples,show_samples,decode_seen,show_seen;
static uint64_t decode_sum,retire_sum,show_sum,engine_sum,submit_sum;
static unsigned engine_current,submit_current,request_current,sleep_current,loops_current;
static uint64_t request_sum,sleep_sum,loops_sum;
static unsigned decode_peak,retire_peak,show_peak,retire_current;
void video_get_profile(unsigned out[11]){
    out[0]=decode_samples?decode_sum/decode_samples:0;out[1]=decode_peak;
    out[2]=decode_samples?retire_sum/decode_samples:0;out[3]=retire_peak;
    out[4]=show_samples?show_sum/show_samples:0;out[5]=show_peak;
    out[6]=decode_samples?engine_sum/decode_samples:0;
    out[7]=decode_samples?submit_sum/decode_samples:0;
    out[8]=decode_samples?request_sum/decode_samples:0;
    out[9]=decode_samples?sleep_sum/decode_samples:0;
    out[10]=decode_samples?loops_sum*100/decode_samples:0;
}
static int64_t clock_us(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (int64_t)t.tv_sec*1000000+t.tv_nsec/1000;}
static void wait_release(int64_t deadline){
    int64_t remaining;
    while((remaining=deadline-clock_us())>0){
        if(!usleep((useconds_t)remaining)||errno!=EINTR)break;
    }
}

#ifndef DSC_PHONE_VIDEO
#include "native_clock.inc"
#endif

static int start_decoder(void){
    if(!plugins_ready){AddVDPlugin();plugins_ready=1;}
    memory=MemAdapterGetOpsS();
    if(!memory||CdcMemOpen(memory)<0){memory=NULL;return -1;}
    decoder=CreateVideoDecoder();
    if(!decoder)return -1;
    VideoStreamInfo info={0};VConfig config={0};
    info.eCodecFormat=hevc?VIDEO_CODEC_FORMAT_H265:VIDEO_CODEC_FORMAT_H264;
    info.nWidth=width;info.nHeight=height_px;info.nFrameRate=60000;info.nFrameDuration=16667;info.bIsFramePackage=1;
    config.memops=memory;config.eOutputPixelFormat=PIXEL_FORMAT_NV21;config.bNoBFrames=1;
    config.commonConfigFlag=IS_MIRACAST_STREAM;
    /* Native has one fewer DMA surface. Keep its existing allocation. */
    config.nDisplayHoldingFrameBufferNum=width==2048?3:RETIRED_FRAMES+1;
    config.nVbvBufferSize=1024*1024;config.bDisable3D=1;
#ifdef DSC_PHONE_VIDEO
    if(phone_layout){
        config.nDisplayHoldingFrameBufferNum=dsc_phone_holding(width,height_px);
        if(!wfd_guard(&config))return -1;
    }
#endif
    return InitializeVideoDecoder(decoder,&info,&config);
}
static void retire_oldest(void){
    unsigned slot=RETIRED_FRAMES-1;
    if(!previous[slot])return;
    int64_t began=clock_us();
    wait_release(retire_us[slot]);
    ReturnPicture(decoder,previous[slot]);previous[slot]=NULL;
    retire_current+=clock_us()-began;
}
/* A 2048-wide mobile image is not the desktop pacing profile. */
static int native_desktop(void){
#ifdef DSC_PHONE_VIDEO
    if(phone_layout)return 0;
#endif
    return width==2048;
}
static int decode_inner(const uint8_t *packet,size_t bytes,uint32_t sequence){
    if(!bytes||bytes>1024*1024)return -1;
    const int cold=!decoder;
    if(cold&&start_decoder()!=0){video_close();return -1;}
    int64_t submitted=clock_us();
    char *first=NULL,*second=NULL;int a=0,b=0;
    if(RequestVideoStreamBuffer(decoder,(int)bytes,&first,&a,&second,&b,0)!=0 || a<0||b<0||(size_t)a+b<bytes)return -1;
    size_t n=(size_t)a<bytes?(size_t)a:bytes;
    if(n)memcpy(first,packet,n);
    if(bytes>n)memcpy(second,packet+n,bytes-n);
    VideoStreamDataInfo data={0};
    data.pData=first;data.nLength=(int)bytes;data.nPts=(int64_t)sequence*16667;data.nPcr=-1;
    data.bIsFirstPart=1;data.bIsLastPart=1;data.bValid=1;
    if(SubmitVideoStreamData(decoder,&data,0)!=0)return -1;
    submit_current=clock_us()-submitted;
    /* Present first, then recycle on the next decode. A native frame
     * formerly waited on the preceding fence even after it was decoded.
     * The third slot only holds a pointer until the next packet is queued:
     * no extra DMA surface, and no earlier return to the decoder. */
    retire_oldest();
    /* Allocate the reference pool on the first IDR. A high-resolution AVC
     * startup can also miss the steady-state 26 ms poll window. Keep the
     * desktop receiver and every follow-up frame on their old deadlines. */
    int startup=cold&&hevc;
#ifdef DSC_PHONE_VIDEO
    if(cold&&phone_layout&&width*height_px>1280*960)startup=1;
#endif
    int64_t deadline=clock_us()+(startup?320000:26000);
    do{
        int64_t engine_start=clock_us();
        int rc=DecodeVideoStream(decoder,0,0,0,0);
        engine_current+=clock_us()-engine_start;
        if(rc<0||rc==VDECODE_RESULT_RESOLUTION_CHANGE)return -1;
        int64_t request_start=clock_us();
        VideoPicture *picture=RequestPicture(decoder,0);
        request_current+=clock_us()-request_start;
        loops_current++;
        if(picture){
            int64_t pts=(picture->nPts+8333)/16667;
            if(pts!=(int64_t)sequence){
                ReturnPicture(decoder,picture);
                if(pts>(int64_t)sequence)return -1;
                continue;
            }
            if(picture->nLineStride<width||picture->nHeight<height_px||
               picture->nLeftOffset<0||picture->nLeftOffset>picture->nLineStride-width||
               picture->nTopOffset<0||picture->nTopOffset>picture->nHeight-height_px||
               (picture->ePixelFormat!=PIXEL_FORMAT_NV21&&picture->ePixelFormat!=PIXEL_FORMAT_NV12)||
               !picture->pData0||!picture->pData1){
                fprintf(stderr,"Unsupported VE picture fmt=%d size=%dx%d stride=%d\n",picture->ePixelFormat,picture->nWidth,picture->nHeight,picture->nLineStride);
                ReturnPicture(decoder,picture);return -1;
            }
            /* Bound fast presentations without delaying a late frame. */
            if(shown&&native_desktop()){
#ifndef DSC_PHONE_VIDEO
                if(native60)pace_native();else
#endif
                wait_release(last_present_us+NATIVE_MIN_FRAME_US);
            }
            for(int i=RETIRED_FRAMES-1;i>0;i--){previous[i]=previous[i-1];retire_us[i]=retire_us[i-1];}
            previous[0]=current;current=picture;
            retire_us[0]=shown?clock_us()+DISPLAY_HOLD_US:0;
            current_sequence=sequence;
            return 1;
        }
        if(rc==VDECODE_RESULT_NO_BITSTREAM){
            int64_t wait_start=clock_us();
            usleep(native_desktop()?180:450);
            sleep_current+=clock_us()-wait_start;
        }
        if(rc==VDECODE_RESULT_NO_FRAME_BUFFER)return -1;
    }while(clock_us()<deadline);
    return 0;
}
int video_decode(const uint8_t *packet,size_t bytes,uint32_t sequence){
    int64_t began=clock_us();retire_current=engine_current=submit_current=request_current=sleep_current=loops_current=0;
    int rc=decode_inner(packet,bytes,sequence);
    unsigned elapsed=clock_us()-began;
    if(++decode_seen>8){decode_samples++;decode_sum+=elapsed;retire_sum+=retire_current;
        engine_sum+=engine_current;submit_sum+=submit_current;
        request_sum+=request_current;sleep_sum+=sleep_current;loops_sum+=loops_current;
        if(elapsed>decode_peak)decode_peak=elapsed;if(retire_current>retire_peak)retire_peak=retire_current;}
    return rc;
}
static int layer_ioctl(int command,struct disp_layer_config2 *layer){
    unsigned long args[4]={0,(unsigned long)layer,1,0};
    return ioctl(display,command,args);
}
/* Retain each transformed DMA frame until the display has latched its
 * successor. On the default landscape path the decoder still feeds VI directly. */
static unsigned panel_rotation, source_rotation, rotation;static int rotator=-1,rot_bypass,rot_next,rot_live=-1;
static void *rotbuf[3];static size_t rot_capacity[3];static int64_t rot_until[3];
static uint32_t rot_seq;static unsigned rot_deg;static int rotation_width,rotation_height;
static unsigned checked_deg;
/* Retain the source transform for the displayed picture. A sensor change
 * between two ACKs must not double-rotate an old or in-flight update. */
void video_orientation(unsigned deg){
    panel_rotation=deg;rotation=(panel_rotation+360-source_rotation)%360;
}
void video_source_orientation(unsigned deg){
    source_rotation=deg;video_orientation(panel_rotation);
}
int video_rotation_backend(void){return !rotation?0:rot_bypass?2:checked_deg==rotation?1:3;}
static g2d_image_enh yuv_image(int fd,int fmt,int sw,int sh,int x,int y,int w,int h){
    g2d_image_enh v={0};v.fd=fd;v.format=fmt;v.width=sw;v.height=sh;v.clip_rect=(g2d_rect){x,y,w,h};
    v.alpha=255;v.mode=G2D_PIXEL_ALPHA;v.gamut=G2D_BT709;return v;
}
static void rotate_plane(uint8_t *dst,const uint8_t *src,int pitch,int w,int h,int bytes){
    int dw=rotation==180?w:h;
    for(int by=0;by<h;by+=16)for(int bx=0;bx<w;bx+=16){
        int ey=by+16<h?by+16:h,ex=bx+16<w?bx+16:w;
        for(int y=by;y<ey;y++)for(int x=bx;x<ex;x++){
            int dx=rotation==90?h-1-y:rotation==180?w-1-x:y,dy=rotation==90?x:rotation==180?h-1-y:w-1-x;
            uint8_t *out=dst+((size_t)dy*dw+dx)*bytes;const uint8_t *in=src+(size_t)y*pitch+x*bytes;
            out[0]=in[0];if(bytes==2)out[1]=in[1];
        }
    }
}
static int rotated_fd(int fd,int stride,int padded,int *rw,int *rh){
    *rw=rotation==180?width:height_px;*rh=rotation==180?height_px:width;
    if(rot_live>=0&&rotation==rot_deg&&current_sequence==rot_seq&&rotation_width==*rw&&rotation_height==*rh)
        return CdcGetBufferFd(memory,rotbuf[rot_live]);
    int slot=rot_next;rot_next=(rot_next+1)%3;wait_release(rot_until[slot]);
    size_t bytes=(size_t)*rw**rh*3/2;
    if(rot_capacity[slot]<bytes){
        struct ScMemOpsS *pool=memory;
#ifdef DSC_PHONE_VIDEO
        if(phone_layout){
            int slots=0;
            for(int i=0;i<3;i++)if(rot_capacity[i]<bytes)slots++;
            if(!wfd_available((int)((bytes+1023)/1024)*slots))return -1;
            pool=&wfd_ops;
        }
#endif
        if(rotbuf[slot])CdcMemPfree(memory,rotbuf[slot],NULL,NULL);
        rotbuf[slot]=CdcMemPalloc(pool,bytes,NULL,NULL);rot_capacity[slot]=rotbuf[slot]?bytes:0;
    }
    if(!rotbuf[slot])return -1;
    int out=CdcGetBufferFd(memory,rotbuf[slot]);if(out<0)return -1;
    if(rotator<0&&!rot_bypass){rotator=open("/dev/g2d",O_RDWR|O_CLOEXEC);if(rotator<0)rot_bypass=1;}
    if(!rot_bypass){int fmt=current->ePixelFormat==PIXEL_FORMAT_NV21?G2D_FORMAT_YUV420UVC_V1U1V0U0:G2D_FORMAT_YUV420UVC_U1V1U0V0;
        g2d_blt_h job={0};job.flag_h=rotation==90?G2D_ROT_90:rotation==180?G2D_ROT_180:G2D_ROT_270;
        job.src_image_h=yuv_image(fd,fmt,stride,padded,current->nLeftOffset,current->nTopOffset,width,height_px);
        job.dst_image_h=yuv_image(out,fmt,*rw,*rh,0,0,*rw,*rh);
        if(ioctl(rotator,G2D_CMD_BITBLT_H,&job)<0){rot_bypass=1;fprintf(stderr,"Video: G2D rotation unavailable (%d); using tiled rotation\n",errno);}
    }
    /* Some Tina kernels accept a transform but implement only a subset of
     * YUV formats. Check asymmetric luma and chroma samples before trusting it. */
    if(!rot_bypass&&checked_deg!=rotation){
        CdcMemFlushCache(memory,rotbuf[slot],bytes);
        const uint8_t *y=(const uint8_t*)current->pData0,*uv=(const uint8_t*)current->pData1,*t=rotbuf[slot];
        int contrast=0,first=-1,bad=0;for(int j=1;j<8;j++)for(int i=1;i<9;i++){
            int x=width*i/10,y0=height_px*j/9;
            int dx=rotation==90?height_px-1-y0:rotation==180?width-1-x:y0,dy=rotation==90?x:rotation==180?height_px-1-y0:width-1-x;
            int orig=y[(current->nTopOffset+y0)*stride+current->nLeftOffset+x];
            const uint8_t *a=uv+((current->nTopOffset+y0)/2)*stride+((current->nLeftOffset+x)&~1);
            const uint8_t *b=t+(size_t)*rw**rh+(dy/2)*(*rw)+(dx&~1);
            if(first<0)first=orig;if(abs(orig-first)>8)contrast=1;
            if(t[dy*(*rw)+dx]!=orig||a[0]!=b[0]||a[1]!=b[1])bad=1;
        }
        if(bad){rot_bypass=1;fprintf(stderr,"Video: YUV rotation readback mismatch; using tiled rotation\n");}
        else if(contrast)checked_deg=rotation;
    }
    if(rot_bypass){const uint8_t *y=(const uint8_t*)current->pData0+current->nTopOffset*stride+current->nLeftOffset;
        const uint8_t *uv=(const uint8_t*)current->pData1+(current->nTopOffset/2)*stride+current->nLeftOffset;
        rotate_plane(rotbuf[slot],y,stride,width,height_px,1);
        rotate_plane((uint8_t*)rotbuf[slot]+(size_t)*rw**rh,uv,stride,width/2,height_px/2,2);
        CdcMemFlushCache(memory,rotbuf[slot],bytes);
    }
    if(rot_live>=0)rot_until[rot_live]=clock_us()+DISPLAY_HOLD_US;
    rot_live=slot;rot_seq=current_sequence;rot_deg=rotation;rotation_width=*rw;rotation_height=*rh;return out;
}
/* The T113 5.4.61 BSP attaches VE and display to the same IOMMU domain.
 * Only reuse a live, decoder-owned IOVA on that exact topology. Never use
 * a CPU physical address or an address supplied by the sender. */
static int shared_iova, direct_active;
static unsigned direct_count, mapped_count, direct_reason;
int video_shared_domain(void){
    struct utsname k;
    return !uname(&k)&&!strcmp(k.release,"5.4.61")&&
        !access("/sys/kernel/iommu_groups/0/devices/1c0e000.ve",F_OK)&&
        !access("/sys/kernel/iommu_groups/0/devices/5000000.disp",F_OK);
}
void video_scanout_stats(unsigned out[3]){
    out[0]=direct_count;out[1]=mapped_count;out[2]=direct_reason;
}
static int direct_eligible(size_t plane){
    if(!shared_iova||!memory->ve_get_phyaddr||!memory->ve_get_viraddr)return 1;
    uintptr_t addr=current->phyYBufAddr;
    if(!addr||(addr&15)||addr<2048u*1536u*4u||plane>0x1000000||addr>UINT32_MAX-plane-plane/2)return 2;
    if(current->phyCBufAddr!=addr+plane)return 3;
    if((uintptr_t)CdcMemGetPhysicAddress(memory,current->pData0)!=addr)return 4;
    if(CdcMemGetVirtualAddress(memory,(void*)addr)!=current->pData0)return 5;
    if(CdcMemGetVirtualAddress(memory,(void*)(addr+plane))!=current->pData1)return 6;
    if(CdcMemGetVirtualAddress(memory,(void*)(addr+plane+plane/2-1))!=current->pData1+plane/2-1)return 7;
    return 0;
}
static int set_direct_layer(const struct disp_layer_config2 *src,size_t plane){
    struct disp_layer_config layer={.enable=1};
    layer.info.mode=src->info.mode;layer.info.zorder=src->info.zorder;
    layer.info.alpha_mode=src->info.alpha_mode;layer.info.alpha_value=src->info.alpha_value;
    layer.info.screen_win=src->info.screen_win;
    struct disp_fb_info *fb=&layer.info.fb;
    fb->format=src->info.fb.format;fb->color_space=src->info.fb.color_space;
    fb->crop=src->info.fb.crop;memcpy(fb->size,src->info.fb.size,sizeof(fb->size));
    fb->addr[0]=current->phyYBufAddr;fb->addr[1]=current->phyCBufAddr;
    fb->addr[2]=fb->addr[1]+plane/2;
    unsigned long args[4]={0,(unsigned long)&layer,1,0};
#ifdef DSC_PHONE_VIDEO
    if(ioctl(display,DISP_LAYER_SET_CONFIG,args)<0)return -1;
#else
    if(cursor_present_video(display,&layer)<0)return -1;
#endif
    if(!shown||!direct_active||!(direct_count%60)){
        struct disp_layer_config check={0};args[1]=(unsigned long)&check;
        if(ioctl(display,DISP_LAYER_GET_CONFIG,args)<0||!check.enable||
           check.info.fb.addr[0]!=fb->addr[0]||check.info.fb.addr[1]!=fb->addr[1]||
           check.info.fb.format!=fb->format||check.info.fb.crop.width!=fb->crop.width||
           check.info.fb.crop.height!=fb->crop.height||check.info.screen_win.width!=2048||
           check.info.screen_win.height!=1536)return -1;
    }
    return 0;
}
static int show_inner(void){
    if(!current)return -1;
    if(display<0){
        display=open("/dev/disp",O_RDWR|O_CLOEXEC);
        if(display<0)return -1;
        shared_iova=allow_direct&&video_shared_domain();
    }
    struct disp_layer_config2 layer={.channel=0,.layer_id=0};
    if(!shown&&(layer_ioctl(DISP_LAYER_GET_CONFIG2,&layer)<0||layer.enable))return -1;
    int fd=CdcGetBufferFd(memory,current->pData0);
    if(fd<0)return -1;
    memset(&layer,0,sizeof(layer));layer.enable=1;
    layer.info.mode=LAYER_MODE_BUFFER;layer.info.zorder=17;layer.info.alpha_mode=1;layer.info.alpha_value=255;
    layer.info.screen_win=(struct disp_rect){0,0,2048,1536};
    struct disp_fb_info2 *fb=&layer.info.fb;
    fb->fd=fd;fb->format=current->ePixelFormat==PIXEL_FORMAT_NV21?DISP_FORMAT_YUV420_SP_VUVU:DISP_FORMAT_YUV420_SP_UVUV;
    fb->color_space=DISP_BT709;fb->trd_right_fd=-1;fb->metadata_fd=-1;
    int stride=current->nLineStride;
    intptr_t plane=(intptr_t)current->pData1-(intptr_t)current->pData0;
    if(plane<=0||plane%stride||plane/stride<height_px||plane/stride>2048)return -1;
    unsigned height=plane/stride;
    fb->size[0]=(struct disp_rectsz){stride,height};
    fb->size[1]=fb->size[2]=(struct disp_rectsz){stride/2,height/2};
    fb->crop.x=(int64_t)current->nLeftOffset<<32;fb->crop.y=(int64_t)current->nTopOffset<<32;
    fb->crop.width=(int64_t)width<<32;fb->crop.height=(int64_t)height_px<<32;
    if(rotation){int rw,rh;int out=rotated_fd(fd,stride,height,&rw,&rh);if(out<0)return -1;
        fb->fd=out;fb->size[0]=(struct disp_rectsz){rw,rh};fb->size[1]=fb->size[2]=(struct disp_rectsz){rw/2,rh/2};
        fb->crop.x=fb->crop.y=0;fb->crop.width=(int64_t)rw<<32;fb->crop.height=(int64_t)rh<<32;
        if(rotation!=180)layer.info.screen_win=(struct disp_rect){DSC_STREAM_LEFT,0,DSC_STREAM_WIDTH,1536};
    }
#ifdef DSC_PHONE_VIDEO
    DscWfdProjection next_wfd={0};
    if(phone_layout){
        /* Capture APIs and Miracast senders can both embed a second matte.
         * Never scan decoder padding, and sample each picture only once. */
        if(wfd_sampled!=current_sequence){
            int x=current->nLeftOffset,y=current->nTopOffset;
            if(x>=0&&y>=0&&!((x|y|stride)&1)&&stride<=4096&&x<=stride-width&&y<=(int)height-height_px){
                const uint8_t *luma=(const uint8_t*)current->pData0+y*stride+x;
                const uint8_t *colour=(const uint8_t*)current->pData1+(y/2)*stride+x;
                dsc_phone_mattes(&wfd_bars,luma,colour,stride,width,height_px);
            }else wfd_bars=(DscWfdPortrait){0};
            wfd_sampled=current_sequence;
        }
        next_wfd=dsc_phone_layout(width,height_px,rotation,wfd_bars.trim,wfd_bars.trim_y,phone_view);
        if(!next_wfd.w||!next_wfd.h)return -1;
        int side=rotation==90||rotation==270;
        int64_t inset_x=(int64_t)(side?next_wfd.trim_y:next_wfd.trim)<<32;
        int64_t inset_y=(int64_t)(side?next_wfd.trim:next_wfd.trim_y)<<32;
        fb->crop.x+=inset_x;fb->crop.width-=2*inset_x;
        fb->crop.y+=inset_y;fb->crop.height-=2*inset_y;
        layer.info.screen_win=(struct disp_rect){next_wfd.x,next_wfd.y,next_wfd.w,next_wfd.h};
    }
#endif
    /* Hold old DMA pictures for two refresh periods from the submit, not
     * from decode. The driver may block here until the next refresh. */
    if(shown&&previous[0]&&retire_us[0])retire_us[0]=clock_us()+DISPLAY_HOLD_US;
#ifndef DSC_PHONE_VIDEO
    if(!shown&&native_scanout_visible())align_first_scan();
#endif
    direct_reason=rotation||!allow_direct?8:direct_eligible((size_t)plane);
    if(!direct_reason){
        if(set_direct_layer(&layer,(size_t)plane)==0){
            direct_active=shown=1;direct_count++;

#ifndef DSC_PHONE_VIDEO
            if(native_scanout_hide()<0){video_hide();return -1;}
#endif
            return 0;
        }
        /* A partial switch may have enabled VI. Keep the picture held. */
        shared_iova=0;direct_reason=9;
        shown=1;
    }
    int verify=!shown||direct_active||direct_reason==9;
    if(layer_ioctl(DISP_LAYER_SET_CONFIG2,&layer)<0)return -1;
    direct_active=0;mapped_count++;
    if(verify){
        struct disp_layer_config2 check={0};
        shown=1;
        if(layer_ioctl(DISP_LAYER_GET_CONFIG2,&check)<0||!check.enable||check.info.fb.format!=fb->format||
           check.info.screen_win.width!=layer.info.screen_win.width||check.info.screen_win.height!=layer.info.screen_win.height||
           check.info.fb.crop.width!=fb->crop.width||check.info.fb.crop.height!=fb->crop.height){video_hide();return -1;}
    }

#ifndef DSC_PHONE_VIDEO
    if(native_scanout_hide()<0){video_hide();return -1;}
#else
    /* Only publish a transform for a successfully submitted frame. */
    if(phone_layout)wfd_presented=next_wfd;
#endif
    shown=1;return 0;
}
int video_show(void){
    int64_t began=clock_us();int rc=show_inner();unsigned elapsed=clock_us()-began;
    if(!rc){
        last_present_us=clock_us();
#ifndef DSC_PHONE_VIDEO
        record_native(last_present_us);
#endif
    }
    if(++show_seen>8){show_samples++;show_sum+=elapsed;if(elapsed>show_peak)show_peak=elapsed;}
    return rc;
}
int video_visible(void){return shown;}
uint32_t video_sequence(void){return current_sequence;}
uint32_t video_crc(void){
    if(!current)return 0;
    uint32_t crc=0;
    for(int i=0;i<2;i++){
        const uint8_t *p=(const uint8_t*)(i?current->pData1:current->pData0);
        p+=(current->nTopOffset>>i)*current->nLineStride+current->nLeftOffset;
        for(int y=0;y<(height_px>>i);y++,p+=current->nLineStride)crc=crc32(crc,p,width);
    }
    return crc;
}
#ifndef DSC_PHONE_VIDEO
int video_direct_visible(void){return shown&&direct_active;}
/* The caller verified that VI was disabled in the replacement batch. */
void video_direct_retired(void){
    shown=direct_active=0;hide_fence_us=clock_us()+DISPLAY_HOLD_US;
}
#endif
void video_hide(void){
#ifndef DSC_PHONE_VIDEO
    stop_panel_clock();
#endif
    if(!shown)return;
    struct disp_layer_config2 layer={0};
    if(layer_ioctl(DISP_LAYER_SET_CONFIG2,&layer)==0){
        shown=direct_active=0;hide_fence_us=clock_us()+DISPLAY_HOLD_US;
#ifndef DSC_PHONE_VIDEO
        cursor_video_released();
#endif
    }
}
int video_proof(uint8_t *grid,size_t capacity,uint32_t *sequence){
    size_t plane=VIDEO_PROOF_W*VIDEO_PROOF_H;
    if(!current||capacity<plane)return -1;
    const unsigned char *y=(const unsigned char*)current->pData0;
    const unsigned char *uv=(const unsigned char*)current->pData1;
    for(int row=0;row<VIDEO_PROOF_H;row++)for(int x=0;x<VIDEO_PROOF_W;x++){
        int py=current->nTopOffset+(2*row+1)*height_px/(2*VIDEO_PROOF_H);
        int px=current->nLeftOffset+(2*x+1)*width/(2*VIDEO_PROOF_W);
        int i=row*VIDEO_PROOF_W+x;
        if(rotation&&rot_live>=0&&rot_deg==rotation&&rot_seq==current_sequence){
            int x=px-current->nLeftOffset,y0=py-current->nTopOffset;
            int dx=rotation==90?height_px-1-y0:rotation==180?width-1-x:y0,dy=rotation==90?x:rotation==180?height_px-1-y0:width-1-x;
            const uint8_t *t=rotbuf[rot_live];grid[i]=t[dy*rotation_width+dx];
            if(capacity>=3*plane){const uint8_t *pair=t+rotation_width*rotation_height+(dy/2)*rotation_width+(dx&~1);
                int vu=current->ePixelFormat==PIXEL_FORMAT_NV21;grid[plane+i]=pair[vu];grid[2*plane+i]=pair[!vu];}
            continue;
        }
        grid[i]=y[py*current->nLineStride+px];
        if(capacity>=3*plane){
            const unsigned char *pair=uv+(py/2)*current->nLineStride+(px/2)*2;
            int vu=current->ePixelFormat==PIXEL_FORMAT_NV21;
            grid[plane+i]=pair[vu];grid[2*plane+i]=pair[!vu];
        }
    }
    *sequence=current_sequence;return 0;
}
void video_close(void){
#ifndef DSC_PHONE_VIDEO
    stop_panel_clock();native60=0;
#endif
    if(shown){video_hide();if(shown){fprintf(stderr,"Video layer disable failed; retaining live DMA buffers\n");return;}}
#ifdef DSC_PHONE_VIDEO
    phone_layout=PHONE_NONE;phone_view=DSC_VIEW_AUTO;wfd_presented=(DscWfdProjection){0};
#endif
    wait_release(hide_fence_us);
    if(decoder){
        if(current)ReturnPicture(decoder,current);
        for(int i=0;i<RETIRED_FRAMES;i++)if(previous[i])ReturnPicture(decoder,previous[i]);
        DestroyVideoDecoder(decoder);
    }
    for(int i=0;i<3;i++){if(rotbuf[i])CdcMemPfree(memory,rotbuf[i],NULL,NULL);rotbuf[i]=NULL;rot_capacity[i]=0;rot_until[i]=0;}
    if(rotator>=0)close(rotator);rotator=-1;rot_bypass=0;rot_live=-1;checked_deg=0;
    if(memory)CdcMemClose(memory);
    if(display>=0)close(display);
    video_source_orientation(0);
    decoder=NULL;memory=NULL;current=NULL;memset(previous,0,sizeof(previous));shown=0;display=-1;current_sequence=0;
}
