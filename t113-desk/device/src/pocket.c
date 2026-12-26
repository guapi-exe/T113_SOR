/* DSC Pocket: an on-demand, local-only cartridge library. */
#include "pocket_internal.h"
#include "pocket_builtin.h"
#include "update_sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <math.h>
#ifdef _WIN32
#include <windows.h>
#define strcasecmp _stricmp
#else
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#endif
#if defined(DESK_WITH_ALSA) && defined(__linux__)
#include <alsa/asoundlib.h>
#define PK_ALSA 1
#endif

static void info(DeskPocket *p,const char *message){snprintf(p->message,sizeof p->message,"%s",message);}
static int compare_game(const void *a,const void *b){
    const PocketEntry *x=a,*y=b;int result=strcasecmp(x->name,y->name);
    return result?result:x->root-y->root;
}
static PocketPlatform file_type(const char *s){
    const char *ext=strrchr(s,'.');
    if(ext){
        if(!strcasecmp(ext,".gb"))return PK_GB;
        if(!strcasecmp(ext,".gbc"))return PK_GBC;
        if(!strcasecmp(ext,".nes"))return PK_NES;
        if(!strcasecmp(ext,".gba"))return PK_GBA;
    }
    return PK_UNKNOWN;
}
static int game_name(const char *s){
    if(*s=='.'||strlen(s)>255||file_type(s)==PK_UNKNOWN)return 0;
    const unsigned char *u=(const unsigned char*)s;
    while(*u){
        unsigned ch=*u++;if(ch<32||ch==127||ch=='/'||ch=='\\')return 0;
        if(ch<128)continue;
        if(ch<194||ch>244||(ch==224&&*u<160)||(ch==237&&*u>=160)||(ch==240&&*u<144)||(ch==244&&*u>=144))return 0;
        for(int i=ch<224?1:ch<240?2:3;i;i--)if((*u++&192)!=128)return 0;
    }
    return 1;
}
static int entry(DeskPocket *p,const char *name){
    if(p->count>=PK_LIMIT){p->limited=1;return 0;}
    PocketEntry *item=&p->games[p->count++];item->root=p->roots;item->kind=file_type(name);
    snprintf(item->name,sizeof item->name,"%s",name);return 1;
}
static void scan_dir(DeskPocket *p,const char *root){
    if(!root||!*root||p->roots>=PK_DIRS||strlen(root)+257>=DESK_PATH)return;
    for(int i=0;i<p->roots;i++)if(!strcmp(root,p->path[i]))return;
    int before=p->count;
#ifdef _WIN32
    wchar_t glob[DESK_PATH];WIN32_FIND_DATAW item;
    if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,root,-1,glob,DESK_PATH-3))return;
    wcscat(glob,L"/*");HANDLE h=FindFirstFileW(glob,&item);if(h==INVALID_HANDLE_VALUE)return;
    do{
        char name[256];
        if(item.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))continue;
        if(!WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,item.cFileName,-1,name,sizeof name,NULL,NULL))continue;
        if(game_name(name)&&!entry(p,name))break;
    }while(FindNextFileW(h,&item));FindClose(h);
#else
    int fd=open(root,O_DIRECTORY|O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(fd<0)return;
    DIR *dir=fdopendir(fd);if(!dir){close(fd);return;}
    struct dirent *e;struct stat st;
    while((e=readdir(dir))){
        if(game_name(e->d_name)&&!fstatat(fd,e->d_name,&st,AT_SYMLINK_NOFOLLOW)&&S_ISREG(st.st_mode)&&!entry(p,e->d_name))break;
    }
    closedir(dir);
#endif
    if(p->count!=before)snprintf(p->path[p->roots++],DESK_PATH,"%s",root);
}
static void cover_clear(DeskPocket *p);
static void library_index(Desk *d);
static void scan(Desk *d){
    DeskPocket *p=d->pocket;char directory[DESK_PATH];const char *override=getenv("DSC_ROM_DIR");
    PocketEntry prior={0};char oldroot[DESK_PATH]="";
    int previous=p->count&&p->selected>=0?p->selected:0;
    if(p->count){prior=p->games[previous];if(prior.root>=0)snprintf(oldroot,sizeof oldroot,"%s",p->path[prior.root]);}
    p->count=PK_DEMOS;p->roots=p->limited=p->page=p->selected=p->toolbar=0;
    static const PocketEntry builtins[PK_DEMOS]={
        {"星港",-1,PK_GB},{"脉冲",-1,PK_GBC},{"双轨",-1,PK_NES},{"跃迁",-1,PK_GBA}
    };
    memcpy(p->games,builtins,sizeof builtins);
    if(override&&*override)scan_dir(p,override);
    else{
        if(snprintf(directory,sizeof directory,"%s/roms",d->state_dir)<DESK_PATH)scan_dir(p,directory);
#ifdef __linux__
        FILE *mounts=fopen("/proc/mounts","r");char line[2048],device[128],mount[768];
        if(mounts){
            while(!p->limited&&fgets(line,sizeof line,mounts)){
                if(sscanf(line,"%127s %767s",device,mount)!=2||strncmp(device,"/dev/mmcblk",11)||!strcmp(mount,"/")||mount[0]!='/'||strchr(mount,'\\'))continue;
                snprintf(directory,sizeof directory,"%s/roms",mount);scan_dir(p,directory);
            }
            fclose(mounts);
        }
#endif
    }
    qsort(p->games+PK_DEMOS,p->count-PK_DEMOS,sizeof(PocketEntry),compare_game);
    if(previous<PK_DEMOS)p->selected=previous;
    else for(int i=PK_DEMOS;i<p->count;i++){
        if(!strcmp(prior.name,p->games[i].name)&&!strcmp(oldroot,p->path[p->games[i].root])){p->selected=i;break;}
    }
    p->shot_game=-1;p->rescan_pending=0;cover_clear(p);library_index(d);
    info(p,p->limited?"已达到 128 个外部游戏的上限":"");
}
/* Only open a regular file in the local library. Check again after scanning. */
static FILE *regular(const char *path){
#ifdef _WIN32
    wchar_t wide[DESK_PATH];if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,wide,DESK_PATH)){errno=EINVAL;return NULL;}
    DWORD attr=GetFileAttributesW(wide);
    if(attr!=INVALID_FILE_ATTRIBUTES&&(attr&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))){errno=EINVAL;return NULL;}
    return _wfopen(wide,L"rb");
