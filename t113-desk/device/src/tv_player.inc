/* A fresh process per item keeps a stalled vendor player out of the UI loop.
 * Cedar sees only the loopback HTTP resource, never a controller-supplied URL.
 * The relay only fetches this item and streams bytes; no flash downloads. */
#include <stdbool.h>
/* Tina keeps its HTTP/cache settings in a single system file. Give only
 * this one-shot process a private, RAM-backed view, preserving codec
 * registrations and platform settings. Never edit the shared configuration. */
#include <sched.h>
#include <sys/mount.h>
#include <sys/resource.h>
static int player_limits(int reduced){
    const struct {const char *name;int limit;} limits[]={
        {"start_play_cache_video_frame_num",4},{"start_play_cache_size",64},
        {"cache_buffer_size",1536},{"cache_buffer_size_live",1536},
        {"start_play_cache_time",1},{"max_start_play_chache_size",512},
        /* 1 MiB stalls Prepare before the first GET on the T113 image. */
        {"max_cache_buffer_size",2048},{"max_http_stream_buf_size",2048},
        {"pic_4list_num",2},{"pic_4di_num",0},{"pic_4smooth_num",1},
        /* The layer needs two slots and the decoder needs one frame of
         * lookahead, including when the screen is upside down. */
        {"scaledown_large_video_flag",reduced}
    };
    const char *path="/etc/cedarx.conf";
    if(unshare(CLONE_NEWNS)||mount(NULL,"/",NULL,MS_REC|MS_PRIVATE,NULL))return 0;
    FILE *in=fopen(path,"r");if(!in)return 0;
    char tmp[]="/tmp/dsc-tv-XXXXXX";
    int fd=mkstemp(tmp);if(fd<0){fclose(in);return 0;}
    FILE *out=fdopen(fd,"w");if(!out){close(fd);unlink(tmp);fclose(in);return 0;}
    char line[1024],key[80];int section=0,scaled=0,ok=0;
    while(fgets(line,sizeof line,in)){
        if(sscanf(line," [%79[^]]",key)==1)section=!strcmp(key,"paramter");
        if(section&&sscanf(line," %79[a-z0-9_] =",key)==1&&strchr(line,'=')){
            for(size_t i=0;i<sizeof limits/sizeof limits[0];i++){
                if(strcmp(key,limits[i].name))continue;
                snprintf(line,sizeof line,"%s = %d\n",key,limits[i].limit);
                if(!strcmp(key,"scaledown_large_video_flag"))scaled=1;
                break;
            }
        }
        if(fputs(line,out)==EOF)goto done;
    }
    if(scaled&&feof(in)&&!ferror(in)&&!fflush(out)&&!mount(tmp,path,NULL,MS_BIND,NULL))ok=1;
done:
    unlink(tmp);fclose(out);fclose(in);return ok;
}

#ifdef DSC_TV_CEDARC
#include "vdecoder.h"
#include "sc_interface.h"
#include "tv_avc.inc"
#else
typedef uint32_t u32;
typedef int32_t s32;
#endif
#include "sunxi_display2.h"
#include "g2d_driver.h"
#include "ion.h"
typedef struct {
    int client,status,sent,photo;
    long long length,first,last,total;
    size_t received,used;
    unsigned char prefix[16];
} MediaFetch;
static TVSource source;
static int transfers,format_checked,received_header;
static unsigned prepared_size;
/* The Tina layer reads its G2D configuration for each queued picture. Keep
 * that choice local to this one-shot player. VE rotation is prepare-only and
 * would require dropping the audio clock and re-opening the HTTP source. */
static int wanted_angle,queued_angle=-1,rotation_shape=-1,rotation_pool;
static int media_side(int a){return a==90||a==270;}
static _Thread_local int frame_angle;
__attribute__((visibility("default")))
int GetConfigParamterInt(const char *name,int fallback){
    if(source.url[0]&&name){
        if(!strcmp(name,"g2d_rotate_flag")){
            int a=__atomic_load_n(&wanted_angle,__ATOMIC_ACQUIRE);
            frame_angle=a;
            if(!a)__atomic_store_n(&queued_angle,0,__ATOMIC_RELEASE);
            return a!=0;
        }
        if(!strcmp(name,"g2d_rotate_degree")){
            __atomic_store_n(&rotation_shape,media_side(frame_angle),__ATOMIC_RELEASE);
            __atomic_store_n(&queued_angle,frame_angle,__ATOMIC_RELEASE);
            return frame_angle;
        }
    }
    typedef int (*ReadInt)(const char *,int);
    ReadInt original=(ReadInt)dlsym(RTLD_NEXT,"GetConfigParamterInt");
    return original?original(name,fallback):fallback;
}
#ifdef DSC_TV_CEDARC
/* The system ION heap can exhaust normal pages in one burst, well before
 * the UI's next sample. Wrap only the private player's Cedar allocation
 * callbacks, leaving the SDK's operations and all other processes intact. */
