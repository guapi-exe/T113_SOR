#define _GNU_SOURCE
#include "desk.h"
#include "management.h"
#include "desk_printers.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__) && defined(DSC_PHONE_VIDEO) && defined(DESK_WITH_CURL) && defined(DESK_WITH_ALSA)
#include <arpa/inet.h>
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <net/if.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <curl/curl.h>
#include "src/extra/libs/qrcode/qrcodegen.h"
#include "tv_file.h"
#include "wfd_link.h"
#include "wfd_prompt.h"
#include "wfd_media.h"

/* Discovery/control live only for the lifetime of the on-screen receiver.
 * The UI thread never resolves a hostname, reads media or waits on a client. */
enum { TV_PORT=17836, TV_URL=4096, TV_PEERS=6, TV_BODY=24576, TV_REPLY=32768,
       TV_SUBS=9, TV_JPEG=4*1024*1024, TV_CHUNK=16384 };
typedef struct {
    char url[TV_URL];
    uint32_t sender;
    int angle,photo,reduced,budget_kb;
    int64_t file_size;
} TVSource;
typedef struct { int op,value,extra; } Signal;
typedef struct {
    int fd,used,sent,len;uint32_t ip;uint64_t expires;
    char in[TV_BODY+1],out[TV_REPLY];
    unsigned char *photo;int total,bytes;
    int file_part,keep;uint64_t wait_file;
} TVPeer;
typedef struct {
    uint32_t ip,seq,version;int service,port;
    uint64_t expires;char sid[48],path[384];
} TVSub;
typedef struct DeskTV {
    int udp,http,link,dirty,visual,paused,playing,failed,volume,mute,photo,frames,audio,down;
    int position,duration,child,stopping,next_play,seek,lease,player_error;
    int video_position,resynced;
    int display_angle,sent_angle;
    uint64_t rotate_at;
    unsigned revision[3],nonce;
    uint32_t ip,mask,owner;
    uint64_t probe_at,announce_at,keep_at,deadline,owner_deadline,last_ssdp;
    int searches,limited,width,height,start_kb,min_kb,low_samples,first_ms,decoded;
    uint64_t started,sample_at,progress_at,frame_at;
    int reduced,retrying,expect_video,source_width,source_height;
    int closing,kill_sent,avc_refs,required_kb,preflight,reconnected;
    int codec,guarded,denied_kb,room_kb,alloc_seen,cma_kb,current_kb;
    int mapped_kb,map_limit_kb,buffering,http_status,fetch_code;
    char uuid[48],name[56],address[16],url[TV_URL];
    TVPeer peers[TV_PEERS];TVSub subscriptions[TV_SUBS];
    struct {struct sockaddr_in peer;uint64_t due;int target;} search[8];
    unsigned char *jpg;size_t received;
    int file_fd,part;int64_t file_size;TVFileRead request;
    char file_id[33];
    char key[25],matrix[33*33+1];
    void *sound;
    int master,dac,pa,sound_error;
    uint64_t gain_at,retry_sound,error_until;
    WfdLink wfd;WfdMedia *mirror;WfdMediaInfo mirror_info;
    WfdPrompt confirm;int error_wfd;
    uint64_t mirror_retry_at;
    int mirror_cap;
} TV;
static int nonblock(int fd){return fcntl(fd,F_SETFL,O_NONBLOCK)>=0;}
static void drop(int *fd){if(*fd>=0)close(*fd);*fd=-1;}
static int integer(const char *v,int max){
    if(!v||!*v)return -1;
    unsigned long n=0;
    for(;*v;v++){
        if(!isdigit((unsigned char)*v))return -1;
        n=n*10+(*v-'0');if(n>(unsigned)max)return -1;
    }
    return (int)n;
}
#include "media_origin.h"
static int media_url(const char *url,uint32_t sender){
    int tls=!strncasecmp(url,"https://",8);
    if(!tls&&strncasecmp(url,"http://",7))return 0;
    for(const unsigned char *p=(const unsigned char*)url;*p;p++)if(*p<=32||*p==127||*p=='\\'||*p=='#'||*p=='<'||*p=='>')return 0;
    const char *a=url+(tls?8:7),*end=a+strcspn(a,"/?");
    char host[256];int port=tls?443:80;
    if(a==end||end-a>=sizeof host)return 0;
    memcpy(host,a,end-a);host[end-a]=0;
    char *colon=strchr(host,':');if(colon){*colon++=0;port=integer(colon,65535);}
    if(!*host||port<1)return 0;
    struct in_addr ip;
    if(inet_pton(AF_INET,host,&ip)==1)return media_origin(ip.s_addr,port,sender);
    if(!strchr(host,'.')||(port!=80&&port!=443))return 0;
    for(const char *p=host;*p;p++)if(!isalnum((unsigned char)*p)&&*p!='-'&&*p!='.')return 0;
    return 1;
}
static int message(int fd,int op,int value,int extra){
    Signal v={op,value,extra};return send(fd,&v,sizeof v,MSG_NOSIGNAL|MSG_DONTWAIT)==sizeof v;
}
static int tv_available(int *cma);
#include "tv_player.inc"
#include "tv_gain.h"
static int level(const TV *v){return v->mute?0:v->volume;}
static void changed(TV *v){v->revision[0]++;v->dirty=1;}
static const char *transport(const TV *v){
    if(v->next_play||v->stopping)return "TRANSITIONING";
    if(v->playing)return v->paused?"PAUSED_PLAYBACK":"PLAYING";
    return *v->url?"STOPPED":"NO_MEDIA_PRESENT";
}
static int running(const TV *v){return v->playing||v->next_play;}
static int menu_rows(const TV *v){return v->mirror&&v->visual?CAST_MIRROR_ROWS:!running(v)?2:v->playing&&v->photo!=1?4:3;}
int desk_tv_idle(const Desk *d){
    const TV *v=d->tv;
    if(!v)return 1;
    if(wfd_busy(&v->wfd)||v->closing||v->child||v->stopping||v->owner||running(v)||v->down||d->cast_menu.rows||d->tv_backend)return 0;
    for(int i=0;i<TV_PEERS;i++)if(v->peers[i].photo)return 0;
    return 1;
}
int desk_tv_owns_volume(const Desk *d){return d->tv&&d->tv->sound!=NULL;}
static int master_level(const Desk *d){
    int level=(int)dj_num(d->settings,"speakerVolume",d->home.volume);
    return level<0?0:level>100?100:level;
}
static void sound_end(Desk *d){
    TV *v=d->tv;
    if(v->sound){
        int master=master_level(d);
        if(v->master!=master)desk_tv_sound_master(v->sound,master);
        desk_tv_sound_end(v->sound);v->sound=NULL;
    }
    v->pa=v->dac=v->sound_error=0;v->retry_sound=0;
}
/* Run after both player messages and DLNA control requests. Audio may start
 * later than the first picture; pictures and silent streams never need a PA. */
