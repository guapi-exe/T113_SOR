/* DSC-HEVC/1 or DSC-AVC/1: one authenticated HTTP upgrade, then big-endian
 * [sequence, byteCount, Annex-B access unit]. ACK=[sequence, result].
 * No separate listener, bearer-token reuse, unbounded queue or UDP holes. */
#include <netinet/tcp.h>
#include "video.h"
enum { AVC_LIMIT=512*1024, AVC_SHOWN=1, AVC_NEED_IDR=2, AVC_LOWER=3 };
static void avc_close(Desk *d,Client *c){
    if(cast_owner(d,c)&&d->cast_avc)desk_cast_end(d);
    client_close(c);
}
static void avc_start(Desk *d,Client *c,int codec){
    const char *accepted=codec==CAST_HEVC?
        "HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: DSC-HEVC/1\r\n\r\n":
        "HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: DSC-AVC/1\r\n\r\n";
    if(!cast_owner(d,c)){error_response(c,401,"Expired cast");return;}
    if(codec==CAST_HEVC&&!video_hevc_available()){error_response(c,409,"HEVC unavailable");return;}
    if(c->upgrade!=codec||c->sequence||strcmp(c->method,"POST")||c->used!=c->header||c->jpeg||c->json_body){error_response(c,400,"Expected matching video upgrade");return;}
    if(d->headless||d->cast_avc||d->cast_sequence||!cast_allowed(d)||d->home.pressed||d->orientation_contact){error_response(c,409,"Display busy");return;}
    int one=1;setsockopt(c->fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof one);
    c->output=strdup(accepted);
    if(!c->output){client_close(c);return;}
    c->output_length=strlen(accepted);c->avc=codec;c->need_idr=1;c->used=0;c->expected=8;
    d->cast_avc=codec;d->cast_deadline=c->deadline=desk_millis()+6000;
}
#include "mobile_nals.h"
#include "avc_framing.h"
/* Reconfigure only on a validated random access unit. Do not carry a
 * half-finished touch, stale ACK, or decoder surfaces into the next size. */