static struct ScMemOpsS guarded_ops;
static const struct ScMemOpsS *base_ops;
static pthread_mutex_t surface_lock=PTHREAD_MUTEX_INITIALIZER;
static int allocation_denied,reported_allocator;
static void *tv_picture_alloc(int size,void *ops,void *self,int uncached){
    void *(*alloc)(int,void *,void *)=uncached?base_ops->palloc_no_cache:base_ops->palloc;
    if(size<=0||!alloc)return NULL;
    if(size<65536)return alloc(size,ops,self);
    pthread_mutex_lock(&surface_lock);
    void *p=NULL;
    if(!allocation_denied){
        int cma=0,kb=tv_available(&cma);
        if(!reported_allocator)reported_allocator=message(3,'G',kb,cma);
        if(tv_surface_fits(kb,cma,size))p=alloc(size,ops,self);
        if(!p){
            allocation_denied=1;
            message(3,'M',kb>cma?kb-cma:0,(int)(((int64_t)size+1023)/1024));
        }
    }
    pthread_mutex_unlock(&surface_lock);
    return p;
}
static void *tv_palloc(int n,void *ops,void *self){return tv_picture_alloc(n,ops,self,0);}
static void *tv_palloc_uncached(int n,void *ops,void *self){return tv_picture_alloc(n,ops,self,1);}
static int tv_guard_memory(VConfig *cfg){
    struct ScMemOpsS *m=cfg->memops;
    if(!m){
        struct ScMemOpsS *(*get_ops)(void)=dlsym(RTLD_DEFAULT,"MemAdapterGetOpsS");
        if(get_ops)m=get_ops();
    }
    if(!m||!m->palloc)return 0;
    if(m==&guarded_ops)return 1;
    if(!base_ops){
        base_ops=m;guarded_ops=*m;
        guarded_ops.palloc=tv_palloc;
        if(m->palloc_no_cache)guarded_ops.palloc_no_cache=tv_palloc_uncached;
    }
    if(m!=base_ops)return 0;
    cfg->memops=&guarded_ops;
    return 1;
}
/* TPlayer has no VBV setter. Its libplayer uses the same public CedarC ABI
 * as our phone receiver. Bound the compressed queue only in the isolated TV
 * process. Keep the decoder's reference count, B frames and timing intact. */
