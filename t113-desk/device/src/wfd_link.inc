/* Miracast uses a negotiated Wi-Fi Direct group, not the optional QR hotspot.
 * Only the foreground TV page owns the sink advertisement. No SAVE_CONFIG,
 * persistent groups, LAN port forwarding, station reset or unattended pairing. */
#include "wfd_link.h"
#define WFD_FREE "000600111c440019"
#define WFD_USED "000600011c440019"
static int wfd_nibble(char c){
    if(c>='0'&&c<='9')return c-'0';
    if(c>='a'&&c<='f')return c-'a'+10;
    return c>='A'&&c<='F'?c-'A'+10:-1;
}
static int wfd_byte(const char *s){
    int a=wfd_nibble(s[0]),b=wfd_nibble(s[1]);return a<0||b<0?-1:a*16+b;
}
static int wfd_mac(const char *s,unsigned char mac[6]){
    if(!s||strcspn(s," \n\r\t")!=17)return 0;
    unsigned any=0;
    for(int i=0;i<6;i++){
        int v=wfd_byte(s+3*i);if(v<0||(i<5&&s[3*i+2]!=':'))return 0;
        mac[i]=(unsigned char)v;any|=v;
    }
    return any&&!(mac[0]&1);
}
/* Peer information is from the supplicant, not the free-form device name.
 * Skip unknown WFD subelements; do not invite other displays or plain P2P peers. */
static int wfd_source(const char *hex,unsigned *port){
    size_t n=strlen(hex);if(n%2)return 0;
    for(size_t i=0;i<n;i++)if(wfd_nibble(hex[i])<0)return 0;
    while(n>=6){
        int id=wfd_byte(hex);size_t size=(size_t)wfd_byte(hex+2)*256+wfd_byte(hex+4);
        if(size>(n-6)/2)return 0;
        if(!id){
            if(size!=6)return 0;
            int role=wfd_byte(hex+8)&3;
            if(role!=0&&role!=3)return 0;
            unsigned value=(unsigned)wfd_byte(hex+10)*256+wfd_byte(hex+12);
            if(value&&value<1024)return 0;
            *port=value?value:7236;return 1;
        }
        hex+=6+size*2;n-=6+size*2;
    }
    return 0;
}
static int wfd_ok(WfdLink *w,const char *cmd){
    char reply[128];return direct_cmd(w->group.ctrl,cmd,reply,sizeof reply,NULL)==1&&!strcmp(reply,"OK");
}
static int wfd_read(WfdLink *w,const char *command,char *reply,size_t length){
    return direct_cmd(w->group.ctrl,command,reply,length,NULL)==1;
}
/* A lifetime lock distinguishes a crashed UI from a second UI. The record
 * is private, volatile and valid for one supplicant socket incarnation only.
 * It never contains a peer address, a passphrase, or a station profile. */
typedef struct {
    unsigned version,pid,extended;
    uint64_t control_id[4];
    char ctrl[96];
    WfdSettings saved;
} WfdOwner;
#ifdef DSC_DIRECT_TEST
static int wfd_identity(const char *path,uint64_t id[4]);
static int wfd_lock(WfdLink *w,WfdOwner *old);
static void wfd_record(WfdLink *w,const WfdOwner *record);
static void wfd_unlock(WfdLink *w);
static unsigned wfd_pid(void);
static int wfd_gone(unsigned pid);
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
static int wfd_identity(const char *path,uint64_t id[4]){
    struct stat st;
    if(lstat(path,&st)||!S_ISSOCK(st.st_mode))return 0;
    id[0]=st.st_dev;id[1]=st.st_ino;id[2]=st.st_ctim.tv_sec;id[3]=st.st_ctim.tv_nsec;
    return 1;
}
static unsigned wfd_pid(void){return (unsigned)getpid();}
static int wfd_gone(unsigned pid){
    char path[48];snprintf(path,sizeof path,"/proc/%u",pid);
    return pid>1&&pid!=wfd_pid()&&!access("/proc/self",F_OK)&&access(path,F_OK)&&errno==ENOENT;
}
static int wfd_lock(WfdLink *w,WfdOwner *old){
    int fd=open("/var/run/dsc-wfd.owner",O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK,0600);
    if(fd<0)return 1; /* A read-only runtime can still start with an empty slot. */
    struct stat st;
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||st.st_nlink!=1||
       (st.st_mode&077)||flock(fd,LOCK_EX|LOCK_NB)){close(fd);return 0;}
    w->owner_fd=fd+1;
    if(st.st_size!=(off_t)sizeof *old||pread(fd,old,sizeof *old,0)!=(ssize_t)sizeof *old)memset(old,0,sizeof *old);
    return 1;
}
static void wfd_record(WfdLink *w,const WfdOwner *record){
    int fd=w->owner_fd-1;
    if(fd<0||ftruncate(fd,0)||!record)return;
    /* A short write cannot be mistaken for a complete restart ticket. */
    if(pwrite(fd,record,sizeof *record,0)!=(ssize_t)sizeof *record)(void)ftruncate(fd,0);
}
static void wfd_unlock(WfdLink *w){if(w->owner_fd)close(w->owner_fd-1);}
#endif
enum { WFD_NAME=1, WFD_TYPE=2, WFD_METHODS=4, WFD_INPUT=8, WFD_R2=16 };
/* Extended Capabilities (subelement 7), two-byte bitmap, bit 0 = UIBC.
 * An existing bitmap belongs to the controller which installed it. */