#else
    struct stat st;int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);if(fd<0)return NULL;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)){close(fd);errno=EINVAL;return NULL;}
    FILE *file=fdopen(fd,"rb");if(!file)close(fd);return file;
#endif
}
static int read_all(FILE *file,uint8_t *data,size_t n){
    int ok=data&&fread(data,1,n,file)==n&&fgetc(file)==EOF&&!ferror(file);fclose(file);return ok;
}
static uint8_t *cartridge(DeskPocket *p,int index,size_t *size){
    if(index<PK_DEMOS)return pocket_builtin(index,size);
    PocketEntry *g=&p->games[index];char full[DESK_PATH];long n;
    if(snprintf(full,sizeof full,"%s/%s",p->path[g->root],g->name)>=DESK_PATH)return NULL;
    FILE *f=regular(full);if(!f)return NULL;
    long limit=g->kind==PK_GBA?POCKET_GBA_MAX:POCKET_ROM_MAX;
    if(fseek(f,0,SEEK_END)||(n=ftell(f))<16||n>limit||fseek(f,0,SEEK_SET)){fclose(f);return NULL;}
    *size=(size_t)n;uint8_t *rom=malloc(*size);
    if(!read_all(f,rom,*size)){free(rom);return NULL;}return rom;
}

#include "pocket_cover.inc"
#include "pocket_library.inc"
#include "pocket_state.inc"
#include "pocket_options.inc"