static void sound_poll(Desk *d,uint64_t now){
    TV *v=d->tv;
    /* A stopped player may still be draining ALSA in Destroy(). Leave its
     * DAC clock running but silence the external PA immediately. waitpid()
     * releases the route and restores the user's stereo mixer state. */
    if((!v->child&&!v->mirror)||(!v->stopping&&(v->photo==1||(!v->next_play&&(!v->playing||!v->audio))))){
        sound_end(d);return;
    }
    if(v->stopping&&!v->sound)return;
    int master=master_level(d);
    /* Headphone holds the DAC clock. Dropping both DAPM routes during mute
     * freezes PCM while the video clock advances, then replays stale audio. */
    int target=v->audio&&!v->paused&&!v->stopping?tv_gain_target(master,level(v)):0;
    int initial=target?(target<TV_DAC_QUIET?target:TV_DAC_QUIET):1;
    if(!v->sound){
        if(now<v->retry_sound)return;
        v->sound=desk_tv_sound_start(initial,target>0);
        v->pa=v->sound&&target>0;
        if(!v->sound){v->sound_error=1;v->retry_sound=now+1500;return;}
        v->master=master;v->dac=initial;v->gain_at=desk_millis();v->sound_error=0;
        return;
    }
    if(master!=v->master){desk_tv_sound_master(v->sound,master);v->master=master;}
    if(!target&&!v->pa&&v->dac==1)return;
    if(!target||!v->pa){
        if(!desk_tv_sound_gain(v->sound,initial))goto failed;
        if(v->pa!=(target>0)&&!desk_tv_sound_pa(v->sound,target>0))goto failed;
        v->pa=target>0;v->dac=initial;v->gain_at=now;return;
    }
    if(v->dac==target||now<=v->gain_at)return;
    int next=tv_gain_step(v->dac,target,now-v->gain_at);
    if(next==v->dac)return;
    if(!desk_tv_sound_gain(v->sound,next))goto failed;
    v->dac=next;v->gain_at=now;return;
failed:
    sound_end(d);v->sound_error=1;v->retry_sound=now+1500;
}
static void volume(TV *v,int value,int mute){
    v->volume=value;v->mute=mute;v->revision[1]++;v->dirty=1;
}
static void reveal(Desk *d){
    TV *v=d->tv;
    if(!v->child)desk_printers_video(d,0);
    if(d->tv_backend){
        if(v->child)return; /* The decoder can still be holding all of its surfaces. */
        if(!desk_renderer_tv_park(d,0))return;
        v->dirty=1;
    }else if(v->visual==1)desk_renderer_phone(d,DESK_PHONE_RESTORE);
    if(v->visual){desk_renderer_interrupt(d);v->visual=0;v->dirty=1;}
}
static void stop_item(Desk *d,int failed){
    TV *v=d->tv;v->next_play=v->playing=v->paused=0;v->failed=failed;v->seek=-1;v->retrying=0;
    drop(&v->file_fd);v->request.length=0;
    if(v->child&&!v->stopping){
        message(v->link,'Q',0,0);v->deadline=desk_millis()+2000;v->stopping=1;
    }
    sound_poll(d,desk_millis());
    v->owner_deadline=desk_millis()+20000;
    free(v->jpg);v->jpg=NULL;v->received=0;reveal(d);changed(v);
}
static void reset_item(Desk *d){
    TV *v=d->tv;stop_item(d,0);v->owner=0;memset(v->url,0,sizeof v->url);
    v->file_size=0;v->file_id[0]=0;
    v->position=v->duration=v->audio=v->frames=v->photo=0;v->reduced=v->reconnected=0;
}
/* libtplayer can resubmit a final frame during destruction. A lease is
 * granted only on an empty channel, while DSC owns the physical display.
 * The last release is made by the parent after waitpid, including timeout. */
