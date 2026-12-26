/* Local-only IPv4 leases for one autonomous Wi-Fi Direct group. No gateway or
 * DNS: joining the display must not advertise it as a route to the Internet. */
#ifndef DSC_DIRECT_DHCP_H
#define DSC_DIRECT_DHCP_H
#include "desk_direct.h"
#include <string.h>
#include <stddef.h>

static const unsigned char direct_ip[4]={192,168,49,1};
/* RFC 2131: Ethernet clients on-link, DHCPDISCOVER / REQUEST / RELEASE only.
 * Replies fit in the minimum BOOTP buffer. Never echo untrusted options. */
static int direct_reply(DirectLease *pool,uint64_t now,const unsigned char *in,size_t len,unsigned char out[300]){
    static const unsigned char magic[]={99,130,83,99}, zeros[6]={0};
    const unsigned char *wanted=NULL,*server=NULL,*mac;
    int type=0,end=0,slot=-1,free_slot=-1,reply=0;
    if(len<244||in[0]!=1||in[1]!=1||in[2]!=6||in[3]||memcmp(in+24,zeros,4)||memcmp(in+236,magic,4))return 0;
    mac=in+28;
    if((mac[0]&1)||!memcmp(mac,zeros,6))return 0;
    for(size_t i=240;i<len;){
        unsigned tag=in[i++];if(tag==255){end=1;break;}
        if(!tag)continue;
        if(i>=len)return 0;
        unsigned n=in[i++];if(n>len-i)return 0;
        if(tag==53){if(n!=1||type||!in[i])return 0;type=in[i];}
        if(tag==50){if(n!=4||wanted)return 0;wanted=in+i;}
        if(tag==54){if(n!=4||server)return 0;server=in+i;}
        i+=n;
    }
    if(!end||(server&&memcmp(server,direct_ip,4))||(type!=1&&type!=3&&type!=7))return 0;
    for(int i=0;i<DIRECT_POOL;i++){
        if(pool[i].until<=now){if(free_slot<0)free_slot=i;}
        else if(!memcmp(pool[i].mac,mac,6))slot=i;
    }
    if(type==7){
        if(slot>=0&&!memcmp(in+12,direct_ip,3)&&in[15]==DIRECT_FIRST+slot)memset(pool+slot,0,sizeof(*pool));
        return 0;
    }
    if(type==1){
        if(slot<0)slot=free_slot;
        if(slot<0)return 0;
        reply=2;
    }else{
        if(!wanted){if(!memcmp(in+12,zeros,4))return 0;wanted=in+12;}
        int idx=(int)wanted[3]-DIRECT_FIRST;
        if(memcmp(wanted,direct_ip,3)||idx<0||idx>=DIRECT_POOL||
           (slot!=idx&&pool[idx].until>now)||(slot>=0&&slot!=idx))reply=6;
        else{slot=idx;reply=5;}
    }
    memset(out,0,300);out[0]=2;out[1]=1;out[2]=6;
    memcpy(out+4,in+4,4);out[10]=0x80;memcpy(out+28,mac,6);memcpy(out+236,magic,4);
    unsigned char options[]={53,1,(unsigned char)reply,54,4,192,168,49,1,255};
    memcpy(out+240,options,sizeof options);
    if(reply!=6){
        DirectLease *lease=pool+slot;
        if(reply==5||lease->until<=now||!lease->bound){
            memcpy(lease->mac,mac,6);lease->bound=reply==5;
            lease->until=now+(lease->bound?3600000u:20000u);
        }
        memcpy(out+16,direct_ip,3);out[19]=(unsigned char)(DIRECT_FIRST+slot);
        static const unsigned char local[]={51,4,0,0,14,16,1,4,255,255,255,0,28,4,192,168,49,255,255};
        memcpy(out+249,local,sizeof local);
    }
    return 300;
}
#endif
