#ifndef DSC_WFD_PROJECTION_H
#define DSC_WFD_PROJECTION_H
/* Source crop in unrotated pixels per edge, VI window in real panel pixels.
 * Fit never hides phone controls. Fill is an explicit centre crop; stretch
 * shows all content without preserving the source aspect ratio. */
enum { DSC_VIEW_AUTO, DSC_VIEW_FILL, DSC_VIEW_STRETCH, DSC_VIEW_ORIGINAL, DSC_VIEW_COUNT };
typedef struct {
    int width,height,angle,trim,x,y,w,h,trim_y;
} DscWfdProjection;

static inline DscWfdProjection dsc_phone_layout(int width,int height,int angle,int trim,int trim_y,int mode){
    DscWfdProjection p={0};
    if(width<2||width>2048||height<2||height>2048||trim<0||trim>=width/2||trim_y<0||trim_y>=height/2||
       mode<0||mode>=DSC_VIEW_COUNT||(angle!=0&&angle!=90&&angle!=180&&angle!=270))return p;
    if(mode==DSC_VIEW_ORIGINAL)trim=trim_y=0;
    /* NV12/21 requires chroma-aligned boundaries on each axis. */
    trim&=~1;trim_y&=~1;
    int side=angle==90||angle==270;
    int sw=width-2*trim,sh=height-2*trim_y;
    int w=2048,h=1536;
    if(mode==DSC_VIEW_FILL){
        int a=side?3:4,b=side?4:3;
        if(sw*b>sh*a)trim+=((sw-sh*a/b)/2)&~1;
        else trim_y+=((sh-sw*b/a)/2)&~1;
    }else if(mode!=DSC_VIEW_STRETCH){
        if(side){int t=sw;sw=sh;sh=t;}
        if(sw*h>sh*w)h=(w*sh/sw)&~1;else w=(h*sw/sh)&~1;
        if(w<2||h<2)return p;
    }
    p=(DscWfdProjection){width,height,angle,trim,(2048-w)/2,(1536-h)/2,w,h,trim_y};
    return p;
}
static inline DscWfdProjection dsc_wfd_layout(int width,int height,int angle,int trim){
    return dsc_phone_layout(width,height,angle,trim,0,DSC_VIEW_AUTO);
}
static inline int dsc_wfd_same_view(const DscWfdProjection *a,const DscWfdProjection *b){
    return a&&b&&a->width==b->width&&a->height==b->height&&a->angle==b->angle&&
           a->trim==b->trim&&a->trim_y==b->trim_y&&a->x==b->x&&a->y==b->y&&a->w==b->w&&a->h==b->h;
}

/* Physical panel -> full encoded frame. Both sets of coordinates are
 * normalized with a top-left origin. Leave inputs unchanged on a miss. */
static inline int dsc_wfd_unproject(const DscWfdProjection *p,double *x,double *y){
    if(!p||!x||!y||p->w<=0||p->h<=0||p->width<=0||p->height<=0)return 0;
    double u=(*x*2048.-p->x)/p->w,v=(*y*1536.-p->y)/p->h;
    if(!(u>=0&&u<=1&&v>=0&&v<=1))return 0;
    double a=u,b=v;
    if(p->angle==90){a=v;b=1-u;}
    else if(p->angle==180){a=1-u;b=1-v;}
    else if(p->angle==270){a=1-v;b=u;}
    else if(p->angle!=0)return 0;
    *x=(p->trim+a*(p->width-2*p->trim))/p->width;
    *y=(p->trim_y+b*(p->height-2*p->trim_y))/p->height;
    return 1;
}
#endif
