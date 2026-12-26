/* The screen stores public track IDs, never a URL, credential or audio file. */
static int public_id(const char *id){
    size_t n=strlen(id);
    return n>=2&&n<=48&&strspn(id,"0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_-")==n;
}
static int saved_index(Music *m,const char *id){
    for(int i=0;i<m->saved_count;i++)if(!strcmp(id,m->saved[i].id))return i;
    return -1;
}
static void load_saved(Desk *d,Music *m){
    char path[DESK_PATH];snprintf(path,sizeof path,"%s/music-online.json",d->state_dir);
    char *json=desk_read(path,65536);if(!json)return;
    cJSON *list=dj_parse(json);free(json);
    if(cJSON_IsArray(list)){
        const cJSON *item;
        cJSON_ArrayForEach(item,list){
            if(m->saved_count>=FAVORITES)break;
            const char *id=dj_str(item,"id",""),*title=dj_str(item,"title",""),*artist=dj_str(item,"artist","");
            if(!public_id(id)||saved_index(m,id)>=0||!*title||!utf_ok(title)||!utf_ok(artist))continue;
            Favorite *t=&m->saved[m->saved_count++];strcpy(t->id,id);
            double ms=dj_num(item,"durationMs",0);if(ms>0&&ms<=86400000)t->ms=(unsigned)ms;
            copytext(t->title,sizeof t->title,title);copytext(t->artist,sizeof t->artist,artist);
        }
    }
    cJSON_Delete(list);
}
/* Build the desired list before changing any live queue indexes. */
static int edit_saved(Desk *d,Music *m,int remove_at,const Favorite *add){
    Favorite next={0};
    if(remove_at<0){
        if(!add&&(!public_id(m->audius)||!m->pc.title[0]))return 0;
        if(m->saved_count==FAVORITES){strcpy(m->message,"收藏已满，请先移除一首歌");return 0;}
        if(add)next=*add;
        else{
            strcpy(next.id,m->audius);copytext(next.title,sizeof next.title,m->pc.title);
            copytext(next.artist,sizeof next.artist,m->pc.artist);next.ms=m->pc.duration;
        }
    }else if(remove_at>=m->saved_count)return 0;
    char path[DESK_PATH],err[DESK_ERR];snprintf(path,sizeof path,"%s/music-online.json",d->state_dir);
    cJSON *list=cJSON_CreateArray();int ok=list!=NULL;
    for(int i=0;ok&&i<m->saved_count+(remove_at<0);i++){
        if(i==remove_at)continue;
        const Favorite *t=i==m->saved_count?&next:&m->saved[i];
        cJSON *entry=cJSON_CreateObject();
        if(!entry||!cJSON_AddItemToArray(list,entry)){cJSON_Delete(entry);ok=0;break;}
        ok=cJSON_AddStringToObject(entry,"id",t->id)&&cJSON_AddStringToObject(entry,"title",t->title)&&cJSON_AddStringToObject(entry,"artist",t->artist)&&cJSON_AddNumberToObject(entry,"durationMs",t->ms);
    }
    ok=ok&&desk_write_json(path,list,err);cJSON_Delete(list);
    if(!ok){strcpy(m->message,"无法保存收藏，请检查可用空间");return 0;}
    if(remove_at<0)m->saved[m->saved_count++]=next;
    else{
        m->saved_count--;
        memmove(m->saved+remove_at,m->saved+remove_at+1,(m->saved_count-remove_at)*sizeof(Favorite));
    }
    return 1;
}
/* Embedded scene artwork is loaded once per station, never per progress tick. */
static void clear_banner(Music *m){
    free(m->banner);m->banner=NULL;m->banner_id=0;m->banner_revision=0;
}
static void load_banner(Desk *d,Music *m){
    int id=m->station?m->station:1;
    if(m->banner&&m->banner_id==id)return;
    clear_banner(m);
    char file[DESK_PATH];
    int n=snprintf(file,sizeof file,"%s/music/radio-%d.jpg",d->cards_dir,id);
    if(n<1||(size_t)n>=sizeof file)return;
    FILE *f=fopen(file,"rb");if(!f)return;
    long length=0;
    if(!fseek(f,0,SEEK_END)&&(length=ftell(f))>0&&length<=131072&&!fseek(f,0,SEEK_SET)){
        uint8_t *data=malloc((size_t)length);
        if(data&&fread(data,1,length,f)==(size_t)length)
            m->banner=desk_cover_decode(data,length,RADIO_W,RADIO_H);
        free(data);
    }
    fclose(f);
    if(m->banner){m->banner_id=id;m->banner_revision=++m->generation;}
}
/* Only public track IDs reach the audio downloader. Search results never
 * supply a stream URL. Reject long DJ sets before spending a song buffer. */
