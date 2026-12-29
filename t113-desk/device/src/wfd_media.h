#ifndef DSC_WFD_MEDIA_H
#define DSC_WFD_MEDIA_H
#include <stdint.h>
#if defined(__linux__)
#include <sys/select.h>
#endif

typedef struct WfdMedia WfdMedia;
typedef struct {
    int connected,playing,paused,visible,audio,width,height;
    unsigned frames,lost;
    unsigned packets,pcm_frames,repairs;
    int audio_error;
    int max_height,selected_height,selected_fps,portrait,input_state;
    int display_fps; /* -1 until a complete, visible one-second sample */
    unsigned reordered;
    unsigned input_events,resizes;
    int active_width,active_height;
} WfdMediaInfo;
enum {
    WFD_IO=-1, WFD_TIMEOUT=-2, WFD_PROTOCOL=-3, WFD_FORMAT=-4,
    WFD_PROTECTED=-5, WFD_DECODER=-6, WFD_MEMORY=-7
};

enum { WFD_NO_INPUT,WFD_NEGOTIATING,WFD_DISABLED,WFD_CONNECTING,WFD_READY,WFD_FAILED };
typedef struct { int id; double x,y; } WfdContact;
/* Exactly one already-authorized P2P peer. IPv4 addresses in dotted notation.
 * All calls are serialized by the desk loop. The caller owns the amplifier,
 * exclusive renderer lease and PREPARE / VISIBLE / RESTORE transitions. */
WfdMedia *wfd_media_start(const char *iface,const char *local_ip,const char *peer_ip,
                          unsigned port,uint64_t now);
#if defined(__linux__)
void wfd_media_watch(WfdMedia *w,fd_set *reads,fd_set *writes,int *maximum);
#endif
/* 1 = in progress, 0 = remote end, negative = error. Stop on either end. */
int wfd_media_poll(WfdMedia *w,unsigned angle,uint64_t now,WfdMediaInfo *out);
int wfd_media_pause(WfdMedia *w,int paused);
/* Refresh before polling. The initial video offer is frozen at M3. */
void wfd_media_budget(WfdMedia *w,int available_kb,int cma_kb,int cap);
/* Physical top-left normalized coordinates. Zero contacts releases, -1 cancels. */
void wfd_media_contacts(WfdMedia *w,const WfdContact *points,int count);
void wfd_media_stop(WfdMedia *w);
#endif
