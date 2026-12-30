/* Only the trusted built-in owns the queue. Actions are indexes, never paths. */
#include "desk_music.h"
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <errno.h>
#include <math.h>
#if defined(_WIN32)
#include <windows.h>
#define strcasecmp _stricmp
#else
#include <sys/stat.h>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <strings.h>
#endif
#if defined(__linux__) && defined(DESK_WITH_ALSA)
#define MUSIC_ALSA
#include <alsa/asoundlib.h>
#include <pthread.h>
#endif

enum { TRACKS=512, ROOTS=6, PAGE=6, CUES=768, MAX_LRC=65536, STALE_MS=6000, COVER_SIDE=280, MAX_COVER=42000 };
typedef struct { char file[256]; int root; } Track;
typedef struct { int time,order; const char *text; } Cue;
typedef struct { int count; char *text; Cue lines[CUES]; } Lyrics;
typedef struct { char title[256],artist[256]; unsigned duration,kbps; Lyrics lyrics; uint16_t *cover; unsigned revision; } Song;
typedef struct { int count,roots,limited; char path[ROOTS][DESK_PATH]; Track tracks[TRACKS]; } Library;
typedef struct {
    FILE *file; unsigned pos,duration,volume,quit,done,seek,kbps;
    unsigned blocks[64],audible;
#ifdef MUSIC_ALSA
    pthread_t thread;
#endif
} Stream;
typedef struct MusicOutput MusicOutput;
typedef struct DeskMusic {
    MusicOutput *output;
    uint64_t packet_at,retry_after,audio_at;
    unsigned ticket;
    int capture,allowed,speaker,request;
    Library *library;
    int scan,selected,page,queue,repeat,remote,large,buffering,was_visible;
    unsigned generation,cover_ack,cue_sheet; char source[64],album[256],lyric_state[16],lyric_source[16];
    Song local,pc;
    Stream *stream;
    unsigned char levels[2][24];
    int pc_meter,approximate;
    unsigned resume,pc_pos; int pc_play,pc_seek,prev,next,toggle;
    uint64_t received,queued;
    char key[81],pending[20],message[128];
    unsigned seek_ms;
    int dragging;
    double bar_left,bar_width,fraction;
    uint64_t draw_after,seek_until;
} Music;
static void copytext(char *out,size_t cap,const char *s){
    size_t len=strlen(s);if(len>=cap){len=cap-1;while(len&&((unsigned char)s[len]&192)==128)len--;}
    memcpy(out,s,len);out[len]=0;
}
static int utf_ok(const char *s){
    const unsigned char *u=(const unsigned char*)s;
    while(*u){unsigned c=*u++;if(c<128)continue;
        if(c<194||c>244||(c==224&&*u<160)||(c==237&&*u>=160)||(c==240&&*u<144)||(c==244&&*u>=144))return 0;
        for(int i=c<224?1:c<240?2:3;i;i--)if((*u++&192)!=128)return 0;
    }return 1;
}
static void song_clear(Song *s){free(s->cover);free(s->lyrics.text);memset(s,0,sizeof *s);}
static int cmp_line(const void *a,const void *b){
    const Cue *x=a,*y=b;return x->time==y->time?x->order-y->order:x->time-y->time;
}
static int stamp(const char *s){
    if(*s<'0'||*s>'9')return -1;
    char *end;long min=strtol(s,&end,10);if(min>1440||*end!=':')return -1;
    s=end+1;if(*s<'0'||*s>'9')return -1;
    long sec=strtol(s,&end,10);if(sec>59)return -1;
    int ms=0;if(*end=='.'||*end==':'){
        end++;int scale=100;while(*end>='0'&&*end<='9'){ms+=(*end++-'0')*scale;scale/=10;}
    }
    return *end?-1:(int)(min*60000+sec*1000+ms);
}
/* LRC timestamps can be repeated, out of order, or shared by translations. */
static void parse_lrc(Song *s,char *text,int tags){
    Lyrics *l=&s->lyrics;free(l->text);l->text=NULL;l->count=0;
    if(!text||!utf_ok(text)){free(text);return;}
    l->text=text;int offset=0;
    if(!strncmp(text,"\xef\xbb\xbf",3))text+=3;
    while(*text&&l->count<CUES){
        char *line=text;text+=strcspn(text,"\n\r");if(*text)*text++=0;
        while(*line==' '||*line=='\t')line++;
        int from=l->count;
        while(*line=='['&&l->count<CUES){
            char *end=strchr(line,']');if(!end)break;
            *end=0;const char *p=line+1;int t=stamp(p);
            if(t>=0){int i=l->count++;l->lines[i].time=t;l->lines[i].order=i;}
            else if(!strncmp(p,"offset:",7)){long n=strtol(p+7,NULL,10);if(n>=-600000&&n<=600000)offset=(int)n;}
            else if(tags&&!strncmp(p,"ar:",3)&&p[3])copytext(s->artist,sizeof s->artist,p+3);
            else if(tags&&!strncmp(p,"ti:",3)&&p[3])copytext(s->title,sizeof s->title,p+3);
            else {*end=']';break;}
            line=end+1;
        }
        while(*line==' '||*line=='\t')line++;
        for(int i=from;i<l->count;i++)l->lines[i].text=line;
    }
    for(int i=0;i<l->count;i++)l->lines[i].time-=offset;
    qsort(l->lines,l->count,sizeof(Cue),cmp_line);
    /* Once sorted, reuse the stable tie-breaker as a distinct cue index.
     * Translations advance together; duplicate words still get a new beat. */
    int group=0;
    for(int i=0;i<l->count;i++){
        if(!i||l->lines[i-1].time!=l->lines[i].time)group++;
        l->lines[i].order=group;
    }
}
// Find the next distinct cue for both rendering and scheduling. Never poll
// the whole Lua card at spectrum frequency in order to advance one line.
static int after_cue(const Lyrics *l,int ms){
    int lo=0,hi=l->count;
    while(lo<hi){int mid=(lo+hi)/2;if(l->lines[mid].time<=ms)lo=mid+1;else hi=mid;}
    return lo;
}
static unsigned cue_interval(const Lyrics *l,unsigned pos,unsigned delay){
    int next=after_cue(l,(int)pos);
    if(next==l->count)return delay;
    unsigned wait=(unsigned)l->lines[next].time-pos;
    return wait<32?32:wait<delay?wait:delay;
}
static void lyric_window(cJSON *out,const Lyrics *l,int ms,unsigned sheet){
    cJSON *rows=cJSON_AddArrayToObject(out,"lines");int lo=after_cue(l,ms);
    int at=lo-1;while(at>0&&l->lines[at-1].time==l->lines[at].time)at--;
    if(at>=0&&sheet)cJSON_AddNumberToObject(out,"cueRevision",(sheet&0xfffffu)*1024u+l->lines[at].order);
    int first=at;
    for(int i=0;i<2&&first>0;i++){
        first--;while(first>0&&l->lines[first-1].time==l->lines[first].time)first--;
    }
    int index=0;
    for(int i=first<0?0:first;i<l->count&&index<5;){
        int t=l->lines[i].time;char text[384];copytext(text,sizeof text,l->lines[i].text);
        cJSON *row=cJSON_CreateObject();cJSON_AddItemToArray(rows,row);
        cJSON_AddNumberToObject(row,"ms",t<0?0:t);cJSON_AddStringToObject(row,"text",text);
        if(i==at)cJSON_AddNumberToObject(out,"line",index+1);
        i++;if(i<l->count&&l->lines[i].time==t){copytext(text,sizeof text,l->lines[i].text);cJSON_AddStringToObject(row,"translation",text);}
        while(i<l->count&&l->lines[i].time==t)i++;
        index++;
    }
}
static int supported(const char *file){
    const char *ext=strrchr(file,'.');
    return *file!='.'&&strlen(file)<256&&ext&&(!strcasecmp(ext,".mp3")||!strcasecmp(ext,".wav")||!strcasecmp(ext,".flac"))&&utf_ok(file);
}
static void add_track(Library *l,const char *name){
    if(l->count>=TRACKS){l->limited=1;return;}
    Track *t=&l->tracks[l->count++];t->root=l->roots;strcpy(t->file,name);
}
static void scan_root(Library *l,const char *root){
    int before=l->count;if(l->roots>=ROOTS||!*root||strlen(root)+270>=DESK_PATH)return;
    for(int i=0;i<l->roots;i++)if(!strcmp(l->path[i],root))return;
#ifdef _WIN32
    wchar_t glob[DESK_PATH];WIN32_FIND_DATAW item;
    if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,root,-1,glob,DESK_PATH-3))return;
    wcscat(glob,L"/*");HANDLE h=FindFirstFileW(glob,&item);if(h==INVALID_HANDLE_VALUE)return;
    do{char file[256];if(item.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))continue;
        if(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,item.cFileName,-1,file,sizeof file,NULL,NULL)&&supported(file))add_track(l,file);
    }while(!l->limited&&FindNextFileW(h,&item));FindClose(h);