#define WFD_INPUT_CAP "00020001"
#define WFD_R2_SINK "00020001" /* subelement 11: two bytes, primary sink */
#define WFD_TYPE_VALUE "7-0050F204-1"
#define WFD_METHODS_VALUE "virtual_push_button"
/* direct_cmd rejects a full receive buffer before stripping CR/LF. A valid
 * 32-byte WPS name therefore needs more than 33 bytes for the wire reply. */
static int wfd_setting(WfdLink *w,const char *cmd,char *out,size_t cap){
    char raw[192]={0};int rc=direct_cmd(w->group.ctrl,cmd,raw,sizeof raw,NULL);
    if(!rc&&(!strcmp(raw,"FAIL")||!strcmp(raw,"UNKNOWN COMMAND")))return -1;
    if(rc!=1||!*raw||strlen(raw)>=cap||strpbrk(raw,"\r\n"))return 0;
    strcpy(out,raw);return 1;
}
static void wfd_snapshot(WfdLink *w,WfdSettings *s){
    int n=wfd_setting(w,"GET device_name",s->old_name,sizeof s->old_name);
    int t=wfd_setting(w,"GET device_type",s->old_type,sizeof s->old_type);
    int m=wfd_setting(w,"GET config_methods",s->old_methods,sizeof s->old_methods);
    /* Older Tina supplicants implement all three SETs but explicitly reject
     * all three GETs. Keep WPS/PBC compatibility only for that signature;
     * a timeout, malformed reply or partial capability is not that signature. */
    s->legacy=n<0&&t<0&&m<0;
    if(s->legacy){
        char status[2048];
        if(wfd_read(w,"STATUS",status,sizeof status)){
            direct_field(status,"device_name=",s->old_name,sizeof s->old_name);
            direct_field(status,"device_type=",s->old_type,sizeof s->old_type);
            direct_field(status,"config_methods=",s->old_methods,sizeof s->old_methods);
        }
    }
}
static int wfd_apply(WfdLink *w,unsigned field,const char *key,const char *value,const char *before){
    char cmd[144],reply[128];WfdSettings *s=&w->settings;
    if((!*before&&!s->legacy)||!strcmp(before,value))return 1;
    snprintf(cmd,sizeof cmd,"SET %s %s",key,value);
    int rc=direct_cmd(w->group.ctrl,cmd,reply,sizeof reply,NULL);
    int ok=rc==1&&!strcmp(reply,"OK");
    if((ok||rc<0)&&*before)s->changed|=field; /* Lost ACK: restore if still ours. */
    return ok;
}
static void wfd_restore(WfdLink *w){
    WfdSettings *s=&w->settings,live={0};char cmd[144];
    /* Preserve a setting edited by another controller while our page was open. */
    if(s->changed)wfd_snapshot(w,&live);
    if((s->changed&WFD_NAME)&&!strcmp(live.old_name,s->name)){
        snprintf(cmd,sizeof cmd,"SET device_name %s",s->old_name);wfd_ok(w,cmd);
    }
    if((s->changed&WFD_TYPE)&&!strcmp(live.old_type,WFD_TYPE_VALUE)){
        snprintf(cmd,sizeof cmd,"SET device_type %s",s->old_type);wfd_ok(w,cmd);
    }
    if((s->changed&WFD_METHODS)&&!strcmp(live.old_methods,WFD_METHODS_VALUE)){
        snprintf(cmd,sizeof cmd,"SET config_methods %s",s->old_methods);wfd_ok(w,cmd);
    }
    if((s->changed&WFD_INPUT)&&wfd_read(w,"WFD_SUBELEM_GET 7",cmd,sizeof cmd)&&!strcmp(cmd,WFD_INPUT_CAP))
        wfd_ok(w,"WFD_SUBELEM_SET 7 ");
    if((s->changed&WFD_R2)&&wfd_read(w,"WFD_SUBELEM_GET 11",cmd,sizeof cmd)&&!strcmp(cmd,WFD_R2_SINK))
        wfd_ok(w,"WFD_SUBELEM_SET 11 ");
    if(s->enabled)wfd_ok(w,"SET wifi_display 0");
}
static int wfd_same_control(WfdLink *w){
    uint64_t id[4];
    return wfd_identity(w->group.ctrl,id)&&!memcmp(w->control_id,id,sizeof id);
}
#include "wfd_aic.inc"
static void wfd_remember(WfdLink *w){
    WfdOwner record={0};
    record.version=1;record.pid=wfd_pid();record.extended=w->extended;
    memcpy(record.control_id,w->control_id,sizeof record.control_id);
    strcpy(record.ctrl,w->group.ctrl);record.saved=w->settings;
    wfd_record(w,&record);
}
static int wfd_text(const char *text,size_t cap){
    return memchr(text,0,cap)!=NULL&&!strpbrk(text,"\r\n");
}
/* Never take over a used, negotiating, anonymous, or live owner's slot.
 * An old ticket is proof only together with the control socket incarnation,
 * the local receiver name, an idle group list and matching live values. */