static void quiet(DeskPocket *p){
#ifdef PK_ALSA
    if(p->pcm){snd_pcm_drop(p->pcm);snd_pcm_close(p->pcm);p->pcm=NULL;}
    if(p->amp){desk_tv_sound_end(p->amp);p->amp=NULL;}
#else
    (void)p;
#endif
}
static void sound(Desk *d){
    DeskPocket *p=d->pocket;p->audio_failed=0;
#ifdef PK_ALSA
    if(p->muted||p->fast||p->pcm)return;
    snd_pcm_t *pcm=NULL;
    if(snd_pcm_open(&pcm,"hw:0,0",SND_PCM_STREAM_PLAYBACK,SND_PCM_NONBLOCK)<0||
       snd_pcm_set_params(pcm,SND_PCM_FORMAT_S16_LE,SND_PCM_ACCESS_RW_INTERLEAVED,2,POCKET_RATE,0,64000)<0||
       !(p->amp=desk_tv_sound_begin())){
        if(pcm)snd_pcm_close(pcm);p->audio_failed=1;return;
    }
    p->pcm=pcm;p->dc[0]=p->dc[1]=0;
#elif defined(_WIN32)
    p->audio_failed=!p->preview_audio;
#else
    p->audio_failed=1;
#endif
}
static void samples(void *user,const uint8_t *bytes,size_t frames){
#ifdef PK_ALSA
    Desk *d=user;DeskPocket *p=d->pocket;int16_t data[2*PK_AUDIO_FRAMES];
    if(frames>PK_AUDIO_FRAMES||!p->pcm)return;
    int gain=(int)dj_num(d->settings,"speakerVolume",50);if(gain<0||gain>100)gain=0;
    for(size_t i=0;i<frames*2;i++){
        int x=bytes[i]*120,k=i&1;p->dc[k]+=(x-p->dc[k])/128;
        data[i]=(int16_t)((x-p->dc[k])*gain/100);
    }
    /* Never block the UI on a busy sound device. Drop late samples. */
    snd_pcm_sframes_t n=snd_pcm_writei(p->pcm,data,frames);
    if(n<0||(size_t)n<frames)p->perf.drops++;
    if(n==-EPIPE||n==-ESTRPIPE){p->perf.underruns++;if(snd_pcm_prepare(p->pcm)>=0)return;}
    if(n<0&&n!=-EAGAIN){quiet(p);p->audio_failed=1;}
#else
    (void)user;(void)bytes;(void)frames;
#endif
}
static int flush_save(DeskPocket *p,char *error){
    if(!p->core)return 1;
    size_t length;uint8_t *ram=pocket_battery(p->core,&length);
    if(!ram)return 1;
    p->dirty|=pocket_changed(p->core);
    if(!p->dirty)return 1;
    if(memcmp(p->saved,ram,length)){
        if(!desk_write_bytes_atomic(p->save,ram,length,error)){
            p->save_error=1;info(p,"存档写入失败，请检查本机空间并重试");return 0;
        }
        memcpy(p->saved,ram,length);
    }
    if(p->save_error)info(p,"");
    p->save_error=p->dirty=0;return 1;
}
static int save_progress(Desk *d,char *error){
    DeskPocket *p=d->pocket;
    if(!flush_save(p,error))return 0;
    if(p->core&&!p->fault&&p->auto_dirty){
        uint64_t mark=desk_millis();int written=pk_checkpoint(d,p->auto_bank==3?4:3,0,0);
        p->perf.save_ms=desk_millis()-mark;
        if(written!=1){
            p->save_error=p->auto_error=1;info(p,"自动存档失败，请检查剩余空间");return 0;
        }
    }
    if(p->auto_error){p->save_error=p->auto_error=0;info(p,"");}
    return 1;
}
static void unload(DeskPocket *p){
    p->shot_game=-1;p->auto_dirty=p->auto_error=0;
    p->pad.buttons=0;p->pad.neutral=0;
    quiet(p);free(p->saved);p->saved=NULL;if(p->core)pocket_free(p->core);p->core=NULL;
    p->finger_count=p->keyboard=p->pressed=p->held=p->latched=p->visual=p->paused=p->fault=p->save_error=p->dirty=0;
    p->focus=p->zoom=p->toolbar=p->swipe=0;p->tapped=PK_NONE;
}
static int restore(Desk *d,const char *key){
    DeskPocket *p=d->pocket;size_t length;uint8_t *ram=pocket_battery(p->core,&length);
    if(!ram)return 1;
    char dir[DESK_PATH];
    if(snprintf(dir,sizeof dir,"%s/pocket",d->state_dir)>=DESK_PATH||!desk_mkdir(dir)||
       snprintf(p->save,sizeof p->save,"%s/%s.sav",dir,key)>=DESK_PATH||!(p->saved=malloc(length))){
        info(p,"无法准备存档，请检查本机空间");return 0;
    }
    FILE *file=regular(p->save);
    if(file?!read_all(file,ram,length):errno!=ENOENT){info(p,"无法读取存档，已保留原文件");return 0;}
    memcpy(p->saved,ram,length);return 1;
}
/* -1: continue when available; -2: restart; 0..2: explicit slot. */
static void start_from(Desk *d,int index,int source){
    DeskPocket *p=d->pocket;size_t size;const char *reason;char key[65];
    if(index<0||index>=p->count)return;
    p->toolbar=p->details=0;info(p,"");
    uint8_t *rom=cartridge(p,index,&size);
    if(!rom){info(p,"游戏无法读取，请检查文件大小或重新扫描");return;}
    pocket_digest(rom,size,key);
    p->core=pocket_load_as(p->games[index].kind,rom,size,&reason);
    if(!p->core){info(p,reason);return;}
    memcpy(p->rom_id,key,65);pocket_patches(d);
    if(!restore(d,key)){unload(p);return;}
    p->pad.buttons=0;p->pad.neutral=0;
    p->frames=p->next_us=p->remainder=p->save_at=0;p->focus=0;p->tapped=PK_NONE;
    int automatic=pk_auto_load(d,source!=-1&&source!=-3);
    if(source==-3&&automatic<=0){unload(p);p->details=1;info(p,"进度不可用，请选择存档");return;}
    if((source==-1&&automatic<0)||(source>=0&&pk_checkpoint(d,source,1,0)!=1)){
        unload(p);p->details=1;info(p,source<0?"自动存档异常，可重新开始":"无法读取此存档");return;
    }
    p->zoom=p->pad.kind!=PK_NO_PAD;
    memset(&p->perf,0,sizeof p->perf);profile_load(d);
    session_begin(p);sound(d);
}
static void start(Desk *d,int index){start_from(d,index,-1);}
int desk_pocket_loaded(const Desk *d){return d->pocket&&d->pocket->core;}
int desk_pocket_open(Desk *d,char *error){
    if(d->pocket)return 1;
    if(d->tv||*d->cast_session||d->screen_terminal||d->settings_ui||d->printer_editor||d->cast_sequence||strcmp(dj_str(d->settings,"mode","cards"),"cards")){
        snprintf(error,DESK_ERR,"请先返回卡片桌面");return 0;
    }
    d->pocket=calloc(1,sizeof *d->pocket);
    if(!d->pocket){snprintf(error,DESK_ERR,"无法打开游戏库");return 0;}
    DeskCard *card=desk_find(d,"pocket");
    d->pocket->pin_available=card&&card->builtin;d->pocket->pinned=card&&card->enabled;
    d->pocket->tapped=PK_NONE;
    d->focused=d->home.gesture=d->home.option=d->home.pressed=d->home.panel=d->home.dock=0;
    preference_read(d,0);preference_read(d,1);history_load(d);scan(d);
    if(d->pocket->history_error)info(d->pocket,"游戏记录不可用，原文件已保留");
    return desk_render(d,error);
}
/* Persist only a display summary and library identifier, never a ROM path or state bytes. */
static void pocket_publish(Desk *d){
    DeskPocket *p=d->pocket;DeskCard *card=desk_find(d,"pocket");
    if(!p||!p->core||!card||!card->builtin||p->save_error||p->fault)return;
    PocketEntry *g=p->games+p->selected;const PocketHistory *h=pocket_stats(p,p->selected);
    char name[256],why[DESK_ERR];snprintf(name,sizeof name,"%s",g->name);
    char *ext=strrchr(name,'.');if(ext&&g->root>=0)*ext=0;
    char *it=name;int width=0;
    while(*it){unsigned char c=(unsigned char)*it;width+=c<128?1:2;if(width>10){strcpy(it,"…");break;}it+=c<128?1:c<224?2:c<240?3:4;}
    cJSON *summary=cJSON_CreateObject();if(!summary)return;
    cJSON_AddStringToObject(summary,"title",name);cJSON_AddStringToObject(summary,"entry",g->id);
    cJSON_AddStringToObject(summary,"system",pocket_label(g->kind));
    cJSON_AddNumberToObject(summary,"art",g->root<0?p->selected:-1);
    cJSON_AddNumberToObject(summary,"seconds",h?(double)(h->elapsed_ms/1000):0);
    cJSON_AddBoolToObject(summary,"resume",p->auto_bank!=0);
    if(desk_store_card_state(d,card,summary,why))desk_renderer_forget_pages(d);
}
int pocket_from_card(Desk *d,int resume,char *error){
    DeskCard *card=desk_find(d,"pocket");
    if(!card||!card->enabled||!card->builtin||d->pocket)return 0;
    if(!desk_pocket_open(d,error))return 0;
    DeskPocket *p=d->pocket;const char *id=dj_str(card->state,"entry","");
    if(!*id)return 1;
    int i=0;while(i<p->count&&strcmp(id,p->games[i].id))i++;
    if(i==p->count)info(p,"未找到上次的游戏，请检查存储卡");
    else{
        library_filter(p,i);
        if(resume&&dj_bool(card->state,"resume",0))start_from(d,i,-3);
    }
    return desk_render(d,error);
}
int desk_pocket_playing(const Desk *d){return d->pocket&&d->pocket->core&&!d->pocket->paused;}
const uint32_t *desk_pocket_pixels(Desk *d){return d->pocket&&d->pocket->core?pocket_lcd(d->pocket->core):NULL;}
void desk_pocket_suspend(Desk *d){
    DeskPocket *p=d->pocket;if(!p)return;
    p->finger_count=p->keyboard=p->pressed=p->held=p->latched=p->visual=0;p->tapped=PK_NONE;d->orientation_contact=0;
    if(!desk_pocket_playing(d))return;
    p->pad.buttons=0;p->pad.neutral=0;
    p->perf.last_ms=p->perf.last_draw=0;
    session_stop(p);p->paused=1;p->focus=0;quiet(p);char why[DESK_ERR];save_progress(d,why);
    if(p->selected<PK_DEMOS)read_best(d,p->selected);
    history_write(d);pocket_publish(d);
    if(p->fault&&!p->save_error)info(p,"此游戏运行异常，请返回游戏库");
}
int desk_pocket_prepare_switch(Desk *d,char *error){
    if(!d->pocket)return 1;
    desk_pocket_suspend(d);
    if(!save_progress(d,error)){
        snprintf(error,DESK_ERR,"%s",d->pocket->message);return 0;
    }
    return 1;
}
int desk_pocket_close(Desk *d,int force,char *error){
    DeskPocket *p=d->pocket;if(!p)return 1;
    char why[DESK_ERR];
    session_stop(p);
    if(!save_progress(d,why)&&!force){quiet(p);p->paused=1;p->focus=0;if(error)snprintf(error,DESK_ERR,"%s",p->message);return 0;}
    if(p->core&&p->selected<PK_DEMOS)read_best(d,p->selected);
    history_write(d);pocket_publish(d);
    pocket_pad_close(&p->pad);unload(p);cover_clear(p);free(p);d->pocket=NULL;d->orientation_contact=0;
    d->next_carousel=desk_millis()+(uint64_t)dj_num(d->settings,"carouselSeconds",20)*1000;return 1;
}