__attribute__((visibility("default")))
int InitializeVideoDecoder(VideoDecoder *decoder,VideoStreamInfo *info,VConfig *cfg){
    typedef int (*Init)(VideoDecoder *,VideoStreamInfo *,VConfig *);
    Init init=(Init)dlsym(RTLD_NEXT,"InitializeVideoDecoder");
    if(!init)return -1;
    if(source.url[0]&&info&&cfg){
        if(info->nWidth>0&&info->nWidth<=4096&&info->nHeight>0&&info->nHeight<=4096)
            __atomic_store_n(&prepared_size,((unsigned)info->nWidth<<16)|info->nHeight,__ATOMIC_RELEASE);
        message(3,'W',info->nWidth,info->nHeight);
        int avc=info->eCodecFormat==VIDEO_CODEC_FORMAT_H264;
        int hevc=info->eCodecFormat==VIDEO_CODEC_FORMAT_H265;
        int guarded=!info->bSecureStreamFlag&&tv_guard_memory(cfg);
        message(3,'C',avc?264:hevc?265:1,guarded);
        if(!guarded)return -1;
        int64_t pixels=(int64_t)info->nWidth*info->nHeight;
        int refs=avc?tv_avc_refs((const uint8_t *)info->pCodecSpecificData,info->nCodecSpecificDataLen):-1;
        /* Unknown DPBs, including HEVC, get the conservative four-reference
         * budget. Never change the codec's own reference picture count. */
        int need=tv_avc_budget(info->nWidth,info->nHeight,refs);
        int defer=!source.reduced&&(need>source.budget_kb||info->nWidth>2560||
                  info->nHeight>2560||pixels>2560*1440);
        /* Choose the hardware output size before allocating pictures. Some
         * senders only serve the original GET; don't reopen it just to scale. */
        int scalable=pixels>1280*720&&(avc||hevc);
        if(defer&&!scalable){message(3,'F',refs,need);return -1;}
        if(!message(3,defer?'Y':'R',refs,need))return -1;
        if(scalable&&(source.reduced||defer)){
            cfg->bScaleDownEn=1;
            cfg->nHorizonScaleDownRatio=cfg->nVerticalScaleDownRatio=1;
            /* HEVC still retains its full-resolution reference pictures.
             * Avoid an additional speculative output on the memory-tight
             * QHD path; preserve both scanout slots and all references. */
            if(hevc&&pixels>=3000000)cfg->nDecodeSmoothFrameBufferNum=0;
        }
        /* Account for three aligned NV21 rotation surfaces. The direct path
         * should keep its native resolution until a transform is requested. */
        if(info->nWidth>0&&info->nWidth<=4096&&info->nHeight>0&&info->nHeight<=4096){
            int w=(info->nWidth+31)&~31,h=(info->nHeight+15)&~15;
            int kb=(w*h*9+2047)/2048;
            if(cfg->bScaleDownEn)kb=(kb+3)/4;
            __atomic_store_n(&rotation_pool,kb,__ATOMIC_RELEASE);
        }
        if(!cfg->nVbvBufferSize||cfg->nVbvBufferSize>1536*1024)cfg->nVbvBufferSize=1536*1024;
    }
    return init(decoder,info,cfg);
}
#endif
static curl_socket_t media_socket(void *opaque,curlsocktype type,struct curl_sockaddr *addr){
    (void)opaque;(void)type;
    if(addr->family!=AF_INET||(addr->socktype&~(SOCK_CLOEXEC|SOCK_NONBLOCK))!=SOCK_STREAM)return CURL_SOCKET_BAD;
    struct sockaddr_in a;memcpy(&a,&addr->addr,sizeof a);
    if(!media_origin(a.sin_addr.s_addr,ntohs(a.sin_port),source.sender))return CURL_SOCKET_BAD;
    /* There are two TCP queues per range request in addition to Cedar's
     * HTTP and demux caches. Bound both sides before streaming starts. */
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0),bytes=160*1024;
    if(fd>=0)setsockopt(fd,SOL_SOCKET,SO_RCVBUF,&bytes,sizeof bytes);
    return fd;
}
static size_t media_header(char *p,size_t size,size_t n,void *arg){
    MediaFetch *f=arg;char line[160];n*=size;if(n>=sizeof line)return n;
    memcpy(line,p,n);line[n]=0;
    if(!strncmp(line,"HTTP/",5)){
        __atomic_store_n(&received_header,1,__ATOMIC_RELEASE);
        f->status=0;sscanf(line,"HTTP/%*s %d",&f->status);
        f->length=f->total=-1;f->first=0;f->last=-1;
    }else if(!strncasecmp(line,"Content-Length:",15))sscanf(line+15,"%lld",&f->length);
    else if(!strncasecmp(line,"Content-Range:",14))sscanf(line+14," bytes %lld-%lld/%lld",&f->first,&f->last,&f->total);
    return n;
}
static int media_send(int fd,const void *data,size_t n){
    const char *p=data;while(n){ssize_t k=send(fd,p,n,MSG_NOSIGNAL);if(k<=0)return 0;p+=k;n-=k;}return 1;
}
static int media_start(MediaFetch *f){
    const unsigned char *p=f->prefix;
    if(f->photo)return p[0]==255&&p[1]==216;
    int partial=f->status==206;
    if(partial&&(f->first<0||f->last<f->first||f->total<=f->last))return 0;
    /* Only ordinary media containers: no playlists, external references or
     * HTML error pages. Subsequent ranges are part of the same stream. */
    int type=__atomic_load_n(&format_checked,__ATOMIC_ACQUIRE);
    if(!f->first){
        type=(!memcmp(p+4,"ftyp",4)||!memcmp(p+4,"moov",4)||!memcmp(p+4,"mdat",4))?1:
             (!memcmp(p,"ID3",3)||(p[0]==255&&(p[1]&224)==224))?2:
             !memcmp(p,"RIFF",4)&&!memcmp(p+8,"WAVE",4)?3:0;
        if(type)__atomic_store_n(&format_checked,type,__ATOMIC_RELEASE);
    }
    if(!type)return 0;
    char extra[180]="",header[512];
    if(partial)snprintf(extra,sizeof extra,"Content-Range: bytes %lld-%lld/%lld\r\nContent-Length: %lld\r\n",f->first,f->last,f->total,f->last-f->first+1);
    else if(f->length>=0)snprintf(extra,sizeof extra,"Content-Length: %lld\r\n",f->length);
    int n=snprintf(header,sizeof header,"HTTP/1.1 %s\r\nContent-Type: %s\r\nAccept-Ranges: bytes\r\n%sConnection: close\r\n\r\n",
        partial?"206 Partial Content":"200 OK",type==1?(source.photo==4?"audio/mp4":"video/mp4"):type==2?"audio/mpeg":"audio/wav",extra);
    return media_send(f->client,header,n);
}
static int media_bytes(MediaFetch *f,const unsigned char *p,size_t n){
    if(!f->photo)return media_send(f->client,p,n);
    if(f->received+n>TV_JPEG)return 0;
    f->received+=n;
    while(n){
        size_t k=n>TV_CHUNK?TV_CHUNK:n;Signal info={'J',(int)k,0};
        struct iovec pair[2]={{&info,sizeof info},{(void*)p,k}};
        struct msghdr packet={.msg_iov=pair,.msg_iovlen=2};
        if(sendmsg(3,&packet,MSG_NOSIGNAL)!=(ssize_t)(k+sizeof info))return 0;
        p+=k;n-=k;
    }
    return 1;
}
static size_t media_body(char *data,size_t size,size_t count,void *arg){
    MediaFetch *f=arg;size_t n=size*count,left=n;const unsigned char *p=(unsigned char*)data;
    if(f->status>=300&&f->status<400)return n;
    if(f->status!=200&&f->status!=206)return 0;
    if(!f->sent){
        if(!f->first||f->photo){
            while(left&&f->used<sizeof f->prefix){f->prefix[f->used++]=*p++;left--;}
            if(f->used<sizeof f->prefix)return n;
        }
        if(!media_start(f)||!media_bytes(f,f->prefix,f->used))return 0;
        f->sent=1;
    }
    return !left||media_bytes(f,p,left)?n:0;
}
/* Browser File.slice supplies only the range Cedar currently wants. Serialize
 * each individual request/reply, never a whole range: a tail metadata probe
 * must make progress even while the first demux connection is backpressured. */