static void return_plane(TV *v){
    if(!v->lease)return;
    int fd=open("/dev/disp",O_RDWR|O_CLOEXEC);
    if(fd>=0){release_media_plane(fd);close(fd);}
    v->lease=0;
}
static int tv_available(int *cma){
    FILE *f=fopen("/proc/meminfo","r");if(!f)return 0;
    char line[128];int kb=0;
    while(fgets(line,sizeof line,f)){
        if(sscanf(line,"MemAvailable: %d",&kb)==1&&!cma)break;
        if(cma&&sscanf(line,"CmaFree: %d",cma)==1&&kb)break;
    }
    fclose(f);return kb;
}
static int start_item(Desk *d){
    TV *v=d->tv;
    if(!v->url[0]||v->child)return 0;
    if(!v->reduced){v->preflight=v->required_kb=0;v->avc_refs=-1;}
    v->codec=v->guarded=v->denied_kb=v->room_kb=v->alloc_seen=v->cma_kb=v->current_kb=0;
    v->mapped_kb=v->map_limit_kb=v->buffering=v->http_status=v->fetch_code=0;
    desk_renderer_interrupt(d);
    if(v->photo!=1){
        int fd=open("/dev/disp",O_RDWR|O_CLOEXEC);struct disp_layer_config2 layer={0};
        unsigned long args[4]={0,(unsigned long)&layer,1,0};
        int busy=fd<0||ioctl(fd,DISP_LAYER_GET_CONFIG2,args)||layer.enable;
        if(fd>=0)close(fd);
        if(busy){v->failed=3;changed(v);return 0;}
    }
    TVSource s={.sender=v->owner,.angle=desk_rotation(d),.photo=v->photo,.reduced=v->reduced,.file_size=v->file_size};
    snprintf(s.url,sizeof s.url,"%s",v->url);
    int fd[2];if(socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,fd))return 0;
    /* Free the 2K scratch surfaces BEFORE Prepare requests its decoder
     * pictures. The player may never get to the first frame otherwise. */
    if(!v->photo)desk_printers_video(d,1);
    if(v->photo!=1)desk_renderer_tv(d,1);
    if(!v->photo&&!desk_renderer_tv_park(d,1)){
        /* No room or no detachable G2D layer: keep the waiting screen. */
        v->reduced=s.reduced=1;
    }
    int reserve_cma=0;
    s.budget_kb=v->min_kb=v->start_kb=tv_available(&reserve_cma);
    v->cma_kb=reserve_cma;v->current_kb=v->start_kb;
    /* The budgets include 8 MiB of reserved pages. Don't count excess
     * CMA twice when the kernel has just retired the desktop scanout. */
    if(reserve_cma>8192&&reserve_cma<s.budget_kb)s.budget_kb-=reserve_cma-8192;
    if(v->photo!=1&&v->start_kb>0&&v->start_kb<36000){
        close(fd[0]);close(fd[1]);stop_item(d,4);return 0;
    }
    if(!v->photo&&s.budget_kb<54000)v->reduced=s.reduced=1;
    if(!nonblock(fd[0])||send(fd[0],&s,sizeof s,MSG_NOSIGNAL)!=sizeof s){
        close(fd[0]);close(fd[1]);stop_item(d,1);return 0;
    }
    int file[2]={-1,-1},capacity=2*TV_FILE_BLOCK;
    if(s.file_size&&(socketpair(AF_UNIX,SOCK_SEQPACKET|SOCK_CLOEXEC,0,file)||!nonblock(file[0])||
       setsockopt(file[0],SOL_SOCKET,SO_SNDBUF,&capacity,sizeof capacity))){
        drop(&file[0]);drop(&file[1]);close(fd[0]);close(fd[1]);stop_item(d,1);return 0;
    }
    v->started=v->sample_at=v->progress_at=v->frame_at=desk_millis();
    v->expect_video=!v->photo;
    v->source_width=v->source_height=v->width=v->height=v->low_samples=v->limited=v->first_ms=v->decoded=0;
    pid_t pid=fork();
    if(!pid){
        if(dup2(fd[1],3)<0||fcntl(3,F_SETFD,0)<0)_exit(126);
        if(s.file_size&&(dup2(file[1],4)<0||fcntl(4,F_SETFD,0)<0))_exit(126);
        int nullfd=open("/dev/null",O_RDWR);
        if(nullfd<0)_exit(126);
        for(int i=0;i<3;i++)dup2(nullfd,i);
        for(int i=s.file_size?5:4;i<1024;i++)close(i);
        char *const args[]={"dsc-player","--tv-player",NULL};
        char *const env[]={"LD_LIBRARY_PATH=/opt/dsc/lib:/usr/lib:/lib","PATH=/usr/bin:/bin",NULL};
        execve("/proc/self/exe",args,env);_exit(127);
    }
    drop(&file[1]);v->file_fd=file[0];
    close(fd[1]);if(pid<0){close(fd[0]);stop_item(d,1);return 0;}
    v->kill_sent=0;v->link=fd[0];v->child=pid;v->lease=v->photo!=1;v->player_error=0;v->deadline=desk_millis()+18000;
    v->frames=v->audio=v->failed=v->position=v->duration=0;
    v->video_position=v->resynced=0;
    v->sent_angle=s.angle;v->display_angle=-1;v->rotate_at=0;
    v->next_play=1;changed(v);return 1;
}
static int play_item(Desk *d,int pause){
    TV *v=d->tv;
    if(!v->url[0])return 0;
    if(v->stopping){if(v->kill_sent)return 0;v->next_play=!pause;changed(v);return 1;}
    if(!running(v)){v->reduced=v->reconnected=0;return !pause&&start_item(d);}
    if(v->next_play)return !pause;
    if(v->paused==pause)return 1;
    if(v->photo==1||!message(v->link,'P',pause,0))return 0;
    v->paused=pause;v->frame_at=v->progress_at=desk_millis();changed(v);return 1;
}
static int receive_display(Desk *d,Signal e,const unsigned char *p,size_t n){
    TV *v=d->tv;
    if(e.op=='J'){
        if(v->photo!=1||n!=e.value||v->received+n>TV_JPEG)return 0;
        if(!v->jpg)v->jpg=malloc(TV_JPEG);
        if(!v->jpg)return 0;
        memcpy(v->jpg+v->received,p,n);v->received+=n;
    }else if(e.op=='I'){
        desk_renderer_interrupt(d);
        if(!v->jpg||!desk_cast_picture(d,v->jpg,v->received))return 0;
        unsigned char *small=realloc(v->jpg,v->received);
        if(small)v->jpg=small;
        v->display_angle=desk_rotation(d);v->visual=2;v->playing=1;v->next_play=0;v->frames=1;changed(v);
    }else if(e.op=='L')v->limited=e.value;
    else if(e.op=='C'){v->codec=e.value;v->guarded=e.extra;}
    else if(e.op=='G')v->alloc_seen=1;
    else if(e.op=='H'){v->http_status=e.value;v->fetch_code=e.extra;}
    else if(e.op=='U')v->buffering=e.value;
    else if(e.op=='V'){if(v->mapped_kb<e.value)v->mapped_kb=e.value;v->map_limit_kb=e.extra;}
    else if(e.op=='M'){v->room_kb=e.value;v->denied_kb=e.extra;}
    else if(e.op=='W'){v->source_width=e.value;v->source_height=e.extra;}
    else if(e.op=='F'||e.op=='R'||e.op=='Y'){
        v->avc_refs=e.value;v->required_kb=e.extra;
        if(e.op=='F')v->preflight=1;
        if(e.op=='Y')v->preflight=v->reduced=1;
    }
    else if(e.op=='D'){v->width=e.value;v->height=e.extra;}
    else if(e.op=='A')v->display_angle=e.value;
    else if(e.op=='X'){
        /* A Tina G2D pool has a fixed stride for the lifetime of its layer.
         * Rebuild only for a changed pool shape or a failed memory check.
         * Plain 0/180 turns never need to reconnect on a healthy link. */
        if(e.value!=v->sent_angle||!v->expect_video)return 1;
        if(e.value!=desk_rotation(d)){v->sent_angle=-1;return 1;}
        if(e.extra&&v->reduced){v->sent_angle=-1;v->rotate_at=desk_millis()+1500;return 1;}
        int resume=v->duration>0?(v->seek>=0?v->seek:v->video_position):-1;
        stop_item(d,0);
        if(e.extra)v->reduced=1;
        v->seek=resume;v->next_play=v->retrying=1;
    }
    else if(e.op=='a')v->audio=1;
    else if(e.op=='B'){
        v->duration=e.value>0?e.value:0;
        if(e.extra==2||e.extra==3)v->expect_video=0;
    }else if(e.op=='T'){
        int count=(unsigned)e.extra>>2;
        int advanced=count!=v->decoded;
        if(advanced||v->paused)v->frame_at=desk_millis();
        /* The player clock follows audio. Do not report audio-only progress
         * or use it as the resume point if video has stopped moving. */
        if(v->expect_video&&e.value>=0){
            if(advanced&&(e.extra&1))v->video_position=e.value;
            e.value=v->video_position;
        }
        v->decoded=count;
        if(e.extra&1){
            if(!v->visual){desk_renderer_interrupt(d);if(!desk_renderer_phone(d,DESK_PHONE_VISIBLE))return 0;v->visual=1;}
            if(!v->frames)v->first_ms=(int)(desk_millis()-v->started);
            v->frames=1;
        }
        if(e.extra&2)v->audio=1;
        /* Start() may succeed even when no decoder surface is available. */
        if(v->next_play&&(v->frames||(!v->expect_video&&v->audio))){
            v->playing=1;v->next_play=0;v->progress_at=desk_millis();
            if(v->seek>0)message(v->link,'S',v->seek,0);
            changed(v);
        }
        if(v->paused||(e.value>=0&&e.value!=v->position))v->progress_at=desk_millis();
        if(e.value>=0){if(e.value/1000!=v->position/1000)v->dirty=1;v->position=e.value;}
        if(v->seek>=0&&abs(v->seek-v->position)<1500)v->seek=-1;
        if(v->playing)v->deadline=desk_millis()+10000;
    }else if(e.op=='S')v->seek=-1;
    return 1;
}
/* MP4 clocks and audio callbacks can run long after the video queue stalls.
 * Only retry a real decoder start, never loop on a dead HTTP source. */
