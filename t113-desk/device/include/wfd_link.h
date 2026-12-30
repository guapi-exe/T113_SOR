#ifndef DSC_WFD_LINK_H
#define DSC_WFD_LINK_H
#include "desk_direct.h"

typedef enum { WFD_OFF, WFD_LISTEN, WFD_ASK, WFD_CONNECT, WFD_IP, WFD_STREAM, WFD_RETRY } WfdPhase;
/* Only non-secret, temporary P2P settings. No station profiles or peer data. */
typedef struct {
    char name[33],old_name[33],old_type[32],old_methods[96];
    unsigned changed,legacy,enabled;
} WfdSettings;
typedef struct {
    DeskDirect group;
    WfdPhase phase;
    int advertised, extended, listening, approved, matched, slot;
    int owner_fd,main_notice;
    uint64_t control_id[4];
    WfdSettings settings;
    char peer[18], ip[16];
    unsigned char client[6];
    unsigned port;
    uint64_t expires, check_at, listen_at, idle_at, guard_at;
    const char *problem,*retry_stage;
    unsigned resume_step;
} WfdLink;
static inline int wfd_busy(const WfdLink *w){return w->phase>=WFD_ASK&&w->phase<=WFD_STREAM;}
void wfd_link_poll(WfdLink *w,const char *name,uint64_t now);
void wfd_link_answer(WfdLink *w,int accept,uint64_t now);
void wfd_link_stop(WfdLink *w);
void wfd_link_resume(WfdLink *w,uint64_t now);
#endif
