/* DSC-HEVC/1 or DSC-AVC/1: one authenticated HTTP upgrade, then big-endian
 * [sequence, byteCount, Annex-B access unit]. ACK=[sequence, result].
 * No separate listener, bearer-token reuse, unbounded queue or UDP holes. */
#include <netinet/tcp.h>
#include "video.h"
enum { AVC_LIMIT=512*1024, AVC_SHOWN=1, AVC_NEED_IDR=2 };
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
    video_set_hevc(codec==CAST_HEVC);
    d->cast_avc=codec;d->cast_deadline=c->deadline=desk_millis()+6000;
    video_set_mode(1,-1,0);
}
#include "mobile_nals.h"
#include "avc_framing.h"
static unsigned avc_present(Desk *d,Client *c,const unsigned char *packet,unsigned size){
    int idr;
    if(c->avc==CAST_HEVC){
        /* The hardware expects lengths, otherwise the last NAL may wait for
         * the following packet and deadlock a single-frame sender. */
        unsigned char *sized=(unsigned char*)c->input+c->expected;
        size=avc_lengths(packet,size,sized,c->capacity-c->expected);
        if(!hevc_packet(sized,size,&idr))return 0;
        packet=sized;
    }else if(!avc_packet(packet,size,&idr))return 0;
    if(c->need_idr&&!idr)return AVC_NEED_IDR;
    if(!d->cast_sequence){
        if(d->home.pressed||d->orientation_contact)return 0;
        desk_renderer_interrupt(d);
        if(!desk_renderer_phone(d,1))return 0;
    }
    d->cast_sequence=c->sequence;
    video_orientation(desk_rotation(d));
    int decoded=video_decode(packet,size,c->sequence);
    if(decoded<1){
        if(++c->avc_errors>3)return 0;
        d->cast_recoveries++;c->need_idr=1;video_close();return AVC_NEED_IDR;
    }
    if(video_show()!=0||!video_visible()||video_sequence()!=c->sequence)return 0;
    if(!d->cast_first_at)d->cast_first_at=desk_millis();
    d->cast_angle=desk_rotation(d);d->cast_presented++;c->need_idr=c->avc_errors=0;return AVC_SHOWN;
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
