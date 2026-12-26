#ifndef DSC_CURSOR_GEOMETRY_H
#define DSC_CURSOR_GEOMETRY_H
#include "../../../device/include/stream_projection.h"
/* Pixel-centre mapping in the 2048 x 1536 desktop. The hotspot, not the
 * top left of the bitmap, has to land on the physical target. */
struct pointer_rect { int x,y,w,h,u,v; };
static inline void pointer_rotate(int deg,int w,int h,int x,int y,int *u,int *v){
    *u=deg==90?h-1-y:deg==180?w-1-x:deg==270?y:x;
    *v=deg==90?x:deg==180?h-1-y:deg==270?w-1-x:y;
}
static inline struct pointer_rect pointer_bounds(int deg,int x,int y,int w,int h,int hx,int hy){
    int xx,yy,hotx,hoty;
    int quarter=deg==90||deg==270;
    pointer_rotate(deg,2048,1536,x,y,&xx,&yy);
    pointer_rotate(deg,w,h,hx,hy,&hotx,&hoty);
    int left=quarter?DSC_STREAM_LEFT:0,right=2048-left;
    if(quarter){xx=left+(xx*3+1)/4;yy=(yy*3+1)/4;}
    struct pointer_rect r={xx-hotx,yy-hoty,quarter?h:w,quarter?w:h,0,0};
    if(r.x<left){r.u=left-r.x;r.x=left;r.w-=r.u;}
    if(r.y<0){r.v=-r.y;r.y=0;r.h-=r.v;}
    if(r.x+r.w>right)r.w=right-r.x;
    if(r.y+r.h>1536)r.h=1536-r.y;
    return r;
}
/* T113: the first two scanlines have insufficient prefetch headroom for
 * a moving ARGB plane on this panel. Clip bitmap rows, never video or
 * input coordinates. Only when the hotspot itself is in that strip does
 * the drawn tip have to stay at row two (at most two physical pixels). */
static inline void pointer_scanout_guard(struct pointer_rect *r,int deg,int w,int h,int hx,int hy){
    if(r->y>=2||r->h<=0)return;
    int u,v;pointer_rotate(deg,w,h,hx,hy,&u,&v);
    int trim=2-r->y;
    if(trim>v-r->v)trim=v-r->v;
    if(trim<0)trim=0;
    r->v+=trim;r->h-=trim;r->y=2;
}
#endif