/* Fixed emulated clock. Carry the fractional microseconds, and run at most two
 * frames per pass so a slow storage operation never causes a catch-up spiral. */
int desk_pocket_update(Desk *d,uint64_t now){
    DeskPocket *p=d->pocket;if(!desk_pocket_playing(d))return 0;
    uint64_t us=now*1000;
    if(p->next_us&&us>p->next_us+35000)p->perf.late++;
    if(!p->next_us||us>p->next_us+35000)p->next_us=us;
    if(us<p->next_us)return 0;
    const int timed=p->perf.last_ms&&now>=p->perf.last_ms;
    if(timed)p->perf.elapsed_ms+=now-p->perf.last_ms;
    p->perf.last_ms=now;p->perf.updates++;
    uint64_t mark=desk_millis();
    for(int i=0;i<2&&us>=p->next_us;i++){
        unsigned keys=pocket_pressed(p)|p->latched;p->latched=0;
        if((keys&3)==3)keys&=~3u;
        if((keys&12)==12)keys&=~12u;
        PocketAudio output=p->pcm?samples:NULL;
#ifdef _WIN32
        if(!p->muted)output=p->preview_audio;
#endif
        for(int pass=0;pass<=p->fast;pass++){
            if(p->cheats)for(int j=0;j<p->patch_count;j++)pocket_patch_byte(p->core,p->patch[j].addr,p->patch[j].value,1);
            if(!pocket_step(p->core,keys,p->fast?NULL:output,d)){
                p->fault=1;desk_pocket_suspend(d);return 1;
            }
            p->frames++;p->auto_dirty=1;p->perf.frames++;
            if(timed)p->perf.timed_frames++;
        }
        p->next_us+=pocket_frame_us(p->core,&p->remainder);
    }
    p->perf.core_ms+=desk_millis()-mark;
    if(!p->save_at)p->save_at=now+30000;
    if(now>=p->save_at){
        p->save_at=now+30000;char why[DESK_ERR];
        if(!flush_save(p,why)){session_stop(p);quiet(p);p->paused=1;p->focus=0;p->finger_count=p->keyboard=p->pressed=p->held=p->visual=p->latched=0;d->orientation_contact=0;return 1;}
    }
    uint64_t previous=p->perf.drawn;mark=desk_millis();desk_renderer_pocket(d);
    p->perf.render_ms+=desk_millis()-mark;
    if(previous==p->perf.drawn)p->perf.skipped++;
    else{
        if(timed)p->perf.timed_draws++;
        if(p->perf.last_draw&&now>=p->perf.last_draw){
            uint64_t delta=now-p->perf.last_draw;unsigned gap=delta>60000?60000:(unsigned)delta;
            if(gap>=50)p->perf.stalls++;
            if(gap>p->perf.peak_ms)p->perf.peak_ms=gap;
            p->perf.gaps[p->perf.cursor]=gap;p->perf.cursor=(p->perf.cursor+1)%120;
            if(p->perf.count<120)p->perf.count++;
        }
        p->perf.last_draw=now;
    }
    return 0;
}
int pocket_menu(DeskPocket *p,int *actions){
    int n=0;
    if(!p->fault)actions[n++]=PK_RESUME;
    if(!p->fault&&!p->audio_failed)actions[n++]=PK_SOUND;
    actions[n++]=PK_LIBRARY;
    if(p->save_error)actions[n++]=PK_DISCARD;
    else if(!p->fault)actions[n++]=PK_QUICK;
    if(!p->fault)actions[n++]=PK_ZOOM;
    return n;
}
static int library_action(Desk *d,int action,char *error){
    DeskPocket *p=d->pocket;
    if(p->filter_open){
        if(action<=PK_SYSTEM&&action>=PK_SYSTEM-4){
            p->system=PK_SYSTEM-action;library_filter(p,p->selected);info(p,"");
        }else if(action!=PK_BACK&&action!=PK_FILTER)return 1;
        p->filter_open=p->focus=p->toolbar=0;return desk_render(d,error);
    }
    if(p->details&&(action==PK_RESTART||(action<=PK_LOAD&&action>PK_LOAD-4))){
        int slot=PK_LOAD-action;
        if(action!=PK_RESTART&&p->shots[slot].valid<=0){info(p,p->shots[slot].valid?"存档格式不匹配":"此位置还没有存档");return desk_render(d,error);}
        start_from(d,p->selected,action==PK_RESTART?-2:slot-1);
        return desk_render(d,error);
    }
    if(p->details&&action==PK_ALT_PLAY){
        start(d,p->selected);if(p->core)p->zoom=!p->zoom;
        return desk_render(d,error);
    }
    if(p->details&&action!=PK_BACK&&action!=PK_PLAY&&action!=PK_FAVORITE)return 1;
    if(action==PK_BACK){
        if(p->details){p->details=p->toolbar=0;info(p,"");}
        else desk_pocket_close(d,0,error);
    }else if(action==PK_PIN&&p->pin_available){
        DeskCard *card=desk_find(d,"pocket");if(!card||!card->builtin)return 1;
        cJSON *bundle=cJSON_CreateObject();int enabled=!card->enabled;char why[DESK_ERR];
        if(!bundle)return 0;
        cJSON_AddItemToObject(bundle,"manifest",dj_clone(card->manifest));
        cJSON_AddItemToObject(bundle,"settings",dj_clone(card->settings));
        cJSON_AddStringToObject(bundle,"source",card->source);cJSON_AddBoolToObject(bundle,"enabled",enabled);
        if(desk_install(d,"pocket",bundle,why)){
            p->pinned=enabled;info(p,enabled?"游戏库已添加到桌面":"游戏库已从桌面移除");
        }else info(p,"桌面卡片设置未保存");
        cJSON_Delete(bundle);
    }else if(action==PK_SCAN){
        scan(d);
        if(!p->limited){
            int external=p->count-PK_DEMOS;
            if(external)snprintf(p->message,sizeof p->message,"已找到 %d 款外部游戏",external);
#ifdef _WIN32
            else info(p,"把游戏放入程序旁的 roms 文件夹后重新扫描");
#else
            else info(p,"把游戏放入 TF 卡的 roms 文件夹后重新扫描");
#endif
        }
    }else if(action==PK_GALLERY||action==PK_LIST||action==PK_VIEW){
        p->list=action==PK_VIEW?!p->list:action==PK_LIST;
        select_visible(p,p->cursor);info(p,"");
    }else if(action==PK_FILTER){
        p->filter_open=1;p->focus=p->system;p->toolbar=0;info(p,"");
    }else if(action==PK_RESET||(action<=PK_ALL&&action>=PK_FAVORITES)){
        if(action==PK_RESET){p->system=0;action=PK_ALL;}
        p->tab=PK_ALL-action;library_filter(p,p->tab==1?-1:p->selected);info(p,"");
    }else if(!p->visible)return 1;
    else if(action==PK_NEXT||action==PK_PREV){
        int next=p->page+(action==PK_NEXT?1:-1),row=pocket_capacity(p);
        if(next>=0&&next*row<p->visible){select_visible(p,next*row);info(p,"");}
    }else if(action==PK_SHUFFLE){
        if(p->visible<2)return 1;
        if(!p->rng)p->rng=(uint32_t)desk_millis()|1;
        p->rng^=p->rng<<13;p->rng^=p->rng>>17;p->rng^=p->rng<<5;
        select_visible(p,(p->cursor+1+(int)(p->rng%(p->visible-1)))%p->visible);info(p,"");
    }else if(action==PK_FAVORITE)toggle_favorite(d,p->selected);
    else if(action==PK_DETAILS){p->details=1;p->toolbar=0;info(p,"");}
    else if(action<=PK_ROW_FAV&&action>PK_ROW_INFO-PK_ROWS){
        int details=action<=PK_ROW_INFO,row=(details?PK_ROW_INFO:PK_ROW_FAV)-action;
        int cap=pocket_capacity(p),pos=p->page*cap+row;if(row>=cap||pos>=p->visible)return 1;
        select_visible(p,pos);
        if(details){p->details=1;info(p,"");}else toggle_favorite(d,p->selected);
    }else if(action==PK_PLAY)start(d,p->selected);
    else if(action>=0&&action<p->visible){
        int run=p->list||(p->cursor==action&&!p->toolbar);
        select_visible(p,action);info(p,"");if(run)start(d,p->selected);
    }else return 1;
    return desk_render(d,error);
}
/* Switching layouts cancels touch chords. Ignore the rest of an active
   gesture so the finger lifting off A cannot pause a newly full screen. */
