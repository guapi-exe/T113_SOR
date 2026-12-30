/* Independent host regression. Compile with -Idevice/include. Uses the real
 * link state machine, control parser and DHCP logic, and no live interfaces. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#define DSC_DIRECT_TEST 1
#include "wfd_link.h"
#include "direct_dhcp.h"
#define CHECK(x) do{if(!(x)){fprintf(stderr,"WFD link check failed at line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
#define PEER "02:00:00:00:aa:01"
#define OTHER "02:00:00:00:aa:02"
#define CLIENT "02:00:00:00:bb:03"
#define IFACE "p2p-wlan0-7"
#define NAME "DSC-Test"
#define PBC "<3>P2P-PROV-DISC-PBC-REQ " PEER " p2p_dev_addr=" PEER " pri_dev_type=10-0050F204-5 name='Phone' config_methods=0x80 dev_capab=0x25 group_capab=0x0"
#define GO_REQ "<3>P2P-GO-NEG-REQUEST " PEER " dev_passwd_id=4 go_intent=0"
#define GO_BASE "<3>P2P-GO-NEG-SUCCESS role=GO freq=2412 ht40=0 peer_dev=" PEER " peer_iface=" CLIENT
#define SUCCESS GO_BASE " wps_method=PBC"
#define START "<3>P2P-GROUP-STARTED " IFACE " GO ssid=\"DIRECT-XX\" freq=2412 go_dev_addr=02:00:00:00:aa:09"
#define REMOVE "<3>P2P-GROUP-REMOVED " IFACE " GO reason=IDLE"
static const uint8_t peer_mac[6]={2,0,0,0,0xaa,1}, client_mac[6]={2,0,0,0,0xbb,3};
static const uint8_t guest_mac[6]={2,0,0,0,0xbb,4};
static struct {
    int enabled,conflict,existing,fail_bind,no_extended,listen_only,connect_failure;
    int idle_calls,idle_failures,guard,busy,renewed;
    int requested,removed,cancelled,attached,released,leased,serving,ext_on,ext_off,stopped;
    int index,live,ctrl,read_error,read_settings,restored,clear_failures,lose_used_ack;
    int remove_failures,delayed_remove,no_status,swap_index,status_reads;
    int read_failures,timeout,unsupported,status_settings,written,main_go,locked,previous_alive;
    unsigned pid,generation;
    char name[96],type[96],methods[144],advertised[128],input_cap[32],r2_cap[32];
    unsigned char ticket[512];
    const char *event,*next_event,*on_cancel,*cap,*group_status;
} env;
static void reset(void){
    memset(&env,0,sizeof env);env.index=7;env.live=env.ctrl=1;
    env.pid=101;env.generation=1;
    strcpy(env.name,"Previous Name");strcpy(env.type,"1-0050F204-1");strcpy(env.methods,"display virtual_push_button");
    env.cap="00000600101c440019010006000000000000";
}
static uint64_t desk_millis(void){return 100;}
static int direct_index(const char *name){return !strcmp(name,IFACE)?env.index:3;}
static int direct_ctrl_exists(DeskDirect *p){(void)p;return env.ctrl;}
static int direct_conflict(void){return env.conflict;}
static int direct_live(DeskDirect *p){return env.live&&p->index==env.index;}
static int direct_event(DeskDirect *p,char *out,size_t size){
    CHECK(p->monitor);
    if(!env.event)return -1;
    int len=snprintf(out,size,"%s",env.event);env.event=env.next_event;env.next_event=NULL;
    CHECK(len>=0&&(size_t)len<size);return len;
}
static void direct_release(DeskDirect *p){
    if(p->monitor)env.released++;
    if(p->dhcp)env.leased--;
}
static int direct_listen(DeskDirect *p){
    CHECK(!strcmp(p->iface,IFACE)&&p->requested&&p->index==env.index&&env.requested);
    p->dhcp=3;env.leased++;
    return !env.fail_bind;
}
static void direct_serve(DeskDirect *p,uint64_t now){
    (void)now;CHECK(env.leased==1&&p->dhcp);env.serving++;
}
static void direct_qr(DeskDirect *p){(void)p;CHECK(0);}
static int direct_ctrl(DeskDirect *p,const char *name,const char *cmd,char *out,size_t cap){
    (void)p;
    CHECK(!strcmp(cmd,"STATUS"));
    if(!strcmp(name,"wlan0"))snprintf(out,cap,"%s",env.main_go==2?"mode=P2P client":env.main_go?"mode=P2P GO":"freq=2412\nwpa_state=COMPLETED");
    else{
        CHECK(!strcmp(name,IFACE));env.status_reads++;
        if(env.no_status)return 0;
        if(env.swap_index)env.index++;
        snprintf(out,cap,"%s",env.group_status?env.group_status:"mode=P2P GO\nssid=DIRECT-XX");
    }
    return 1;
}
static int direct_cmd(const char *path,const char *cmd,char *out,size_t cap,int *monitor){
    CHECK(path&&*path);const char *reply="OK";out[0]=0;
    if(!strcmp(cmd,"ATTACH")){CHECK(monitor);*monitor=2;env.attached++;}
    else if(!strcmp(cmd,"GET wifi_display"))reply=env.enabled?"1":"0";
    else if(!strcmp(cmd,"SET wifi_display 1"))env.enabled=1;
    else if(!strcmp(cmd,"SET wifi_display 0"))env.enabled=0;
    else if(!strcmp(cmd,"INTERFACES"))reply=env.existing?"wlan0\n" IFACE:"wlan0\np2p-dev-wlan0";
    else if(!strcmp(cmd,"STATUS")){
        if(!env.status_settings)reply="wpa_state=DISCONNECTED";
        else{
            int len=snprintf(out,cap,"device_name=%s\ndevice_type=%s\nconfig_methods=%s",env.name,env.type,env.methods);
            CHECK(len>=0&&(size_t)len<cap);return 1;
        }
    }else if(!strncmp(cmd,"GET ",4)){
        int key=!strcmp(cmd,"GET device_name")?1:!strcmp(cmd,"GET device_type")?2:4;
        if(env.timeout&key)return -1;
        if(!env.read_settings||(env.unsupported&key)){strcpy(out,"FAIL");return 0;}
        reply=key==1?env.name:key==2?env.type:env.methods;
        if(strlen(reply)+1>=cap)return 0;
    }else if(!strncmp(cmd,"SET device_name ",16)){
        env.written|=1;strcpy(env.name,cmd+16);if(!strcmp(env.name,"Previous Name"))env.restored|=1;
    }else if(!strncmp(cmd,"SET device_type ",16)){
        env.written|=2;strcpy(env.type,cmd+16);if(!strcmp(env.type,"1-0050F204-1"))env.restored|=2;
    }else if(!strncmp(cmd,"SET config_methods ",19)){
        env.written|=4;strcpy(env.methods,cmd+19);if(!strcmp(env.methods,"display virtual_push_button"))env.restored|=4;
    }
    else if(!strcmp(cmd,"WFD_SUBELEM_GET 11"))reply=env.r2_cap;
    else if(!strncmp(cmd,"WFD_SUBELEM_SET 11 ",19)){
        CHECK(strlen(cmd+19)<sizeof env.r2_cap);strcpy(env.r2_cap,cmd+19);
    }
    else if(!strcmp(cmd,"WFD_SUBELEM_GET 7"))reply=env.input_cap;
    else if(!strncmp(cmd,"WFD_SUBELEM_SET 7 ",18)){
        CHECK(strlen(cmd+18)<sizeof env.input_cap);strcpy(env.input_cap,cmd+18);
    }
    else if(!strcmp(cmd,"WFD_SUBELEM_GET 0")){
        if(env.read_failures){env.read_failures--;return -1;}
        if(env.read_error)return -1;
        reply=env.advertised;
    }else if(!strncmp(cmd,"WFD_SUBELEM_SET 0 ",18)){
        if(!cmd[18]&&env.clear_failures){env.clear_failures--;return 0;}
        CHECK(strlen(cmd+18)<sizeof env.advertised);strcpy(env.advertised,cmd+18);
        if(env.lose_used_ack&&!strcmp(cmd+18,"000600011c440019")){env.lose_used_ack=0;return -1;}
    }else if(!strcmp(cmd,"P2P_EXT_LISTEN 220 440")){
        if(env.no_extended)return 0;
        env.ext_on++;
    }else if(!strcmp(cmd,"P2P_EXT_LISTEN 160 1630")){
        env.idle_calls++;
        if(env.idle_failures){env.idle_failures--;return 0;}
    }else if(!strcmp(cmd,"P2P_EXT_LISTEN"))env.ext_off++;
    else if(!strcmp(cmd,"P2P_LISTEN 1"))env.listen_only++;
    else if(!strcmp(cmd,"P2P_STOP_FIND"))env.stopped++;
    else if(!strcmp(cmd,"P2P_PEER " PEER)){
        int n=snprintf(out,cap,PEER "\npri_dev_type=10-0050F204-5\ndevice_name=Phone\noper_freq=0\nwfd_subelems=%s\nlevel=-42",env.cap);
        CHECK(n>0&&(size_t)n<cap);return 1;
    }else if(!strcmp(cmd,"P2P_CONNECT " PEER " pbc go_intent=15")){
        env.requested++;if(env.connect_failure)return 0;
    }else if(!strcmp(cmd,"P2P_CANCEL")){env.cancelled++;if(env.on_cancel)env.event=env.on_cancel;}
    else if(!strcmp(cmd,"P2P_GROUP_REMOVE " IFACE)){
        CHECK(env.requested&&env.index==7);env.removed++;
        if(env.remove_failures){env.remove_failures--;env.existing=1;return -1;}
        if(env.delayed_remove)env.existing=1;
        else{env.existing=0;env.index=0;}
    }
    else if(!strncmp(cmd,"GET ",4)||!strncmp(cmd,"P2P_PEER ",9))return 0;
    else CHECK(!"unexpected wireless control command");
    CHECK(strlen(reply)<cap);strcpy(out,reply);return 1;
}
#include "../src/wifi_direct.inc"
typedef struct {uint64_t id;uint32_t phy;unsigned char mac[6];} WfdRadio;
static int wfd_aic_supported(void){return env.guard;}
static int wfd_guard_active(void){return env.busy;}
static int wfd_guard_after_close(WfdLink *w){
    CHECK(!*env.advertised&&env.locked&&w->owner_fd);env.renewed++;return 1;
}
#include "../src/wfd_link.inc"
/* Model process lifetime and socket replacement without touching the host
 * filesystem, OS processes, or any real wireless controller. */
