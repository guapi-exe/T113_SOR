#ifndef DESK_LAN_H
#define DESK_LAN_H
#include <stdint.h>
#include <string.h>

/* A LAN heartbeat is not a video session. Remember the working station in RAM
 * only. Port forwarding, P2P and guest /health have no bearing on LAN reachability. */
typedef struct {
    char address[16], station[33], last_good[33];
    uint64_t seen;
} DeskLan;

static inline int desk_lan_recent(const DeskLan *p,const char *address,uint64_t now){
    return p->seen && now>=p->seen && now-p->seen<12000 && *address && !strcmp(p->address,address);
}
static inline void desk_lan_reset(DeskLan *p){
    p->seen=0;p->address[0]=p->station[0]=0;
}
static inline void desk_lan_observe(DeskLan *p,const char *ssid,const char *address){
    if(!*ssid||strlen(ssid)>=sizeof p->station||!*address||strlen(address)>=sizeof p->address||!strcmp(address,"0.0.0.0")){
        desk_lan_reset(p);return;
    }
    if(strcmp(p->station,ssid)||strcmp(p->address,address)){
        p->seen=0;
        memcpy(p->station,ssid,strlen(ssid)+1);
        memcpy(p->address,address,strlen(address)+1);
    }
}
static inline void desk_lan_contact(DeskLan *p,const char *local,uint64_t now){
    if(!*p->station||strcmp(local,p->address))return;
    p->seen=now;
    memcpy(p->last_good,p->station,strlen(p->station)+1);
}
#endif