static void game_view(Desk *d,int full){
    DeskPocket *p=d->pocket;
    p->zoom=full;
    if(p->paused)return;
    p->keyboard=p->held=p->latched=p->visual=0;
    p->tapped=PK_NONE;
}
void pocket_pad_attached(Desk *d){
    DeskPocket *p=d->pocket;
    if(p&&p->core&&!p->zoom)game_view(d,1);
}
static int perform(Desk *d,int action,char *error){
    DeskPocket *p=d->pocket;char why[DESK_ERR];
    if(p->panel){panel_action(d,action);return desk_render(d,error);}
    if(!p->core&&action==PK_AWARDS){panel_open(d,PK_BADGES);return desk_render(d,error);}
    if(!p->core)return library_action(d,action,error);
    if(p->paused&&action==PK_QUICK&&!p->fault&&!p->save_error){panel_open(d,PK_OPTIONS);return desk_render(d,error);}
    if(action==PK_ZOOM&&!p->fault){
        game_view(d,!p->zoom);
    }else if(!p->paused){
        if(action!=PK_PAUSE)return 1;
        desk_pocket_suspend(d);
    }else if(action==PK_LIBRARY||(action==PK_DISCARD&&p->save_error)){
        if(action==PK_DISCARD||save_progress(d,why)){if(action!=PK_DISCARD)pocket_publish(d);unload(p);library_return(d);}
    }else if(action==PK_SOUND&&!p->audio_failed)p->muted=!p->muted;
    else if(action==PK_RESUME&&!p->fault){p->pad.neutral=0;p->paused=p->pressed=p->focus=0;p->next_us=0;p->started=desk_millis();sound(d);}
    else return 1;
    return desk_render(d,error);
}
static int navigate(Desk *d,int step,int click,char *error){
    DeskPocket *p=d->pocket;
    if(p->panel){
        int tools[16],n=pocket_tools(p->panel,tools);
        if(click)return perform(d,PK_PANEL_ITEM-p->tool,error);
        p->tool=((p->tool+step)%n+n)%n;p->confirm=0;p->bind=0;info(p,"");
    }else if(!p->core){
        if(p->filter_open){
            if(click)return perform(d,PK_SYSTEM-p->focus,error);
            p->focus=((p->focus+step)%5+5)%5;
        }else{
            int tools[11],n=0,entries=p->details?1:p->visible;
            if(p->visible)tools[n++]=PK_FAVORITE;
            if(p->details){tools[n++]=PK_RESTART;tools[n++]=PK_ALT_PLAY;
                for(int k=0;k<4;k++)if(p->shots[k].valid>0)tools[n++]=PK_LOAD-k;
                tools[n++]=PK_BACK;}
            else{
                if(p->visible)tools[n++]=PK_DETAILS;else tools[n++]=PK_RESET;
                tools[n++]=PK_ALL;tools[n++]=PK_RECENT;tools[n++]=PK_FAVORITES;tools[n++]=PK_FILTER;
                if(p->visible>1)tools[n++]=PK_SHUFFLE;
                tools[n++]=PK_VIEW;tools[n++]=PK_SCAN;tools[n++]=PK_AWARDS;
                if(p->pin_available)tools[n++]=PK_PIN;
            }
            if(click)return perform(d,p->toolbar?p->toolbar:entries?PK_PLAY:PK_RESET,error);
            int total=entries+n,i=p->details?0:p->cursor;
            if(!entries&&!p->toolbar)i=step>0?-1:0;
            for(int j=0;j<n;j++)if(p->toolbar==tools[j])i=entries+j;
            i=((i+step)%total+total)%total;
            if(i>=entries)p->toolbar=tools[i-entries];
            else if(p->details)p->toolbar=0;
            else select_visible(p,i);
            info(p,"");
        }
    }else{
        int actions[PK_MENU_CAP],n=pocket_menu(p,actions);
        if(click)return perform(d,actions[p->focus%n],error);
        p->focus=((p->focus+step)%n+n)%n;
    }
    return desk_render(d,error);
}

