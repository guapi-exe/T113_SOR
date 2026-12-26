#ifndef DSC_STREAM_PROJECTION_H
#define DSC_STREAM_PROJECTION_H
/* Both transports carry a 2048 x 1536 desktop. Quarter turns fit the whole
 * desktop into 1152 x 1536, centered on the physical panel. */
#define DSC_STREAM_LEFT 448
#define DSC_STREAM_WIDTH 1152
static inline int dsc_stream_unproject(int deg,double *x,double *y){
    double u=*x,v=*y;
    if(deg==90||deg==270){u=(u*2048.-DSC_STREAM_LEFT)/DSC_STREAM_WIDTH;
        if(u<0||u>1)return 0;
        if(deg==90){*x=v;*y=1-u;}else{*x=1-v;*y=u;}
    }else if(deg==180){*x=1-u;*y=1-v;}return 1;
}
#endif
