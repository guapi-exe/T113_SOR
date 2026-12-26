/* C11, no device headers. Check the displayed hot pixel against the same
 * inverse projection used by touch, including quarter-turn letterboxing. */
#include <assert.h>
#include <math.h>
#include "../cursor_geometry.h"

static void check(int deg,int x,int y,int w,int h,int hx,int hy){
    int u,v,quarter=deg==90||deg==270;
    pointer_rotate(deg,w,h,hx,hy,&u,&v);
    struct pointer_rect r=pointer_bounds(deg,x,y,w,h,hx,hy);
    int left=quarter?DSC_STREAM_LEFT:0;
    int px=r.x+u-r.u,py=r.y+v-r.v;
    double a=(px+.5)/2048.,b=(py+.5)/1536.;
    assert(dsc_stream_unproject(deg,&a,&b));
    assert(fabs(a*2048-(x+.5))<1.01&&fabs(b*1536-(y+.5))<1.01);
    pointer_scanout_guard(&r,deg,w,h,hx,hy);
    assert(r.x>=left&&r.y>=2&&r.x+r.w<=2048-left&&r.y+r.h<=1536);
    assert(r.u>=0&&r.u<=u&&u<r.u+r.w&&r.u+r.w<=(quarter?h:w));
    assert(r.v>=0&&r.v<=v&&v<r.v+r.h&&r.v+r.h<=(quarter?w:h));
    assert(r.x+u-r.u==px&&r.y+v-r.v==(py<2?2:py));
}
int main(void){
    for(int d=0;d<360;d+=90)for(int edge=0;edge<4;edge++){
        for(int offset=0;offset<=100;offset++)for(int n=0;n<2048;n++){
            int x=edge<2?n:(edge==2?offset:2047-offset);
            int y=edge<2?(edge?1535-offset:offset):n%1536;
            check(d,x,y,48,48,0,0);
            check(d,x,y,32,61,15,30);
            check(d,x,y,96,19,95,18);
            check(d,x,y,1,1,0,0);
        }
    }
    return 0;
}