static void video_failure(Desk *d,int reason){
    TV *v=d->tv;
    int retry=v->expect_video&&!v->reduced&&(reason==4||v->decoded||v->source_width||v->width||v->audio);
    int resume=v->seek>=0?v->seek:v->video_position;
    stop_item(d,retry?0:reason);
    if(!retry)return;
    v->reduced=1;v->seek=resume>1000?resume:-1;
    if(v->child)v->next_play=v->retrying=1;
    else if(!start_item(d))stop_item(d,reason);
}
static int at_video_tail(const TV *v){
    return v->expect_video&&v->frames&&v->decoded&&v->duration>0&&v->seek<0&&
           v->video_position>=v->duration-1000;
}
static void poll_player(Desk *d,uint64_t now){
    TV *v=d->tv;if(!v->child)return;
    for(int i=0;i<32;i++){
        struct {Signal info;unsigned char part[TV_CHUNK];} packet;
        int n=recv(v->link,&packet,sizeof packet,MSG_DONTWAIT);
        if(n<=0)break;
        if(!v->stopping&&(n<(int)sizeof(Signal)||!receive_display(d,packet.info,packet.part,n-sizeof(Signal))))stop_item(d,1);
        /* Drain a large JPEG before reaping a producer which already exited. */
        if(i==31&&v->photo==1&&!v->stopping)return;
    }
    if(!v->stopping&&(v->denied_kb||(v->preflight&&!v->reduced))){video_failure(d,4);return;}
    int status=0;int rc=waitpid(v->child,&status,WNOHANG);
    if(rc<0&&errno==EINTR)return;
    if(!rc){
        if(!v->stopping&&now>=v->sample_at){
            int cma=0,kb=tv_available(&cma);
            v->cma_kb=cma;v->current_kb=kb;
            v->sample_at=now+(v->decoded>12||(!v->expect_video&&v->playing)?200:40);
            if(kb>0&&(!v->min_kb||kb<v->min_kb))v->min_kb=kb;
            /* MemAvailable includes reserved display memory. Start shedding
             * the large queue before page reclaim also blocks the UI. */
            int guard=v->expect_video&&!v->reduced?19456:13312;
            /* Once scans are advancing, base the reserve on the actual
             * unavailable CMA pool. Its size changes by several MiB between
             * items. Keep a full display handoff margin in ordinary RAM. */
            if(v->alloc_seen&&cma>0&&kb>=cma){
                /* At native 2K the display can need one more surface before
                 * the next sample. Leave headroom for that final handoff. */
                guard=cma+(!v->reduced&&(int64_t)v->source_width*v->source_height>=3000000?11264:7168);
                if(guard<13312)guard=13312;
            }
            v->low_samples=kb>0&&kb<guard?v->low_samples+1:0;
            /* A working decoder has already allocated its surfaces. A short
             * reclaim dip between frames need not restart the stream. Retain
             * the immediate hard floor, especially while preparing or stuck. */
            int flowing=v->playing&&!v->paused&&v->decoded>12&&now<v->frame_at+500;
            if(v->low_samples>=(flowing?7:2)||(kb>0&&kb<guard-3072)){video_failure(d,4);return;}
        }
        /* Some MP4s have an audio tail and no final video callback. Don't
         * relaunch (and seek past the end of) a video that already finished. */
        if(!v->stopping&&v->playing&&!v->paused&&at_video_tail(v)&&now>v->frame_at+1500){
            stop_item(d,0);return;
        }
        /* Once per scaled item, try to refill the decoder from the last
         * moving picture. Never seek a live source, while buffering, on a
         * pending user seek or when the original watchdog already expired. */
        if(!v->stopping&&v->playing&&v->reduced&&!v->resynced&&!v->paused&&
           !v->buffering&&v->expect_video&&v->frames&&v->seek<0&&v->video_position>0&&
           v->duration>0&&now>v->frame_at+2500&&now<v->frame_at+6000){
            v->resynced=1;
            if(message(v->link,'S',v->video_position,0)){
                v->seek=v->video_position;v->frame_at=v->progress_at=now;
            }
        }
        /* Player heartbeats alone don't prove that a frame was decoded. */
        if(!v->stopping&&v->expect_video&&!v->paused&&
           ((!v->frames&&now>v->started+12000)||(v->frames&&now>v->frame_at+6000))){
            video_failure(d,v->source_width&&!v->buffering&&!v->fetch_code?7:5);return;
        }
        if(!v->stopping&&v->playing&&!v->paused&&now>v->progress_at+12000){
            stop_item(d,5);return;
        }
        if(now>v->deadline){
            if(!v->stopping)stop_item(d,5);
            else if(!v->kill_sent){kill(v->child,SIGKILL);v->kill_sent=1;}
        }
        return;
    }
    drop(&v->file_fd);v->request.length=0;
    drop(&v->link);v->child=0;sound_end(d);return_plane(v);
    if(rc>0&&!v->stopping)v->player_error=WIFEXITED(status)?WEXITSTATUS(status):128+WTERMSIG(status);
    if(v->stopping){
        v->stopping=0;changed(v);
        if(!v->retrying)reveal(d);
        else {
            if(v->visual==1)desk_renderer_phone(d,DESK_PHONE_PREPARE);
            v->visual=0;v->retrying=0;
        }
        if(v->next_play&&!start_item(d))stop_item(d,1);
    }else if(v->visual!=2){
        int error=rc<0||!WIFEXITED(status)||WEXITSTATUS(status)!=0;
        if(v->player_error==128+SIGKILL||v->player_error==8)error=4;
        if(v->player_error==9)error=6;
        /* An immediate connection failure before any HTTP response may
         * recover with a fresh socket. Do not loop on HTTP errors or stalls. */
        if(v->player_error==10&&!v->reconnected&&!v->decoded&&!v->frames&&now<v->started+2500){
            v->reconnected=1;
            if(!start_item(d))stop_item(d,1);
            return;
        }
        if(!error&&v->expect_video&&v->duration>0&&!at_video_tail(v)&&
           (v->source_width||v->frames)&&v->seek<0)error=7;
        if(error==4||error==7||(error==1&&v->expect_video&&(v->decoded||v->source_width)))video_failure(d,error);
        else stop_item(d,error);
    }
}
/* The fragment stays in the phone's browser, never in a GET or Referer. */
static void issue_code(TV *v){
    unsigned char random[12],buf[qrcodegen_BUFFER_LEN_FOR_VERSION(4)],qr[sizeof buf];
    char uri[80];v->key[0]=v->matrix[0]=0;
    int fd=open("/dev/urandom",O_RDONLY|O_CLOEXEC);if(fd<0)return;
    int n=read(fd,random,sizeof random);close(fd);if(n!=sizeof random)return;
    for(int i=0;i<n;i++)snprintf(v->key+i*2,3,"%02x",random[i]);
    snprintf(uri,sizeof uri,"http://%s:%d/#%s",v->address,TV_PORT,v->key);
    if(!qrcodegen_encodeText(uri,buf,qr,qrcodegen_Ecc_MEDIUM,4,4,qrcodegen_Mask_AUTO,true)){v->key[0]=0;return;}
    for(int i=0;i<33*33;i++)v->matrix[i]=qrcodegen_getModule(qr,i%33,i/33)?'1':'0';
}
const char *desk_tv_code(const Desk *d){return d->tv?d->tv->matrix:"";}
#include "tv_upnp.inc"
#include "tv_wfd.inc"
#include "update_sha256.h"
int desk_tv_supported(void){return 1;}
/* Wake the main loop on a control request, media block or player message.
 * Without this, each 24/32 KiB read can wait a full desktop polling interval. */