static int wfd_main_group(WfdLink *w);
static int wfd_recover(WfdLink *w,const WfdOwner *old,const char *name){
    WfdSettings live={0};const WfdSettings *s=&old->saved;
    if(!w->owner_fd||old->version!=1||!wfd_gone(old->pid)||old->extended>1||
       !wfd_text(old->ctrl,sizeof old->ctrl)||strcmp(old->ctrl,w->group.ctrl)||
       memcmp(old->control_id,w->control_id,sizeof old->control_id)||!wfd_same_control(w)||
       !wfd_text(s->name,sizeof s->name)||strcmp(s->name,name)||!wfd_text(s->old_name,sizeof s->old_name)||
       !wfd_text(s->old_type,sizeof s->old_type)||!wfd_text(s->old_methods,sizeof s->old_methods)||
       s->changed>31||s->enabled>1||s->legacy>1)return 0;
    wfd_snapshot(w,&live);
    if(live.legacy!=s->legacy||(!*live.old_name&&!s->legacy)||
       (*live.old_name&&strcmp(live.old_name,name))||
       ((s->changed&WFD_NAME)&&(!*s->old_name||!*live.old_name))||
       ((s->changed&WFD_TYPE)&&(!*s->old_type||strcmp(live.old_type,WFD_TYPE_VALUE)))||
       ((s->changed&WFD_METHODS)&&(!*s->old_methods||strcmp(live.old_methods,WFD_METHODS_VALUE))))return 0;
    char value[96];
    if(direct_find_group(&w->group)!=0||wfd_main_group(w)||!wfd_same_control(w)||
       !wfd_read(w,"WFD_SUBELEM_GET 0",value,sizeof value)||strcmp(value,WFD_FREE))return 0;
    w->settings=*s;w->extended=old->extended;w->listening=w->extended;w->advertised=1;
    return 1;
}
static void wfd_rest(WfdLink *w){
    if(w->extended&&!wfd_ok(w,"P2P_EXT_LISTEN"))wfd_ok(w,"P2P_EXT_LISTEN");
    if(w->listening)wfd_ok(w,"P2P_STOP_FIND");
    w->extended=w->listening=0;
}
/* Bitmask of changes made by this process, never inferred from a foreign
 * advertisement. SET may have taken effect even when its reply times out. */
enum { WFD_SLOT_FREE=1, WFD_SLOT_USED=2 };
static int wfd_slot(const char *value){
    return !strcmp(value,WFD_FREE)?WFD_SLOT_FREE:!strcmp(value,WFD_USED)?WFD_SLOT_USED:0;
}
static int wfd_publish(WfdLink *w,int slot){
    char ack[64];
    if(!wfd_same_control(w))return 0;
    int rc=direct_cmd(w->group.ctrl,slot==WFD_SLOT_USED?"WFD_SUBELEM_SET 0 " WFD_USED:
                      "WFD_SUBELEM_SET 0 " WFD_FREE,ack,sizeof ack,NULL);
    if(rc==1&&!strcmp(ack,"OK")){w->advertised=slot;return 1;}
    if(rc<0)w->advertised|=slot;
    return 0;
}
/* A retry after a transient clear failure is local to this process, interface
 * and exact slot. A used slot is never eligible for cross-process recovery. */
