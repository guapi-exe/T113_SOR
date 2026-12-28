#ifndef DSC_EXPAND_MOTION_H
#define DSC_EXPAND_MOTION_H
#include "native_g2d.h"
#include "motion_timing.h"
#include <math.h>

/* The starting direction fixes buffer ownership. A reversal only changes
 * the sign of the next scanout step; keep the configured speed ratio. */
static inline double motion_expand_step(double phase,double dt,int duration,int opening,int reverse,int expedite){
    double ms=duration;
    if(reverse)ms*=opening?(double)DSC_CLOSE_MS/DSC_OPEN_MS:(double)DSC_OPEN_MS/DSC_CLOSE_MS;
    if(expedite>0)ms=fmin(ms,expedite);
    double step=fmax(0,dt)/ms;
    return fmin(1,fmax(0,phase+(reverse?-step:step)));
}

/* Use exclusive edges so rounding can never create a gap or an overlap. */
static inline DeskLayerRect motion_expand_area(DeskLayerRect a,int w,int h,double phase){
    if(phase<=0)return (DeskLayerRect){0};
    double k=1-motion_expand(phase,1);
    int x=(int)lround(k*a.x),y=(int)lround(k*a.y);
    int end_x=w-(int)lround(k*(w-a.x-a.width));
    int end_y=h-(int)lround(k*(h-a.y-a.height));
    return (DeskLayerRect){x,y,end_x-x,end_y-y};
}
static inline void motion_expand_band(DeskLayerRect a,int w,int h,double previous,double phase,int opening,
                                      DeskLayerRect *outer,DeskLayerRect *inner){
    *outer=motion_expand_area(a,w,h,opening?phase:1-previous);
    *inner=motion_expand_area(a,w,h,opening?previous:1-phase);
}
#endif