static pthread_mutex_t file_lock=PTHREAD_MUTEX_INITIALIZER;
static int fetch_phone_file(MediaFetch *f,const char *range){
    int64_t pos,stop;
    if(!tv_file_range(range,source.file_size,&pos,&stop))return 0;
    f->status=*range?206:200;f->first=pos;f->last=stop-1;f->total=source.file_size;f->length=stop-pos;
    /* The vendor demuxer can start on the first tiny HTTP read and then
     * starve before its first IDR has left the queue. Feed a short burst
     * for an opening MP4 range only. Keep seeks, audio and tails immediate. */
    int burst=!pos&&!source.photo&&stop>=4*TV_FILE_BLOCK?4:1;
    char *data=malloc((size_t)burst*TV_FILE_BLOCK);
    if(!data&&burst>1){burst=1;data=malloc(TV_FILE_BLOCK);}
    if(!data)return 0;
    size_t queued=0;uint64_t until=0;
    while(pos<stop){
        int n=stop-pos>TV_FILE_BLOCK?TV_FILE_BLOCK:(int)(stop-pos);
        TVFileRead request={pos,n,0};
        pthread_mutex_lock(&file_lock);
        int ok=send(4,&request,sizeof request,MSG_NOSIGNAL)==sizeof request&&recv(4,data+queued,n,MSG_TRUNC)==n;
        if(!ok)shutdown(4,SHUT_RDWR);
        pthread_mutex_unlock(&file_lock);
        if(!ok)break;
        if(pos==f->first){
            __atomic_store_n(&received_header,1,__ATOMIC_RELEASE);
            message(3,'H',f->status,0);
        }
        if(burst>1&&!queued)until=desk_millis()+240;
        queued+=n;pos+=n;
        if(queued<(size_t)burst*TV_FILE_BLOCK&&pos<stop&&desk_millis()<until)continue;
        if(media_body(data,1,queued,f)!=queued){free(data);return 0;}
        if(burst>1){char *small=realloc(data,TV_FILE_BLOCK);if(small)data=small;burst=1;}
        queued=0;
    }
    free(data);return pos==stop&&f->sent;
}
static int fetch_media(MediaFetch *f,const char *range){
    if(source.file_size)return fetch_phone_file(f,range);
    CURL *c=curl_easy_init();if(!c)return 0;
    /* The firmware ships libcurl 7.x. Use the long mask ABI also on newer SDKs. */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    long schemes=CURLPROTO_HTTPS|(!strncasecmp(source.url,"http:",5)?CURLPROTO_HTTP:0);
    if(curl_easy_setopt(c,CURLOPT_PROTOCOLS,schemes)||curl_easy_setopt(c,CURLOPT_REDIR_PROTOCOLS,schemes)||
       curl_easy_setopt(c,CURLOPT_OPENSOCKETFUNCTION,media_socket)){curl_easy_cleanup(c);return 0;}
#pragma clang diagnostic pop
    curl_easy_setopt(c,CURLOPT_URL,source.url);curl_easy_setopt(c,CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(c,CURLOPT_PROXY,"");curl_easy_setopt(c,CURLOPT_IPRESOLVE,CURL_IPRESOLVE_V4);
    curl_easy_setopt(c,CURLOPT_CAINFO,"/opt/dsc/assets/certs/cacert.pem");
    curl_easy_setopt(c,CURLOPT_FOLLOWLOCATION,1L);curl_easy_setopt(c,CURLOPT_MAXREDIRS,3L);
    curl_easy_setopt(c,CURLOPT_CONNECTTIMEOUT,6L);curl_easy_setopt(c,CURLOPT_LOW_SPEED_LIMIT,256L);
    curl_easy_setopt(c,CURLOPT_LOW_SPEED_TIME,15L);curl_easy_setopt(c,CURLOPT_USERAGENT,"DSC/1.0 UPnP/1.0 DLNADOC/1.50");
    if(range&&*range)curl_easy_setopt(c,CURLOPT_RANGE,range);
    curl_easy_setopt(c,CURLOPT_HEADERFUNCTION,media_header);curl_easy_setopt(c,CURLOPT_HEADERDATA,f);
    curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,media_body);curl_easy_setopt(c,CURLOPT_WRITEDATA,f);
    CURLcode result=curl_easy_perform(c);
    if(!f->photo)message(3,'H',f->status,(int)result);
    int ok=result==CURLE_OK&&f->sent;curl_easy_cleanup(c);return ok;
}
static void *relay_stream(void *arg){
    int fd=(int)(intptr_t)arg;struct timeval timeout={3,0};
    int bytes=64*1024;
    setsockopt(fd,SOL_SOCKET,SO_SNDBUF,&bytes,sizeof bytes);
    setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof timeout);
    char request[4096]={0},range[56]="";int used=0;
    while(used<(int)sizeof request-1&&!strstr(request,"\r\n\r\n")){
        int n=recv(fd,request+used,sizeof request-used-1,0);if(n<=0)goto done;used+=n;
    }
    if(strncmp(request,"GET /media.",11))goto done;
    const char *p=strcasestr(request,"\r\nRange:");
    if(p){p+=8;while(*p==' ')p++;
        if(strncasecmp(p,"bytes=",6))goto done;
        p+=6;size_t n=strspn(p,"0123456789-");if(!n||n>=sizeof range||p[n]!='\r')goto done;
        memcpy(range,p,n);
    }
    MediaFetch f={.client=fd};fetch_media(&f,range);
    if(!f.sent){const char reply[]="HTTP/1.1 415 Unsupported Media Type\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";media_send(fd,reply,sizeof reply-1);}
