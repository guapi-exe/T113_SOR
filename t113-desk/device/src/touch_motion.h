#ifndef DSC_TOUCH_MOTION_H
#define DSC_TOUCH_MOTION_H

#include <stdint.h>
#include <stdlib.h>

/* The controller and panel have independent clocks. For a steady drag,
 * resample the newest report at the display tick instead of alternating
 * between single and double report steps. Only the visible pan uses this;
 * hit testing, direction and release thresholds always use raw positions. */
typedef struct {
    uint64_t at;
    int x,dx,dt;
    double velocity;
} DeskPanSample;

static inline void desk_pan_sample(DeskPanSample *p,int x,uint64_t at){
    int dt=p->at&&at>p->at&&at-p->at<=20?(int)(at-p->at):0;
    int dx=x-p->x;
    if(dt<4)dt=0;
    p->velocity=0;
    if(dt&&p->dt&&((dx>0&&p->dx>0)||(dx<0&&p->dx<0))){
        /* Require two consecutive moves in the same direction. Use the
         * slower slope when decelerating or after a noisy short interval. */
        double v=(double)dx/dt,prior=(double)p->dx/p->dt;
        p->velocity=(dx>0?v<prior:v>prior)?v:prior;
    }
    p->at=at;p->x=x;p->dx=dx;p->dt=dt;
}

static inline int desk_pan_position(const DeskPanSample *p,uint64_t now,int current,int width){
    if(!p->velocity||now<p->at||now-p->at>14)return p->x;
    /* Sample at a fixed offset from the vblank. A variable 0..half-report
     * prediction otherwise alternates long and short steps (100 Hz vs 60 Hz).
     * Use the previous segment for fresh reports, never past the last report
     * by more than half an interval. Zero lag on starts, stops and reversals. */
    int age=(int)(now-p->at),lag=p->dt/2,max_px=width/200;
    if(lag>6)lag=6;
    if(age>lag*2)age=lag*2;
    /* Quantize the display offset once in pixel space. Rounding a signed
     * time difference flips the tie at half-pixels (e.g. 3 px/report),
     * injecting a 4/5/6 cadence into an otherwise exact 5 px/frame pan. */
    double bias=p->dx>0?.5:-.5;
    int delta=(int)(p->velocity*age+bias)-(int)(p->velocity*lag+bias);
    if(delta>max_px)delta=max_px;
    if(delta< -max_px)delta= -max_px;
    int x=p->x+delta;
    if((p->dx>0&&x<current)||(p->dx<0&&x>current))return current;
    return x;
}

/* Projection is only for a recent, consistent movement towards this page.
 * A stationary hold or direction reversal must launch from rest. */
static inline double desk_pan_launch(const DeskPanSample *p,uint64_t now,int distance,int ms){
    if(!distance||!p->at||now<p->at||now-p->at>32||p->velocity*distance<=0)return 0;
    double speed=p->velocity*ms/distance;
    return speed>1.25?1.25:speed;
}

/* The RGB565 grid pair must start on even pixels. Track the position the
 * mixer actually displayed. A stationary finger dithering on a rounding
 * boundary must not make every glyph alternate between two positions. Keep
 * this on the visual path only; UP and hit testing still use raw input. */
typedef struct { int direction; } DeskPanTrack;
static inline int desk_pan_visual(DeskPanTrack *track,int x,int shown,int grid,int extent){
    if(grid){
        int n=(abs(x)+1)&~1;
        if(n>extent-8)n=extent;
        x=x<0?-n:n;
    }
    int delta=x-shown;
    if(!delta||(!shown&&abs(x)<=2))return shown;
    int dir=delta<0?-1:1;
    if(x&&track->direction==-dir&&abs(delta)<=2)return shown;
    track->direction=x?dir:0;
    return x;
}

/* The controller rejects tiny DMA slices. As the finger reverses through
 * zero, put the seam inside the grid's empty outer gutter instead of snapping
 * the entire page between zero and eight pixels. Both crops stay aligned. */
typedef struct {int source,dest,span,neighbor_source,neighbor_dest,neighbor_span;} DeskPanSlices;
static inline DeskPanSlices desk_pan_slices(int extent,int travel){
    int n=(abs(travel)+1)&~1;
    if(n>extent-8)n=extent;
    int edge=n&&n<8?8:n;
    if(travel<0)return (DeskPanSlices){n,0,extent-edge,0,extent-edge,edge};
    return (DeskPanSlices){edge-n,edge,extent-edge,extent-edge,0,edge};
}
#endif