static int avc_reset(Desk *d,Client *c){
    if(video_visible()&&!desk_renderer_phone(d,DESK_PHONE_PREPARE))return 0;
    DscCastTouch *t=&d->cast_touch;
    if(t->held||t->size){
        int held=t->held||d->orientation_contact;
        t->head=t->size=0;
        cast_queue(t,(DscCastReport){.frame=d->cast_sequence,.at=desk_millis(),.count=DSC_TOUCH_CANCEL});
        t->blocked=held;
    }
    video_close();
    if(video_visible())return 0;
    t->viewport=(DscCastViewport){0};
    c->media_w=c->media_h=c->media_refs=0;c->need_idr=1;
    return 1;
}
static unsigned avc_smaller(Desk *d,Client *c,unsigned w,unsigned h){
    if(!avc_reset(d,c)||++c->avc_errors>8)return 0;
    d->cast_recoveries++;
    if(w==1280&&h==960)return c->avc_errors<=3?AVC_NEED_IDR:0;
    c->lower_pixels=w*h;
    return AVC_LOWER;
}
static unsigned avc_present(Desk *d,Client *c,const unsigned char *packet,unsigned size){
    int idr;MobileFormat fmt;
    if(c->avc==CAST_HEVC){
        /* The hardware expects lengths, otherwise the last NAL may wait for
         * the following packet and deadlock a single-frame sender. */
        unsigned char *sized=(unsigned char*)c->input+c->expected;
        size=avc_lengths(packet,size,sized,c->capacity-c->expected);
        if(!hevc_packet(sized,size,&idr,&fmt))return 0;
        packet=sized;
    }else if(!avc_packet(packet,size,&idr,&fmt))return 0;
    if(c->need_idr&&!idr)return c->lower_pixels?AVC_LOWER:AVC_NEED_IDR;
    if(!d->cast_sequence){
        if(d->home.pressed||d->orientation_contact)return 0;
        /* Drop the shadow, transition spare and page caches before sizing
         * Cedar. Keep the current RGB surface visible until the first ACK. */
        desk_renderer_tv(d,1);
        if(!desk_renderer_phone(d,DESK_PHONE_PREPARE)){
            desk_renderer_tv(d,0);return 0;
        }
        desk_printers_video(d,1);desk_providers_pause(d);
    }
    d->cast_sequence=c->sequence;
    if(idr){
        unsigned w=fmt.width,h=fmt.height;
        if(c->lower_pixels&&w*h>=c->lower_pixels)return AVC_LOWER;
        if(c->media_w&&(c->media_w!=w||c->media_h!=h||c->media_refs<fmt.refs)){
            uint64_t now=desk_millis();
            if(c->resized_at&&now-c->resized_at<450){c->need_idr=1;return AVC_NEED_IDR;}
            if(!avc_reset(d,c))return 0;
            c->resized_at=now;
        }
        if(!c->media_w){
            /* Reuse DLNA's small waiting surface. The menu and physical
             * input outlive the dormant widget tree, even across rotation. */
            if(w*h>1280u*960u&&!d->tv_backend)desk_renderer_tv_park(d,1);
            if(!video_mobile_fits(w,h,fmt.refs)){
                /* Tina retires a disabled VI dma-buf on the next commit
                 * after vblank. A 4:3 frame holds 4.5 MiB. Allow one vblank
                 * after parking the home layer as well as on resize. Never
                 * block normal IDRs or relax either allocation limit. */
                if(c->resized_at){
                    if(!desk_renderer_phone(d,DESK_PHONE_PREPARE))return avc_smaller(d,c,w,h);
                }else if(w*h<=1280u*960u||!d->tv_backend){
                    return avc_smaller(d,c,w,h);
                }
                desk_sleep(20);
                if(!video_mobile_fits(w,h,fmt.refs))return avc_smaller(d,c,w,h);
            }
            if(video_set_mobile_mode(w,h,c->avc==CAST_HEVC))return 0;
            c->media_w=w;c->media_h=h;c->media_refs=fmt.refs;c->lower_pixels=0;
        }
    }
    video_orientation(desk_cast_rotation(d));
    int recovering=!video_visible();
    int decoded=video_decode(packet,size,c->sequence);
    if(decoded<1){
        if(recovering&&c->avc_errors)return avc_smaller(d,c,c->media_w,c->media_h);
        if(++c->avc_errors>3||!avc_reset(d,c))return 0;
        d->cast_recoveries++;return AVC_NEED_IDR;
    }
    if(video_show()!=0||!video_visible()||video_sequence()!=c->sequence)
        return avc_smaller(d,c,c->media_w,c->media_h);
    DscWfdProjection viewport={0};
    if(!video_wfd_projection(&viewport))return 0;
    if(d->cast_touch.held&&!dsc_wfd_same_view(&d->cast_touch.viewport.shown,&viewport))
        cast_queue(&d->cast_touch,(DscCastReport){.at=desk_millis(),.frame=c->sequence,.count=DSC_TOUCH_CANCEL});
    d->cast_touch.viewport.shown=viewport;
    d->cast_touch.viewport.source_w=(int)c->media_w;
    d->cast_touch.viewport.source_h=(int)c->media_h;
    if(recovering&&!desk_renderer_phone(d,DESK_PHONE_VISIBLE))return 0;
    if(!d->cast_first_at)d->cast_first_at=desk_millis();
    d->cast_angle=desk_cast_rotation(d);d->cast_presented++;c->need_idr=c->avc_errors=0;return AVC_SHOWN;
}
static void avc_read(Desk *d,Client *c){
    if(!cast_owner(d,c)||!d->cast_avc||!cast_allowed(d)||desk_millis()>=d->cast_deadline)goto failed;
    int n=recv(c->fd,c->input+c->used,c->expected-c->used,0);
    if(n<0&&pending())return;
    if(n<=0)goto failed;
    c->used+=n;if(c->used!=c->expected)return;
    uint32_t header[2];memcpy(header,c->input,8);
    unsigned seq=ntohl(header[0]),size=ntohl(header[1]);
    if(size>AVC_LIMIT||!seq||seq!=c->sequence+1)goto failed;
    if(c->used==8&&size){
        c->expected=8+size;
        /* One reusable buffer; at most one extra byte per three-byte prefix. */
        size_t capacity=c->expected+(c->avc==CAST_HEVC?size+128:0);
        if(c->capacity<capacity){
            char *p=realloc(c->input,capacity);if(!p)goto failed;
            c->input=p;c->capacity=capacity;
        }
        return;
    }
    c->sequence=seq;
    unsigned result=size?avc_present(d,c,(const unsigned char*)c->input+8,size):AVC_SHOWN;
    if(!result||(!size&&!d->cast_presented))goto failed;
    d->cast_deadline=c->deadline=desk_millis()+6000;
    desk_display_input_at(d,desk_millis(),time(NULL));
    header[1]=htonl(result);c->output=malloc(8);if(!c->output)goto failed;
    memcpy(c->output,header,8);c->output_length=8;c->expected=8;c->used=0;return;
failed:avc_close(d,c);
}