enum { RADIO_BYTES=256*1024 };
int desk_music_parse_radio(DeskMusicRadio *out,const char *json){
    if(!out)return 0;
    out->count=0;
    if(!json||strlen(json)>RADIO_BYTES||!utf_ok(json))return 0;
    cJSON *response=dj_parse(json),*rows=dj_get(response,"data");
    if(cJSON_IsArray(rows)){
        const cJSON *item;
        cJSON_ArrayForEach(item,rows){
            if(out->count>=RADIO_MAX)break;
            const char *id=dj_str(item,"id",""),*title=dj_str(item,"title","");
            const char *artist=dj_str(dj_get(item,"user"),"name","");
            double seconds=dj_num(item,"duration",0);
            if(!public_id(id)||!*title||seconds<=0||seconds>240||!dj_bool(item,"is_streamable",0)||
               dj_bool(item,"is_stream_gated",0)||dj_bool(item,"is_unlisted",0)||dj_bool(item,"is_delete",0)||
               !dj_bool(dj_get(item,"access"),"stream",1))continue;
            int i=0;while(i<out->count&&strcmp(out->rows[i].id,id))i++;
            if(i<out->count)continue;
            Favorite *t=&out->rows[out->count++];
            strcpy(t->id,id);copytext(t->title,sizeof t->title,title);copytext(t->artist,sizeof t->artist,artist);
            t->ms=(unsigned)(seconds*1000);
        }
    }
    cJSON_Delete(response);return out->count;
}
int desk_music_apply_radio(Desk *d,int station,const DeskMusicRadio *result,const char *error){
    Music *m=d->music;
    if(!m||!m->online||m->remote||station<1||station!=m->station||station!=m->catalog_wanted)return 0;
    m->catalog_wanted=0;
    if(error||!result||result->count<=0||result->count>RADIO_MAX){
        copytext(m->message,sizeof m->message,error?error:"没有可播放的短曲");return 0;
    }
    memcpy(m->radio,result->rows,sizeof(Favorite)*result->count);
    m->radio_count=result->count;m->queue=1;m->message[0]=0;select_song(m,0);return 1;
}
static void drop_cache(Music *m){free(m->cached);m->cached=NULL;m->cached_size=0;}
#if defined(MUSIC_ALSA) && defined(DESK_WITH_CURL)
#define MUSIC_WEB
#include <curl/curl.h>
#include "media_origin.h"
#include <sys/socket.h>
/* One compressed song, retained while paused to support seeking. Never decode
 * on the UI thread. A cancelled job must finish before the next one starts. */
