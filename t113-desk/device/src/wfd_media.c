/* Wi-Fi Display sink. One nonblocking session owned by the desk event loop.
 * Only an already authorized Wi-Fi Direct peer can supply RTSP or RTP. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "wfd_media.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <errno.h>
#ifdef _MSC_VER
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#else
#include <strings.h>
#endif
#if defined(__linux__) && defined(DSC_PHONE_VIDEO) && !defined(DSC_WFD_TEST)
#define WFD_LIVE 1
#include <net/if.h>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include "video.h"
#ifdef DESK_WITH_ALSA
#include <alsa/asoundlib.h>
#endif
#endif
#if defined(WFD_LIVE) || defined(DSC_WFD_TEST)
enum { WFD_HEAD=1024,WFD_AU=512*1024,WFD_SOUND=32*1024,WFD_TS=188,WFD_WINDOW=16 };
#include "../include/wfd_budget.h"
#include "../include/wfd_projection.h"
enum { R_NONE,R_OPTIONS,R_SETUP,R_PLAY,R_PAUSE,R_TEARDOWN,R_IDR };
#include "wfd_uibc.h"
typedef struct {
    int pid,cc;
    size_t used,expected,capacity;
    uint8_t *bytes;
} WfdPes;
typedef struct {uint8_t bytes[1024];size_t used;int cc;} WfdPsi;
typedef struct {uint64_t at;uint16_t seq,n;uint8_t data[7*WFD_TS];} WfdRtp;
struct WfdMedia {
    WfdMediaInfo state;
    uint64_t now,born,next_try,active,since,requested,last_idr,last_pcm;
    char uri[256],session[96],rx[12289],tx[4096];
    size_t received,queued;
    unsigned cseq,waiting,port,source_port;
    int pending,ended,options,ready,muted,repair,repair_requested;
    unsigned ssrc,seq;
    int locked,pmt,got_pmt,need_idr;
    WfdRtp held[WFD_WINDOW];
    unsigned buffered;
    WfdPsi pat,program;
    WfdPes picture,sound;
    uint8_t vbuf[WFD_HEAD+WFD_AU],abuf[WFD_SOUND];
    uint8_t sps[512],pps[256];
    size_t nsps,npps;
    int sx,sy,refs,active_refs,offered,available_kb,cma_kb;
    uint64_t resized,rate_at;
    unsigned rate_frames;
    WfdInput input;
#ifdef WFD_LIVE
    int tcp,udp,connecting,decoder,failures;
    char iface[IFNAMSIZ];
    struct sockaddr_in local,peer;
    unsigned angle,number;
#ifdef DESK_WITH_ALSA
    snd_pcm_t *pcm;
    uint64_t retry_pcm;
    int16_t ring[2*4800];
    unsigned tail,samples;
#endif
#endif
};
static int wfd_picture(WfdMedia *w,const uint8_t *p,size_t n);
static void wfd_pcm(WfdMedia *w,const uint8_t *p,size_t frames);
static void wfd_quiet(WfdMedia *w);
static void wfd_init(WfdMedia *w,uint64_t now){
    w->input.fd=-1;w->state.max_height=720;
    w->born=w->now=w->active=now;w->need_idr=1;w->pmt=-1;
    w->picture.pid=w->sound.pid=w->picture.cc=w->sound.cc=-1;
    w->pat.cc=w->program.cc=-1;
    w->picture.bytes=w->vbuf+WFD_HEAD;w->picture.capacity=WFD_AU;
    w->sound.bytes=w->abuf;w->sound.capacity=WFD_SOUND;
}
static void wfd_discontinuity(WfdMedia *w){
    w->picture.used=w->sound.used=0;w->picture.cc=w->sound.cc=-1;
    w->pat.used=w->program.used=0;w->pat.cc=w->program.cc=-1;
    w->need_idr=w->repair=1;
}
static void wfd_reset_rtp(WfdMedia *w){
    /* A source may restart its sequence after PAUSE. Never replay the
     * previous session's held packets on the first PLAY of a new epoch. */
    for(unsigned i=0;i<WFD_WINDOW;i++)w->held[i].n=0;
    w->buffered=0;w->locked=0;wfd_discontinuity(w);
}
#include "wfd_media_rtsp.inc"
/* Only a parsed remote stop can turn a missing final acknowledgement into
 * normal completion. Do not mask a transport failure on a live stream. */