static struct {int slot,extended;uint64_t control_id[4];WfdSettings saved;} wfd_pending;
static int wfd_unpublish(WfdLink *w){
    char info[128];
    if(!wfd_same_control(w))return -1;
    if(!wfd_read(w,"WFD_SUBELEM_GET 0",info,sizeof info))return 0;
    if(*info){
        int slot=wfd_slot(info);
        if(!(slot&w->advertised))return -1;
        w->advertised=slot;
    }
    wfd_rest(w);
    if(!*info)return 1;
    if(!wfd_ok(w,"WFD_SUBELEM_SET 0 ")||!wfd_read(w,"WFD_SUBELEM_GET 0",info,sizeof info))return 0;
    return !*info?1:(wfd_slot(info)&w->advertised)?0:-1;
}
/* A group name is reusable, even while the display page is closing. Keep
 * only the identity from our matched temporary GO event, never a passphrase
 * or a group discovered later via INTERFACES. */
static struct {char ctrl[96],iface[16],ssid[33];int index,tries;uint64_t control_id[4];} wfd_retired;
static int wfd_retry_group(WfdLink *w){
    DeskDirect *p=&w->group;
    if(!wfd_retired.tries)return 1;
    if(strcmp(p->ctrl,wfd_retired.ctrl)||memcmp(wfd_retired.control_id,w->control_id,sizeof w->control_id)||
       !wfd_same_control(w)||direct_index(wfd_retired.iface)!=wfd_retired.index)goto forget;
    char status[2048],ssid[33],cmd[64];
    wfd_retired.tries--;
    if(!direct_ctrl(p,wfd_retired.iface,"STATUS",status,sizeof status))return 0;
    if(!direct_go(status)||!direct_field(status,"ssid=",ssid,sizeof ssid)||strcmp(ssid,wfd_retired.ssid)||
       !wfd_same_control(w)||direct_index(wfd_retired.iface)!=wfd_retired.index)goto forget;
    snprintf(cmd,sizeof cmd,"P2P_GROUP_REMOVE %s",wfd_retired.iface);
    wfd_ok(w,cmd);
    if(direct_index(wfd_retired.iface)==wfd_retired.index)return 0;
forget:
    memset(&wfd_retired,0,sizeof wfd_retired);return 1;
}
static int wfd_track_group(WfdLink *w,const char *event){
    DeskDirect *p=&w->group;char iface[16];
    if(!w->approved||!w->matched||p->requested||!direct_started(event,iface))return 0;
    if(!strcmp(iface,"wlan0")){w->main_notice=1;return 0;}
    if(strstr(event,"[PERSISTENT]"))return 0;
    w->main_notice=0;
    strcpy(p->iface,iface);p->index=direct_index(iface);p->requested=1;
    const char *s=strstr(event," ssid=\"");
    if(s){
        s+=7;size_t n=strcspn(s,"\"\r\n\\");
        if(s[n]=='\"'&&n>=9&&n<sizeof p->ssid&&!strncmp(s,"DIRECT-",7)){
            memcpy(p->ssid,s,n);p->ssid[n]=0;
        }
    }
    return 1;
}
static int wfd_same(const char *s,const char *peer);
static int wfd_negotiated(WfdLink *w,const char *event){
    const char *dev=strstr(event," peer_dev="),*mac=strstr(event," peer_iface=");
    const char *method=strstr(event," wps_method=");
    return (!method||(toupper((unsigned char)method[12])=='P'&&toupper((unsigned char)method[13])=='B'&&
            toupper((unsigned char)method[14])=='C'&&(!method[15]||isspace((unsigned char)method[15]))))&&
           dev&&mac&&wfd_same(dev+10,w->peer)&&wfd_mac(mac+12,w->client)&&strstr(event," role=GO ");
}
static int wfd_removed(const DeskDirect *p,const char *event){
    return !strncmp(event,"P2P-GROUP-REMOVED ",18)&&*p->iface&&!strncmp(event+18,p->iface,strlen(p->iface))&&
           event[18+strlen(p->iface)]==' ';
}
/* P2P_CANCEL cannot remove an already formed group. Process queued events
 * around that command without starting DHCP or opening a media session. */