enum { TRACK_BYTES=10*1024*1024 };
struct MusicFetch {
    pthread_t thread;
    unsigned done,cancel;
    int too_large,station;
    size_t limit;
    DeskMusicRadio result;
    char id[49];
    unsigned char *data;
    size_t used;
    const char *error;
};
static curl_socket_t song_socket(void *ctx,curlsocktype type,struct curl_sockaddr *addr){
    (void)ctx;
    if(type!=CURLSOCKTYPE_IPCXN||addr->family!=AF_INET||addr->addrlen<sizeof(struct sockaddr_in))return CURL_SOCKET_BAD;
    struct sockaddr_in a;memcpy(&a,&addr->addr,sizeof a);
    if(ntohs(a.sin_port)!=443||!media_origin(a.sin_addr.s_addr,443,0))return CURL_SOCKET_BAD;
    return socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);
}
static int song_progress(void *ctx,curl_off_t total,curl_off_t got,curl_off_t up,curl_off_t sent){
    (void)got;(void)up;(void)sent;
    MusicFetch *f=ctx;if(total>(curl_off_t)f->limit)f->too_large=1;
    return LOAD(f->cancel)||f->too_large;
}
static size_t song_chunk(char *bytes,size_t size,size_t n,void *ctx){
    MusicFetch *f=ctx;if(LOAD(f->cancel)||!size)return 0;
    if(n>(f->limit-f->used)/size){f->too_large=1;return 0;}
    n*=size;memcpy(f->data+f->used,bytes,n);f->used+=n;return n;
}
static void *fetch_worker(void *arg){
    MusicFetch *f=arg;char url[160];
    static const char *queries[]={"","lofi","synthwave","bossa%20nova"};
    if(f->station){
        snprintf(url,sizeof url,"https://api.audius.co/v1/tracks/search?query=%s&limit=16&app_name=DSC",queries[f->station]);
        f->limit=RADIO_BYTES;f->error="电台加载失败，请检查网络后重试";
    }else{
        snprintf(url,sizeof url,"https://api.audius.co/v1/tracks/%s/stream?app_name=DSC",f->id);
        f->limit=TRACK_BYTES;f->error="音乐服务暂不可用，点播放重试";
    }
    f->data=malloc(f->limit+1);
    if(!f->data){f->error="内存不足，请在电脑播放";goto end;}
    for(int attempt=0;attempt<2&&!LOAD(f->cancel);attempt++){
        CURL *c=curl_easy_init();if(!c)break;
        const char *ca=getenv("T113_DESK_CA_BUNDLE");
        if(curl_easy_setopt(c,CURLOPT_PROTOCOLS,(long)CURLPROTO_HTTPS)||
           curl_easy_setopt(c,CURLOPT_REDIR_PROTOCOLS,(long)CURLPROTO_HTTPS)||
           curl_easy_setopt(c,CURLOPT_OPENSOCKETFUNCTION,song_socket)){curl_easy_cleanup(c);break;}
        curl_easy_setopt(c,CURLOPT_URL,url);curl_easy_setopt(c,CURLOPT_NOSIGNAL,1L);
        curl_easy_setopt(c,CURLOPT_PROXY,"");curl_easy_setopt(c,CURLOPT_IPRESOLVE,CURL_IPRESOLVE_V4);
        curl_easy_setopt(c,CURLOPT_SSL_VERIFYPEER,1L);curl_easy_setopt(c,CURLOPT_SSL_VERIFYHOST,2L);
        curl_easy_setopt(c,CURLOPT_CAINFO,ca&&*ca?ca:"/opt/dsc/assets/certs/cacert.pem");
        curl_easy_setopt(c,CURLOPT_FOLLOWLOCATION,1L);curl_easy_setopt(c,CURLOPT_MAXREDIRS,4L);
        curl_easy_setopt(c,CURLOPT_USERAGENT,"DSC/" DESK_VERSION);curl_easy_setopt(c,CURLOPT_FAILONERROR,1L);
        curl_easy_setopt(c,CURLOPT_CONNECTTIMEOUT,6L);curl_easy_setopt(c,CURLOPT_TIMEOUT,f->station?9L:30L);
        curl_easy_setopt(c,CURLOPT_MAXFILESIZE_LARGE,(curl_off_t)f->limit);
        curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,song_chunk);curl_easy_setopt(c,CURLOPT_WRITEDATA,f);
        curl_easy_setopt(c,CURLOPT_XFERINFOFUNCTION,song_progress);curl_easy_setopt(c,CURLOPT_XFERINFODATA,f);
        curl_easy_setopt(c,CURLOPT_NOPROGRESS,0L);f->used=0;
        long code=0;CURLcode rc=curl_easy_perform(c);
        curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&code);curl_easy_cleanup(c);
        if(f->too_large||rc==CURLE_FILESIZE_EXCEEDED){f->error=f->station?"电台列表过大，请换台":"歌曲超过 10 MB，请在电脑播放";break;}
        if(code>=400&&code<500)break;
        if(f->station){
            if(rc!=CURLE_OK||code!=200)continue;
            f->data[f->used]=0;
            f->error=desk_music_parse_radio(&f->result,(const char*)f->data)?NULL:"没有可播放的短曲";
            break;
        }
        if(rc==CURLE_OK&&code==200&&f->used>=4&&(!memcmp(f->data,"ID3",3)||(f->data[0]==255&&(f->data[1]&224)==224))){
            f->error=NULL;break;
        }
    }
end:
    STORE(f->done,1);return NULL;
}
static void cancel_fetch(Music *m){m->catalog_wanted=m->wanted=0;if(m->fetch)STORE(m->fetch->cancel,1);}
static void finish_fetch(Desk *d,Music *m){
    MusicFetch *f=m->fetch;if(!f)return;
    pthread_join(f->thread,NULL);
    if(!f->cancel&&f->station)desk_music_apply_radio(d,f->station,&f->result,f->error);
    else if(!f->cancel&&m->wanted&&m->online&&m->selected<online_count(m)&&!strcmp(f->id,online_row(m,m->selected)->id)){
        if(f->error){strcpy(m->message,f->error);m->wanted=0;}
        else{m->cached=f->data;m->cached_size=f->used;f->data=NULL;}
    }
    free(f->data);free(f);m->fetch=NULL;
}
static void start_fetch(Music *m){
    MusicFetch *f=calloc(1,sizeof *f);
    if(f){
        f->station=m->catalog_wanted;
        if(!f->station)strcpy(f->id,online_row(m,m->selected)->id);
        if(!pthread_create(&f->thread,NULL,fetch_worker,f)){m->fetch=f;return;}
        free(f);
    }
    m->catalog_wanted=m->wanted=0;strcpy(m->message,"无法启动在线播放");
}
#else
static void cancel_fetch(Music *m){m->catalog_wanted=m->wanted=0;}
static void finish_fetch(Desk *d,Music *m){(void)d;(void)m;}
#endif
static void request_catalog(Desk *d,Music *m,int station){
    song_clear(&m->local);m->station=station;m->catalog_wanted=station;
#ifndef MUSIC_WEB
    if(!d->headless){m->catalog_wanted=0;strcpy(m->message,"此固件不支持在线电台");}
#else
    (void)d;
#endif
}