static int wfd_stop_result(WfdMedia *w,int rc){
    if(!w->ended&&w->pending!=R_TEARDOWN)return rc;
    if(w->ended||rc==WFD_IO||rc==WFD_TIMEOUT||w->now-w->requested>=800){w->ended=1;return 0;}
    return rc;
}

#ifdef WFD_LIVE
static void wfd_input_flush(WfdMedia *w);
#endif
/* The picture parser checks actual SPS dimensions even after negotiation. */
#include "wfd_media_ts.inc"
/* Count confirmed scanout submissions, not advertised frequency, RTP packets
 * or the content source's target. Pause and a new SPS start a fresh sample. */
static void wfd_sample_rate(WfdMedia *w){
    if(!w->state.playing||!w->state.visible){
        w->rate_at=0;w->state.display_fps=-1;return;
    }
    if(!w->rate_at||w->now<w->rate_at||w->state.frames<w->rate_frames){
        w->rate_at=w->now;w->rate_frames=w->state.frames;w->state.display_fps=-1;return;
    }
    uint64_t dt=w->now-w->rate_at;
    if(dt<1000)return;
    w->state.display_fps=(int)(((uint64_t)(w->state.frames-w->rate_frames)*1000+dt/2)/dt);
    w->rate_frames=w->state.frames;w->rate_at=w->now;
}
/* A single missing picture gets an early repair. A persistent gap should not
 * cause a succession of large I frames that crowds out the next good one. */
static int wfd_repair_due(const WfdMedia *w){
    if(w->pending||!w->state.playing||!w->need_idr)return 0;
    unsigned delay=w->state.visible&&w->repair&&!w->repair_requested?250:700;
    return w->now-w->last_idr>=delay&&(w->repair||w->now-w->since>=1000);
}

