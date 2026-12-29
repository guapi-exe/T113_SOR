#ifndef DSC_CAST_TOUCH_H
#define DSC_CAST_TOUCH_H
#include <stdint.h>
#include <string.h>
#include "stream_projection.h"
#include "wfd_projection.h"

/* Physical reader and HTTP loop run on the same thread. Preserve contact edges
 * across a burst of GT928 reports; coalesce only moves with the same IDs. */
typedef struct {int pw,ph,left,top,width,height,source_w,source_h;DscWfdProjection shown;} DscCastViewport;
typedef struct {uint16_t id,x,y;} DscCastPoint;
typedef struct {
    uint64_t at;
    uint32_t frame;
    uint16_t width,height;
    unsigned char count,quarter;
    DscCastPoint points[2];
} DscCastReport;
enum {DSC_TOUCH_CANCEL=255, DSC_TOUCH_PING=254, DSC_TOUCH_RING=12};
typedef struct {
    char key[65];
    int connected,blocked,held,head,size;
    DscCastViewport viewport;
    DscCastReport reports[DSC_TOUCH_RING];
} DscCastTouch;
static inline int cast_point(DscCastReport *r,const DscCastViewport *v,int video,
                             int angle,unsigned id,double x,double y){
    if(id>65535||r->count>=2||!(x>=0&&x<=1&&y>=0&&y<=1))return 0;
    if(video){
        int width=v&&v->source_w?v->source_w:1280,height=v&&v->source_h?v->source_h:960;
        DscWfdProjection fit=v&&v->shown.w?v->shown:dsc_wfd_layout(width,height,angle,0);
        if(fit.width!=width||fit.height!=height||fit.angle!=angle)return 0;
        if(!dsc_wfd_unproject(&fit,&x,&y))return 0;
        r->width=(uint16_t)width;r->height=(uint16_t)height;
    }else{
        if(!v->width||!v->height)return 0;
        double u=(x*v->pw-v->left)/v->width,w=(y*v->ph-v->top)/v->height;
        if(u<0||u>1||w<0||w>1)return 0;
        switch(angle){
            case 90:x=w;y=1-u;break;
            case 180:x=1-u;y=1-w;break;
            case 270:x=1-w;y=u;break;
            default:x=u;y=w;
        }
        r->width=(uint16_t)v->source_w;r->height=(uint16_t)v->source_h;
    }
    r->points[r->count++]=(DscCastPoint){(uint16_t)id,(uint16_t)(x*65535+.5),(uint16_t)(y*65535+.5)};
    return 1;
}
static inline void cast_queue(DscCastTouch *t,DscCastReport r){
    if(!t->connected)return;
    if(r.count==DSC_TOUCH_CANCEL)t->blocked=1;
    else if(t->blocked){if(!r.count)t->blocked=0;return;}
    if(!r.count&&!t->held)return;
    t->held=r.count==1||r.count==2;
    if(t->size>=2&&t->held){
        DscCastReport *last=t->reports+(t->head+t->size-1)%DSC_TOUCH_RING;
        DscCastReport *prior=t->reports+(t->head+t->size-2)%DSC_TOUCH_RING;
        if(prior->count==r.count&&last->count==r.count&&
           last->points[0].id==r.points[0].id&&last->points[1].id==r.points[1].id&&
           prior->points[0].id==r.points[0].id&&prior->points[1].id==r.points[1].id){*last=r;return;}
    }
    if(t->size==DSC_TOUCH_RING){
        t->size=t->head=t->held=0;t->blocked=!!r.count;r.count=DSC_TOUCH_CANCEL;
    }
    t->reports[(t->head+t->size++)%DSC_TOUCH_RING]=r;
}
#endif
