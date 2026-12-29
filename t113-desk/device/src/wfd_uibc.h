#ifndef DSC_WFD_UIBC_H
#define DSC_WFD_UIBC_H
/* Single loop, bounded by the local touch controller. Partial TCP writes
 * retain a packet boundary. Never make video wait for a slow phone. */
enum { UI_MAX=10,UI_QUEUE=16,UI_DOWN=0,UI_UP=1,UI_MOVE=2 };
typedef struct { int tracking; uint16_t x,y; uint8_t id; } WfdFinger;
typedef struct { uint8_t bytes[8+5*UI_MAX],length,offset; } WfdInputPacket;
typedef struct {
    int fd,connecting,blocked,held,multi,enabled,asked,broken;
    unsigned port,ack,tries,count,head,used;
    uint64_t retry,started,requested,queued_at;
    DscWfdProjection viewport;
    WfdFinger active[UI_MAX];
    WfdInputPacket packets[UI_QUEUE];
} WfdInput;
#endif