int pocket_navigate_direction(Desk *d,unsigned input,char *error){
    DeskPocket *p=d->pocket;
    if(!p||desk_pocket_playing(d)||!(input&15))return 0;
    int step=input&(PK_UP|PK_LEFT)?-1:1;
    if(!p->panel&&!p->core&&!p->details&&!p->filter_open&&!p->list&&!p->toolbar&&desk_rotation(d)%180&&(input&(PK_UP|PK_DOWN))){
        int target=p->cursor+step*2;
        if(target>=0&&target<p->visible)step*=2;
    }
    return navigate(d,step,0,error);
}

/* Neutral handoff prevents held Confirm from selecting twice, or a reconnected
 * controller from instantly resuming an interrupted game. */
int pocket_pad_apply(Desk *d,int attached,unsigned input,uint64_t now){
    DeskPocket *p=d->pocket;if(!p)return 0;
    PocketPad *pad=&p->pad;char why[DESK_ERR];
    if(attached&&(p->map_kind!=pad->kind||p->map_model!=pad->model)){
        profile_load(d);p->test_seen=p->test_raw=0;if(p->panel==PK_MAPPING)panel_open(d,PK_MAPPING);
    }
    if(!attached){
        p->bind=0;p->test_raw=p->test_seen=0;
        if(p->core){p->perf.disconnects++;p->zoom=0;}
        pad->buttons=pad->previous=pad->neutral=0;
        if(!desk_pocket_playing(d))return 0;
        desk_pocket_suspend(d);desk_render(d,why);return 1;
    }
    if(p->panel==PK_PAD_TEST){
        if(input==p->test_raw)return 0;
        unsigned was=p->test_raw;p->test_raw=input;p->test_seen|=input;
        pad->buttons=pad->previous=0;pad->neutral=0;
        if((input&(PK_START|PK_SELECT))==(PK_START|PK_SELECT)&&was!=input)panel_open(d,PK_OPTIONS);
        if(input)desk_display_input_at(d,now,time(NULL));desk_render(d,why);return 1;
    }
    if(!input){pad->previous=pad->buttons=0;pad->neutral=1;pad->repeat_at=0;return 0;}
    if(!pad->neutral)return 0;
    unsigned newly=input&~pad->previous;pad->previous=input;
    if(newly&&desk_display_input_at(d,now,time(NULL))){pad->neutral=0;return 0;}
    if(p->panel==PK_MAPPING&&p->bind){
        if(newly&(PK_MENU|PK_VIEW_KEY)){p->bind=0;pad->neutral=0;desk_render(d,why);return 1;}
        unsigned raw=input&1023u;
        if(!raw||(raw&(raw-1))||!(newly&raw))return 0;
        int target=p->bind-1;
        for(int i=0;i<PK_KEYS;i++)if(raw==(1u<<p->draft[i])){
            int old=p->draft[target];p->draft[target]=p->draft[i];p->draft[i]=old;break;
        }
        p->bind=0;pad->neutral=0;desk_render(d,why);return 1;
    }
    if(!p->panel&&!p->paused&&(newly&PK_VIEW_KEY)){
        pad->neutral=pad->buttons=0;perform(d,p->core?PK_ZOOM:PK_VIEW,why);return 1;
    }
    if(desk_pocket_playing(d)){
        /* Physical chords work even when a game swaps L/R or Start/Select. */
        if((input&PK_SELECT)&&(newly&(PK_START|PK_L|PK_R))){
            desk_pocket_suspend(d);
            if(!p->save_error&&!(newly&PK_START)){
                panel_open(d,PK_OPTIONS);
                int load=!!(newly&PK_R);p->tool=load?2:1;p->confirm=load?PK_RECALL:PK_STORE;
                snprintf(p->message,sizeof p->message,"按 A %s位置 %d，按 B 取消",load?"读取":p->slot_used?"覆盖":"保存到",p->slot+1);
            }
            desk_render(d,why);return 1;
        }
        if(newly&PK_MENU){perform(d,PK_PAUSE,why);return 1;}
        pad->buttons=remap(p,input)&1023u;p->latched|=remap(p,newly)&1023u;return 0;
    }
    if(newly&(PK_MENU|PK_B)){
        perform(d,!p->core?PK_BACK:p->fault?PK_LIBRARY:PK_RESUME,why);return 1;
    }
    if(!p->panel&&!p->core&&!p->filter_open&&(newly&(PK_L|PK_R|PK_SELECT))){
        library_action(d,newly&PK_L?PK_FAVORITE:newly&PK_R?PK_DETAILS:PK_FILTER,why);return 1;
    }
    if(newly&(PK_A|PK_START)){navigate(d,0,1,why);return 1;}
    if(!(input&15)||(!(newly&15)&&now<pad->repeat_at))return 0;
    pad->repeat_at=now+((newly&15)?380:126);
    pocket_navigate_direction(d,input,why);return 1;
}
int desk_pocket_poll_pad(Desk *d,uint64_t now){return pocket_pad_poll(d,now);}
/* Contacts are simultaneous, not a sequence of inferred key presses. A short
 * tap survives until the next emulated frame even when release is already queued. */