static void wfd_close_events(WfdLink *w){
    DeskDirect *p=&w->group;
    for(int i=0;w->approved&&i<12;i++){
        char buf[1536];int n=direct_event(p,buf,sizeof buf-1);if(n<=0)return;
        buf[n]=0;const char *event=buf,*s;
        if(*event=='<'&&(s=strchr(event,'>')))event=s+1;
        if(wfd_removed(p,event)){
            p->requested=p->address_set=w->approved=0;
        }else if(!p->requested){
            if(!strncmp(event,"P2P-GO-NEG-SUCCESS ",19)){
                if(!(w->matched=wfd_negotiated(w,event)))w->approved=0;
            }else if(!strncmp(event,"P2P-GO-NEG-FAILURE",18)||!strncmp(event,"P2P-GROUP-FORMATION-FAILURE",27)){
                w->approved=0;
            }else wfd_track_group(w,event);
        }
    }
}
void wfd_link_stop(WfdLink *w){
    DeskDirect *p=&w->group;
    if(p->monitor){
        char value[144];int retry=0,late=!p->requested,cleared=1;
        int current=wfd_same_control(w);
        if(!current){w->approved=0;p->requested=p->address_set=0;}
        if(w->advertised)cleared=wfd_unpublish(w);
        wfd_close_events(w);
        if(w->approved&&!w->main_notice&&!p->requested&&cleared>=0)wfd_ok(w,"P2P_CANCEL");
        wfd_close_events(w);
        direct_release(p);
        if(p->requested&&p->iface[0]&&direct_name(p->iface)&&strcmp(p->iface,"wlan0")&&
           p->index&&direct_index(p->iface)==p->index){
            /* An event first read at close may already be stale. Its index
             * was not observed during setup, so require STATUS even once. */
            int ok=0;
            if(!late){
                snprintf(value,sizeof value,"P2P_GROUP_REMOVE %s",p->iface);
                ok=wfd_ok(w,value);
            }
            if(*p->ssid&&direct_index(p->iface)==p->index){
                memcpy(wfd_retired.control_id,w->control_id,sizeof w->control_id);
                strcpy(wfd_retired.ctrl,p->ctrl);strcpy(wfd_retired.iface,p->iface);
                strcpy(wfd_retired.ssid,p->ssid);wfd_retired.index=p->index;
                wfd_retired.tries=3;retry=!ok;
            }
        }
        if(w->advertised&&!cleared)cleared=wfd_unpublish(w);
        if(w->advertised&&!cleared){
            wfd_pending.slot=w->advertised;
            memcpy(wfd_pending.control_id,w->control_id,sizeof w->control_id);
            wfd_pending.saved=w->settings;wfd_pending.extended=w->extended;
        }else if(w->advertised)wfd_record(w,NULL);
        if(current&&cleared>0&&wfd_same_control(w))wfd_restore(w);
        if(retry)wfd_retry_group(w);
        if(w->guard_at&&w->advertised&&current&&cleared>0&&!w->main_notice&&wfd_same_control(w))
            wfd_guard_after_close(w);
        wfd_unlock(w);
    }
    memset(w,0,sizeof *w);
}
static void wfd_again(WfdLink *w,const char *problem,uint64_t now){
    wfd_link_stop(w);w->phase=WFD_RETRY;w->problem=problem;w->expires=now+4500;
}
/* The source can remove its group before or after RTSP TEARDOWN. Drain
 * either order once, then let the supplicant finish removing its interface.
 * No sleep on the UI thread and no invitation without fresh consent. */
