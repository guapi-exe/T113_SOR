#ifndef DESK_DIRECT_H
#define DESK_DIRECT_H
#include <stdint.h>

#define DIRECT_HOST "192.168.49.1"
#define DIRECT_POOL 8
#define DIRECT_FIRST 10

typedef struct { uint8_t mac[6]; uint64_t until; int bound; } DirectLease;
typedef enum { DIRECT_OFF, DIRECT_STARTING, DIRECT_READY, DIRECT_STOPPING, DIRECT_FAILED } DirectPhase;
typedef struct {
    DirectPhase phase;
    int monitor, dhcp, index, address_set, requested, station_connected;
    /* Evidence for this temporary group only. Never treat a lease as a live stream. */
    int app_verified, desktop_verified;
    uint64_t deadline, next_probe;
    char ctrl[96], iface[16], ssid[33], key[64], matrix[33*33+1], message[128];
    DirectLease leases[DIRECT_POOL];
} DeskDirect;

void desk_direct_start(DeskDirect *p);
void desk_direct_stop(DeskDirect *p);
static inline const char *desk_direct_iface(const DeskDirect *p){
    return p->phase==DIRECT_READY?p->iface:"wlan0";
}
#endif