done:
    close(fd);__atomic_sub_fetch(&transfers,1,__ATOMIC_RELAXED);return NULL;
}
static void *serve_media(void *arg){
    int fd=(int)(intptr_t)arg;
    for(;;){
        int peer=accept(fd,NULL,NULL);if(peer<0){if(errno==EINTR)continue;return NULL;}
        pthread_t th;
        if(__atomic_add_fetch(&transfers,1,__ATOMIC_RELAXED)>3||pthread_create(&th,NULL,relay_stream,(void*)(intptr_t)peer)){
            __atomic_sub_fetch(&transfers,1,__ATOMIC_RELAXED);close(peer);
        }else pthread_detach(th);
    }
}
static int local_media(char path[96]){
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);
    struct sockaddr_in local={.sin_family=AF_INET,.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
    socklen_t len=sizeof local;pthread_t th;
    if(fd<0||bind(fd,(void*)&local,len)||getsockname(fd,(void*)&local,&len)||listen(fd,3)||
       pthread_create(&th,NULL,serve_media,(void*)(intptr_t)fd))return 0;
    pthread_detach(th);
    snprintf(path,96,"http://127.0.0.1:%d/media.%s",ntohs(local.sin_port),source.photo==2?"mp3":source.photo==3?"wav":"mp4");
    return 1;
}
/* Tina TPlayer C ABI. Load only in the short-lived child so cards and the
 * low-latency PC sender retain their own memory budget and decoder setup. */
typedef struct {
    void *(*Create)(int);
    void (*Destroy)(void *);
    int (*SetNotifyCallback)(void *,int (*)(void*,int,int,void*),void *);
    int (*SetDataSource)(void *,const char *,const void *);
    int (*Prepare)(void *),(*Start)(void *),(*Pause)(void *),(*Stop)(void *);
    int (*SeekTo)(void *,int),(*SetVolume)(void *,int);
    int (*GetDuration)(void *,int *),(*GetCurrentPosition)(void *,int *);
    void (*SetDisplayRect)(void *,int,int,unsigned,unsigned);
    int (*SetHoldLastPicture)(void *,int);
} TVApi;
static int load_player(TVApi *api){
    void *h=dlopen("libtplayer.so",RTLD_NOW|RTLD_GLOBAL);if(!h)return 0;
#define TV_LOAD(fn) if(!(api->fn=dlsym(h,"TPlayer" #fn)))return 0
    api->SetHoldLastPicture=dlsym(h,"TPlayerSetHoldLastPicture");
    TV_LOAD(Create);TV_LOAD(Destroy);TV_LOAD(SetNotifyCallback);TV_LOAD(SetDataSource);
    TV_LOAD(Prepare);TV_LOAD(Start);TV_LOAD(Pause);TV_LOAD(Stop);TV_LOAD(SeekTo);
    TV_LOAD(SetVolume);TV_LOAD(GetDuration);TV_LOAD(GetCurrentPosition);TV_LOAD(SetDisplayRect);
#undef TV_LOAD
    return 1;
}
static int finished,has_audio;
static unsigned delivered;
static int tv_notify(void *opaque,int msg,int ext,void *param){
    (void)opaque;(void)ext;(void)param;
    if(msg==5||msg==6)message(3,'U',msg==5,0);
    if(msg==1||msg==3)__atomic_store_n(&finished,msg,__ATOMIC_RELEASE);
    if(msg==11)__atomic_add_fetch(&delivered,1,__ATOMIC_RELAXED);
    if(msg==12&&!__atomic_exchange_n(&has_audio,1,__ATOMIC_ACQ_REL))message(3,'a',0,0);
    return 0;
}
static int layer_rect(int fd,int *w,int *h){
    struct disp_layer_config2 layer={.channel=0,.layer_id=0};
    unsigned long args[4]={0,(unsigned long)&layer,1,0};
    if(fd<0||ioctl(fd,DISP_LAYER_GET_CONFIG2,args)||!layer.enable)return 0;
    *w=(int)(layer.info.fb.crop.width>>32);*h=(int)(layer.info.fb.crop.height>>32);
    return *w>0&&*w<=4096&&*h>0&&*h<=4096;
}
/* TPlayer may keep the final NV21 frame enabled even after Destroy. Do
 * not release somebody else's layer: the player must have acquired a free
 * VI channel and the returned layer must match the Tina video plane. */