int desk_pocket_contacts(Desk *d,const double xy[][2],int count){
    DeskPocket *p=d->pocket;if(!desk_pocket_playing(d))return 0;
    if(count<0||count>64||(count&&!xy)){
        /* Keep visual until the next render so released controls unhighlight. */
        p->finger_count=p->pressed=p->held=p->latched=0;p->tapped=PK_NONE;d->orientation_contact=0;return 0;}
    if(p->zoom){
        if(!count){
            int action=p->pressed?p->tapped:PK_NONE;
            p->pressed=d->orientation_contact=0;p->tapped=PK_NONE;
            if(action!=PK_ZOOM&&action!=PK_PAUSE)return 0;
            char why[DESK_ERR];perform(d,action,why);return 1;
        }
        if(!p->pressed){
            unsigned mask=0;
            p->down_x=xy[0][0];p->down_y=xy[0][1];
            p->tapped=pocket_hit(d,p->down_x,p->down_y,&mask);
        }
        if(count!=1||fabs(xy[0][0]-p->down_x)>.045||fabs(xy[0][1]-p->down_y)>.045)p->tapped=PK_NONE;
        p->pressed=count;d->orientation_contact=1;return 0;
    }
    unsigned keys=0;int control=PK_NONE;
    for(int i=0;i<count;i++){
        unsigned mask=0;int action=pocket_hit(d,xy[i][0],xy[i][1],&mask);
        keys|=mask;control=action;
    }
    keys=pocket_directions(keys);
    d->orientation_contact=count>0;
    if(!count&&(p->tapped==PK_PAUSE||p->tapped==PK_ZOOM)){
        int action=p->tapped;char ignored[DESK_ERR];
        p->pressed=0;p->tapped=PK_NONE;perform(d,action,ignored);return 1;
    }
    if(!p->pressed)p->tapped=control;
    if(count!=1||control!=p->tapped)p->tapped=PK_NONE;
    p->pressed=count;p->latched|=keys&~p->held;p->held=keys;return 0;
}
/* WM_TOUCH and local pointer events carry changes, not necessarily a full
 * frame. Keep stationary fingers and commit all changes from a packet together. */
