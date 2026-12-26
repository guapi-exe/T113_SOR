/* DSC boot mark. 180-degree symmetry before the IMU has settled. The two
 * ends follow equal arc length along the rounded outline of the 4:3 panel.
 * Only the small bounding box is ever repainted. No font, GPU or assets. */
#ifndef DSC_BOOT_MARK_H
#define DSC_BOOT_MARK_H
#include <math.h>
#include <stdint.h>
#include <string.h>
enum { MARK_W=256, MARK_H=200, LOOP_MS=1640, PATH_N=1024 };
#define BOOT_BG 0x18c3u
/* Native 565 greys: the extra bit of green uses the same rounding as R/B. */
static uint16_t grey(int v){
    unsigned c=(unsigned)v;
    return (uint16_t)(c*0x801u+((c*63+15)/31)*32u);
}
typedef struct {uint16_t x,y,phase,cover;} Ink;
static Ink ink[MARK_W*MARK_H/2];
static int nink;
static uint16_t tile[MARK_H][MARK_W];
static void prepare_mark(void){
    const float w=79,h=51,r=31,arc=r*1.57079633f,half=(w+h+arc)*2;
    nink=0;
    for(int j=0;j<MARK_H/2;j++)for(int i=0;i<MARK_W;i++){
        tile[j][i]=tile[MARK_H-1-j][MARK_W-1-i]=BOOT_BG;
        float x=i+.5f-MARK_W*.5f,y=MARK_H*.5f-j-.5f;
        float u=fabsf(x)-w,v=y-h,s,edge;
        if(u<=0){s=fabsf(x);edge=v-r;}
        else if(v<=0){s=w+arc-v;edge=u-r;}
        else {edge=sqrtf(u*u+v*v)-r;if(fabsf(edge)>5.5f)continue;s=w+r*atan2f(u,v);}
        /* Echo the card carousel with three balanced bars at the centre. */
        float a=fabsf(x);int side=a>26;
        float dx=fmaxf(0,fabsf(a-(side?43:0))-(side?0:13));
        float dot=sqrtf(dx*dx+y*y);
        if(dot<8){
            float k=fminf(1,fmaxf(0,7.5f-dot));
            uint16_t c=grey(3+(int)(k*(side?10:26)+.5f));
            tile[j][i]=tile[MARK_H-1-j][MARK_W-1-i]=c;
        }
        float cover=5.0f-fabsf(edge);
        if(cover>0){
            if(x<0)s=half-s;
            ink[nink++]=(Ink){i,j,(int)(s*(PATH_N/half)+.5f)&(PATH_N-1),
                              (uint16_t)(fminf(1,cover)*256+.5f)};
        }
    }
}
static void draw_mark(unsigned ms){
    unsigned t=(ms%LOOP_MS)*PATH_N/LOOP_MS;
    for(int i=0;i<nink;i++){
        Ink p=ink[i];
        int d=(t-p.phase+PATH_N+40)&(PATH_N-1);
        /* A soft front edge and a longer decelerating tail. */
        int q=d<40?d*256/40:d<635?(635-d)*256/595:0;
        int smooth=(q*q*(768-2*q)+32768)>>16;
        uint16_t c=grey(3+((p.cover*(6*256+21*smooth)+32768)>>16));
        tile[p.y][p.x]=tile[MARK_H-1-p.y][MARK_W-1-p.x]=c;
    }
}
#endif