static int wfd_identity(const char *path,uint64_t id[4]){
    CHECK(*path);id[0]=1;id[1]=2;id[2]=3;id[3]=env.generation;return 1;
}
static int wfd_lock(WfdLink *w,WfdOwner *old){
    if(env.locked)return 0;
    typedef char owner_fits_mock[(sizeof *old<=sizeof env.ticket)?1:-1];
    (void)sizeof(owner_fits_mock);
    memcpy(old,env.ticket,sizeof *old);w->owner_fd=env.locked=1;return 1;
}
static void wfd_record(WfdLink *w,const WfdOwner *record){
    CHECK(w->owner_fd&&env.locked);memset(env.ticket,0,sizeof env.ticket);
    if(record)memcpy(env.ticket,record,sizeof *record);
}
static void wfd_unlock(WfdLink *w){if(w->owner_fd)env.locked=0;}
static unsigned wfd_pid(void){return env.pid;}
static int wfd_gone(unsigned pid){return pid>1&&pid!=env.pid&&!env.previous_alive;}
static void crash(WfdLink *w){
    CHECK(env.locked&&w->group.monitor);
    env.pid++;env.locked=0;env.released++;memset(w,0,sizeof *w);
}
static void event(WfdLink *w,const char *text,uint64_t now){
    env.event=text;wfd_link_poll(w,NAME,now);CHECK(!env.event);
}
static void listen_start(WfdLink *w){
    wfd_link_poll(w,NAME,100);
    CHECK(w->phase==WFD_LISTEN&&!wfd_busy(w)&&env.enabled&&w->group.monitor);
    CHECK(!strcmp(env.advertised,"000600111c440019")&&!env.requested&&!env.leased);
}
static void ask(WfdLink *w,const char *request){
    listen_start(w);event(w,request,200);
    CHECK(w->phase==WFD_ASK&&wfd_busy(w)&&!strcmp(w->peer,PEER)&&w->port==7236);
    CHECK(!env.requested&&!env.leased);
    event(w,"<3>P2P-GO-NEG-REQUEST " OTHER " dev_passwd_id=4 go_intent=0",210);
    CHECK(!strcmp(w->peer,PEER)&&w->phase==WFD_ASK);
}
static void approve(WfdLink *w){
    ask(w,PBC);wfd_link_answer(w,1,220);
    CHECK(w->phase==WFD_CONNECT&&w->approved&&env.requested==1&&!env.leased);
    event(w,START,230);CHECK(w->phase==WFD_CONNECT&&!env.leased);
    event(w,SUCCESS,240);CHECK(w->matched&&!memcmp(w->client,client_mac,6));
}
static void group_start(WfdLink *w){
    approve(w);event(w,START,250);
    CHECK(w->phase==WFD_IP&&env.leased==1&&env.serving>0);
    CHECK(!strcmp(env.advertised,"000600011c440019"));
}
static void dhcp(WfdLink *w,const uint8_t *mac,int type,int slot,uint64_t now){
    unsigned char packet[256]={1,1,6},reply[300];
    static const uint8_t options[]={99,130,83,99,53,1,1,255};
    memcpy(packet+28,mac,6);memcpy(packet+236,options,sizeof options);packet[242]=(uint8_t)type;
    if(type!=1){memcpy(packet+12,direct_ip,3);packet[15]=(uint8_t)(DIRECT_FIRST+slot);}
    int bytes=direct_reply(w->group.leases,now,packet,244,reply);
    if(type==7)CHECK(!bytes);
    else CHECK(bytes==300&&reply[19]==DIRECT_FIRST+slot&&reply[242]==(type==1?2:5));
    wfd_link_poll(w,NAME,now);
}
static void connect_phone(WfdLink *w){
    group_start(w);
    /* A peer P2P device address, its negotiated interface and an unrelated
     * holder of another lease must never be treated as interchangeable. */
    dhcp(w,guest_mac,1,0,260);dhcp(w,guest_mac,3,0,270);
    dhcp(w,peer_mac,1,1,280);dhcp(w,peer_mac,3,1,290);
    dhcp(w,client_mac,1,2,300);CHECK(w->phase==WFD_IP&&!*w->ip);
    dhcp(w,client_mac,3,2,310);CHECK(w->phase==WFD_STREAM&&!strcmp(w->ip,"192.168.49.12"));
}
static void released(WfdLink *w){
    CHECK(!wfd_busy(w)&&!env.leased&&!w->group.monitor&&!env.enabled&&!*env.advertised);
    CHECK(!*w->peer&&!*w->ip&&!w->approved&&env.released==env.attached&&env.ext_off==env.ext_on);
}
static void authorization(void){
    WfdLink w={0};reset();ask(&w,GO_REQ);wfd_link_answer(&w,0,260);released(&w);
    CHECK(!env.requested&&!env.removed&&!env.cancelled);
    wfd_link_poll(&w,NAME,w.expires);CHECK(w.phase==WFD_LISTEN);
    wfd_link_stop(&w);released(&w);
    reset();ask(&w,PBC);wfd_link_poll(&w,NAME,w.expires);released(&w);CHECK(!env.requested);
    wfd_link_stop(&w);reset();ask(&w,GO_REQ);wfd_link_answer(&w,1,w.expires);released(&w);CHECK(!env.requested);
    wfd_link_stop(&w);reset();ask(&w,PBC);env.conflict=1;wfd_link_answer(&w,1,230);released(&w);CHECK(!env.requested);
    wfd_link_stop(&w);reset();ask(&w,PBC);env.connect_failure=1;wfd_link_answer(&w,1,230);released(&w);CHECK(!env.removed);
}
static void interrupted(void){
    WfdLink w={0};reset();approve(&w);wfd_link_poll(&w,NAME,w.expires);released(&w);
    CHECK(env.cancelled==1&&!env.removed);
    wfd_link_stop(&w);reset();ask(&w,PBC);wfd_link_answer(&w,1,220);
    event(&w,"<3>P2P-GO-NEG-SUCCESS role=GO freq=2412 ht40=0 peer_dev=" OTHER " peer_iface=" CLIENT " wps_method=PBC",230);
    released(&w);CHECK(!env.removed&&!env.serving);
    wfd_link_stop(&w);reset();approve(&w);env.fail_bind=1;event(&w,START,250);
    released(&w);CHECK(env.removed==1);
    wfd_link_stop(&w);reset();group_start(&w);wfd_link_poll(&w,NAME,w.expires);released(&w);
    CHECK(env.removed==1&&!env.cancelled);
    wfd_link_stop(&w);reset();connect_phone(&w);wfd_link_stop(&w);released(&w);
    CHECK(env.removed==1&&!env.cancelled);wfd_link_stop(&w);CHECK(env.removed==1);
    reset();connect_phone(&w);env.index++;wfd_link_poll(&w,NAME,w.check_at);released(&w);CHECK(!env.removed);
    wfd_link_stop(&w);reset();connect_phone(&w);env.ctrl=0;wfd_link_poll(&w,NAME,w.check_at);released(&w);
    wfd_link_stop(&w);reset();connect_phone(&w);
    event(&w,"<3>P2P-GROUP-REMOVED p2p-wlan0-71 GO reason=IDLE",380);CHECK(w.phase==WFD_STREAM);
    event(&w,REMOVE,390);released(&w);CHECK(!env.removed&&!env.cancelled);
    wfd_link_stop(&w);reset();connect_phone(&w);
    dhcp(&w,guest_mac,7,0,340);CHECK(w.phase==WFD_STREAM);
    dhcp(&w,client_mac,7,2,350);released(&w);CHECK(env.removed==1);
    wfd_link_stop(&w);reset();connect_phone(&w);
    w.group.leases[2].until=410;wfd_link_poll(&w,NAME,410);released(&w);CHECK(env.removed==1);
    wfd_link_stop(&w);reset();connect_phone(&w);
    memcpy(w.group.leases[2].mac,guest_mac,sizeof guest_mac);
    wfd_link_poll(&w,NAME,420);released(&w);CHECK(env.removed==1);
}
static void discovery(void){
    WfdLink w={0};reset();env.no_extended=1;listen_start(&w);CHECK(env.listen_only==1);
    wfd_link_poll(&w,NAME,w.listen_at);CHECK(env.listen_only==2);
    event(&w,"<3>P2P-GO-NEG-REQUEST " PEER " dev_passwd_id=1 go_intent=0",1800);
    event(&w,"<3>P2P-GO-NEG-REQUEST " PEER " dev_passwd_id=40 go_intent=0",1800);
    event(&w,"<3>P2P-GO-NEG-REQUEST " PEER " dev_passwd_id=41 go_intent=0",1800);
    event(&w,"<3>P2P-PROV-DISC-ENTER-PIN " PEER,1800);
    event(&w,"<3>P2P-PROV-DISC-SHOW-PIN " PEER,1800);
    event(&w,"<3>P2P-PROV-DISC-PBC-REQ 01:00:00:00:aa:01",1801);
    CHECK(w.phase==WFD_LISTEN);
    const char *invalid[]={"","00000600111c440019","00000600121c440019","000006001000500019","0000060010","00000600101c44001g"};
    for(unsigned i=0;i<sizeof invalid/sizeof *invalid;i++){
        env.cap=invalid[i];event(&w,PBC,1820+i);CHECK(w.phase==WFD_LISTEN);
    }
    env.cap="01000600000000000000000600131c450019";
    event(&w,GO_REQ,1900);CHECK(w.phase==WFD_ASK&&w.port==7237);wfd_link_stop(&w);released(&w);
    reset();env.existing=1;wfd_link_poll(&w,NAME,100);released(&w);CHECK(!env.removed&&!env.requested);
    wfd_link_stop(&w);reset();env.read_error=1;wfd_link_poll(&w,NAME,100);released(&w);CHECK(!env.removed&&!env.requested);
    wfd_link_stop(&w);reset();env.enabled=1;strcpy(env.advertised,"000600111c440032");
    wfd_link_poll(&w,NAME,100);CHECK(w.phase==WFD_RETRY&&env.enabled&&!strcmp(env.advertised,"000600111c440032"));
    wfd_link_stop(&w);reset();env.enabled=1;listen_start(&w);wfd_link_stop(&w);
    CHECK(env.enabled&&!*env.advertised&&env.attached==env.released);
    reset();env.enabled=1;listen_start(&w);strcpy(env.advertised,"000600111c45001a");
    wfd_link_poll(&w,NAME,w.check_at);
    CHECK(w.phase==WFD_RETRY&&env.enabled&&!strcmp(env.advertised,"000600111c45001a"));
    CHECK(!env.removed&&!env.requested&&env.attached==env.released);
    wfd_link_stop(&w);reset();env.read_settings=1;listen_start(&w);
    CHECK(!env.restored);wfd_link_stop(&w);released(&w);CHECK(env.restored==7);
}
static void delayed_group(void){
    WfdLink w={0};reset();approve(&w);
    wfd_link_poll(&w,NAME,1600);
    CHECK(w.phase==WFD_CONNECT&&w.matched&&!env.leased&&!env.cancelled);
    event(&w,"<3>P2P-GROUP-STARTED wlan0 GO",1900);
    event(&w,"<3>P2P-GROUP-STARTED p2p-wlan0-2 client",2000);
    CHECK(w.phase==WFD_CONNECT&&!env.leased);
    event(&w,START,2240);CHECK(w.phase==WFD_IP&&env.leased==1);
    dhcp(&w,client_mac,1,0,2400);dhcp(&w,client_mac,3,0,2450);
    CHECK(w.phase==WFD_STREAM&&env.requested==1);
    wfd_link_stop(&w);released(&w);CHECK(env.removed==1);
}
static void negotiated_methods(void){
    /* Some supplicants omit the method; others spell it differently. A
     * present field must be the complete PBC token, never a PIN fallback. */
    static const struct {const char *text;int accepted;} variants[]={
        {GO_BASE,1},{SUCCESS,1},{GO_BASE " wps_method=pbc",1},
        {GO_BASE " wps_method=PbC persistent=0",1},
        {GO_BASE " wps_method=DISPLAY",0},{GO_BASE " wps_method=Keypad",0},
        {GO_BASE " wps_method=PBC-PIN",0},{GO_BASE " wps_method=PB",0},{GO_BASE " wps_method=",0}
    };
    for(unsigned i=0;i<sizeof variants/sizeof *variants;i++){
        WfdLink w={0};reset();ask(&w,GO_REQ);wfd_link_answer(&w,1,220);
        event(&w,variants[i].text,230);
        if(variants[i].accepted)CHECK(w.phase==WFD_CONNECT&&w.matched);
        else CHECK(w.phase==WFD_RETRY&&!w.matched);
        wfd_link_stop(&w);released(&w);CHECK(!env.removed&&!env.serving);
    }
}
static void phone_stop_cycles(void){
    WfdLink w={0};reset();env.read_settings=1;listen_start(&w);
    for(unsigned pass=0;pass<128;pass++){
        uint64_t t=1000+pass*5000;
        env.index=7;env.lose_used_ack=pass%2;
        event(&w,PBC,t);CHECK(w.phase==WFD_ASK&&env.requested==pass);
        wfd_link_answer(&w,1,t+40);event(&w,SUCCESS,t+70);event(&w,START,t+120);
        dhcp(&w,client_mac,1,0,t+150);dhcp(&w,client_mac,3,0,t+160);
        CHECK(w.phase==WFD_STREAM&&env.requested==pass+1);
        if(pass%4<2)env.read_failures=2;
        if(pass%8>=4)env.clear_failures=2;
        /* Either the RTSP socket or the P2P group can close first. */
        if(pass%3==0)event(&w,REMOVE,t+200);
        else if(pass%3==1)dhcp(&w,client_mac,7,0,t+200);
        else wfd_link_resume(&w,t+200);
        CHECK(w.phase==WFD_RETRY&&!w.problem&&!env.locked&&!env.leased&&!w.group.monitor);
        CHECK(env.attached==env.released&&!w.approved&&!*w.ip&&!*w.peer);
        wfd_link_poll(&w,NAME,t+439);CHECK(!env.locked);
        for(unsigned n=0;n<4&&w.phase==WFD_RETRY;n++)wfd_link_poll(&w,NAME,w.expires);
        CHECK(w.phase==WFD_LISTEN&&!w.problem&&!w.retry_stage&&!w.resume_step);
        CHECK(!strcmp(env.advertised,WFD_FREE)&&!w.approved&&env.requested==pass+1);
    }
    wfd_link_stop(&w);released(&w);CHECK(env.restored==7);
}
static void resume_boundaries(void){
    WfdLink w={0};reset();connect_phone(&w);env.delayed_remove=1;
    wfd_link_resume(&w,1000);CHECK(w.expires==1240&&env.existing&&!w.problem);
    /* A slow removal must not keep the screen in an error loop. */
    wfd_link_poll(&w,NAME,1240);
    CHECK(w.phase==WFD_RETRY&&!w.problem&&w.resume_step&&!strcmp(w.retry_stage,"group"));
    env.existing=0;env.index=0;wfd_link_poll(&w,NAME,w.expires);
    CHECK(w.phase==WFD_LISTEN&&!w.problem&&!w.retry_stage&&!w.resume_step);
    wfd_link_stop(&w);released(&w);
    reset();connect_phone(&w);wfd_link_resume(&w,700);env.read_error=1;
    for(int i=0;i<4;i++){
        wfd_link_poll(&w,NAME,w.expires);
        CHECK(w.phase==WFD_RETRY&&!env.locked&&env.attached==env.released);
        CHECK((w.problem!=NULL)==(i==3)&&!strcmp(w.retry_stage,"read-slot"));
    }
    CHECK(!w.resume_step);env.read_error=0;wfd_link_poll(&w,NAME,w.expires);
    CHECK(w.phase==WFD_LISTEN&&!w.problem&&!w.retry_stage);wfd_link_stop(&w);released(&w);
    /* A timeout is not permission to take a different interface's busy slot. */
    reset();env.lose_used_ack=1;connect_phone(&w);env.generation++;
    wfd_link_resume(&w,400);env.written=0;wfd_link_poll(&w,NAME,w.expires);
    CHECK(w.phase==WFD_RETRY&&!strcmp(w.retry_stage,"occupied")&&!strcmp(env.advertised,WFD_USED));
    CHECK(!env.written&&!env.removed&&!env.locked);wfd_link_stop(&w);
}
static void phone_stop_lost_ack(void){
    /* The control service committed the busy flag but its ACK was lost.
     * A real source can hang up immediately, before the next periodic poll. */
    WfdLink w={0};reset();env.lose_used_ack=1;connect_phone(&w);
    wfd_link_stop(&w);CHECK(!env.leased&&env.removed==1&&!env.locked);
    wfd_link_poll(&w,NAME,5200);
    CHECK(w.phase==WFD_LISTEN&&!strcmp(env.advertised,WFD_FREE));
    event(&w,PBC,5300);CHECK(w.phase==WFD_ASK&&env.requested==1);
    wfd_link_stop(&w);released(&w);
}
static void interrupted_cleanup(void){
    WfdLink w={0};reset();connect_phone(&w);env.clear_failures=1;
    wfd_link_stop(&w);released(&w);
    reset();connect_phone(&w);env.clear_failures=2;
    wfd_link_stop(&w);CHECK(!strcmp(env.advertised,WFD_USED));
    wfd_link_poll(&w,NAME,5100);
    CHECK(w.phase==WFD_LISTEN&&!strcmp(env.advertised,WFD_FREE)&&env.requested==1&&!env.leased);
    wfd_link_stop(&w);released(&w);
    reset();env.enabled=1;strcpy(env.advertised,WFD_USED);
    wfd_link_poll(&w,NAME,100);CHECK(w.phase==WFD_RETRY&&!strcmp(env.advertised,WFD_USED));
}
static void closing_races(void){
    WfdLink w={0};reset();approve(&w);env.on_cancel=START;
    wfd_link_stop(&w);released(&w);
    CHECK(env.cancelled==1&&env.removed==1&&!env.serving&&!env.event);
    reset();ask(&w,PBC);wfd_link_answer(&w,1,220);env.event=SUCCESS;env.next_event=START;
    wfd_link_stop(&w);released(&w);
    CHECK(!env.cancelled&&env.removed==1&&!env.serving&&!env.event);
    reset();approve(&w);env.event=START;env.next_event=REMOVE;
    wfd_link_stop(&w);released(&w);CHECK(!env.cancelled&&!env.removed&&!env.serving);
    reset();ask(&w,PBC);wfd_link_answer(&w,1,220);env.event=START;
    wfd_link_stop(&w);released(&w);CHECK(!env.removed&&!env.serving);
    reset();approve(&w);env.on_cancel=START " [PERSISTENT]";
    wfd_link_stop(&w);released(&w);CHECK(!env.removed&&!env.serving);
    reset();approve(&w);env.event=START;env.group_status="mode=P2P GO\nssid=DIRECT-someone-else";
    wfd_link_stop(&w);released(&w);CHECK(!env.removed&&env.status_reads==1&&!env.serving);
    reset();ask(&w,PBC);env.connect_failure=1;wfd_link_answer(&w,1,220);
    released(&w);CHECK(!env.cancelled&&!env.removed);
}
static void pending_group_cleanup(void){
    WfdLink w={0};reset();connect_phone(&w);env.remove_failures=1;
    wfd_link_stop(&w);released(&w);CHECK(env.removed==2&&env.status_reads==1&&!env.existing);
    reset();connect_phone(&w);env.remove_failures=2;env.clear_failures=2;
    wfd_link_stop(&w);CHECK(env.removed==2&&env.existing&&!strcmp(env.advertised,WFD_USED));
    wfd_link_poll(&w,NAME,5100);
    CHECK(w.phase==WFD_LISTEN&&env.removed==3&&!env.existing&&!strcmp(env.advertised,WFD_FREE));
    wfd_link_stop(&w);released(&w);
    /* An accepted remove may finish late. Never repeat it on a different
     * ifindex, another SSID, a client, or an interface replaced during STATUS. */
    for(int i=0;i<6;i++){
        reset();connect_phone(&w);env.delayed_remove=1;
        wfd_link_stop(&w);released(&w);CHECK(env.removed==1&&env.existing);
        if(i==0)env.index++;
        if(i==1)env.group_status="mode=P2P GO\nssid=DIRECT-XX-other";
        if(i==2)env.group_status="mode=P2P client\nssid=DIRECT-XX";
        if(i==3)env.swap_index=1;
        if(i==4)env.group_status="mode=P2P GO";
        if(i==5)env.generation++; /* same group name/index, new supplicant */
        wfd_link_poll(&w,NAME,5100);CHECK(w.phase==WFD_RETRY&&env.removed==1&&env.existing);
        wfd_link_stop(&w);released(&w);
    }
    reset();connect_phone(&w);env.remove_failures=8;env.no_status=1;
    wfd_link_stop(&w);released(&w);CHECK(env.removed==1&&env.existing);
    for(int i=0;i<5;i++)wfd_link_poll(&w,NAME,5100+5000*i);
    CHECK(w.phase==WFD_RETRY&&env.removed==1&&env.status_reads==3);
    wfd_link_stop(&w);released(&w);
}
static void settings_restore(void){
    WfdLink w={0};
    /* Full-width names are valid. Never silently restore a truncated value. */
    const char *full="0123456789abcdef0123456789abcdef";
    reset();env.read_settings=1;strcpy(env.name,full);listen_start(&w);
    CHECK(!strcmp(env.name,NAME)&&!strcmp(w.settings.old_name,full));
    wfd_link_stop(&w);released(&w);CHECK(!strcmp(env.name,full)&&env.restored==6);
    reset();env.read_settings=1;strcpy(env.name,"0123456789abcdef0123456789abcdefX");
    listen_start(&w);wfd_link_stop(&w);released(&w);CHECK(env.written==6&&env.restored==6);
    for(int mask=1;mask<=7;mask++){
        reset();env.read_settings=1;env.timeout=mask;
        listen_start(&w);wfd_link_stop(&w);released(&w);
        CHECK(env.written==(7^mask)&&env.restored==(7^mask));
    }
    reset();env.read_settings=1;env.unsupported=2;listen_start(&w);
    wfd_link_stop(&w);released(&w);CHECK(env.written==5&&env.restored==5);
    reset();listen_start(&w);CHECK(env.written==7&&!strcmp(env.name,NAME));
    wfd_link_stop(&w);released(&w);CHECK(!env.restored);
    reset();env.status_settings=1;listen_start(&w);wfd_link_stop(&w);released(&w);
    CHECK(env.written==7&&env.restored==7);
}
static void restart_owned(void){
    for(int mode=0;mode<4;mode++){
        WfdLink w={0};reset();env.read_settings=mode==1;env.status_settings=mode==2;env.no_extended=mode==3;
        listen_start(&w);crash(&w);listen_start(&w);
        CHECK(!env.requested&&!env.removed&&!env.ext_off&&!env.stopped);
        CHECK(env.ext_on==(mode!=3)&&env.listen_only==(mode==3?2:0));
        wfd_link_stop(&w);released(&w);
        CHECK(!env.locked&&!env.ticket[0]);CHECK(env.restored==(mode==1||mode==2?7:0));
    }
    WfdLink w={0},other={0};reset();env.enabled=env.read_settings=1;listen_start(&w);
    wfd_link_poll(&other,NAME,123);CHECK(other.phase==WFD_RETRY&&env.locked&&!env.ext_off&&env.enabled);
    wfd_link_stop(&other);crash(&w);listen_start(&w);wfd_link_stop(&w);
    CHECK(env.enabled&&!*env.advertised&&env.restored==7&&env.ext_off==1&&!env.locked);
}
static void restart_refused(void){
    for(int scenario=0;scenario<12;scenario++){
        WfdLink w={0};reset();env.read_settings=1;listen_start(&w);
        if(scenario==10){event(&w,PBC,200);wfd_link_answer(&w,1,220);CHECK(!env.ticket[0]);}
        crash(&w);env.written=0;
        if(scenario==0)env.previous_alive=1;
        if(scenario==1)env.generation++;
        if(scenario==2)memset(env.ticket,0,sizeof env.ticket);
        if(scenario==3)strcpy(env.advertised,"000600111c440032");
        if(scenario==4)strcpy(env.advertised,WFD_USED);
        if(scenario==5)env.existing=1;
        if(scenario==6)strcpy(env.name,"Other app");
        if(scenario==7)env.timeout=1;
        if(scenario==8)env.pid--;
        if(scenario==9)env.ticket[0]=99;
        const char *name=scenario==11?"DSC-Other":NAME;
        char expected[128];strcpy(expected,env.advertised);int prior=env.ext_off;
        for(int i=0;i<3;i++)wfd_link_poll(&w,name,100+4500*i);
        CHECK(w.phase==WFD_RETRY&&env.enabled&&!strcmp(expected,env.advertised));
        CHECK(!env.removed&&!env.cancelled&&!env.written&&env.ext_off==prior&&!env.locked);
        wfd_link_stop(&w);
    }
    WfdLink w={0};reset();env.read_settings=1;listen_start(&w);
    strcpy(env.advertised,"000600111c45001a");env.written=0;
    wfd_link_poll(&w,NAME,w.check_at);
    CHECK(env.enabled&&!strcmp(env.advertised,"000600111c45001a")&&!env.ext_off&&!env.stopped);
    CHECK(!env.written&&!env.locked&&!env.ticket[0]);
}
static void station_group(void){
    for(int consent=0;consent<3;consent++){
        WfdLink w={0};reset();if(consent)approve(&w);
        env.main_go=consent==2?2:1;
        if(consent)event(&w,"<3>P2P-GROUP-STARTED wlan0 GO",1900);
        else wfd_link_poll(&w,NAME,100);
        CHECK(w.phase==WFD_RETRY&&w.problem&&w.expires==UINT64_MAX&&!env.leased);
        int count=env.attached;wfd_link_poll(&w,NAME,90000);
        CHECK(env.attached==count&&!env.removed&&!env.cancelled&&!env.serving);
        wfd_link_stop(&w);released(&w);env.main_go=env.requested=0;
        listen_start(&w);wfd_link_stop(&w);released(&w);
    }
}
static void ownership_changes(void){
    WfdLink w={0};reset();env.read_settings=1;listen_start(&w);
    strcpy(env.name,"Manual edit");wfd_link_stop(&w);released(&w);
    CHECK(!strcmp(env.name,"Manual edit")&&env.restored==6);
    reset();env.read_settings=1;listen_start(&w);env.read_failures=1;
    wfd_link_stop(&w);released(&w);CHECK(env.restored==7);
    reset();env.read_settings=1;listen_start(&w);env.read_failures=2;
    wfd_link_stop(&w);CHECK(!env.restored&&!env.ext_off&&!strcmp(env.advertised,WFD_FREE));
    listen_start(&w);wfd_link_stop(&w);released(&w);CHECK(env.restored==7);
    reset();ask(&w,PBC);env.generation++;env.written=0;
    wfd_link_answer(&w,1,300);CHECK(!env.requested&&!env.written&&!env.ext_off&&!env.cancelled);
    CHECK(!strcmp(env.advertised,WFD_FREE));wfd_link_stop(&w);
    reset();approve(&w);event(&w,"<3>P2P-GROUP-STARTED wlan0 GO",600);
    CHECK(w.phase==WFD_CONNECT);wfd_link_poll(&w,NAME,w.expires);
    CHECK(w.phase==WFD_RETRY&&w.expires==UINT64_MAX&&!env.cancelled&&!env.removed&&!env.serving);
    wfd_link_stop(&w);released(&w);
}
static void aic_idle(void){
    WfdLink w={0};WfdRadio r={0};
    const char *ok="ifname=p2p-dev-wlan0\nwdev_id=2\nphyname=phy0\nscan_state=NO_SCAN";
    const char *mac="p2p_device_address=" PEER;
    CHECK(wfd_driver_idle(ok)&&wfd_radio_id(ok,mac,&r)&&r.id==2&&!r.phy&&!memcmp(r.mac,peer_mac,6));
    CHECK(!wfd_driver_idle("scan_state=NO_SCAN\npending_remain_on_chan=1"));
    CHECK(!wfd_driver_idle("scan_state=SCAN_REQUESTED"));
    CHECK(!wfd_radio_id("ifname=wlan0\nwdev_id=2\nphyname=phy0",mac,&r));
    CHECK(!wfd_radio_id("ifname=p2p-dev-wlan0\nwdev_id=2\nphyname=phy1",mac,&r));
    CHECK(!wfd_radio_id("ifname=p2p-dev-wlan0\nwdev_id=-1\nphyname=phy0",mac,&r));
    CHECK(!wfd_radio_id(ok,"address=" PEER,&r));
    reset();env.guard=1;listen_start(&w);wfd_link_poll(&w,NAME,90099);
    CHECK(!env.renewed&&w.phase==WFD_LISTEN);
    wfd_link_poll(&w,NAME,90100);CHECK(env.renewed==1&&w.phase==WFD_RETRY);released(&w);
    env.busy=1;wfd_link_poll(&w,NAME,90400);CHECK(!env.enabled&&env.attached==1);
    env.busy=0;wfd_link_poll(&w,NAME,90500);CHECK(w.phase==WFD_LISTEN&&env.attached==2);
    wfd_link_stop(&w);CHECK(env.renewed==2);released(&w);
    reset();env.guard=1;listen_start(&w);event(&w,PBC,90100);
    CHECK(!env.renewed&&w.phase==WFD_ASK);wfd_link_answer(&w,1,90200);
    wfd_link_poll(&w,NAME,90210);CHECK(!env.renewed&&w.phase==WFD_CONNECT);
    wfd_link_stop(&w);released(&w);
    reset();env.guard=1;connect_phone(&w);wfd_link_poll(&w,NAME,270100);
    CHECK(!env.renewed&&w.phase==WFD_STREAM);wfd_link_stop(&w);released(&w);
    reset();env.guard=1;listen_start(&w);env.generation++;wfd_link_poll(&w,NAME,90100);
    CHECK(!env.renewed&&!env.ext_off);wfd_link_stop(&w);
    reset();env.guard=1;listen_start(&w);strcpy(env.advertised,"000600111c440032");
    wfd_link_poll(&w,NAME,90100);CHECK(!env.renewed&&!env.ext_off);wfd_link_stop(&w);
}
static void long_wait(void){
    WfdLink w={0};reset();listen_start(&w);
    wfd_link_poll(&w,NAME,30099);CHECK(!env.idle_calls);
    wfd_link_poll(&w,NAME,30100);CHECK(env.idle_calls==1&&!env.ext_off);
    wfd_link_poll(&w,NAME,400000);CHECK(env.idle_calls==1&&w.phase==WFD_LISTEN);
    event(&w,PBC,400001);CHECK(w.phase==WFD_ASK&&!env.requested);
    wfd_link_answer(&w,1,400010);CHECK(w.phase==WFD_CONNECT&&env.requested==1);
    wfd_link_stop(&w);released(&w);
    reset();env.idle_failures=1;listen_start(&w);wfd_link_poll(&w,NAME,30100);
    wfd_link_poll(&w,NAME,45099);CHECK(env.idle_calls==1&&!env.ext_off);
    wfd_link_poll(&w,NAME,45100);CHECK(env.idle_calls==2&&w.phase==WFD_LISTEN);
    wfd_link_stop(&w);released(&w);
    for(int i=0;i<2;i++){
        reset();env.no_extended=i;listen_start(&w);event(&w,PBC,30100);
        CHECK(!env.idle_calls&&env.listen_only==i&&w.phase==WFD_ASK);
        wfd_link_answer(&w,0,30120);released(&w);wfd_link_stop(&w);
        reset();env.no_extended=i;listen_start(&w);env.generation++;
        wfd_link_poll(&w,NAME,30100);CHECK(!env.idle_calls&&env.listen_only==i&&!env.ext_off);
        CHECK(w.phase==WFD_RETRY);wfd_link_stop(&w);
    }
    reset();env.no_extended=1;listen_start(&w);wfd_link_poll(&w,NAME,30100);
    wfd_link_poll(&w,NAME,35099);CHECK(env.listen_only==2);
    wfd_link_poll(&w,NAME,35100);CHECK(env.listen_only==3);
    wfd_link_stop(&w);released(&w);
}
static void input_advertisement(void){
    WfdLink w={0};reset();listen_start(&w);CHECK(!strcmp(env.input_cap,"00020001"));
    CHECK(!strcmp(env.r2_cap,"00020001"));
    wfd_link_stop(&w);CHECK(!*env.input_cap&&!*env.r2_cap);
    reset();strcpy(env.r2_cap,"00020003");listen_start(&w);wfd_link_stop(&w);
    CHECK(!strcmp(env.r2_cap,"00020003"));
    reset();strcpy(env.input_cap,"00020008");listen_start(&w);
    CHECK(!strcmp(env.input_cap,"00020008"));wfd_link_stop(&w);CHECK(!strcmp(env.input_cap,"00020008"));
    reset();listen_start(&w);strcpy(env.input_cap,"00020010");
    wfd_link_stop(&w);CHECK(!strcmp(env.input_cap,"00020010"));
}
int main(void){
    input_advertisement();
    aic_idle();long_wait();ownership_changes();
    settings_restore();restart_owned();restart_refused();station_group();
    closing_races();pending_group_cleanup();
    phone_stop_cycles();resume_boundaries();phone_stop_lost_ack();interrupted_cleanup();
    discovery();authorization();delayed_group();interrupted();negotiated_methods();
    puts("WFD discovery, consent, peer binding, DHCP, settings, restart ownership, station protection and cleanup passed");
    return 0;
}