static void release_media_plane(int fd){
    struct disp_layer_config2 layer={.channel=0,.layer_id=0};
    unsigned long args[4]={0,(unsigned long)&layer,1,0};
    if(fd<0||ioctl(fd,DISP_LAYER_GET_CONFIG2,args)||!layer.enable||layer.info.zorder!=0||
       (layer.info.fb.format!=DISP_FORMAT_YUV420_SP_VUVU&&layer.info.fb.format!=DISP_FORMAT_YUV420_SP_UVUV))return;
    layer.enable=0;
    if(!ioctl(fd,DISP_LAYER_SET_CONFIG2,args))usleep(40000);
}
static struct disp_rect media_rect(int w,int h){
    int x=2048,y=(2048*h/w)&~1;if(y>1536){y=1536;x=(1536*w/h)&~1;}
    return (struct disp_rect){(2048-x)/2,(1536-y)/2,x,y};
}
static void fit_media(TVApi *api,void *player,int w,int h){
    struct disp_rect r=media_rect(w,h);
    if(r.width&&r.height)api->SetDisplayRect(player,r.x,r.y,r.width,r.height);
}
/* A paused TPlayer queues no pictures. Rotate its currently owned NV12/21
 * scanout into a temporary DMA buffer. Do not seek, step playback or alter
 * decoder reference pictures. Only a paused layer gets a second submitter. */