static void watch_fd(int fd,fd_set *fds,int *maximum){
    if(fd<0||fd>=FD_SETSIZE)return;
    FD_SET(fd,fds);if(fd>*maximum)*maximum=fd;
}
void desk_tv_watch(const Desk *d,fd_set *reads,fd_set *writes,int *maximum){
    const TV *v=d->tv;if(!v)return;
    int free_peer=0;
    watch_fd(v->wfd.group.monitor-1,reads,maximum);
    watch_fd(v->wfd.group.dhcp-1,reads,maximum);
    if(v->mirror)wfd_media_watch(v->mirror,reads,writes,maximum);
    watch_fd(v->udp,reads,maximum);
    if(!v->request.length)watch_fd(v->file_fd,reads,maximum);
    if(!v->stopping)watch_fd(v->link,reads,maximum);
    for(int i=0;i<TV_PEERS;i++){
        const TVPeer *p=v->peers+i;
        if(p->fd<0)free_peer=1;
        else if(!p->wait_file)watch_fd(p->fd,p->len?writes:reads,maximum);
    }
    if(free_peer)watch_fd(v->http,reads,maximum);
}
int desk_tv_visual(const Desk *d){return d->tv&&(d->tv->visual||d->tv_backend);}
int desk_tv_mirroring(const Desk *d){return d->tv&&d->tv->wfd.phase==WFD_STREAM&&d->tv->mirror&&!d->tv->closing;}
int desk_tv_mirror_size(const Desk *d,int *width,int *input_state){
    if(!desk_tv_mirroring(d))return 0;
    const TV *v=d->tv;
    if(width)*width=v->mirror_info.width;
    if(input_state)*input_state=v->mirror_info.input_state;
    return v->mirror_info.visible?v->mirror_info.height:0;
}
void desk_tv_close(Desk *d){
    TV *v=d->tv;if(!v)return;
    if(!v->closing){
        desk_cast_menu_close(d);
        v->closing=1;
        if(v->mirror)mirror_end(d,0,desk_millis());else wfd_link_stop(&v->wfd);
        offline(v);stop_item(d,0);
    }
    /* A task blocked in a display ioctl can remain alive even after SIGKILL.
     * Retain its layer lease; never block the main loop or start a second
     * decoder while the first still owns the display channel. */
    if(v->child){
        poll_player(d,desk_millis());
        if(v->child)return;
    }
    v->child=0;return_plane(v);reveal(d);drop(&v->link);free(v);d->tv=NULL;
    d->home.pressed=d->home.gesture=d->home.panel=d->home.dock=0;
    desk_renderer_tv(d,0);
}
int desk_tv_open(Desk *d,char *error){
    if(d->display.standby){snprintf(error,DESK_ERR,"请先唤醒屏幕");return 0;}
    if(d->tv&&d->tv->closing){snprintf(error,DESK_ERR,"正在结束投屏");return 0;}
    if(d->tv)return 1;
    if(!d->home.enabled||d->headless||d->focused||d->settings_ui||d->printer_editor||d->pocket||d->screen_terminal||
       d->clock_notice_visible||desk_management_pairing_active()||d->renderer_suspended||!d->renderer||
       strcmp(dj_str(d->settings,"mode","cards"),"cards")||*d->cast_session){
        snprintf(error,DESK_ERR,"请先返回卡片桌面");return 0;
    }
    TV *v=calloc(1,sizeof *v);if(!v){snprintf(error,DESK_ERR,"无法打开无线投屏");return 0;}
    v->http=v->udp=v->link=v->file_fd=v->seek=-1;
    for(int i=0;i<TV_PEERS;i++)v->peers[i].fd=-1;
    v->volume=65;for(int i=0;i<3;i++)v->revision[i]=1;
    DscSha256 hash;unsigned char bytes[32];char hex[65];const char *id=desk_management_id();
    dsc_sha_init(&hash);dsc_sha_update(&hash,"DSC TV",6);dsc_sha_update(&hash,id,strlen(id));dsc_sha_final(&hash,bytes);
    bytes[6]=(bytes[6]&15)|64;bytes[8]=(bytes[8]&63)|128;dsc_sha_hex(bytes,hex);
    snprintf(v->uuid,sizeof v->uuid,"uuid:%.8s-%.4s-%.4s-%.4s-%.12s",hex,hex+8,hex+12,hex+16,hex+20);
    snprintf(v->name,sizeof v->name,"DSC-%.4s",hex+28);v->nonce=(unsigned)desk_millis();
    d->tv=v;d->home.panel=d->home.dock=d->home.pressed=d->home.gesture=0;
    desk_display_input_at(d,desk_millis(),time(NULL));desk_renderer_interrupt(d);
    wifi(d,desk_millis());mirror_poll(d,desk_millis());v->dirty=0;
    if(desk_render(d,error)){
        /* Let the display driver retire carousel buffers while the sender
         * is connecting. A first Play can arrive immediately after discovery. */
        desk_renderer_tv(d,1);desk_providers_pause(d);return 1;
    }
    desk_tv_close(d);return 0;
}
int desk_tv_poll(Desk *d,uint64_t now){
    TV *v=d->tv;
    if(v->closing){desk_tv_close(d);return !d->tv;}
    if(now>=v->keep_at){desk_display_input_at(d,now,time(NULL));v->keep_at=now+1000;}
    if(v->owner&&!v->child&&!running(v)&&now>=v->owner_deadline){int err=v->failed;reset_item(d);v->failed=err;}
    poll_player(d,now);
    if(!v->child&&!v->mirror&&d->tv_backend)reveal(d);
    int angle=desk_rotation(d);
    if(!v->stopping&&!v->down&&now>=v->rotate_at){
        if(v->visual==2&&v->jpg&&angle!=v->display_angle){
            if(desk_cast_picture(d,v->jpg,v->received))v->display_angle=angle;
            v->rotate_at=now+500;
        }else if(v->child&&v->expect_video&&v->frames&&angle!=v->sent_angle){
            if(message(v->link,'A',angle,0))v->sent_angle=angle;
            v->rotate_at=now+100;
        }
    }
    if(!mirror_poll(d,now))network(d,now);
    sound_poll(d,now);
    desk_cast_menu_refresh(d,menu_rows(v),v->paused,now);
    int dirty=v->dirty;v->dirty=0;return dirty&&!v->visual;
}
cJSON *desk_tv_snapshot(const Desk *d){
    TV *v=d->tv;cJSON *r=cJSON_CreateObject();
    cJSON_AddBoolToObject(r,"supported",1);cJSON_AddBoolToObject(r,"enabled",v!=NULL);
    if(!v)return r;
    mirror_snapshot(v,r);
    cJSON_AddBoolToObject(r,"direct",d->direct.phase==DIRECT_READY);
    cJSON_AddBoolToObject(r,"menuOpen",d->cast_menu.rows!=0);
    cJSON_AddBoolToObject(r,"browserFile",v->file_size&&running(v));
    cJSON_AddNumberToObject(r,"menuFocus",d->cast_menu.focus);
    if(v->mirror)cJSON_AddBoolToObject(r,"followDisplay",!d->cast_turn);
    cJSON_AddStringToObject(r,"name",v->name);cJSON_AddStringToObject(r,"address",v->address);
    cJSON_AddStringToObject(r,"transport",transport(v));cJSON_AddNumberToObject(r,"error",v->failed);
    cJSON_AddNumberToObject(r,"playerCode",v->player_error);
    cJSON_AddBoolToObject(r,"boundedCache",v->limited);
    cJSON_AddBoolToObject(r,"desktopParked",d->tv_backend!=NULL);
    cJSON_AddBoolToObject(r,"stopping",v->stopping);
    cJSON_AddBoolToObject(r,"closing",v->closing);
    cJSON_AddBoolToObject(r,"reducedMode",v->reduced);
    cJSON_AddBoolToObject(r,"preflightReduced",v->preflight);
    cJSON_AddBoolToObject(r,"reconnected",v->reconnected);
    if(v->codec)cJSON_AddStringToObject(r,"videoCodec",v->codec==264?"H.264":v->codec==265?"H.265":"other");
    cJSON_AddBoolToObject(r,"allocationGuard",v->guarded);
    cJSON_AddBoolToObject(r,"allocatorActive",v->alloc_seen);
    cJSON_AddNumberToObject(r,"availableKiB",v->current_kb);
    cJSON_AddNumberToObject(r,"cmaFreeKiB",v->cma_kb);
    cJSON_AddNumberToObject(r,"peakMappedKiB",v->mapped_kb);
    cJSON_AddNumberToObject(r,"mappedLimitKiB",v->map_limit_kb);
    cJSON_AddBoolToObject(r,"buffering",v->buffering);
    cJSON_AddNumberToObject(r,"degrees",desk_rotation(d));
    cJSON_AddNumberToObject(r,"displayDegrees",v->visual?v->display_angle:desk_rotation(d));
    cJSON_AddNumberToObject(r,"sourceStatus",v->http_status);
    cJSON_AddNumberToObject(r,"fetchCode",v->fetch_code);
    if(v->denied_kb){
        cJSON_AddNumberToObject(r,"refusedBufferKiB",v->denied_kb);
        cJSON_AddNumberToObject(r,"ordinaryAvailableKiB",v->room_kb);
    }
    if(v->required_kb){
        cJSON_AddNumberToObject(r,"referenceFrames",v->avc_refs);
        cJSON_AddNumberToObject(r,"nativeBudgetKiB",v->required_kb);
    }
    cJSON_AddNumberToObject(r,"startAvailableKiB",v->start_kb);
    cJSON_AddNumberToObject(r,"minAvailableKiB",v->min_kb);
    cJSON_AddNumberToObject(r,"videoWidth",v->width);cJSON_AddNumberToObject(r,"videoHeight",v->height);
    cJSON_AddNumberToObject(r,"sourceWidth",v->source_width);cJSON_AddNumberToObject(r,"sourceHeight",v->source_height);
    cJSON_AddNumberToObject(r,"firstFrameMs",v->first_ms);
    cJSON_AddNumberToObject(r,"decodedFrames",v->decoded);
    cJSON_AddNumberToObject(r,"videoPositionMs",v->video_position);
    cJSON_AddBoolToObject(r,"resynced",v->resynced);
    cJSON_AddBoolToObject(r,"pending",v->next_play||v->stopping);cJSON_AddBoolToObject(r,"playing",v->playing);
    cJSON_AddBoolToObject(r,"paused",v->paused);cJSON_AddBoolToObject(r,"visible",v->visual!=0);
    cJSON_AddBoolToObject(r,"video",v->frames&&v->photo!=1);cJSON_AddBoolToObject(r,"audio",v->audio);
    cJSON_AddBoolToObject(r,"muted",v->mute);
    cJSON_AddBoolToObject(r,"amplifierOn",v->pa);
    cJSON_AddBoolToObject(r,"audioRoute",v->sound!=NULL);
    cJSON_AddBoolToObject(r,"audioOutputError",v->sound_error);
    cJSON_AddNumberToObject(r,"masterVolume",master_level(d));
    cJSON_AddNumberToObject(r,"dacLevel",v->dac);
    cJSON_AddNumberToObject(r,"volume",level(v));cJSON_AddNumberToObject(r,"positionMs",v->position);
    cJSON_AddNumberToObject(r,"durationMs",v->duration);return r;
}
int desk_tv_event(Desk *d,const cJSON *event,char *error){
    TV *v=d->tv;const char *key=dj_str(event,"type","");
    if(v->closing)return 1;
    if(v->wfd.phase==WFD_ASK)return mirror_prompt(d,event,key,error);
    int selected;
    if(d->cast_menu.rows||!strcmp(key,"click")||!strcmp(key,"back")){
        v->down=0;
        if(v->mirror)wfd_media_contacts(v->mirror,NULL,-1);
        selected=desk_cast_menu_input(d,event,menu_rows(v),v->paused);
    }else if(!strcmp(key,"touch")){
        const char *phase=dj_str(event,"phase","");
        if(!strcmp(phase,"down")){v->down=tv_options_hit(d,event);return 1;}
        if(!strcmp(phase,"cancel")||!tv_options_hit(d,event))v->down=0;
        if(strcmp(phase,"up")||!v->down)return 1;
        v->down=0;
        desk_cast_menu_open(d,menu_rows(v),v->paused);return 1;
    }else if(!strcmp(key,"rotate")&&running(v)){
        double step=dj_num(event,"delta",0);if(step>=-100&&step<=100){
            int vol=v->volume+(int)step*(dj_bool(d->settings,"encoderReversed",0)?-5:5);
            volume(v,vol<0?0:vol>100?100:vol,0);
        }
        return 1;
    }else return 1;
    if(selected==CAST_EXIT)desk_tv_close(d);
    else if(selected==CAST_STOP&&wfd_busy(&v->wfd))mirror_end(d,0,desk_millis());
    else if(selected==CAST_PAUSE&&v->mirror)wfd_media_pause(v->mirror,!v->paused);
    else if(selected==CAST_STOP)reset_item(d);
    else if(selected==CAST_PAUSE)play_item(d,!v->paused);
    else return 1;
    return desk_render(d,error);
}
#else
int desk_tv_supported(void){return 0;}
int desk_tv_idle(const Desk *d){return d->tv==NULL;}
int desk_tv_owns_volume(const Desk *d){(void)d;return 0;}
const char *desk_tv_code(const Desk *d){(void)d;return "";}
int desk_tv_visual(const Desk *d){(void)d;return 0;}
int desk_tv_mirroring(const Desk *d){(void)d;return 0;}
int desk_tv_mirror_size(const Desk *d,int *width,int *state){(void)d;(void)width;(void)state;return 0;}
void desk_tv_contacts(Desk *d,const DeskTouchPoint *points,int n){(void)d;(void)points;(void)n;}
int desk_tv_open(Desk *d,char *error){(void)d;snprintf(error,DESK_ERR,"TV receiver unavailable");return 0;}
void desk_tv_close(Desk *d){(void)d;}
int desk_tv_poll(Desk *d,uint64_t now){(void)d;(void)now;return 0;}
int desk_tv_event(Desk *d,const cJSON *event,char *error){(void)d;(void)event;(void)error;return 0;}
int desk_tv_player(void){return 2;}
cJSON *desk_tv_snapshot(const Desk *d){(void)d;return dj_parse("{\"supported\":false,\"enabled\":false}");}
#endif
