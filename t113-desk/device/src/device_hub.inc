/* Management actions are scoped to the paired screen. No caller-supplied file paths. */
#include "desk_clock.h"
#include "task_hub.inc"
#ifndef _WIN32
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <dirent.h>
#include <strings.h>
typedef struct {
    uint64_t apps,games,covers,cache,reclaimable,cleared,saves,external;
    int remaining,partial,clean,failed;
    time_t now;
} HubStorage;
enum HubFolder { HUB_ROOT,HUB_PACKAGES,HUB_ROMS,HUB_SAVES,HUB_CACHE,HUB_RUNTIME,HUB_TF };
static int hub_suffix(const char *s,const char *suffix){
    size_t n=strlen(s),k=strlen(suffix);return n>=k&&!strcasecmp(s+n-k,suffix);
}
static void hub_folder(HubStorage *m,int fd,enum HubFolder kind,int depth){
    if(fd<0){if(errno!=ENOENT)m->partial=1;return;}
    DIR *dir=fdopendir(fd);if(!dir){m->partial=1;close(fd);return;}
    struct dirent *e;
    while((e=readdir(dir))){
        const char *name=e->d_name;
        if(!strcmp(name,".")||!strcmp(name,".."))continue;
        if(!m->remaining){m->partial=1;break;}m->remaining--;
        struct stat st;if(fstatat(fd,name,&st,AT_SYMLINK_NOFOLLOW)){m->partial=1;continue;}
        if(S_ISDIR(st.st_mode)){
            int next=kind;
            if(kind==HUB_ROOT){
                if(!strcmp(name,"packages"))next=HUB_PACKAGES;
                else if(!strcmp(name,"roms"))next=HUB_ROMS;
                else if(!strcmp(name,"pocket"))next=HUB_SAVES;
                else if(!strcmp(name,"cache"))next=HUB_CACHE;
                else continue;
            }else if(kind!=HUB_PACKAGES&&kind!=HUB_CACHE&&kind!=HUB_SAVES)continue;
            if(depth<5)hub_folder(m,openat(fd,name,O_DIRECTORY|O_NOFOLLOW|O_RDONLY|O_CLOEXEC),next,depth+1);
            else m->partial=1;
            continue;
        }
        if(!S_ISREG(st.st_mode))continue;
        uint64_t size=st.st_size;
        int temp=(kind==HUB_ROMS&&!strcmp(name,".pocket-incoming")&&!desk_pocket_upload_busy())||
            (kind==HUB_ROOT&&(!strcmp(name,"snapshot.json.new")||!strcmp(name,"provider-stocks.json.new")))||
            (kind==HUB_CACHE&&depth==1&&hub_suffix(name,".tmp"));
        if(temp&&st.st_nlink==1&&st.st_mtime>0&&difftime(m->now,st.st_mtime)>=86400){
            if(m->clean){if(!unlinkat(fd,name,0)){m->cleared+=size;continue;}m->failed++;}
            m->reclaimable+=size;
        }
        if(temp||kind==HUB_CACHE||(kind==HUB_ROOT&&(!strcmp(name,"snapshot.json")||!strcmp(name,"provider-stocks.json"))))m->cache+=size;
        else if(kind==HUB_PACKAGES)m->apps+=size;
        else if(kind==HUB_RUNTIME&&(!strncmp(name,"runtime.xz",10)||!strncmp(name,"native.xz",9)))m->apps+=size;
        else if(kind==HUB_SAVES)m->saves+=size;
        else if(kind==HUB_ROMS||kind==HUB_TF){
            if(hub_suffix(name,".png")||hub_suffix(name,".jpg")||hub_suffix(name,".jpeg"))m->covers+=size;
            else if(hub_suffix(name,".gb")||hub_suffix(name,".gbc")||hub_suffix(name,".gba")||hub_suffix(name,".nes"))m->games+=size;
            else continue;
            if(kind==HUB_TF)m->external+=size;
        }
    }
    closedir(dir);
}
static int hub_dir(const char *path){return open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_DIRECTORY);}
static cJSON *hub_storage(Desk *d,int clean){
    HubStorage m={.remaining=4096,.clean=clean,.now=time(NULL)};
    struct statvfs fs;if(statvfs(d->state_dir,&fs))return NULL;
    int base=hub_dir(d->state_dir);if(base<0)return NULL;
    hub_folder(&m,base,HUB_ROOT,0);
    /* Factory builds keep the executable and bundled cards next to state;
     * compact builds may instead boot from two split XZ archives. */
    if(!strcmp(d->state_dir,"/mnt/UDISK/dsc-apps/state")){
        hub_folder(&m,hub_dir("/mnt/UDISK/dsc-apps/current"),HUB_PACKAGES,0);
    }else{
        if(!strcmp(d->state_dir,"/mnt/dsc-apps/state"))
            hub_folder(&m,hub_dir("/mnt/dsc-apps/current"),HUB_PACKAGES,0);
        hub_folder(&m,hub_dir("/etc/dsc-storage"),HUB_RUNTIME,0);
        hub_folder(&m,hub_dir("/mnt/UDISK/dsc-home"),HUB_RUNTIME,0);
    }
    FILE *mounts=fopen("/proc/mounts","r");char line[2048],dev[128],mount[768],root[DESK_PATH];
    struct stat own,ext;int have=snprintf(root,sizeof root,"%s/roms",d->state_dir)<DESK_PATH&&!stat(root,&own);
    if(mounts){
        while(m.remaining&&fgets(line,sizeof line,mounts)){
            if(sscanf(line,"%127s %767s",dev,mount)!=2||strncmp(dev,"/dev/mmcblk",11)||mount[0]!='/'||!strcmp(mount,"/")||strchr(mount,'\\'))continue;
            if(snprintf(root,sizeof root,"%s/roms",mount)>=DESK_PATH||lstat(root,&ext)||!S_ISDIR(ext.st_mode))continue;
            if(have&&own.st_dev==ext.st_dev&&own.st_ino==ext.st_ino)continue;
            hub_folder(&m,hub_dir(root),HUB_TF,0);
        }fclose(mounts);
    }
    if(clean&&statvfs(d->state_dir,&fs))m.partial=1;
    cJSON *r=cJSON_CreateObject();
    cJSON_AddNumberToObject(r,"total",(double)fs.f_blocks*fs.f_frsize);
    cJSON_AddNumberToObject(r,"free",(double)fs.f_bavail*fs.f_frsize);
    cJSON_AddNumberToObject(r,"apps",m.apps);cJSON_AddNumberToObject(r,"games",m.games);
    cJSON_AddNumberToObject(r,"covers",m.covers);cJSON_AddNumberToObject(r,"saves",m.saves);
    cJSON_AddNumberToObject(r,"external",m.external);cJSON_AddNumberToObject(r,"cache",m.cache);
    cJSON_AddNumberToObject(r,"reclaimable",m.reclaimable);
    cJSON_AddNumberToObject(r,"cleared",m.cleared);cJSON_AddNumberToObject(r,"failed",m.failed);
    cJSON_AddBoolToObject(r,"partial",m.partial);return r;
}
#else
static cJSON *hub_storage(Desk *d,int clean){(void)d;(void)clean;return NULL;}
#endif
static int hub_ready(Desk *d){
    return !strcmp(dj_str(d->settings,"mode","cards"),"cards")&&!d->display.standby&&
        (d->display.state==DESK_DISPLAY_ACTIVE||(d->display.state==DESK_DISPLAY_CLOCK&&d->display.reason==DESK_REASON_IDLE))&&
        !d->focused&&!d->settings_ui&&!d->home.pressed&&!d->home.panel&&!d->screen_terminal&&!d->tv&&
        !d->cast_session[0]&&!d->clock_notice_visible&&!d->pocket&&!d->maintenance_requested&&!desk_management_pairing_active();
}
static int hub_mode(Desk *d,const char *mode){
    cJSON *next=dj_clone(d->settings);char error[DESK_ERR]={0};if(!next)return 0;
    dj_set(next,"mode",cJSON_CreateString(mode));int ok=desk_save_settings(d,next,error);cJSON_Delete(next);return ok;
}
/* Only an expired, confirmed smart session can return after host sleep.
 * The owner is checked again at POST time and never exposed by /v1/system. */