#else
    int fd=open(root,O_DIRECTORY|O_RDONLY|O_CLOEXEC|O_NOFOLLOW);if(fd<0)return;
    DIR *dir=fdopendir(fd);if(!dir){close(fd);return;}
    struct stat st;struct dirent *e;
    while(!l->limited&&(e=readdir(dir)))if(supported(e->d_name)&&!fstatat(fd,e->d_name,&st,AT_SYMLINK_NOFOLLOW)&&S_ISREG(st.st_mode))add_track(l,e->d_name);
    closedir(dir);
#endif
    if(before!=l->count)strcpy(l->path[l->roots++],root);
}
static FILE *track_open(const Library *l,int i,const char *suffix){
    const Track *t=&l->tracks[i];const char *root=l->path[t->root];char file[268];strcpy(file,t->file);
    if(suffix)strcpy(strrchr(file,'.'),suffix);
#ifdef _WIN32
    char path[DESK_PATH];wchar_t wide[DESK_PATH];snprintf(path,sizeof path,"%s/%s",root,file);
    if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,wide,DESK_PATH))return NULL;
    DWORD attrs=GetFileAttributesW(wide);if(attrs==INVALID_FILE_ATTRIBUTES||(attrs&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))return NULL;
    return _wfopen(wide,L"rb");
#else
    int dir=open(root,O_DIRECTORY|O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(dir<0)return NULL;
    int fd=openat(dir,file,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);close(dir);if(fd<0)return NULL;
    FILE *f=NULL;struct stat st;
    if(!fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_size>0&&st.st_size<=INT_MAX)f=fdopen(fd,"rb");
    if(!f)close(fd);return f;
#endif
}
/* A scene only carries a revision. Keep image bytes out of Lua and give
 * the render object its own copy for the duration of page transitions. */