#endif
#ifdef WFD_LIVE
static int wfd_picture(WfdMedia *w,const uint8_t *p,size_t n){
    if(!w->decoder){
        if(!video_wfd_fits(w->sx,w->sy,w->refs))return WFD_MEMORY;
        if(video_set_wfd_mode(w->state.width,w->state.height)<0)return WFD_DECODER;
        w->decoder=1;
    }
    video_orientation(w->angle);
    int rc=video_decode(p,n,++w->number);
    if(rc!=1){
        if(rc<0||++w->failures>=3)return WFD_DECODER;
        return 0;
    }
    w->failures=0;
    return !video_show()&&video_visible()&&video_sequence()==w->number?1:WFD_DECODER;
}
static void wfd_quiet(WfdMedia *w){
    w->state.audio=0;w->last_pcm=0;
#ifdef DESK_WITH_ALSA
    if(w->pcm){snd_pcm_drop(w->pcm);snd_pcm_close(w->pcm);w->pcm=NULL;}
    w->samples=w->tail=0;
#endif
}
#ifdef DESK_WITH_ALSA
static void wfd_sound_error(WfdMedia *w,int rc){
    wfd_quiet(w);w->state.audio_error=rc;w->retry_pcm=w->now+1500;
}
static void wfd_write(WfdMedia *w){
    for(int i=0;i<3&&w->samples;i++){
        unsigned n=4800-w->tail;if(n>w->samples)n=w->samples;
        snd_pcm_sframes_t sent=snd_pcm_writei(w->pcm,w->ring+2*w->tail,n);
        if(sent==-EAGAIN||sent==-EINTR||!sent)return;
        if(sent==-EPIPE&&snd_pcm_prepare(w->pcm)>=0)continue;
        if(sent<0){wfd_sound_error(w,(int)sent);return;}
        w->samples-=(unsigned)sent;w->tail=(w->tail+(unsigned)sent)%4800;
        w->state.pcm_frames+=(unsigned)sent;w->state.audio=1;w->last_pcm=w->now;
        w->state.audio_error=0;
    }
}
#endif
static void wfd_pcm(WfdMedia *w,const uint8_t *p,size_t frames){
#ifdef DESK_WITH_ALSA
    if(w->now<w->retry_pcm)return;
    if(!w->pcm){
        int rc=snd_pcm_open(&w->pcm,"hw:0,0",SND_PCM_STREAM_PLAYBACK,SND_PCM_NONBLOCK);
        if(rc>=0)rc=snd_pcm_set_params(w->pcm,SND_PCM_FORMAT_S16_LE,SND_PCM_ACCESS_RW_INTERLEAVED,2,48000,0,80000);
        if(rc<0){wfd_sound_error(w,rc);return;}
    }
    /* Maximum 100 ms of backlog; never block control on an ALSA write. */
    if(frames>4800){p+=4*(frames-4800);frames=4800;}
    if(frames+w->samples>4800){
        unsigned drop=(unsigned)frames+w->samples-4800;
        w->samples-=drop;w->tail=(w->tail+drop)%4800;
    }
    unsigned pos=(w->tail+w->samples)%4800;
    for(size_t i=0;i<frames;i++,p+=4){
        w->ring[pos*2]=(int16_t)wfd_u16(p);w->ring[pos*2+1]=(int16_t)wfd_u16(p+2);
        if(++pos==4800)pos=0;
    }
    w->samples+=(unsigned)frames;wfd_write(w);
#else
    (void)p;(void)frames;w->state.audio_error=-ENOSYS;
#endif
}
static int wfd_socket(WfdMedia *w,int type){
    int fd=socket(AF_INET,type|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(fd<0)return -1;
    if(fd>=FD_SETSIZE||setsockopt(fd,SOL_SOCKET,SO_BINDTODEVICE,w->iface,(socklen_t)strlen(w->iface)+1)<0){
        close(fd);return -1;
    }
    return fd;
}
static int wfd_addr(const char *ip,struct sockaddr_in *a){
    if(!ip||inet_pton(AF_INET,ip,&a->sin_addr)!=1)return 0;
    unsigned first=ntohl(a->sin_addr.s_addr)>>24;
    if(!first||first>=224||first==127)return 0;
    a->sin_family=AF_INET;return 1;
}
WfdMedia *wfd_media_start(const char *iface,const char *local,const char *peer,unsigned port,uint64_t now){
    if(!iface||!*iface||strlen(iface)>=IFNAMSIZ||!port||port>65535)return NULL;
    WfdMedia *w=calloc(1,sizeof *w);if(!w)return NULL;
    wfd_init(w,now);w->tcp=w->udp=-1;
    if(!wfd_addr(local,&w->local)||!wfd_addr(peer,&w->peer)||w->local.sin_addr.s_addr==w->peer.sin_addr.s_addr)goto fail;
    strcpy(w->iface,iface);w->peer.sin_port=htons((uint16_t)port);
    snprintf(w->uri,sizeof w->uri,"rtsp://%s:%u/wfd1.0/streamid=0",peer,port);
    w->udp=wfd_socket(w,SOCK_DGRAM);if(w->udp<0)goto fail;
    /* A 512 KiB IDR arrives in bursts; let the kernel apply its rmem_max. */
    int rx=512*1024;
    setsockopt(w->udp,SOL_SOCKET,SO_RCVBUF,&rx,sizeof rx);
    struct sockaddr_in addr=w->local;
    for(unsigned p=19000;p<19032;p+=2){
        addr.sin_port=htons((uint16_t)p);
        if(!bind(w->udp,(struct sockaddr *)&addr,sizeof addr)){w->port=p;return w;}
        if(errno!=EADDRINUSE)break;
    }
fail:
    wfd_media_stop(w);return NULL;
}
static int wfd_connect(WfdMedia *w){
    if(w->now-w->born>=14000)return WFD_TIMEOUT;
    if(w->now<w->next_try)return 0;
    if(w->connecting){
        struct pollfd p={.fd=w->tcp,.events=POLLOUT};
        int rc=poll(&p,1,0);
        if(rc<0&&errno!=EINTR)return WFD_IO;
        if(rc<=0)return 0;
        int err=0;socklen_t len=sizeof err;
        if(getsockopt(w->tcp,SOL_SOCKET,SO_ERROR,&err,&len)||err)goto retry;
    }else{
        w->tcp=wfd_socket(w,SOCK_STREAM);if(w->tcp<0)return WFD_IO;
        if(bind(w->tcp,(struct sockaddr *)&w->local,sizeof w->local)<0)return WFD_IO;
        int one=1;setsockopt(w->tcp,IPPROTO_TCP,TCP_NODELAY,&one,sizeof one);
        if(connect(w->tcp,(struct sockaddr *)&w->peer,sizeof w->peer)<0){
            if(errno==EINPROGRESS){w->connecting=1;return 0;}
            goto retry;
        }
    }
    w->connecting=0;w->state.connected=1;w->active=w->since=w->now;
    return 1;
retry:
    close(w->tcp);w->tcp=-1;w->connecting=0;w->next_try=w->now+250;
    return 0;
}
static int wfd_again(void){return errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR;}
#include "wfd_uibc_io.inc"
static int wfd_flush(WfdMedia *w){
    if(!w->queued)return 1;
    ssize_t n=send(w->tcp,w->tx,w->queued,MSG_NOSIGNAL);
    if(n<0)return wfd_again()?1:WFD_IO;
    if(!n)return WFD_IO;
    w->queued-=(size_t)n;memmove(w->tx,w->tx+n,w->queued);
    return 1;
}
static int wfd_control(WfdMedia *w){
    if(wfd_flush(w)<0)return WFD_IO;
    for(unsigned i=0;i<4&&!w->ended&&w->queued<2048;i++){
        ssize_t n=recv(w->tcp,w->rx+w->received,sizeof w->rx-1-w->received,0);
        if(n<0){if(wfd_again())break;return WFD_IO;}
        if(!n){w->ended=1;return 0;}
        w->received+=(size_t)n;
        int rc=wfd_messages(w);if(rc<0)return rc;
        if(wfd_flush(w)<0)return WFD_IO;
    }
    if(w->ended)return 0;
    if(w->pending&&w->now-w->requested>=(w->pending==R_IDR?800u:7000u)){
        if(w->pending==R_IDR)w->pending=R_NONE;
        else return WFD_TIMEOUT;
    }
    if(!w->state.paused&&!w->state.visible&&w->now-w->since>=14000)return WFD_TIMEOUT;
    if(w->now-w->active>=65000)return WFD_TIMEOUT;
    return 1;
}
void wfd_media_watch(WfdMedia *w,fd_set *reads,fd_set *writes,int *max){
    if(!w||w->ended)return;
    if(w->tcp>=0){
        if(!w->connecting)FD_SET(w->tcp,reads);
        if(w->connecting||w->queued)FD_SET(w->tcp,writes);
        if(w->tcp>*max)*max=w->tcp;
    }
    if(w->pending==R_TEARDOWN)return;
    if(w->input.fd>=0){
        FD_SET(w->input.fd,reads);
        if(w->input.connecting||w->input.used)FD_SET(w->input.fd,writes);
        if(w->input.fd>*max)*max=w->input.fd;
    }
    if(w->udp>=0&&w->state.connected){
        FD_SET(w->udp,reads);
        if(w->udp>*max)*max=w->udp;
    }
}
static int wfd_step(WfdMedia *w,unsigned angle){
    if(w->ended)return 0;
    if(!w->state.connected){
        int rc=wfd_connect(w);if(rc<=0)return rc?rc:1;
    }
    int rc=wfd_stop_result(w,wfd_control(w));
    if(rc!=1||w->pending==R_TEARDOWN)return rc;
    wfd_input_tick(w);
    if(angle!=w->angle){
        wfd_input_release(w);wfd_input_flush(w);
        w->angle=angle;
        if(w->state.visible){video_orientation(angle);if(video_show()<0)return WFD_DECODER;}
    }
#ifdef DESK_WITH_ALSA
    if(w->samples)wfd_write(w);
    if(w->state.audio&&w->now-w->last_pcm>500)wfd_quiet(w);
#endif
    /* Let select wake us immediately for the next batch. A large IDR may
     * span several batches; hand control back after each decoded picture. */
    unsigned previous=w->number;
    for(unsigned i=0;i<96&&previous==w->number;i++){
        uint8_t packet[2048];struct sockaddr_in a;socklen_t len=sizeof a;
        ssize_t n=recvfrom(w->udp,packet,sizeof packet,MSG_TRUNC,(struct sockaddr *)&a,&len);
        if(n<0){if(wfd_again())break;return WFD_IO;}
        if(n>(ssize_t)sizeof packet||len<sizeof a||a.sin_family!=AF_INET||a.sin_addr.s_addr!=w->peer.sin_addr.s_addr)continue;
        rc=wfd_rtp(w,packet,(size_t)n,ntohs(a.sin_port));if(rc<0)return rc;
    }
    if(w->buffered&&w->number==previous){rc=wfd_release(w,0);if(rc<0)return rc;}
    if(wfd_repair_due(w)){
        if(wfd_request(w,R_IDR)!=1||wfd_flush(w)<0)return WFD_IO;
    }
    return 1;
}
int wfd_media_poll(WfdMedia *w,unsigned angle,uint64_t now,WfdMediaInfo *out){
    if(!w)return WFD_IO;
    w->now=now;
    int rc=wfd_step(w,angle);
    wfd_sample_rate(w);
    if(rc==1&&w->state.visible)wfd_viewport(w);
    if(out)*out=w->state;
    return rc;
}
void wfd_media_stop(WfdMedia *w){
    if(!w)return;
    wfd_input_release(w);wfd_input_flush(w);wfd_input_close(&w->input);
    if(w->tcp>=0){
        if(!w->ended&&w->session[0]&&w->pending!=R_TEARDOWN&&wfd_request(w,R_TEARDOWN)==1)wfd_flush(w);
        close(w->tcp);
    }
    if(w->udp>=0)close(w->udp);
    wfd_quiet(w);
    if(w->decoder)video_close();
    free(w);
}
#elif !defined(DSC_WFD_TEST)
WfdMedia *wfd_media_start(const char *iface,const char *local,const char *peer,unsigned port,uint64_t now){
    (void)iface;(void)local;(void)peer;(void)port;(void)now;return NULL;
}
#if defined(__linux__)
void wfd_media_watch(WfdMedia *w,fd_set *r,fd_set *s,int *m){(void)w;(void)r;(void)s;(void)m;}
#endif
int wfd_media_poll(WfdMedia *w,unsigned angle,uint64_t now,WfdMediaInfo *out){
    (void)w;(void)angle;(void)now;(void)out;return WFD_IO;
}
int wfd_media_pause(WfdMedia *w,int paused){(void)w;(void)paused;return 0;}
void wfd_media_budget(WfdMedia *w,int kb,int cma,int cap){(void)w;(void)kb;(void)cma;(void)cap;}
void wfd_media_contacts(WfdMedia *w,const WfdContact *p,int n){(void)w;(void)p;(void)n;}
void wfd_media_stop(WfdMedia *w){(void)w;}
#endif
