#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define DSC_DIRECT_TEST 1
#include "desk_direct.h"
/* Exercise the production state machine without touching a host interface. */
static int busy,existing,removed,serving,ready=1,group,fail_bind,closed,same;
static const char *pending;
static uint64_t desk_millis(void){return 100;}
static int direct_index(const char *name){return !strcmp(name,"wlan0")?3:7;}
static int direct_ctrl_exists(DeskDirect *p){(void)p;return 1;}
static int direct_event(DeskDirect *p,char *out,size_t cap){
    (void)p;if(!pending)return -1;
    int n=snprintf(out,cap,"%s",pending);pending=NULL;return n;
}
static void direct_release(DeskDirect *p){if(p->monitor)closed++;}
static void direct_qr(DeskDirect *p){p->matrix[0]='1';}
static int direct_conflict(void){return busy;}
static int direct_live(DeskDirect *p){(void)p;return ready;}
static int direct_listen(DeskDirect *p){p->dhcp=3;return !fail_bind;}
static void direct_serve(DeskDirect *p,uint64_t now){(void)p;(void)now;serving++;}
static int direct_cmd(const char *path,const char *cmd,char *out,size_t cap,int *monitor){
    (void)path;
    const char *result="OK";
    if(!strcmp(cmd,"ATTACH"))*monitor=2;
    else if(!strcmp(cmd,"INTERFACES"))result=(existing||group)?"wlan0\np2p-wlan0-3":"wlan0";
    else if(!strcmp(cmd,"P2P_GROUP_REMOVE p2p-wlan0-3")||!strcmp(cmd,"P2P_GROUP_REMOVE wlan0")){removed++;group=0;}
    else if(strcmp(cmd,"P2P_GROUP_ADD freq=5180"))return 0;
    snprintf(out,cap,"%s",result);return 1;
}
static int direct_ctrl(DeskDirect *p,const char *name,const char *cmd,char *out,size_t len){
    (void)p;const char *result=NULL;
    int station=!strcmp(name,"wlan0")&&!same;
    if(!strcmp(cmd,"STATUS"))result=station?"freq=5180\nwpa_state=COMPLETED":"mode=P2P GO\nssid=DIRECT-test";
    else if(!station&&!strcmp(cmd,"P2P_GET_PASSPHRASE"))result="Demo-Pass";
    else if(!strcmp(cmd,"RECONNECT"))return 1;
    if(!result)return 0;snprintf(out,len,"%s",result);return 1;
}
#include "../src/wifi_direct.inc"
#define CHECK(x) do{if(!(x)){fprintf(stderr,"P2P test failed at %d: %s\n",__LINE__,#x);return 1;}}while(0)
int main(void){
    DeskDirect p={0};char uri[224];
    CHECK(!direct_started("P2P-GROUP-STARTED wlan0 client",p.iface));
    CHECK(!direct_started("P2P-GROUP-STARTED eth0 GO",p.iface));
    CHECK(!direct_started("P2P-GROUP-STARTED p2p-wlan0-1/.. GO",p.iface));
    CHECK(direct_started("P2P-GROUP-STARTED p2p-wlan0-3 GO ssid=\"DIRECT-XX\" freq=5180",p.iface));
    CHECK(!direct_credentials(&p,"mode=station\nssid=DIRECT-XX\n","ABCDEFGH"));
    CHECK(direct_credentials(&p,"bssid=01:23:45:67:89:ab\nmode=P2P GO\nssid=DIRECT-XX;desk\n","AB,cd:12"));
    direct_wifi_uri(&p,uri);CHECK(!strcmp(uri,"WIFI:T:WPA;S:DIRECT-XX\\;desk;P:AB\\,cd\\:12;;"));
    p.phase=DIRECT_READY;CHECK(!strcmp(desk_direct_iface(&p),"p2p-wlan0-3"));
    direct_clear(&p,DIRECT_OFF,"");CHECK(!*p.key&&!strcmp(desk_direct_iface(&p),"wlan0"));
    busy=1;desk_direct_start(&p);CHECK(p.phase==DIRECT_FAILED&&!p.monitor&&!removed);
    busy=0;existing=1;desk_direct_start(&p);CHECK(p.phase==DIRECT_FAILED&&!removed);
    existing=0;desk_direct_start(&p);CHECK(p.phase==DIRECT_STARTING&&p.monitor);
    pending="<3>P2P-GROUP-STARTED p2p-wlan0-3 GO";
    CHECK(direct_poll(&p,120)&&p.phase==DIRECT_READY&&p.matrix[0]&&!strcmp(p.key,"Demo-Pass"));
    CHECK(!direct_poll(&p,130)&&serving==1);
    desk_direct_stop(&p);CHECK(p.phase==DIRECT_OFF&&removed==1&&!p.monitor&&!*p.key);
    desk_direct_start(&p);desk_direct_stop(&p);CHECK(p.phase==DIRECT_STOPPING);
    pending="<3>P2P-GROUP-STARTED p2p-wlan0-3 GO";
    CHECK(direct_poll(&p,200)&&removed==2&&p.phase==DIRECT_OFF);
    desk_direct_start(&p);CHECK(direct_poll(&p,12000)&&p.phase==DIRECT_FAILED&&removed==2);
    desk_direct_start(&p);group=1;CHECK(direct_poll(&p,900)&&p.phase==DIRECT_READY);
    ready=0;CHECK(direct_poll(&p,2500)&&p.phase==DIRECT_FAILED&&removed==3);
    ready=1;fail_bind=1;desk_direct_start(&p);group=1;CHECK(direct_poll(&p,850)&&p.phase==DIRECT_FAILED&&removed==4);
    fail_bind=0;desk_direct_start(&p);same=1;pending="<3>P2P-GROUP-STARTED wlan0 GO";
    CHECK(direct_poll(&p,860)&&p.phase==DIRECT_FAILED&&removed==5);
    same=0;desk_direct_start(&p);group=1;direct_close(&p);CHECK(removed==6&&closed==8);
    unsigned char pkt[320]={1,1,6},out[300];pkt[4]=33;pkt[28]=2;
    unsigned char options[]={99,130,83,99,53,1,1,255};memcpy(pkt+236,options,sizeof options);
    for(int i=0;i<244;i++)CHECK(!direct_reply(p.leases,10,pkt,i,out));
    CHECK(direct_reply(p.leases,10,pkt,244,out)==300&&out[242]==2&&out[19]==10&&out[4]==33);
    CHECK(!p.leases[0].bound);
    unsigned char request[]={53,1,3,50,4,192,168,49,10,54,4,192,168,49,2,255};
    memcpy(pkt+240,request,sizeof request);CHECK(!direct_reply(p.leases,40,pkt,256,out));
    pkt[254]=1;CHECK(direct_reply(p.leases,60,pkt,256,out)==300&&out[242]==5&&out[19]==10);
    CHECK(p.leases[0].bound&&p.leases[0].until==3600060);
    pkt[33]=2;CHECK(direct_reply(p.leases,70,pkt,256,out)&&out[242]==6&&!out[19]);
    pkt[33]=0;memcpy(pkt+12,pkt+245,4);pkt[243]=255;
    CHECK(direct_reply(p.leases,120,pkt,244,out)&&out[242]==5&&p.leases[0].until==3600120);
    pkt[242]=7;CHECK(!direct_reply(p.leases,130,pkt,244,out)&&!p.leases[0].until);
    pkt[242]=1;memset(pkt+12,0,4);
    for(int i=0;i<DIRECT_POOL;i++){
        pkt[33]=(unsigned char)i;CHECK(direct_reply(p.leases,140,pkt,244,out)&&out[19]==10+i);
    }
    pkt[33]=99;CHECK(!direct_reply(p.leases,150,pkt,244,out));
    CHECK(direct_reply(p.leases,20141,pkt,244,out)&&out[19]==10);
    pkt[24]=10;CHECK(!direct_reply(p.leases,20142,pkt,244,out));
    return 0;
}
