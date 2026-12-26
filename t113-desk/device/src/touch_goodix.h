#ifndef DESK_TOUCH_GOODIX_H
#define DESK_TOUCH_GOODIX_H

#include <stdint.h>
#include <stddef.h>
#include "orientation.h"

enum { DESK_GOODIX_CONTACTS = 10 };

typedef struct {
    int id, x, y;
} DeskGoodixPoint;

typedef struct {
    uint64_t sampled;
    int connected, resync, width, height, count;
    unsigned read_us;
    unsigned char edge_mode, trigger, refresh, signaled, capacity;
    DeskGoodixPoint points[DESK_GOODIX_CONTACTS];
} DeskGoodixFrame;

/* GT9xx reports can reorder contacts on any sample. The low nibble is a
 * tracking ID, not the ordinal of the contact or the number of fingers. */
static inline unsigned desk_goodix_bytes(unsigned count){return count ? 6+8*(count-1) : 1;}
static inline int desk_goodix_decode(DeskGoodixFrame *frame,const uint8_t *data,size_t bytes){
    if(!bytes||!(data[0]&0x80))return 0;
    unsigned count=data[0]&15,seen=0;
    if(count>DESK_GOODIX_CONTACTS||count>frame->capacity||bytes<desk_goodix_bytes(count))return 0;
    DeskGoodixPoint points[DESK_GOODIX_CONTACTS];
    for(unsigned i=0;i<count;i++){
        const uint8_t *v=data+1+8*i;
        DeskGoodixPoint pt={v[0]&15,v[1]|v[2]<<8,v[3]|v[4]<<8};
        if((seen&(1u<<pt.id))||pt.x>frame->width||pt.y>frame->height)return 0;
        seen|=1u<<pt.id;points[i]=pt;
    }
    for(unsigned i=0;i<count;i++)frame->points[i]=points[i];
    frame->count=(int)count;return 1;
}

typedef struct DeskGoodix DeskGoodix;

DeskGoodix *desk_goodix_open(int *event_fd);
int desk_goodix_accel(DeskGoodix *reader, DeskAccel *sample);
void desk_goodix_close(DeskGoodix *reader);

#endif