int pocket_contact_changes(Desk *d,const PocketContactChange *changes,int n){
    if(!desk_pocket_playing(d))return 0;
    DeskPocket *p=d->pocket;
    if(!changes||n<=0||n>64)return desk_pocket_contacts(d,NULL,-1);
    for(int j=0;j<n;j++){
        PocketFinger point=changes[j].point;
        int i=0;while(i<p->finger_count&&p->fingers[i].id!=point.id)i++;
        if(changes[j].phase==PK_UP_EVENT){
            if(i<p->finger_count){
                p->finger_count--;p->fingers[i]=p->fingers[p->finger_count];
            }
        }else{
            if(i==p->finger_count){
                if(changes[j].phase!=PK_DOWN_EVENT)continue;
                if(i==PK_FINGERS)return desk_pocket_contacts(d,NULL,-1);
                if(p->pressed)p->tapped=PK_NONE;
                p->finger_count++;
            }
            p->fingers[i]=point;
        }
    }
    double xy[PK_FINGERS][2];
    for(int i=0;i<p->finger_count;i++){
        xy[i][0]=p->fingers[i].x;xy[i][1]=p->fingers[i].y;
    }
    return desk_pocket_contacts(d,xy,p->finger_count);
}
int desk_pocket_event(Desk *d,const cJSON *event,char *error){
    DeskPocket *p=d->pocket;const char *type=dj_str(event,"type","");
    if(!p||!strcmp(type,"tick"))return 1;
    if(desk_display_input_at(d,desk_millis(),time(NULL))){p->tapped=PK_NONE;p->pressed=0;return desk_render(d,error);}
    if(!p->panel&&!p->core){
        if(!strcmp(type,"pocket-favorite"))return library_action(d,PK_FAVORITE,error);
        if(!strcmp(type,"pocket-details"))return library_action(d,PK_DETAILS,error);
        if(!strcmp(type,"pocket-filter"))return library_action(d,PK_FILTER,error);
        if(!strcmp(type,"pocket-shuffle"))return library_action(d,PK_SHUFFLE,error);
    }
    if(!p->panel&&!strcmp(type,"pocket-view")&&!p->paused)return perform(d,p->core?PK_ZOOM:PK_VIEW,error);
    if(!strcmp(type,"touch")){
        const char *phase=dj_str(event,"phase","");int up=!strcmp(phase,"up"),cancel=!strcmp(phase,"cancel");
        double xy[1][2]={{dj_num(event,"x",-1),dj_num(event,"y",-1)}};
        if(desk_pocket_playing(d)){
            if(cancel){desk_pocket_contacts(d,NULL,-1);return 1;}
            double id=dj_num(event,"id",0);
            if(!(id>=0&&id<=UINT32_MAX&&id==(uint32_t)id)||(!up&&strcmp(phase,"down")&&strcmp(phase,"move"))){
                d->orientation_contact=p->pressed!=0;return 0;
            }
            PocketContactChange edit={{(uint32_t)id,xy[0][0],xy[0][1]},
                up?PK_UP_EVENT:!strcmp(phase,"down")?PK_DOWN_EVENT:PK_MOVE_EVENT};
            pocket_contact_changes(d,&edit,1);return 1;
        }
        unsigned mask=0;int a=pocket_hit(d,xy[0][0],xy[0][1],&mask);
        double x=xy[0][0],y=xy[0][1];desk_rotation_inverse(desk_rotation(d),&x,&y);
        if(!strcmp(phase,"down")){
            p->tapped=a;p->pressed=1;p->down_x=x;p->down_y=y;p->swipe=!p->panel&&!p->core&&!p->details&&!p->filter_open&&p->visible>0&&y>.16;
        }
        double dx=x-p->down_x,dy=y-p->down_y;
        if(p->panel==PK_LAYOUT&&p->pressed){
            if(!strcmp(phase,"down")&&a<=PK_GRAB){p->group=PK_GRAB-a;p->drag=1;p->tapped=PK_NONE;}
            if(p->drag){
                int tall=desk_rotation(d)%180!=0;
                if(!cancel&&x>=0&&x<=1&&y>=0&&y<=1){
                    pocket_place_key(p,p->group,tall,(int)lround(dx*1024),(int)lround(dy*(tall?1365:768)));
                    p->down_x=x;p->down_y=y;
                }
                if(up||cancel)p->drag=p->pressed=0;
                return desk_render(d,error);
            }
        }
        if(a!=p->tapped||fabs(dx)>.045||fabs(dy)>.045)p->tapped=PK_NONE;
        if(up||cancel){
            int ok=up&&p->pressed&&a==p->tapped,swipe=up&&p->pressed&&p->swipe;
            p->swipe=0;p->tapped=PK_NONE;p->pressed=0;
            if(swipe&&fabs(dx)>.102&&fabs(dx)>fabs(dy)*1.6){
                if(p->list)return perform(d,dx<0?PK_NEXT:PK_PREV,error);
                /* Swipes stay on the shelf. Only physical navigation enters the toolbar. */
                select_visible(p,(p->cursor+(dx<0?1:p->visible-1))%p->visible);info(p,"");
                return desk_render(d,error);
            }
            if(swipe&&p->list&&fabs(dy)>.12&&fabs(dy)>fabs(dx)*1.6)return perform(d,dy<0?PK_NEXT:PK_PREV,error);
            if(ok)return perform(d,a,error);
        }
        return 1;
    }
    if(!strcmp(type,"back"))return perform(d,!p->core?PK_BACK:!p->paused?PK_PAUSE:p->fault?PK_LIBRARY:PK_RESUME,error);
    int turn=!strcmp(type,"rotate"),click=!strcmp(type,"click");double delta=dj_num(event,"delta",0);
    if((!click&&!turn)||(turn&&(!delta||fabs(delta)>100||floor(delta)!=delta))){snprintf(error,DESK_ERR,"Invalid game input");return 0;}
    int step=(int)(turn?delta:0)*(dj_bool(d->settings,"encoderReversed",0)?-1:1);
    if(desk_pocket_playing(d)){
        p->latched|=click?PK_A:step>0?PK_RIGHT:PK_LEFT;return 1;
    }
    return navigate(d,step,click,error);
}

#include "pocket_transfer.inc"