static void set_cover(Music *m,Song *song,const uint8_t *bytes,size_t len){
    uint16_t *cover=desk_cover_decode(bytes,len,COVER_SIDE,COVER_SIDE);
    if(!cover)return;
    free(song->cover);song->cover=cover;song->revision=++m->generation;
}
uint16_t *desk_music_pixels(Desk *d,unsigned revision,unsigned *w,unsigned *h){
    Music *m=d->music;if(!m||!revision)return NULL;
    DeskCard *owner=desk_find(d,"music");if(!owner||!owner->enabled||!owner->builtin)return NULL;
    Song *song=m->remote?&m->pc:&m->local;
    if(song->revision!=revision||!song->cover)return NULL;
    size_t bytes=COVER_SIDE*COVER_SIDE*sizeof(uint16_t);uint16_t *out=malloc(bytes);
    if(out){memcpy(out,song->cover,bytes);*w=*h=COVER_SIDE;}
    return out;
}
static void cover_file(Music *m,int i){
    static const char *ext[]={".jpg",".png",".jpeg",".JPG",".PNG",".JPEG"};
    for(unsigned k=0;k<sizeof ext/sizeof ext[0];k++){
        FILE *f=track_open(m->library,i,ext[k]);if(!f)continue;
        long size;if(!fseek(f,0,SEEK_END)&&(size=ftell(f))>0&&size<=1048576&&!fseek(f,0,SEEK_SET)){
            uint8_t *data=malloc((size_t)size);
            if(data&&fread(data,1,size,f)==(size_t)size)set_cover(m,&m->local,data,size);
            free(data);
        }
        fclose(f);if(m->local.cover)break;
    }
}
static void cover_remote(Music *m,const char *text,unsigned rev){
    static const char table[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t n=strlen(text);if(!rev||n<4||n>MAX_COVER||n%4||m->cover_ack==rev)return;
    uint8_t *data=malloc(n/4*3);if(!data)return;
    unsigned bits=0,acc=0,used=0;
    for(size_t i=0;i<n;i++){
        if(text[i]=='='&&i+2>=n&&(i+1==n||text[i+1]=='='))break;
        const char *v=strchr(table,text[i]);if(!v){free(data);return;}
        acc=(acc<<6)|(unsigned)(v-table);bits+=6;
        if(bits>=8){bits-=8;data[used++]=(uint8_t)(acc>>bits);}
    }
    unsigned prior=m->pc.revision;
    set_cover(m,&m->pc,data,used);free(data);
    if(m->pc.revision!=prior)m->cover_ack=rev;
}
static void select_song(Music *m,int i){
    m->cue_sheet++;m->dragging=0;m->seek_until=0;m->resume=0;m->selected=i;m->page=i/PAGE;song_clear(&m->local);
    const char *file=m->library->tracks[i].file;char name[256];strcpy(name,file);*strrchr(name,'.')=0;
    char *split=strstr(name," - ");if(split){*split=0;strcpy(m->local.artist,name);}
    strcpy(m->local.title,split?split+3:name);
    cover_file(m,i);
    FILE *f=track_open(m->library,i,".lrc");if(!f)f=track_open(m->library,i,".LRC");
    if(f){char *buf=malloc(MAX_LRC+1);if(buf){size_t n=fread(buf,1,MAX_LRC+1,f);
        if(n<=MAX_LRC&&!ferror(f)){buf[n]=0;parse_lrc(&m->local,buf,1);}else free(buf);}
        fclose(f);
    }
}
static int compare_tracks(const void *a,const void *b){const Track *x=a,*y=b;int c=strcmp(x->file,y->file);return c?c:x->root-y->root;}
static void scan_library(Desk *d,Music *m){
    Library *l=m->library;if(!l)l=m->library=calloc(1,sizeof *l);
    if(!l){strcpy(m->message,"曲库内存不足");return;}
    char name[256]="",oldroot[DESK_PATH]="",path[DESK_PATH];unsigned pos=m->resume;
    if(l->count){Track *t=&l->tracks[m->selected];strcpy(name,t->file);strcpy(oldroot,l->path[t->root]);}
    l->count=l->roots=l->limited=0;m->scan=1;m->page=0;m->selected=0;
    const char *custom=getenv("DSC_MUSIC_DIR");
    if(custom&&*custom)scan_root(l,custom);
    else{
        snprintf(path,sizeof path,"%s/music",d->state_dir);scan_root(l,path);
#ifdef __linux__
        FILE *mounts=fopen("/proc/mounts","r");if(mounts){
            char line[2048],device[128],mount[768];
            while(fgets(line,sizeof line,mounts)){
                if(sscanf(line,"%127s %767s",device,mount)!=2||strncmp(device,"/dev/mmcblk",11)||mount[0]!='/'||!strcmp(mount,"/")||strchr(mount,'\\'))continue;
                snprintf(path,sizeof path,"%s/Music",mount);scan_root(l,path);
            }fclose(mounts);
        }
#endif
    }
    qsort(l->tracks,l->count,sizeof(Track),compare_tracks);
    for(int i=0;i<l->count;i++)if(!strcmp(name,l->tracks[i].file)&&!strcmp(oldroot,l->path[l->tracks[i].root])){
        unsigned duration=m->local.duration;select_song(m,i);m->resume=pos;m->local.duration=duration;return;
    }
    if(m->stream)desk_music_pause(d);
    song_clear(&m->local);m->resume=0;if(l->count)select_song(m,0);
}
#ifdef MUSIC_ALSA
#define LOAD(x) __atomic_load_n(&(x),__ATOMIC_ACQUIRE)
#define STORE(x,val) __atomic_store_n(&(x),(val),__ATOMIC_RELEASE)
/* The worker only sees this stream, never Desk, Lua or the directory index. */
static void *audio_worker(void *arg){
    Stream *s=arg;unsigned duration=0,done=2;int16_t pcm[960*2];
    MusicDecoder *dec=music_decoder_open(s->file,&duration);
    void *amp=NULL;snd_pcm_t *output=NULL;
    if(!dec||LOAD(s->quit))goto finish;
    STORE(s->kbps,music_decoder_kbps(dec));
    STORE(s->duration,duration);
    unsigned block=0;
    if(LOAD(s->pos)&&!music_decoder_seek(dec,LOAD(s->pos)))goto finish;
    done=3;
    if(snd_pcm_open(&output,"hw:0,0",SND_PCM_STREAM_PLAYBACK,SND_PCM_NONBLOCK)<0)goto finish;
    if(snd_pcm_set_params(output,SND_PCM_FORMAT_S16_LE,SND_PCM_ACCESS_RW_INTERLEAVED,2,48000,0,100000)<0||!(amp=desk_tv_sound_begin()))goto finish;
    uint64_t written=(uint64_t)LOAD(s->pos)*48;
    while(!LOAD(s->quit)){
        unsigned seek=__atomic_exchange_n(&s->seek,0,__ATOMIC_ACQ_REL);
        if(seek){
            snd_pcm_drop(output);if(snd_pcm_prepare(output)<0)goto finish;
            if(!music_decoder_seek(dec,seek-1)){done=2;goto finish;}
            block=0;STORE(s->audible,0);
            written=(uint64_t)(seek-1)*48;STORE(s->pos,seek-1);
        }
        int frames=music_decoder_read(dec,pcm,960);
        if(frames<0||ferror(s->file)){done=2;goto finish;}
        if(!frames){
            for(int n=0;n<80&&!LOAD(s->quit);n++){
                int rc=snd_pcm_drain(output);if(rc!=-EAGAIN)break;usleep(3000);
            }
            done=1;break;
        }
        /* The global level is already applied to the hardware DAC. */
        if(!LOAD(s->volume))memset(pcm,0,(size_t)frames*2*sizeof *pcm);
        uint64_t last=desk_millis();
        int p=0;
        for(;p<frames&&!LOAD(s->quit)&&!LOAD(s->seek);){
            snd_pcm_sframes_t n=snd_pcm_writei(output,pcm+p*2,frames-p);
            if(n>0){p+=(int)n;written+=(uint64_t)n;last=desk_millis();continue;}
            if(desk_millis()-last>1200)goto finish;
            if(n==-EAGAIN||n==0){usleep(3000);continue;}
            if((n!=-EPIPE&&n!=-ESTRPIPE)||snd_pcm_prepare(output)<0)goto finish;
        }
        snd_pcm_sframes_t lag=0;
        if(snd_pcm_delay(output,&lag)<0||lag<0||(uint64_t)lag>written)lag=0;
        /* Retain 20 ms envelopes, indexed by the hardware play head rather
         * than the decoder. The UI reads at most 48 entries behind this head. */
        if(p==frames&&!LOAD(s->seek)){
            unsigned queued=(unsigned)((lag+480)/960);
            STORE(s->blocks[block%64],music_levels(pcm,(unsigned)frames));
            block++;
            STORE(s->audible,block>queued?block-queued:0);
        }
        STORE(s->pos,(unsigned)((written-lag)/48));
    }
finish:
    if(output){snd_pcm_drop(output);snd_pcm_close(output);}
    if(amp)desk_tv_sound_end(amp);
    music_decoder_close(dec);fclose(s->file);STORE(s->done,done);return NULL;
}
#else
#define LOAD(x) (x)
#endif
#include "music_output.inc"
static int count(Music *m){return m->library?m->library->count:0;}
static void stop_stream(Music *m){
    Stream *s=m->stream;if(!s)return;
#ifdef MUSIC_ALSA
    STORE(s->quit,1);pthread_join(s->thread,NULL);
#endif
    m->resume=s->pos;m->local.duration=s->duration;m->local.kbps=s->kbps;free(s);m->stream=NULL;
}
void desk_music_pause(void *user){Desk *d=user;if(d&&d->music){stop_stream(d->music);output_reset(d->music);}}
int desk_music_focus(void *user,int notification){
    Desk *d=user;
    if(notification&&d->music){
        if(d->music->stream||output_active(d->music))return 0;
        /* Yield an idle PCM device, not the user's speaker choice. */
        output_close(d->music);return 1;
    }
    desk_music_pause(d);return 1;
}
unsigned desk_music_interval(Desk *d,DeskCard *card){
    Music *m=d->music;
    if(!m||(!m->stream&&!m->remote))return 60000;
    if(!m->stream&&!desk_music_remote(d))return 60000;
    int focus=d->focused&&!strcmp(dj_str(d->settings,"activeCardId",""),card->id);
    int playing=m->remote?m->pc_play:m->stream!=NULL;
    unsigned delay=focus&&playing?500:1200;
    if(!playing||m->dragging||m->queue)return delay;
    const Song *song=m->remote?&m->pc:&m->local;
    if(!song->lyrics.count||(m->remote&&!song->duration))return delay;
    unsigned pos=m->remote?m->pc_pos+(unsigned)(desk_millis()-m->received):LOAD(m->stream->pos);
    return cue_interval(&song->lyrics,pos,delay);
}
#ifdef MUSIC_ALSA
static void start_stream(Music *m,Desk *d,FILE *f){
    if(!f){strcpy(m->message,"无法读取歌曲，请重新扫描");return;}
    Stream *s=calloc(1,sizeof *s);
    if(s){
        s->file=f;s->pos=m->resume;s->volume=(unsigned)dj_num(d->settings,"speakerVolume",50);
        if(!pthread_create(&s->thread,NULL,audio_worker,s)){m->stream=s;return;}
        free(s);
    }
    fclose(f);strcpy(m->message,"无法启动播放");
}
#endif
static void play(Music *m,Desk *d,int i){
    if(i<0||i>=count(m))return;
    stop_stream(m);
    if(i!=m->selected)select_song(m,i);
    m->queue=0;m->message[0]=0;
    if(m->local.duration&&m->resume>=m->local.duration)m->resume=0;
#ifdef MUSIC_ALSA
    if(!d->headless){
        start_stream(m,d,track_open(m->library,i,NULL));return;
    }
#else
    (void)d;
#endif
    strcpy(m->message,"此预览没有扬声器输出");
}
static Music *session(Desk *d){
    if(!d->music){d->music=calloc(1,sizeof(Music));if(d->music)d->music->remote=1;}
    return d->music;
}
static int live(Music *m,uint64_t now){return m->received&&now>=m->received&&now-m->received<STALE_MS;}
static void clear_pc(Music *m){
    m->dragging=0;m->seek_until=0;
    m->pc_meter=0;m->approximate=0;
    m->cover_ack=0;m->buffering=0;*m->source=*m->album=*m->lyric_state=*m->lyric_source=0;
    song_clear(&m->pc);m->key[0]=m->pending[0]=0;m->pc_pos=m->received=0;m->was_visible=0;
    m->pc_play=m->pc_seek=m->prev=m->next=m->toggle=0;
}
/* A hidden music card may receive track metadata but never PCM or spectrum.
 * Keep this permission separate from the live output/foreground predicate. */
int desk_music_metadata(Desk *d){
    DeskCard *c=desk_find(d,"music");
    return (!d->music||d->music->remote)&&c&&c->builtin&&c->enabled&&!d->display.standby&&
        d->display.state==DESK_DISPLAY_ACTIVE&&!d->settings_ui&&!d->screen_terminal&&!d->pocket&&
        !d->tv&&!d->cast_sequence&&!d->clock_notice_visible&&!strcmp(dj_str(d->settings,"mode","cards"),"cards");
}
int desk_music_remote(Desk *d){
    if(!desk_music_metadata(d))return 0;
    if(d->focused||!d->home.enabled)return !strcmp(dj_str(d->settings,"activeCardId",""),"music");
    const cJSON *nodes=dj_get(d->frame,"nodes");
    for(const cJSON *n=nodes?nodes->child:NULL;n;n=n->next)
        if(!strcmp(dj_str(n,"id",""),"home-music-song"))return 1;
    return 0;
}
void desk_music_poll(Desk *d){
    Music *m=d->music;if(!m)return;
    DeskCard *card=desk_find(d,"music");
    if(!card||!card->enabled||!card->builtin){desk_music_close(d);return;}
    if(d->display.standby||d->pocket||d->tv||d->cast_sequence||d->clock_notice_visible||strcmp(dj_str(d->settings,"mode","cards"),"cards")){
        desk_music_pause(d);
        if(m->remote&&m->received){clear_pc(m);desk_renderer_music_changed(d);desk_card_invalidate(d,"music");}
        return;
    }
    if(m->received&&!live(m,desk_millis())){
        output_reset(m);clear_pc(m);desk_renderer_music_changed(d);card->next_refresh=0;desk_card_invalidate(d,"music");
    }
    /* A hidden card uses a long timer. Re-arm on the first visible tick,
     * even when title, cover and playback state haven't changed. */
    int visible=m->remote&&m->received&&desk_music_remote(d);
    if(visible&&!m->was_visible){card->next_refresh=0;desk_card_invalidate(d,"music");}
    m->was_visible=visible;
    if(m->remote&&(m->output||m->capture||m->allowed||m->pc_meter)&&!visible){
        output_reset(m);m->pc_meter=0;
    }
    output_poll(m,d);
    if(!m->stream)return;
#ifdef MUSIC_ALSA
    STORE(m->stream->volume,(unsigned)dj_num(d->settings,"speakerVolume",50));
#endif
    unsigned done=LOAD(m->stream->done);if(!done)return;
    stop_stream(m);m->resume=0;card->next_refresh=0;
    if(done==1){
        int next=m->selected+1;
        if(m->repeat==2)next=m->selected;
        if(m->repeat==1&&next==count(m))next=0;
        int queue=m->queue,page=m->page;
        if(next<count(m))play(m,d,next);
        if(queue){m->queue=1;m->page=page;}
    }else strcpy(m->message,done==2?"歌曲损坏或格式不支持":"扬声器暂不可用");
}
void desk_music_close(Desk *d){
    Music *m=d->music;if(!m)return;
    stop_stream(m);output_reset(m);song_clear(&m->local);song_clear(&m->pc);free(m->library);free(m);d->music=NULL;
}
static int read_meter(Music *m,const cJSON *rows){
    if(!cJSON_IsArray(rows)||cJSON_GetArraySize(rows)!=2)return 0;
    int c=0;
    cJSON *row,*v;
    cJSON_ArrayForEach(row,rows){
        if(!cJSON_IsArray(row)||cJSON_GetArraySize(row)!=24)return 0;
        int i=0;
        cJSON_ArrayForEach(v,row){
            if(!cJSON_IsNumber(v)||v->valueint!=v->valuedouble||v->valueint<0||v->valueint>255)return 0;
            m->levels[c][i++]=(unsigned char)v->valueint;
        }
        c++;
    }
    return 1;
}

int desk_music_ready(Desk *d){
    Music *m=d->music;
    return m&&m->capture&&live(m,desk_millis())&&desk_music_remote(d);
}
int desk_music_receive(Desk *d,const unsigned char *p,size_t size){
    if(!p||size<MUSIC_HEADER||p[0]!='D'||p[1]!='R'||p[2]!=1||p[3]>1||
       size!=MUSIC_HEADER+p[3]*MUSIC_AUDIO||!desk_music_ready(d))return 0;
    Music *m=d->music;uint64_t now=desk_millis();
    unsigned ticket=(unsigned)p[4]|((unsigned)p[5]<<8)|((unsigned)p[6]<<16)|((unsigned)p[7]<<24);
    if(ticket!=m->ticket)return 0;
    memcpy(m->levels,p+8,48);m->packet_at=now;
    if(p[3]&&m->speaker&&m->allowed)output_write(m,d,p+MUSIC_HEADER,now);
    return 1;
}
int desk_music_levels(Desk *d,unsigned char levels[2][24]){
    Music *m=d->music;uint64_t now=desk_millis();
    memset(levels,0,48);
    if(!m||m->dragging||now<m->seek_until)return 0;
    if(m->remote){
        if(!live(m,now))return 0;
        if(m->capture){
            if(m->packet_at&&now-m->packet_at<550)memcpy(levels,m->levels,48);
            return 1;
        }
        if(!m->pc_play||!m->pc_meter||now-m->received>=450)return 0;
        memcpy(levels,m->levels,48);return 1;
    }
    Stream *s=m->stream;if(!s)return 0;
    unsigned head=LOAD(s->audible);
    if(LOAD(s->volume))for(unsigned c=0;c<2;c++)for(unsigned i=0;i<24&&head>2*i;i++){
        unsigned at=head-1-2*i;
        unsigned a=(LOAD(s->blocks[at%64])>>(8*c))&255;
        unsigned b=at?(LOAD(s->blocks[(at-1)%64])>>(8*c))&255:0;
        levels[c][i]=(unsigned char)(a>b?a:b);
    }
    return 1;
}
static void snapshot_meter(Desk *d,cJSON *v,Music *m){
    Stream *s=m->remote?NULL:m->stream;
    unsigned kbps=m->remote?m->pc.kbps:s?LOAD(s->kbps):m->local.kbps;
    if(kbps){
        cJSON_AddNumberToObject(v,"kbps",kbps);
        cJSON_AddBoolToObject(v,"approximate",m->remote&&m->approximate);
    }
    unsigned char levels[2][24];
    if(!desk_music_levels(d,levels))return;
    cJSON *rows=cJSON_AddArrayToObject(v,"levels");if(!rows)return;
    for(unsigned c=0;c<2;c++){
        cJSON *row=cJSON_CreateArray();if(!row)return;
        cJSON_AddItemToArray(rows,row);
        for(unsigned i=0;i<24;i++)cJSON_AddItemToArray(row,cJSON_CreateNumber(levels[c][i]));
    }
}

/* Song key is a host-issued opaque id. Do not accept a delayed command for
 * another track, or apply a queued click again after a transport retry. */
cJSON *desk_music_exchange(Desk *d,const cJSON *body){
    if(!cJSON_IsObject(body)||!desk_music_metadata(d))return NULL;
    int visible=desk_music_remote(d);
    if(!visible&&!dj_bool(body,"metadataWhileHidden",0))return NULL;
    Music *m=session(d);if(!m)return NULL;
    uint64_t now=desk_millis();
    const char *key=dj_str(body,"key",""),*title=dj_str(body,"title",""),*artist=dj_str(body,"artist",""),*lrc=dj_str(body,"lrc",NULL);
    double pos=dj_num(body,"positionMs",0),duration=dj_num(body,"durationMs",0);
    if(strlen(key)>80||strlen(title)>1024||strlen(artist)>1024||pos<0||pos>86400000||duration<0||duration>86400000||
       !utf_ok(key)||!utf_ok(title)||!utf_ok(artist)||(lrc&&strlen(lrc)>MAX_LRC)||(*key&&!*title))return NULL;
    const char *album=dj_str(body,"album",""),*state=dj_str(body,"lyricsState",""),*origin=dj_str(body,"lyricsSource","");
    if(strlen(album)>1024||!utf_ok(album)||strlen(state)>=sizeof m->lyric_state||!utf_ok(state)||
       strlen(origin)>=sizeof m->lyric_source||!utf_ok(origin))return NULL;
    int expired=!live(m,now);
    int changed=strcmp(key,m->key)||expired;
    unsigned expected=m->pc_pos+(m->pc_play&&m->pc.duration&&!expired?(unsigned)(now-m->received):0);
    int redraw=changed||lrc||fabs(pos-expected)>650||strcmp(state,m->lyric_state)||strcmp(origin,m->lyric_source)||m->pc_play!=dj_bool(body,"playing",0)||m->toggle!=dj_bool(body,"toggle",0)||
        m->capture!=(visible&&dj_bool(body,"capture",0))||m->prev!=dj_bool(body,"previous",0)||m->next!=dj_bool(body,"next",0)||
        m->buffering!=dj_bool(body,"buffering",0)||m->pc.duration!=(unsigned)duration||dj_bool(body,"failed",0);
    if(expired&&m->received)output_reset(m);
    if(changed){clear_pc(m);strcpy(m->key,key);m->message[0]=0;}
    const char *cover=dj_str(body,"cover",NULL),*source=dj_str(body,"source","");
    double rev=dj_num(body,"coverRev",0);
    if(cover&&*key&&rev>0&&rev<=INT_MAX)cover_remote(m,cover,(unsigned)rev);
    m->buffering=dj_bool(body,"buffering",0);
    copytext(m->source,sizeof m->source,utf_ok(source)?source:"");
    copytext(m->album,sizeof m->album,album);
    copytext(m->lyric_state,sizeof m->lyric_state,state);
    copytext(m->lyric_source,sizeof m->lyric_source,origin);
    double offered=visible?dj_num(body,"outputTicket",0):0;
    unsigned ticket=offered>0&&offered<=INT_MAX&&floor(offered)==offered?(unsigned)offered:0;
    int capture=visible&&dj_bool(body,"capture",0);
    /* Capture can restart when the computer changes its audio endpoint.
     * A restart must not undo the user's mute on this authorization. */
    int allowed=ticket&&dj_bool(body,"speakerAllowed",0);
    if(ticket!=m->ticket||allowed!=m->allowed){
        output_close(m);m->retry_after=m->packet_at=0;
        m->speaker=allowed;m->ticket=ticket;m->allowed=allowed;redraw=1;
        if(allowed){m->request=0;m->message[0]=0;}
    }
    if(!capture&&m->capture){output_close(m);m->retry_after=m->packet_at=0;}
    m->capture=capture;
    m->received=now;m->pc_pos=(unsigned)pos;m->pc.duration=(unsigned)duration;
    copytext(m->pc.title,sizeof m->pc.title,title);copytext(m->pc.artist,sizeof m->pc.artist,artist);
    m->pc_play=dj_bool(body,"playing",0);m->pc_seek=dj_bool(body,"seek",0)&&duration>0;
    double rate=dj_num(body,"kbps",0);
    m->pc.kbps=*key&&rate>0&&rate<=100000?(unsigned)rate:0;
    m->approximate=dj_bool(body,"approximate",0);
    m->pc_meter=visible&&!capture&&*key&&m->pc_play&&read_meter(m,dj_get(body,"levels"));
    m->toggle=dj_bool(body,"toggle",0);m->prev=dj_bool(body,"previous",0);m->next=dj_bool(body,"next",0);
    if(lrc&&*key){char *text=malloc(strlen(lrc)+1);if(text){m->cue_sheet++;parse_lrc(&m->pc,strcpy(text,lrc),0);}}
    if(dj_bool(body,"failed",0))strcpy(m->message,"播放器没有接受操作");
    if(dj_bool(body,"noLyrics",0)&&!*state&&!m->pc.lyrics.count){strcpy(m->message,"未匹配到同步歌词");redraw=1;}
    if(m->pc.lyrics.count&&lrc)m->message[0]=0;
    cJSON *reply=cJSON_CreateObject();cJSON_AddStringToObject(reply,"key",key);
    cJSON_AddBoolToObject(reply,"visible",visible);
    cJSON_AddNumberToObject(reply,"rhythm",visible?1:0);
    cJSON_AddNumberToObject(reply,"outputTicket",m->ticket);
    cJSON_AddBoolToObject(reply,"speaker",m->speaker);
    cJSON_AddBoolToObject(reply,"speakerActive",output_active(m));
    cJSON_AddBoolToObject(reply,"speakerRequested",m->request);
    cJSON_AddBoolToObject(reply,"meter",visible&&!capture&&*key&&d->focused&&m->pc_play&&dj_bool(body,"meter",0));
    cJSON_AddNumberToObject(reply,"coverRev",m->cover_ack);
    cJSON_AddBoolToObject(reply,"hasLyrics",m->pc.lyrics.count>0);
    if(visible&&*m->pending&&now-m->queued<2400&&*key){
        cJSON_AddStringToObject(reply,"action",m->pending);
        if(!strcmp(m->pending,"seek"))cJSON_AddNumberToObject(reply,"ms",m->seek_ms);
    }
    *m->pending=0;
    if(m->seek_until&&(dj_bool(body,"failed",0)||fabs(pos-m->seek_ms)<700))m->seek_until=0;
    if(redraw||cover){
        desk_renderer_music_changed(d);
        if(visible)desk_find(d,"music")->next_refresh=0;
        if(changed||lrc||cover)desk_card_invalidate(d,"music");
        else desk_card_invalidate_auto(d,"music");
    }
    return reply;
}
void desk_music_action(Desk *d,const char *id,double fraction){
    Music *m=session(d);if(!m)return;
    DeskCard *owner=desk_find(d,"music");if(!owner||!owner->builtin)return;
    owner->next_refresh=0;m->dragging=0;m->seek_until=0;
    m->message[0]=0;
    if(!strcmp(id,"large")){m->large=!m->large;m->queue=0;return;}
    if(!strcmp(id,"computer")){
        if(!m->remote){desk_music_pause(d);m->remote=1;}
        m->queue=0;return;
    }
    if(!strcmp(id,"local")){
        output_reset(m);clear_pc(m);m->remote=0;m->queue=0;
        if(!m->scan)scan_library(d,m);
        return;
    }
    if(!strcmp(id,"speaker")&&m->remote){
        if(!m->allowed||!live(m,desk_millis())){
            m->request=1;strcpy(m->message,"请先在电脑 DSC 的音乐页开启音箱");
        }else{
            m->speaker=!m->speaker;m->retry_after=0;
            if(!m->speaker)output_close(m);
        }
        return;
    }
    int n=count(m),remote=m->remote;
    unsigned duration=remote?m->pc.duration:m->stream?LOAD(m->stream->duration):m->local.duration;
    int seek=!strcmp(id,"seek")||!strncmp(id,"cue-",4);
    unsigned ms=0;
    if(seek){
        if(!duration)return;
        if(!strncmp(id,"cue-",4))ms=(unsigned)strtoul(id+4,NULL,10);
        else if(fraction>=0&&fraction<=1)ms=(unsigned)(fraction*duration);
        else ms=(remote?m->pc_pos:m->stream?LOAD(m->stream->pos):m->resume)+10000;
        if(ms>=duration)ms=duration-1;
    }
    if(remote){
        if(!*m->key||!live(m,desk_millis()))return;
        if(!((seek&&m->pc_seek)||(!strcmp(id,"toggle")&&m->toggle)||(!strcmp(id,"previous")&&m->prev)||
            (!strcmp(id,"next")&&m->next)||!strcmp(id,"lyrics")))return;
        if(*m->pending&&!seek&&desk_millis()-m->queued<2400)return;
        strcpy(m->pending,seek?"seek":id);m->seek_ms=ms;m->queued=desk_millis();
        if(seek){m->cue_sheet++;m->seek_until=m->queued+1250;}
        return;
    }
    if(!strcmp(id,"scan")){scan_library(d,m);m->queue=count(m)>0;}
    else if(!strcmp(id,"library")){m->queue=!m->queue;m->page=m->selected/PAGE;}
    else if(!strcmp(id,"earlier")&&m->page>0)m->page--;
    else if(!strcmp(id,"later")&&(m->page+1)*PAGE<n)m->page++;
    else if(!strcmp(id,"repeat"))m->repeat=(m->repeat+1)%3;
    else if(!strncmp(id,"song-",5))play(m,d,atoi(id+5));
    else if(!strcmp(id,"toggle")){if(m->stream)stop_stream(m);else play(m,d,m->selected);}
    else if(n&&(!strcmp(id,"next")||!strcmp(id,"previous")))play(m,d,(m->selected+(!strcmp(id,"next")?1:n-1))%n);
    else if(seek){
        m->cue_sheet++;
        if(!m->stream)m->resume=ms;
#ifdef MUSIC_ALSA
        else STORE(m->stream->seek,ms+1);
#endif
    }
}
/* Capture by the actual Lua action rectangle, after orientation correction.
 * Preview locally; only the release issues a decoder seek or network command. */
int desk_music_scrub(Desk *d,const char *phase,double x,double y){
    Music *m=d->music;if(!m)return 0;
    if(!strcmp(phase,"cancel")||!d->focused||strcmp(dj_str(d->settings,"activeCardId",""),"music")){
        m->dragging=0;return 0;
    }
    if(!strcmp(phase,"down")){
        m->dragging=0;
        double w=dj_num(d->frame,"width",1),h=dj_num(d->frame,"height",1);
        const cJSON *a;
        cJSON_ArrayForEach(a,dj_get(d->frame,"actions")){
            if(strcmp(dj_str(a,"id",""),"seek"))continue;
            double top=dj_num(a,"y",0)/h;
            m->bar_left=dj_num(a,"x",0)/w;m->bar_width=dj_num(a,"width",0)/w;
            if(y<top||y>top+dj_num(a,"height",0)/h||m->bar_width<=0||x<m->bar_left||x>m->bar_left+m->bar_width)return 0;
            m->dragging=1;m->draw_after=0;break;
        }
    }
    if(!m->dragging)return 0;
    m->fraction=fmax(0,fmin(1,(x-m->bar_left)/m->bar_width));
    if(!strcmp(phase,"up")){desk_music_action(d,"seek",m->fraction);return 1;}
    uint64_t now=desk_millis();if(now<m->draw_after)return 0;
    m->draw_after=now+33;return 1;
}
cJSON *desk_music_snapshot(Desk *d){
    cJSON *v=cJSON_CreateObject();Music *m=session(d);if(!m)return v;
    if(!m->remote&&!m->scan&&d->focused&&!strcmp(dj_str(d->settings,"activeCardId",""),"music"))scan_library(d,m);
    int n=count(m),r=m->remote;uint64_t now=desk_millis();int connected=r&&live(m,now);
    int playing=r?(connected&&m->pc_play):(m->stream!=NULL);
    Song *s=r?&m->pc:&m->local;
    unsigned pos=r?m->pc_pos+(playing&&s->duration?(unsigned)(now-m->received):0):m->stream?LOAD(m->stream->pos):m->resume;
    unsigned length=(!r&&m->stream)?LOAD(m->stream->duration):s->duration;
    if(m->dragging&&d->focused)pos=(unsigned)(length*m->fraction);
    else if(r&&now<m->seek_until)pos=m->seek_ms;
#ifdef MUSIC_ALSA
    else if(!r&&m->stream){unsigned pending=LOAD(m->stream->seek);if(pending)pos=pending-1;}
#endif
    if(length&&pos>length)pos=length;
    snapshot_meter(d,v,m);
    cJSON_AddNumberToObject(v,"artRevision",s->revision);
    cJSON_AddBoolToObject(v,"large",m->large);
    cJSON_AddBoolToObject(v,"buffering",r&&m->buffering);
    cJSON_AddBoolToObject(v,"capture",connected&&m->capture);
    cJSON_AddBoolToObject(v,"spectrum",connected&&m->capture&&m->packet_at&&now-m->packet_at<650);
    cJSON_AddBoolToObject(v,"speakerAllowed",connected&&m->allowed);
    cJSON_AddBoolToObject(v,"speaker",connected&&m->speaker);
    cJSON_AddBoolToObject(v,"speakerActive",connected&&output_active(m));
    cJSON_AddStringToObject(v,"source",r?m->source:"");
    if(r){
        cJSON_AddStringToObject(v,"album",m->album);
        cJSON_AddStringToObject(v,"lyricsState",m->lyric_state);
        cJSON_AddStringToObject(v,"lyricsSource",m->lyric_source);
    }
    cJSON_AddBoolToObject(v,"remote",r);cJSON_AddBoolToObject(v,"connected",connected);
    cJSON_AddBoolToObject(v,"scanned",m->scan);cJSON_AddBoolToObject(v,"limited",m->library&&m->library->limited);
    cJSON_AddStringToObject(v,"title",s->title);cJSON_AddStringToObject(v,"artist",s->artist);
    cJSON_AddStringToObject(v,"message",m->message);cJSON_AddBoolToObject(v,"playing",playing);
    cJSON_AddNumberToObject(v,"positionMs",pos);cJSON_AddNumberToObject(v,"durationMs",length);
    cJSON_AddBoolToObject(v,"toggle",r?connected&&m->toggle:n>0);cJSON_AddBoolToObject(v,"seek",length&&(!r||(connected&&m->pc_seek)));
    cJSON_AddBoolToObject(v,"previous",r?connected&&m->prev:n>1);cJSON_AddBoolToObject(v,"next",r?connected&&m->next:n>1);
    cJSON_AddNumberToObject(v,"loop",m->repeat);cJSON_AddNumberToObject(v,"count",n);cJSON_AddNumberToObject(v,"page",m->page);
    cJSON_AddNumberToObject(v,"selected",m->selected);cJSON_AddBoolToObject(v,"queue",m->queue);
    if(m->queue){cJSON *files=cJSON_AddArrayToObject(v,"tracks");
        for(int i=m->page*PAGE;i<n&&i<m->page*PAGE+PAGE;i++)
            cJSON_AddItemToArray(files,cJSON_CreateString(m->library->tracks[i].file));
    }
    if(!r||s->duration)lyric_window(v,&s->lyrics,(int)pos,
        playing&&!m->dragging&&now>=m->seek_until?m->cue_sheet:0);
    return v;
}