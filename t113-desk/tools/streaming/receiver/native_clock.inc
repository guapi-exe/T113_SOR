/* The Tina LCD publishes VSYNC0 in CLOCK_MONOTONIC nanoseconds. Drain only
 * already queued kernel events; never block the central input/display lock
 * on a new uevent. Use a free-running deadline when that path is absent. */
#include <linux/netlink.h>
#include <poll.h>
#include <sys/socket.h>
#include "native_pace.h"

static int panel_fd=-1, native60, tried_vsync;
static struct native_pace cadence;
static struct {
    uint64_t span, wait, edge_span;
    int64_t previous_edge, last_at_edge, history[4];
    unsigned scans, repeated, skipped, unknown;
    unsigned starts, first_edges, first_wait;
    unsigned gaps, over20, over25, over33, longest, pulses, timer, commits;
} timing;

static void stop_panel_clock(void){
    if(panel_fd>=0){
        unsigned long args[4]={0};
        ioctl(display,DISP_VSYNC_EVENT_EN,args);
        close(panel_fd);panel_fd=-1;
    }
    tried_vsync=0;
    timing.previous_edge=timing.last_at_edge=0;
    memset(timing.history,0,sizeof timing.history);
    cadence=(struct native_pace){0};
}
void video_native_60(int enabled){
    stop_panel_clock();
    native60=enabled&&width==2048;
    memset(&timing,0,sizeof timing);
}
static void start_panel_clock(void){
    if(tried_vsync||display<0)return;
    tried_vsync=1;
    int fd=socket(AF_NETLINK,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,NETLINK_KOBJECT_UEVENT);
    if(fd<0)return;
    struct sockaddr_nl addr={.nl_family=AF_NETLINK,.nl_groups=1};
    unsigned long args[4]={0,1,0,0};
    if(bind(fd,(struct sockaddr*)&addr,sizeof addr)||ioctl(display,DISP_VSYNC_EVENT_EN,args)){
        close(fd);return;
    }
    panel_fd=fd;
}
/* Count successful submit timestamps in each complete VSYNC interval.
 * This estimates reuse on the scan side without reading a DMA surface.
 * Do not infer a dropped picture if a kernel event is missing. */
static void account_refresh(int64_t edge){
    if(edge<=timing.previous_edge||!timing.commits)return;
    int64_t last=0;
    for(unsigned i=0;i<4;i++)if(timing.history[i]<=edge&&timing.history[i]>last)last=timing.history[i];
    int64_t d=edge-timing.previous_edge;
    if(timing.previous_edge){
        if(d<14000||d>19500||!last||!timing.last_at_edge)timing.unknown++;
        else{
            timing.edge_span+=d;timing.scans++;
            if(last==timing.last_at_edge)timing.repeated++;
            for(unsigned i=0;i<4;i++)if(timing.history[i]>timing.last_at_edge&&timing.history[i]<last)timing.skipped++;
        }
    }
    timing.previous_edge=edge;timing.last_at_edge=last;
}
static int64_t newest_refresh(void){
    int64_t newest=0;
    if(panel_fd<0)return 0;
    for(int i=0;i<12;i++){
        struct sockaddr_nl sender={0};socklen_t length=sizeof sender;
        char data[2049];
        ssize_t n=recvfrom(panel_fd,data,sizeof(data)-1,MSG_DONTWAIT,(struct sockaddr*)&sender,&length);
        if(n<=0)break;
        if(length<sizeof sender||sender.nl_pid)continue;
        data[n]=0;
        for(char *f=data;f<data+n;f+=strlen(f)+1){
            if(strncmp(f,"VSYNC0=",7))continue;
            char *end;int64_t us=strtoull(f+7,&end,10)/1000;
            if(end>f+7&&!*end&&us>newest&&us<=clock_us()+1000){account_refresh(us);newest=us;}
        }
    }
    return newest;
}
/* A stopped desktop loses its VSYNC subscription. Prime the native clock
 * before handing over RGB, not after the first VI address has already gone
 * live. Only that transition pays a wait, bounded to one panel period. */
static void align_first_scan(void){
    if(!native60||shown||display<0)return;
    start_panel_clock();
    if(panel_fd<0)return;
    int64_t begin=clock_us(),limit=begin+NATIVE_STEP_US;
    while(clock_us()<limit){
        int64_t edge=newest_refresh(),now=clock_us();
        if(edge>=begin-300&&edge<=now&&native_edge(&cadence,edge,now)){
            int64_t due=edge+NATIVE_PHASE_US;
            timing.first_edges++;
            if(due>now)wait_release(due<limit?due:limit);
            break;
        }
        int64_t left=limit-now;
        if(left<1000)break;
        struct pollfd wait={.fd=panel_fd,.events=POLLIN};
        if(poll(&wait,1,(int)(left/1000))<=0||!(wait.revents&POLLIN))break;
    }
    timing.first_wait+=(unsigned)(clock_us()-begin);timing.starts++;
}
static void pace_native(void){
    int64_t edge=newest_refresh(), now=clock_us();
    if(native_edge(&cadence,edge,now))timing.pulses++;
    if(!cadence.edge||now-cadence.edge>=2*NATIVE_STEP_US)timing.timer++;
    int64_t due=native_deadline(&cadence,now);
    if(due>now){
        struct timespec ts={due/1000000,(due%1000000)*1000};
        int err;
        do err=clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&ts,NULL);while(err==EINTR);
        if(err)wait_release(due);
        timing.wait+=clock_us()-now;
    }
}
static void record_native(int64_t began){
    if(!native60)return;
    start_panel_clock();
    if(cadence.last){
        int64_t d=began-cadence.last;
        timing.span+=d;timing.gaps++;
        timing.over20+=d>20000;timing.over25+=d>25000;timing.over33+=d>33333;
        if(d>timing.longest)timing.longest=d>UINT32_MAX?UINT32_MAX:(unsigned)d;
    }
    timing.history[timing.commits%4]=clock_us();
    timing.commits++;
    native_committed(&cadence,began);
}
void video_cadence(char *out,size_t n){
    snprintf(out,n,"native60=%d commits=%u gaps=%u span_us=%llu gt20=%u gt25=%u gt33=%u peak_us=%u vsync_samples=%u timer=%u period_us=%d wait_us=%llu",
        native60,timing.commits,timing.gaps,(unsigned long long)timing.span,timing.over20,timing.over25,
        timing.over33,timing.longest,timing.pulses,timing.timer,cadence.period,(unsigned long long)timing.wait);
    size_t used=strlen(out);
    snprintf(out+used,n-used," vsync_n=%u vsync_us=%llu repeat_est=%u missed_est=%u unknown=%u starts=%u first_edges=%u first_wait_us=%u",
        timing.scans,(unsigned long long)timing.edge_span,timing.repeated,timing.skipped,timing.unknown,timing.starts,timing.first_edges,timing.first_wait);
}