static int still_buffer(size_t bytes){
    int cma=0,kb=tv_available(&cma);
    if(kb-cma<(int)((bytes+1023)/1024)+8192)return -1;
    int ion=open("/dev/ion",O_RDWR|O_CLOEXEC),fd=-1;
    if(ion<0)return -1;
    struct ion_heap_data heaps[16];
    struct ion_heap_query q={.cnt=16,.heaps=(uintptr_t)heaps};
    if(!ioctl(ion,ION_IOC_HEAP_QUERY,&q))for(unsigned i=0;i<q.cnt&&i<16;i++){
        if(heaps[i].type!=ION_HEAP_TYPE_SYSTEM||heaps[i].heap_id>=32)continue;
        struct ion_allocation_data a={.len=bytes,.heap_id_mask=1u<<heaps[i].heap_id};
        if(!ioctl(ion,ION_IOC_ALLOC,&a)){fd=a.fd;break;}
    }
    close(ion);return fd;
}
static int rotate_still(int display,int delta,int *held){
    struct disp_layer_config2 layer={.channel=0,.layer_id=0};
    unsigned long args[4]={0,(unsigned long)&layer,1,0};
    if(ioctl(display,DISP_LAYER_GET_CONFIG2,args)||!layer.enable||layer.info.zorder!=0)return 0;
    struct disp_fb_info2 *fb=&layer.info.fb;
    if(fb->fd<0||fb->lbc_en||fb->fbd_en||fb->metadata_flag||
       (fb->format!=DISP_FORMAT_YUV420_SP_VUVU&&fb->format!=DISP_FORMAT_YUV420_SP_UVUV))return 0;
    int x=fb->crop.x>>32,y=fb->crop.y>>32,w=fb->crop.width>>32,h=fb->crop.height>>32;
    int sw=fb->size[0].width,sh=fb->size[0].height;
    if(sw<=0||sh<=0||sw>4096||sh>4096||x<0||y<0||w<2||h<2||x>sw-w||y>sh-h||
       ((w|h|x|y|sw|sh)&1)||w*h>2560*1440)return 0;
    int dw=media_side(delta)?h:w,dh=media_side(delta)?w:h;
    int fd=still_buffer((size_t)dw*dh*3/2);if(fd<0)return 0;
    int g=open("/dev/g2d",O_RDWR|O_CLOEXEC);
    g2d_blt_h job={0};
    job.flag_h=delta==90?G2D_ROT_90:delta==180?G2D_ROT_180:G2D_ROT_270;
    job.src_image_h=(g2d_image_enh){.fd=fb->fd,.width=sw,.height=sh,.clip_rect={x,y,w,h},
        .format=fb->format==DISP_FORMAT_YUV420_SP_VUVU?G2D_FORMAT_YUV420UVC_V1U1V0U0:G2D_FORMAT_YUV420UVC_U1V1U0V0,
        .alpha=255,.mode=G2D_PIXEL_ALPHA,.gamut=G2D_BT709};
    job.dst_image_h=job.src_image_h;job.dst_image_h.fd=fd;
    job.dst_image_h.width=dw;job.dst_image_h.height=dh;
    job.dst_image_h.clip_rect=(g2d_rect){0,0,dw,dh};
    int ok=g>=0&&!ioctl(g,G2D_CMD_BITBLT_H,&job);
    if(g>=0)close(g);
    if(!ok){close(fd);return 0;}
    fb->fd=fd;fb->crop=(struct disp_rect64){0,0,(int64_t)dw<<32,(int64_t)dh<<32};
    fb->size[0]=(struct disp_rectsz){dw,dh};
    fb->size[1]=fb->size[2]=(struct disp_rectsz){dw/2,dh/2};
    memset(fb->align,0,sizeof fb->align);layer.info.screen_win=media_rect(dw,dh);
    if(ioctl(display,DISP_LAYER_SET_CONFIG2,args)){close(fd);return 0;}
    if(*held>=0)close(*held);
    *held=fd;return 1;
}
static int tv_play(TVApi *api,void *p,int display){
    int duration=0,position=0,paused=0,shown=0,success=0,reported=-1;
    uint64_t measure_at=0;
    int held=-1,held_angle=-1,deferred=-1,viewport=source.angle;
    api->GetDuration(p,&duration);
    /* Stage the viewport before scanout. Re-submitting the active layer from
     * another thread can race the first picture leaving the decoder queue. */
    unsigned size=__atomic_load_n(&prepared_size,__ATOMIC_ACQUIRE);
    int vw=size>>16,vh=size&65535;
    if(source.angle==90||source.angle==270){int tmp=vw;vw=vh;vh=tmp;}
    if(size)fit_media(api,p,vw,vh);
    /* This SDK subtracts 20 from SetVolume. Do not amplify or quantise
     * volume in the decoder; the parent owns the ramp and both PA gates. */
    if(api->SetVolume(p,20)<0||api->Start(p)<0)return 0;
    message(3,'B',duration,__atomic_load_n(&format_checked,__ATOMIC_ACQUIRE));
    struct pollfd ctrl={3,POLLIN,0};
    while(1){
        int done=__atomic_load_n(&finished,__ATOMIC_ACQUIRE);
        if(done){success=done==1;break;}
        int w,h;
        if(!shown&&layer_rect(display,&w,&h)){
            /* The size callback doubles some native videos on this SDK.
             * Only report a picture after the actual VI crop is installed. */
            if(!size||vw*h!=vh*w)fit_media(api,p,w,h);
            shown=1;message(3,'D',w,h);
        }
        int queued=__atomic_load_n(&queued_angle,__ATOMIC_ACQUIRE);
        if(!paused&&held>=0&&queued==held_angle){
            struct disp_layer_config2 l={.channel=0,.layer_id=0};
            unsigned long a[4]={0,(unsigned long)&l,1,0};
            if(!ioctl(display,DISP_LAYER_GET_CONFIG2,a)&&l.enable&&l.info.fb.fd!=held){
                close(held);held=held_angle=-1;
            }
        }
        if(held<0&&shown&&queued>=0&&(queued!=reported||viewport!=queued)&&layer_rect(display,&w,&h)){
            /* The config callback precedes scanout. Wait for the right crop. */
            int swap=media_side(viewport)!=media_side(queued);
            int wide=media_side(source.angle)!=media_side(queued)?vh>vw:vw>vh;
            if(!swap||!size||vw==vh||(w>h)==wide){
                if(swap)fit_media(api,p,w,h);
                viewport=queued;message(3,'D',w,h);
                if(message(3,'A',queued,0))reported=queued;
            }
        }
        api->GetCurrentPosition(p,&position);
        uint64_t tick=desk_millis();
        if(tick>=measure_at){
            struct rlimit lim;unsigned long pages;
            FILE *f=fopen("/proc/self/statm","r");
            if(f){
                if(fscanf(f,"%lu",&pages)==1&&!getrlimit(RLIMIT_AS,&lim))
                    message(3,'V',(int)(pages*sysconf(_SC_PAGESIZE)/1024),(int)(lim.rlim_cur/1024));
                fclose(f);
            }
            measure_at=tick+800;
        }
        unsigned frames=__atomic_load_n(&delivered,__ATOMIC_RELAXED);
        message(3,'T',position,shown+2*__atomic_load_n(&has_audio,__ATOMIC_ACQUIRE)+4*(frames&0x1fffffffU));
        if(poll(&ctrl,1,shown||source.photo>=2?180:90)<1)continue;
        Signal cmd;
        if(recv(3,&cmd,sizeof cmd,0)!=sizeof cmd||cmd.op=='Q'){success=1;break;}
        if(cmd.op=='P'&&paused!=cmd.value){
            if(!cmd.value&&deferred>=0){message(3,'X',deferred,0);continue;}
            int rc=cmd.value?api->Pause(p):api->Start(p);if(rc<0)break;
            paused=cmd.value;message(3,'P',paused,0);
        }else if(cmd.op=='A'&&(cmd.value==0||cmd.value==90||cmd.value==180||cmd.value==270)){
            int shape=__atomic_load_n(&rotation_shape,__ATOMIC_ACQUIRE);
            deferred=-1;
            if(paused&&shown&&reported>=0&&reported!=cmd.value&&
               rotate_still(display,(cmd.value+360-reported)%360,&held)){
                if(layer_rect(display,&w,&h))message(3,'D',w,h);
                held_angle=reported=cmd.value;message(3,'A',reported,0);
            }
            if(cmd.value&&shape>=0&&shape!=media_side(cmd.value)){
                /* A preallocated surface cannot change stride. */
                if(paused)deferred=cmd.value;
                else message(3,'X',cmd.value,0);
                continue;
            }
            int need=__atomic_load_n(&rotation_pool,__ATOMIC_ACQUIRE),cma=0;
            if(cmd.value&&shape<0&&need){
                int kb=tv_available(&cma);
                if(kb-cma<need+8192){
                    if(paused)deferred=cmd.value;
                    else message(3,'X',cmd.value,1);
                    continue;
                }
            }
            __atomic_store_n(&wanted_angle,cmd.value,__ATOMIC_RELEASE);
            if(held>=0)held_angle=cmd.value;
        }else if(cmd.op=='S'){
            if(api->SeekTo(p,cmd.value)<0)message(3,'S',-1,0);
        }
    }
    api->Stop(p);if(held>=0)close(held);return success;
}
/* Account for the mapped application, including the large, untouched UI
 * BSS, and shared libraries separately. Rotating a native 2048x1536
 * picture needs additional mappings. Physical RAM is polled separately. */
