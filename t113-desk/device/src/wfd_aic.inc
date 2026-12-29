/* The SDIO 2026_0123 AIC8800 build schedules a private idle-removal
 * timer on its first P2P-device ROC. Repeated ROC does not extend it.
 * Do not apply this BSP-specific workaround to other drivers. */
#ifndef DSC_DIRECT_TEST
#include <pthread.h>
#include "wfd_nl80211.inc"
static int wfd_aic_supported(void){
    static const char version[]="F57AC6F3770C0D1A7D442D3";
    char data[64]={0};
    int fd=open("/sys/module/aic8800_fdrv/srcversion",O_RDONLY|O_CLOEXEC);
    if(fd<0)return 0;
    ssize_t n=read(fd,data,sizeof data-1);close(fd);
    return n>0&&(!strcmp(data,version)||(n==sizeof version&&data[n-1]=='\n'&&!memcmp(data,version,sizeof version-1)));
}
#endif
static int wfd_radio_id(const char *driver,const char *status,WfdRadio *radio){
    char value[48],*end;uint64_t id;unsigned long phy;
    if(!direct_field(driver,"ifname=",value,sizeof value)||strcmp(value,"p2p-dev-wlan0")||
       !direct_field(driver,"wdev_id=",value,sizeof value)||strspn(value,"0123456789")!=strlen(value))return 0;
    id=strtoull(value,&end,10);if(!id||id==UINT64_MAX||*end)return 0;
    if(!direct_field(driver,"phyname=",value,sizeof value)||strncmp(value,"phy",3)||!value[3]||
       strspn(value+3,"0123456789")!=strlen(value+3))return 0;
    phy=strtoul(value+3,&end,10);if(*end||phy>=UINT32_MAX||phy!=(id>>32))return 0;
    if(!direct_field(status,"p2p_device_address=",value,sizeof value)||strlen(value)!=17||!wfd_mac(value,radio->mac))return 0;
    radio->id=id;radio->phy=(uint32_t)phy;return 1;
}
static int wfd_driver_idle(const char *driver){
    char scan[48];
    return direct_field(driver,"scan_state=",scan,sizeof scan)&&
        (!strcmp(scan,"NO_SCAN")||!strcmp(scan,"SCAN_COMPLETED")||!strcmp(scan,"SCAN_ABORTED"))&&
        !strstr(driver,"pending_remain_on_chan=1");
}
static int wfd_guard_quiet(WfdLink *w,WfdRadio *r){
    char status[2048],driver[4096];
    if(!wfd_same_control(w)||!wfd_read(w,"WFD_SUBELEM_GET 0",status,sizeof status)||*status||
       !wfd_read(w,"STATUS-DRIVER",driver,sizeof driver)||!wfd_driver_idle(driver)||
       !wfd_read(w,"STATUS",status,sizeof status)||!wfd_radio_id(driver,status,r))return 0;
    if(direct_find_group(&w->group)!=0||!direct_ctrl(&w->group,"wlan0","STATUS-DRIVER",driver,sizeof driver)||
       !wfd_driver_idle(driver)||!wfd_same_control(w))return 0;
    return 1;
}
#ifndef DSC_DIRECT_TEST
/* A netlink send can block while the firmware acknowledges REMOVE_IF. This
 * task owns only a copy of the control socket identity and a duplicate of
 * the lifetime lock, never the live TV object, event socket or a group. */
static int wfd_guard_busy;
static int wfd_guard_active(void){return __atomic_load_n(&wfd_guard_busy,__ATOMIC_ACQUIRE);}
static int wfd_aic_cycle(WfdLink *w){
    int family=wfd_nl(GENL_ID_CTRL,CTRL_CMD_GETFAMILY,NULL);
    if(family<=GENL_ID_CTRL)return 0;
    WfdRadio a={0},b={0};
    for(int tries=0;tries<14;tries++){
        usleep(80000);
        if(!wfd_same_control(w))return 0;
        if(!wfd_guard_quiet(w,&a))continue;
        usleep(50000);
        if(!wfd_guard_quiet(w,&b)||a.id!=b.id||a.phy!=b.phy||memcmp(a.mac,b.mac,6))continue;
        if(wfd_nl(family,NL80211_CMD_GET_INTERFACE,&a)!=1||!wfd_same_control(w))return 0;
        /* An absent ACK is ambiguous. START of an already running discovery
         * device is harmless. Never retry STOP or recreate any interface. */
        int stopped=wfd_nl(family,NL80211_CMD_STOP_P2P_DEVICE,&a);
        if(stopped<0)return 0;
        for(int i=0;i<3;i++){
            if(i){
                usleep(80000);
                if(!wfd_same_control(w)||wfd_nl(family,NL80211_CMD_GET_INTERFACE,&a)!=1)return -1;
            }
            int started=wfd_nl(family,NL80211_CMD_START_P2P_DEVICE,&a);
            if(started==1||started==-EALREADY)return stopped==1?1:0;
        }
        return -1;
    }
    return 0;
}
static void *wfd_guard_thread(void *opaque){
    WfdLink *job=opaque;
    int rc=wfd_aic_cycle(job);
    fprintf(stderr,"[miracast] P2P idle guard: %s\n",rc>0?"renewed":rc<0?"resume failed":"skipped");
    wfd_unlock(job);free(job);
    __atomic_store_n(&wfd_guard_busy,0,__ATOMIC_RELEASE);
    return NULL;
}
static int wfd_guard_after_close(WfdLink *w){
    if(!w->owner_fd||!wfd_aic_supported()||wfd_guard_active())return 0;
    WfdLink *job=calloc(1,sizeof *job);if(!job)return 0;
    int fd=fcntl(w->owner_fd-1,F_DUPFD_CLOEXEC,3);
    if(fd<0){free(job);return 0;}
    job->owner_fd=fd+1;
    memcpy(job->control_id,w->control_id,sizeof job->control_id);strcpy(job->group.ctrl,w->group.ctrl);
    pthread_t thread;
    if(__atomic_exchange_n(&wfd_guard_busy,1,__ATOMIC_ACQ_REL)){close(fd);free(job);return 0;}
    if(pthread_create(&thread,NULL,wfd_guard_thread,job)){
        close(fd);free(job);__atomic_store_n(&wfd_guard_busy,0,__ATOMIC_RELEASE);return 0;
    }
    pthread_detach(thread);return 1;
}
#endif
