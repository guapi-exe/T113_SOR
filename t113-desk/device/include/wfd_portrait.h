#ifndef DSC_WFD_PORTRAIT_H
#define DSC_WFD_PORTRAIT_H
#include <stdint.h>
#include <stddef.h>
#if defined(__ARM_NEON) && !defined(DSC_NO_SIMD)
#include <arm_neon.h>
#endif
/* Source pixels only: detecting black borders is independent of panel angle.
 * trim and trim_y are even amounts removed from EACH side of the NV frame. */
typedef struct {int trim,candidate,frames,trim_y,candidate_y,width,height,recheck,phase;} DscWfdPortrait;

static inline int dsc_matte_pixel(const uint8_t *y,const uint8_t *uv,int stride,int x,int row){
    const uint8_t *c=uv+(size_t)(row/2)*stride+(x&~1);
    return y[(size_t)row*stride+x]<=22&&(unsigned)(c[0]-122)<=12&&(unsigned)(c[1]-122)<=12;
}
/* Track paired, straight edges, not the bounding box of arbitrary bright
 * objects. A missed off-centre mark is checked at full resolution below. */
static inline int dsc_matte_axis(const uint8_t *y,const uint8_t *uv,int stride,int width,int height,int vertical){
    enum { N=32 };
    int end=vertical?height:width,cross=vertical?width:height;
    int minimum=end/32,limit=end/2,near[N],far[N],edge=limit;
    for(int i=0;i<N;i++){
        int line=(2*i+1)*cross/(2*N);
        for(int side=0;side<2;side++){
            int inset=0;
            for(;inset<limit;inset+=2){
                int k=side?end-1-inset:inset;
                if(!dsc_matte_pixel(y,uv,stride,vertical?line:k,vertical?k:line))break;
            }
            if(inset<minimum)return 0;
            if(inset<edge)edge=inset;
            if(side)far[i]=inset;else near[i]=inset;
        }
    }
    if(end-2*edge<end/7||edge<10)return 0;
    int from=N,to=-1,hits=0,slack=vertical?end/12:end/80;
    for(int i=0;i<N;i++)if(near[i]<=edge+slack&&far[i]<=edge+slack){
        if(i<from)from=i;
        to=i;hits++;
    }
    if(hits<5||to-from<5||from>N-1-to+3||N-1-to>from+3)return 0;
    return (edge-6)&~1;
}

/* Verify all pixels on acquisition. Once locked, protect the status/nav
 * strips and the rows immediately outside the crop on every frame. Rotate
 * through the interior rows in four phases. Text, UI elements and format
 * switches span multiple rows; even an isolated dot is checked in <=4 frames. */
static inline int dsc_matte_plane(const uint8_t *src,int stride,int width,int height,int x,int y,int chroma,int phase){
    int block=chroma?8:16;
    for(int row=0;row<height;row++){
        if(phase>=0&&row>=block&&row<height-block&&(row&3)!=phase&&
           (row<y-block||row>=y)&&(row<height-y||row>=height-y+block))continue;
        const uint8_t *a=src+(size_t)row*stride;
        int n=(row<y||row>=height-y)?width/2:x;
        if(!n){row=height-y-1;continue;}
        const uint8_t *b=a+width-n;
        uint8_t bad=0;
#if defined(__ARM_NEON) && !defined(DSC_NO_SIMD)
        /* Contiguous vector loads from each side amortize the loop and
         * avoids a horizontal reduction until the end of each visible row. */
        uint8x16_t peaks=vdupq_n_u8(0),bias=vdupq_n_u8(chroma?122:0);
        int span=n&~15;
        for(int i=0;i<span;i+=16){
            uint8x16_t l=vsubq_u8(vld1q_u8(a+i),bias),r=vsubq_u8(vld1q_u8(b+i),bias);
            peaks=vmaxq_u8(peaks,vmaxq_u8(l,r));
        }
        uint8x16_t fail=vcgtq_u8(peaks,vdupq_n_u8(chroma?12:22));
        if(vget_lane_u64(vreinterpret_u64_u8(vorr_u8(vget_low_u8(fail),vget_high_u8(fail))),0))return 0;
        a+=span;b+=span;n-=span;
#endif
        if(chroma){
            for(int i=0;i<n;i++)bad|=((uint8_t)(a[i]-122)>12)|((uint8_t)(b[i]-122)>12);
        }else{
            for(int i=0;i<n;i++)bad|=(a[i]>22)|(b[i]>22);
        }
        if(bad)return 0;
    }
    return 1;
}
static inline int dsc_matte_clear(const uint8_t *y,const uint8_t *uv,int stride,int w,int h,int x,int top){
    return dsc_matte_plane(y,stride,w,h,x,top,0,-1)&&dsc_matte_plane(uv,stride,w,h/2,x,top/2,1,-1);
}
static inline int dsc_matte_watch(const uint8_t *y,const uint8_t *uv,int stride,int w,int h,int x,int top,int phase){
    return dsc_matte_plane(y,stride,w,h,x,top,0,phase)&&dsc_matte_plane(uv,stride,w,h/2,x,top/2,1,phase);
}
static inline void dsc_phone_mattes(DscWfdPortrait *p,const uint8_t *y,const uint8_t *uv,int stride,int width,int height){
    if(!p)return;
    if(!y||!uv||stride<width||stride>4096||width<320||width>2048||height<320||height>2048||
       ((width|height|stride)&1)){
        *p=(DscWfdPortrait){0};return;
    }
    if(p->width!=width||p->height!=height){
        *p=(DscWfdPortrait){0};p->width=width;p->height=height;
    }
    if(p->trim||p->trim_y){
        p->phase=(p->phase+1)&3;
        if(!dsc_matte_watch(y,uv,stride,width,height,p->trim,p->trim_y,p->phase)){
            p->trim=p->trim_y=p->frames=p->recheck=0;return;
        }
        if(!p->frames&&++p->recheck<24)return;
        p->recheck=0;
    }
    int x=dsc_matte_axis(y,uv,stride,width,height,0);
    int top=dsc_matte_axis(y,uv,stride,width,height,1);
    int sw=width-2*x,sh=height-2*top;
    int longer=sw>sh?sw:sh,shorter=sw>sh?sh:sw;
    if((!x&&!top)||shorter<128||longer*10>shorter*29||
       (x&&top&&(longer*10<shorter*12||(sw*2<width&&sh*2<height)))||
       (x<=p->trim+8&&top<=p->trim_y+8)){
        p->frames=0;return;
    }
    if(!p->frames||x>p->candidate+8||x<p->candidate-8||top>p->candidate_y+8||top<p->candidate_y-8){
        p->candidate=x;p->candidate_y=top;p->frames=1;return;
    }
    if(x<p->candidate)p->candidate=x;
    if(top<p->candidate_y)p->candidate_y=top;
    if(++p->frames<3)return;
    if(dsc_matte_clear(y,uv,stride,width,height,p->candidate,p->candidate_y)){
        p->trim=p->candidate;p->trim_y=p->candidate_y;
    }
    p->frames=0;
}
static inline int dsc_wfd_portrait(DscWfdPortrait *p,const uint8_t *y,const uint8_t *uv,int stride,int width,int height){
    if(!p)return 0;
    if(width<=height){*p=(DscWfdPortrait){0};return 0;}
    dsc_phone_mattes(p,y,uv,stride,width,height);
    return p->trim;
}
#endif