static int limit_player_growth(void){
    FILE *f=fopen("/proc/self/statm","r");
    if(!f)return 0;
    unsigned long pages=0;
    int ok=fscanf(f,"%lu",&pages)==1;
    fclose(f);
    long bytes=sysconf(_SC_PAGESIZE);
    if(!ok||bytes<=0||!pages||pages>(40UL<<20)/(unsigned long)bytes)return 0;
    /* DMA mappings also consume address space. The scaled HEVC path keeps
     * full-size reference pictures AND small output surfaces, so shrinking
     * its address limit can stall before any frame reaches the display. */
    rlim_t ceiling=pages*(unsigned long)bytes+(62UL<<20);
    struct rlimit limit;
    if(getrlimit(RLIMIT_AS,&limit))return 0;
    if(limit.rlim_cur<=ceiling)return 1;
    limit.rlim_cur=ceiling;
    return setrlimit(RLIMIT_AS,&limit)==0;
}
int desk_tv_player(void){
    signal(SIGPIPE,SIG_IGN);
    /* If ION exhausts RAM between two samples, the disposable player must
     * be reclaimed before the desktop (which owns touch and discovery). */
    prctl(PR_SET_NAME,"dsc-tv-player",0,0,0);
    int oom=open("/proc/self/oom_score_adj",O_WRONLY|O_CLOEXEC);
    if(oom>=0){ssize_t n=write(oom,"800",3);close(oom);(void)n;}
    if(prctl(PR_SET_PDEATHSIG,SIGKILL)||getppid()<=1||recv(3,&source,sizeof source,0)!=sizeof source||source.url[TV_URL-1])return 2;
    if(source.file_size){
        struct timeval timeout={9,0};
        if(strcmp(source.url,"dsc:phone")||source.file_size<16||source.file_size>TV_FILE_LIMIT||source.photo==1||
           setsockopt(4,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof timeout))return 2;
    }else if(!media_url(source.url,source.sender)||curl_global_init(CURL_GLOBAL_DEFAULT))return 2;
    if(source.photo==1){
        MediaFetch f={.client=-1,.photo=1};
        if(!fetch_media(&f,NULL))return 3;
        Signal end={'I',0,0};return send(3,&end,sizeof end,MSG_NOSIGNAL)==sizeof end?0:3;
    }
    if(!player_limits(source.reduced))return 9;
    message(3,'L',1,0);
    char path[96];TVApi api={0};if(!load_player(&api)||!local_media(path))return 4;
    if(!limit_player_growth())return 8;
    int display=open("/dev/disp",O_RDWR|O_CLOEXEC),w,h;
    if(display<0||layer_rect(display,&w,&h))return 5;
    void *p=api.Create(0);if(!p)return 6;
    api.SetNotifyCallback(p,tv_notify,NULL);
    if(api.SetHoldLastPicture)api.SetHoldLastPicture(p,0);
    __atomic_store_n(&wanted_angle,source.angle,__ATOMIC_RELEASE);
    api.SetDisplayRect(p,0,0,2048,1536);
    int ok=api.SetDataSource(p,path,NULL)>=0&&api.Prepare(p)>=0&&tv_play(&api,p,display);
    /* The parent retires the layer once after waitpid. Do not submit a
     * second SET_CONFIG2 from libtplayer's teardown path. */
    api.Destroy(p);close(display);
    if(!ok&&!__atomic_load_n(&received_header,__ATOMIC_ACQUIRE))return 10;
    return ok?0:7;
}