void wfd_link_resume(WfdLink *w,uint64_t now){
    wfd_link_stop(w);w->phase=WFD_RETRY;w->expires=now+240;
    w->resume_step=1;w->retry_stage="settling";
}
static void wfd_start_failed(WfdLink *w,const char *stage,const char *problem,uint64_t now){
    unsigned step=w->resume_step;
    wfd_again(w,problem,now);w->retry_stage=stage;
    if(step&&step<=3){
        w->resume_step=step+1;w->expires=now+(250u<<(step-1));w->problem=NULL;
    }
}
static int wfd_listen(WfdLink *w,uint64_t now){
    /* Most phones start scanning right after the receiver page opens. Keep
     * advertising after that, but leave more airtime for the station. Do not
     * reprogram an active negotiation or an advertisement we no longer own. */
    if(w->extended){
        if(w->phase==WFD_LISTEN&&w->idle_at&&now>=w->idle_at){
            char info[96];
            if(!wfd_same_control(w)||!wfd_read(w,"WFD_SUBELEM_GET 0",info,sizeof info)||strcmp(info,WFD_FREE))return 0;
            if(wfd_ok(w,"P2P_EXT_LISTEN 160 1630"))w->idle_at=0;
            else w->idle_at=now+15000; /* busy controller: keep current listen, no restart loop */
        }
        return 1;
    }
    if(now<w->listen_at||w->phase==WFD_ASK)return 1;
    if(w->listening){
        char info[96];
        if(!wfd_same_control(w)||!wfd_read(w,"WFD_SUBELEM_GET 0",info,sizeof info)||strcmp(info,WFD_FREE))return 0;
    }
    if(!w->listening&&wfd_ok(w,"P2P_EXT_LISTEN 220 440"))w->extended=1;
    else{
        if(!wfd_ok(w,"P2P_LISTEN 1"))return 0;
        w->listen_at=now+(now>=w->idle_at?5000:1600);
    }
    w->listening=1;return 1;
}
static int wfd_main_group(WfdLink *w){
    char status[2048],mode[32];
    return direct_ctrl(&w->group,"wlan0","STATUS",status,sizeof status)&&
           direct_field(status,"mode=",mode,sizeof mode)&&!strncmp(mode,"P2P ",4);
}
static void wfd_main_busy(WfdLink *w,uint64_t now){
    /* The station is not ours. Do not CANCEL, disconnect, assign it an IP,
     * remove the group, or keep toggling the global WFD switch. */
    w->approved=0;
    wfd_again(w,"主网卡正用于直连，请结束直连后重开投屏",now);
    w->expires=UINT64_MAX;
}
static void wfd_start(WfdLink *w,const char *name,uint64_t now){
    static const char *paths[]={"/var/sockets/p2p-dev-wlan0","/var/run/wpa_supplicant/p2p-dev-wlan0","/run/wpa_supplicant/p2p-dev-wlan0"};
    char value[128];DeskDirect *p=&w->group;WfdOwner old={0};WfdSettings *s=&w->settings;
    for(size_t k=0;k<sizeof paths/sizeof paths[0]&&!p->monitor;k++){
        strcpy(p->ctrl,paths[k]);direct_cmd(p->ctrl,"ATTACH",value,sizeof value,&p->monitor);
    }
    const char *stage="control",*hint;
    if(!p->monitor||!wfd_identity(p->ctrl,w->control_id))goto unavailable;
    stage="owner";
    if(!wfd_lock(w,&old))goto unavailable;
    stage="wifi-display";
    if(!wfd_read(w,"GET wifi_display",value,sizeof value)||(strcmp(value,"0")&&strcmp(value,"1")))goto unavailable;
    int disabled=!strcmp(value,"0");
    if(wfd_main_group(w)){wfd_main_busy(w,now);return;}
    if(!wfd_retry_group(w)||direct_find_group(p)!=0){
        wfd_start_failed(w,"group","无线直连正忙，正在等待释放",now);return;
    }
    if(direct_conflict()){
        wfd_start_failed(w,"route","无线直连网段冲突",now);return;
    }
    stage="read-slot";
    if(!wfd_read(w,"WFD_SUBELEM_GET 0",value,sizeof value))goto unavailable;
    int retry=(wfd_pending.slot&wfd_slot(value))&&!strcmp(name,wfd_pending.saved.name)&&
              !memcmp(wfd_pending.control_id,w->control_id,sizeof w->control_id);
    wfd_pending.slot=0;
    if(*value&&!retry){
        stage="occupied";
        if(disabled||strcmp(value,WFD_FREE)||!wfd_recover(w,&old,name))goto unavailable;
    }else{
        wfd_record(w,NULL);stage="configure";
        if(retry){w->advertised=wfd_slot(value);*s=wfd_pending.saved;w->listening=w->extended=wfd_pending.extended;}
        else{
            wfd_snapshot(w,s);
            snprintf(s->name,sizeof s->name,"%.32s",name);
            if(!wfd_same_control(w)||!wfd_read(w,"WFD_SUBELEM_GET 0",value,sizeof value)||*value)goto unavailable;
            if(disabled){
                if(!wfd_ok(w,"SET wifi_display 1"))goto unavailable;
                s->enabled=1;
            }
            if(!wfd_apply(w,WFD_NAME,"device_name",s->name,s->old_name))goto unavailable;
            wfd_apply(w,WFD_TYPE,"device_type",WFD_TYPE_VALUE,s->old_type);
            wfd_apply(w,WFD_METHODS,"config_methods",WFD_METHODS_VALUE,s->old_methods);
        }
        stage="publish";
        if(!wfd_publish(w,WFD_SLOT_FREE)||!wfd_read(w,"WFD_SUBELEM_GET 0",value,sizeof value)||
           strcmp(value,WFD_FREE))goto unavailable;
    }
    /* Keep legacy subelement 0 in place. R2 discovery is optional on older
     * supplicants; never overwrite or clear another controller's value. */
    if(wfd_same_control(w)&&wfd_read(w,"WFD_SUBELEM_GET 11",value,sizeof value)&&!*value){
        int sent=wfd_ok(w,"WFD_SUBELEM_SET 11 " WFD_R2_SINK);
        if((wfd_read(w,"WFD_SUBELEM_GET 11",value,sizeof value)&&!strcmp(value,WFD_R2_SINK))||sent)
            s->changed|=WFD_R2;
    }
    if(wfd_same_control(w)&&wfd_read(w,"WFD_SUBELEM_GET 7",value,sizeof value)&&!*value){
        int sent=wfd_ok(w,"WFD_SUBELEM_SET 7 " WFD_INPUT_CAP);
        if((wfd_read(w,"WFD_SUBELEM_GET 7",value,sizeof value)&&!strcmp(value,WFD_INPUT_CAP))||sent)
            s->changed|=WFD_INPUT;
    }
    w->idle_at=now+30000;
    if(w->owner_fd&&wfd_aic_supported())w->guard_at=now+90000;
    stage="listen";
    if(!wfd_listen(w,now))goto unavailable;
    wfd_remember(w);
    w->phase=WFD_LISTEN;w->problem=w->retry_stage=NULL;w->resume_step=0;w->check_at=now+3500;return;
unavailable:
    hint=!strcmp(stage,"control")?"等待 Wi-Fi 直连服务启动":
        !strcmp(stage,"occupied")||!strcmp(stage,"owner")?"无线显示正在使用中，等待释放":
        !strcmp(stage,"listen")||!strcmp(stage,"publish")?"正在恢复无线投屏广播":
        "无线服务未响应，正在重试";
    wfd_start_failed(w,stage,hint,now);
}
static int wfd_same(const char *s,const char *peer){
    unsigned char a[6],b[6];return wfd_mac(s,a)&&wfd_mac(peer,b)&&!memcmp(a,b,6);
}
static void wfd_offer(WfdLink *w,const char *peer,uint64_t now){
    char query[48],details[3072],info[1024];unsigned char mac[6];unsigned port;
    if(!wfd_mac(peer,mac))return;
    snprintf(query,sizeof query,"P2P_PEER %.17s",peer);
    if(!wfd_read(w,query,details,sizeof details)||!direct_field(details,"wfd_subelems=",info,sizeof info)||
       !wfd_source(info,&port))return;
    snprintf(w->peer,sizeof w->peer,"%.17s",peer);w->port=port;
    w->phase=WFD_ASK;w->expires=now+15000;
}
void wfd_link_answer(WfdLink *w,int accept,uint64_t now){
    if(w->phase!=WFD_ASK)return;
    char cmd[96];
    /* A permanent P2P_REJECT also prevents subsequent attempts on some phones. */
    if(!accept||now>=w->expires){wfd_again(w,NULL,now);w->expires=now+1200;return;}
    if(!wfd_same_control(w)||!wfd_read(w,"WFD_SUBELEM_GET 0",cmd,sizeof cmd)||strcmp(cmd,WFD_FREE)){
        wfd_again(w,"无线显示已变化，请重新连接",now);return;
    }
    if(wfd_main_group(w)){wfd_main_busy(w,now);return;}
    if(direct_conflict()||direct_find_group(&w->group)!=0){
        wfd_again(w,"直连已被占用",now);
        return;
    }
    wfd_record(w,NULL); /* Negotiation is never an abandoned idle page. */
    wfd_rest(w);
    /* Android's display source normally has a low GO preference. The sink runs
     * a DHCP server only on the newly negotiated, isolated group interface. */
    snprintf(cmd,sizeof cmd,"P2P_CONNECT %s pbc go_intent=15",w->peer);
    char reply[128];int rc=direct_cmd(w->group.ctrl,cmd,reply,sizeof reply,NULL);
    w->approved=rc==-1||(rc==1&&!strcmp(reply,"OK"));
    if(rc!=1||!w->approved){wfd_again(w,"请在手机上重新选择本屏",now);return;}
    w->phase=WFD_CONNECT;w->expires=now+21000;
}
static void wfd_event(WfdLink *w,const char *event,uint64_t now){
    DeskDirect *p=&w->group;const char *s;
    if(*event=='<'&&(s=strchr(event,'>')))event=s+1;
    if(!strncmp(event,"CTRL-EVENT-TERMINATING",22)){wfd_again(w,"等待无线服务",now);return;}
    if(w->phase==WFD_LISTEN){
        static const char pbc[]="P2P-PROV-DISC-PBC-REQ ",go[]="P2P-GO-NEG-REQUEST ";
        if(!strncmp(event,pbc,sizeof pbc-1))wfd_offer(w,event+sizeof pbc-1,now);
        else if(!strncmp(event,go,sizeof go-1)&&(s=strstr(event," dev_passwd_id=4"))&&(s[16]==0||isspace((unsigned char)s[16])))wfd_offer(w,event+sizeof go-1,now);
        return;
    }
    if(!w->approved)return;
    if(w->phase==WFD_CONNECT&&!strncmp(event,"P2P-GO-NEG-SUCCESS ",19)){
        if(!wfd_negotiated(w,event)){
            const char *dev=strstr(event," peer_dev=");
            if(dev&&wfd_same(dev+10,w->peer))wfd_ok(w,"P2P_CANCEL");
            w->approved=w->matched=0;
            wfd_again(w,"投屏设备校验失败",now);return;
        }
        w->matched=1;
    }else if(w->phase==WFD_CONNECT&&w->matched&&!strncmp(event,"P2P-GROUP-STARTED wlan0 GO",26)&&wfd_main_group(w)){
        wfd_main_busy(w,now);return;
    }else if(w->phase==WFD_CONNECT&&wfd_track_group(w,event)){
        if(!direct_listen(p)){wfd_again(w,"无法分配直连地址",now);return;}
        char info[96];
        if(!wfd_same_control(w)||!wfd_read(w,"WFD_SUBELEM_GET 0",info,sizeof info)||strcmp(info,WFD_FREE)){
            wfd_again(w,"无线显示已变化，请重新连接",now);return;
        }
        wfd_publish(w,WFD_SLOT_USED);
        w->phase=WFD_IP;w->expires=now+14500;w->check_at=now+800;
    }else if(wfd_removed(p,event)){
        p->requested=p->address_set=w->approved=0;wfd_link_resume(w,now);
    }else if(!strncmp(event,"P2P-GO-NEG-FAILURE",18)||!strncmp(event,"P2P-GROUP-FORMATION-FAILURE",27)){
        wfd_again(w,"直连协商失败，请重试",now);
    }
}
void wfd_link_poll(WfdLink *w,const char *name,uint64_t now){
    if(w->phase==WFD_RETRY&&now<w->expires)return;
    if(w->phase==WFD_OFF||w->phase==WFD_RETRY){
        if(!wfd_guard_active())wfd_start(w,name,now);
        return;
    }
    DeskDirect *p=&w->group;
    for(int i=0;i<12&&p->monitor;i++){
        char buf[1536];int n=direct_event(p,buf,sizeof buf-1);if(n<=0)break;
        buf[n]=0;wfd_event(w,buf,now);
    }
    if(!p->monitor)return;
    if(w->phase==WFD_ASK&&now>=w->expires){wfd_link_answer(w,0,now);return;}
    /* Drain offers first: the 15 s consent window and every later state have
     * priority over the AIC idle deadline. Only renew an unclaimed sink. */
    if(w->phase==WFD_LISTEN&&w->guard_at&&now>=w->guard_at){
        wfd_link_stop(w);w->phase=WFD_RETRY;w->expires=now+180;return;
    }
    if(w->phase==WFD_LISTEN||w->phase==WFD_ASK){
        char info[96];
        if(!wfd_listen(w,now)||(now>=w->check_at&&(!wfd_same_control(w)||!wfd_read(w,"WFD_SUBELEM_GET 0",info,sizeof info)||strcmp(info,WFD_FREE)))){
            wfd_again(w,"正在恢复无线显示",now);return;
        }
        if(now>=w->check_at)w->check_at=now+3500;
        return;
    }
    if(w->phase!=WFD_STREAM&&now>=w->expires){
        if(w->phase==WFD_CONNECT&&(w->main_notice||wfd_main_group(w)))wfd_main_busy(w,now);
        else wfd_again(w,"连接超时，请重新选择本屏",now);
        return;
    }
    if(!p->dhcp)return;
    if(now>=w->check_at){
        if(!direct_live(p)||!direct_ctrl_exists(p)){wfd_link_resume(w,now);return;}
        w->check_at=now+1500;
    }
    direct_serve(p,now);
    if(w->phase==WFD_STREAM){
        const DirectLease *lease=&p->leases[w->slot];
        if(!lease->bound||lease->until<=now||memcmp(lease->mac,w->client,6))wfd_link_resume(w,now);
        return;
    }
    if(w->phase==WFD_IP)for(int i=0;i<DIRECT_POOL;i++){
        const DirectLease *lease=&p->leases[i];
        if(lease->bound&&lease->until>now&&!memcmp(lease->mac,w->client,6)){
            snprintf(w->ip,sizeof w->ip,"192.168.49.%d",DIRECT_FIRST+i);
            w->slot=i;w->phase=WFD_STREAM;return;
        }
    }
}