static int hub_resumable(Desk *d,uint64_t now){
    return !d->hub_deadline && d->hub_resume_owner[0] && now<d->hub_resume_until && hub_ready(d);
}
static void hub_tick(Desk *d,uint64_t now){
    if(!d->hub_deadline)return;
    if(!strcmp(dj_str(d->settings,"mode","cards"),"cards")){d->hub_deadline=0;d->hub_owner[0]=0;return;}
    if(now>=d->hub_deadline){
        char previous[sizeof d->hub_owner]={0};
        if(d->hub_confirmed)strcpy(previous,d->hub_owner);
        if(!hub_mode(d,"cards"))d->hub_deadline=now+5000;
        else {
            d->hub_deadline=0;d->hub_owner[0]=0;d->hub_confirmed=0;
            strcpy(d->hub_resume_owner,previous);
            d->hub_resume_until=previous[0]?now+12ULL*60*60*1000:0;
        }
    }
}
static void hub_route(Desk *d,Client *c){
    if(c->origin||strcmp(c->method,"POST")||!c->json_body||c->expected-c->header>8192){error_response(c,400,"Invalid device action");return;}
    cJSON *v=dj_parse(c->input+c->header),*result=NULL;
    if(!cJSON_IsObject(v)||strcmp(dj_str(v,"deviceId",""),desk_management_id())){cJSON_Delete(v);error_response(c,409,"Screen changed");return;}
    const char *op=dj_str(v,"action",""),*owner=dj_str(v,"owner",""),*mode=dj_str(v,"mode","");
    uint64_t now=desk_millis();int ok=0;
    if(strcmp(op,"tasks")&&c->expected-c->header>2048){cJSON_Delete(v);error_response(c,400,"Device action too large");return;}
    if(!strcmp(op,"storage")||!strcmp(op,"clean")){
        if(strcmp(op,"clean")||(!d->maintenance_requested&&!d->pocket))result=hub_storage(d,!strcmp(op,"clean"));
    }else if(!strcmp(op,"games")){
        if(desk_find(d,"pocket")&&hub_ready(d)){
            char error[DESK_ERR]={0};desk_display_input_at(d,now,time(NULL));
            ok=desk_pocket_open(d,error);
        }
    }else if(!strcmp(op,"exitLibrary")){
        /* Never interrupt an emulator, including a paused game. */
        char error[DESK_ERR]={0};
        ok=!d->pocket||(!desk_pocket_loaded(d)&&desk_pocket_close(d,0,error)&&desk_render(d,error));
    }else if(!strcmp(op,"tasks")){
        ok=task_snapshot(d,dj_get(v,"snapshot"),now);
    }else if(!strcmp(op,"notice")){
        ok=task_notice(d,v,now);
    }else if(strlen(owner)>=16&&strlen(owner)<sizeof d->hub_owner){
        int resume=!strcmp(op,"resume")&&hub_resumable(d,now)&&!strcmp(d->hub_resume_owner,owner);
        if((resume||!strcmp(op,"enter"))&&hub_ready(d)&&!d->hub_deadline&&(!strcmp(mode,"wired")||!strcmp(mode,"wireless"))){
            d->hub_confirmed=0;
            strcpy(d->hub_owner,owner);d->hub_deadline=now+55000;
            ok=hub_mode(d,mode);
            if(ok)d->hub_resume_owner[0]=0;
            if(!ok&&!strcmp(dj_str(d->settings,"mode","cards"),"cards")){*d->hub_owner=0;d->hub_deadline=0;}
        }else if(d->hub_deadline&&!strcmp(d->hub_owner,owner)){
            if(!strcmp(op,"alive")){
                /* A running process without video progress must not hold the
                 * display indefinitely. Legacy clients omit this field. */
                const cJSON *receiving=dj_get(v,"receiving");
                if(cJSON_IsTrue(receiving))d->hub_confirmed=1;
                if(!receiving||cJSON_IsTrue(receiving))d->hub_deadline=now+30000;
                ok=1;
            }
            if(!strcmp(op,"leave")){d->hub_confirmed=0;d->hub_deadline=now;hub_tick(d,now);ok=!d->hub_deadline;}
        }
    }
    cJSON_Delete(v);if(result||ok)response(c,200,result?result:dj_parse("{\"ok\":true}"));else error_response(c,409,"Device busy or session expired");
}
