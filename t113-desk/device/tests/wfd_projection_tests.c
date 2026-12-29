/* Generated NV12/21 planes; no decoder, device, or recorded phone output. */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "wfd_projection.h"
#include "wfd_portrait.h"
#include "wfd_budget.h"
#include "stream_projection.h"

static void projection(int width,int height,int trim){
    for(int angle=0;angle<360;angle+=90){
        DscWfdProjection p=dsc_wfd_layout(width,height,angle,trim);
        assert(p.x>=0&&p.y>=0&&2*p.x+p.w==2048&&2*p.y+p.h==1536);
        assert((p.w==2048||p.h==1536)&&!(p.w&1)&&!(p.h&1));
        int sw=width-2*trim,sh=height;
        if(angle%180){int t=sw;sw=sh;sh=t;}
        assert(abs(sw*p.h-sh*p.w)<2*(sw>sh?sw:sh));
        for(int i=0;i<=10;i++)for(int j=0;j<=8;j++){
            double u=i/10.,v=j/8.;
            double a=angle==90?1-v:angle==180?1-u:angle==270?v:u;
            double b=angle==90?u:angle==180?1-v:angle==270?1-u:v;
            double x=(p.x+a*p.w)/2048.,y=(p.y+b*p.h)/1536.;
            assert(dsc_wfd_unproject(&p,&x,&y));
            assert(fabs(x-(u*(width-2*trim)+trim)/width)<1e-10&&fabs(y-v)<1e-10);
        }
        double x=p.x?0.:.5,y=p.y?0.:.5,old_x=x,old_y=y;
        if(p.x||p.y)assert(!dsc_wfd_unproject(&p,&x,&y)&&x==old_x&&y==old_y);
        x=NAN;y=.5;assert(!dsc_wfd_unproject(&p,&x,&y));
    }
}
static void phone(int width,int height,int active){
    int stride=width+64,pad=(width-active)/2;
    size_t size=(size_t)stride*height*3/2;
    uint8_t *data=malloc(size);assert(data);
    memset(data,244,size); /* Nonblack row padding must not affect detection. */
    uint8_t *y=data+8,*uv=data+(size_t)stride*height+8;
    DscWfdPortrait bars={0};
    for(int i=0;i<height;i++){
        memset(y+i*stride,i%3?16:0,width);
        if(i<height/2)memset(uv+i*stride,128,width);
    }
    for(int i=0;i<6;i++)assert(!dsc_wfd_portrait(&bars,y,uv,stride,width,height));
    for(int i=height/3;i<2*height/3;i++)memset(y+i*stride+pad,207,active);
    for(int i=0;i<6;i++)assert(!dsc_wfd_portrait(&bars,y,uv,stride,width,height)); /* logo */
    for(int i=0;i<height;i++)memset(y+i*stride+pad,185,active);
    assert(!dsc_wfd_portrait(&bars,y,uv,stride,width,height));
    assert(!dsc_wfd_portrait(&bars,y,uv,stride,width,height));
    int trim=dsc_wfd_portrait(&bars,y,uv,stride,width,height);
    assert(trim>=pad-10&&trim<=pad&&!(trim&1));
    projection(width,height,trim);
    /* A dark app does not make the viewport hunt for its edges. */
    for(int i=0;i<height;i++)memset(y+i*stride+pad,16,active);
    assert(dsc_wfd_portrait(&bars,y,uv,stride,width,height)==trim);
    /* A single unsampled colour mark, or a new landscape frame, must be
     * visible on its first frame. No delayed release or residual transform. */
    uv[2*stride+width-3]=222;
    assert(!dsc_wfd_portrait(&bars,y,uv,stride,width,height));
    uv[2*stride+width-3]=128;
    for(int i=0;i<height;i++)memset(y+i*stride+pad,185,active);
    for(int i=0;i<3;i++)dsc_wfd_portrait(&bars,y,uv,stride,width,height);
    assert(bars.trim==trim);
    y[3*stride+1]=29;
    assert(!dsc_wfd_portrait(&bars,y,uv,stride,width,height));
    for(int i=0;i<height;i++)memset(y+i*stride,95,width);
    for(int i=0;i<5;i++)assert(!dsc_wfd_portrait(&bars,y,uv,stride,width,height));
    for(int i=0;i<height;i++){
        memset(y+i*stride,16,width);
        memset(y+i*stride+pad+40,180,active);
    }
    for(int i=0;i<5;i++)assert(!dsc_wfd_portrait(&bars,y,uv,stride,width,height)); /* off-center */
    free(data);
}
static void native_phones(void){
    /* Native portrait carries all its pixels. No second black-bar removal. */
    int sizes[][2]={{480,640},{480,720},{720,1280},{1080,1920},{1200,1920},{1536,2048}};
    for(unsigned i=0;i<sizeof sizes/sizeof sizes[0];i++){
        int w=sizes[i][0],h=sizes[i][1];
        assert(dsc_wfd_resolution(w,h)==w&&dsc_wfd_resolution(h,w)==w);
        projection(w,h,0);projection(h,w,0);
        DscWfdPortrait state={100,100,3};
        uint8_t empty=0;
        assert(!dsc_wfd_portrait(&state,&empty,&empty,w,w,h));
        assert(!state.trim&&!state.frames);
    }
    /* Client-native 2048 long edge (e.g. 928x2048) is a different
     * protocol from Miracast and never authorizes additional WFD sizes. */
    assert(!dsc_wfd_resolution(928,2048));
    assert(dsc_mobile_resolution(928,2048)&&dsc_mobile_resolution(2048,928));
    projection(928,2048,0);projection(2048,928,0);
    DscWfdProjection native=dsc_wfd_layout(928,2048,90,0);
    assert(native.x==0&&native.y==304&&native.w==2048&&native.h==928);
    assert(dsc_mobile_resolution(640,256)&&dsc_mobile_resolution(1536,2048));
    assert(!dsc_mobile_resolution(624,256)&&!dsc_mobile_resolution(640,240));
    assert(!dsc_mobile_resolution(929,2048)&&!dsc_mobile_resolution(928,2047));
    assert(!dsc_mobile_resolution(1552,2048)&&!dsc_mobile_resolution(1536,2064));
    assert(!dsc_mobile_resolution(2560,1440)&&!dsc_wfd_resolution(2560,1440));
    assert(!dsc_mobile_resolution(1440,2560)&&!dsc_wfd_resolution(1440,2560));
    assert(!dsc_mobile_resolution(0,0)&&!dsc_mobile_resolution(0xfffffff0u,640));
    /* Every original 4:3 app display and touch point must match the legacy
     * desktop projection, including the inactive region beside a rotation. */
    for(int angle=0;angle<360;angle+=90){
        DscWfdProjection p=dsc_wfd_layout(1280,960,angle,0);
        for(int i=0;i<=32;i++)for(int j=0;j<=24;j++){
            double x=i/32.,y=j/24.,a=x,b=y;
            int inside=dsc_stream_unproject(angle,&x,&y);
            assert(inside==dsc_wfd_unproject(&p,&a,&b));
            if(inside)assert(fabs(x-a)<1e-10&&fabs(y-b)<1e-10);
        }
    }
}
static void nested(int w,int h,int left,int top){
    int stride=w+32;
    size_t off=(size_t)stride*h;
    uint8_t *y=malloc(off*3/2);assert(y);
    uint8_t *uv=y+off;
    memset(y,16,off);memset(uv,128,off/2);
    for(int i=top;i<h-top;i++)memset(y+(size_t)i*stride+left,173,w-2*left);
    DscWfdPortrait bars={0};
    for(int i=0;i<3;i++)dsc_phone_mattes(&bars,y,uv,stride,w,h);
    assert(bars.trim==(left?left-6:0)&&bars.trim_y==(top?top-6:0));
    for(int angle=0;angle<360;angle+=90)for(int mode=0;mode<DSC_VIEW_COUNT;mode++){
        DscWfdProjection p=dsc_phone_layout(w,h,angle,bars.trim,bars.trim_y,mode);
        assert(p.w&&p.h&&!(p.trim&1)&&!(p.trim_y&1));
        assert(p.w+2*p.x==2048&&p.h+2*p.y==1536);
        if(mode==DSC_VIEW_ORIGINAL)assert(!p.trim&&!p.trim_y);
        else if(mode==DSC_VIEW_FILL||mode==DSC_VIEW_STRETCH)assert(p.w==2048&&p.h==1536);
        else assert(p.trim==bars.trim&&p.trim_y==bars.trim_y);
        if(mode==DSC_VIEW_FILL){
            int a=w-2*p.trim,b=h-2*p.trim_y;
            assert(abs(angle%180?4*a-3*b:3*a-4*b)<=16);
        }
        for(int i=0;i<=8;i++)for(int j=0;j<=8;j++){
            double u=i/8.,v=j/8.;
            double dx=angle==90?1-v:angle==180?1-u:angle==270?v:u;
            double dy=angle==90?u:angle==180?1-v:angle==270?1-u:v;
            double x=(p.x+dx*p.w)/2048.,z=(p.y+dy*p.h)/1536.;
            assert(dsc_wfd_unproject(&p,&x,&z));
            assert(fabs(x*w-p.trim-u*(w-2*p.trim))<1e-8&&fabs(z*h-p.trim_y-v*(h-2*p.trim_y))<1e-8);
        }
    }
    if(left){
        for(int row=h/2;row<h/2+4;row++){
            y[row*stride+1]=60;
            int detected=0;
            for(int phase=0;phase<4;phase++)detected+=!dsc_matte_watch(y,uv,stride,w,h,bars.trim,bars.trim_y,phase);
            assert(detected);y[row*stride+1]=16;
        }
    }
    y[stride+5]=56;dsc_phone_mattes(&bars,y,uv,stride,w,h);
    assert(!bars.trim&&!bars.trim_y);
    free(y);
}
int main(void){
    nested(1920,1080,660,100);nested(1280,720,0,112);
    nested(1080,1920,0,650);nested(1080,1920,64,700);
    nested(2048,1536,0,306);nested(928,2048,0,600);
    native_phones();
    projection(1280,720,0);projection(1920,1080,0);projection(640,480,0);
    phone(1280,720,405);phone(1280,720,324);phone(640,480,222);phone(1920,1080,498);
    phone(1920,1200,544);phone(2048,1536,696);
    assert(dsc_wfd_fits(67428,14336,1920,1080,4));
    assert(dsc_wfd_fits(67428,14336,1080,1920,4));
    assert(!dsc_wfd_fits(67427,14336,1080,1920,4));
    assert(dsc_wfd_fits(61440,12288,1920,1200,1));
    assert(dsc_wfd_fits(61440,12288,1200,1920,1));
    assert(!dsc_wfd_fits(61440,12288,1920,1200,4));
    assert(!dsc_wfd_fits(61440,12288,2048,1536,1));
    assert(dsc_wfd_fits(67072,12288,1536,2048,1));
    assert(!dsc_wfd_fits(67071,12288,1536,2048,1));
    /* 2-reference HEVC: 7 decoder surfaces; three more for rotation. */
    assert(dsc_mobile_decoder_fits(57856,12288,2048,1536,2));
    assert(!dsc_mobile_decoder_fits(57855,12288,1536,2048,2));
    assert(!dsc_mobile_fits(57856,12288,2048,1536,2));
    assert(dsc_mobile_fits(71680,12288,1536,2048,2));
    assert(!dsc_mobile_decoder_fits(90000,12288,2560,1440,1));
    assert(!dsc_mobile_decoder_fits(90000,12288,928,2048,5));
    assert(dsc_mobile_fits(53440,12288,928,2048,1));
    assert(!dsc_mobile_fits(53439,12288,928,2048,1));
    assert(dsc_mobile_fits(61440,12288,2048,928,3));
    assert(!dsc_mobile_fits(61440,12288,928,2048,4));
    assert(!dsc_mobile_fits(90000,12288,928,2048,-1));
    assert(!dsc_mobile_fits(90000,12288,928,2048,5));
    assert(!dsc_mobile_fits(90000,12288,2560,1440,1));
    assert(!dsc_wfd_fits(67427,14336,1920,1080,4));
    assert(dsc_wfd_fits(58248,14336,1920,1080,1));
    assert(!dsc_wfd_fits(58248,14336,1920,1080,2));
    assert(!dsc_wfd_fits(90000,8192,1920,1080,5));
    assert(!dsc_wfd_fits(90000,8192,1920,1088,1));
    assert(!dsc_wfd_room(20200,14000,3060)&&!dsc_wfd_room(13312,0,1));
    assert(!dsc_wfd_room(22491,4096,9180)&&dsc_wfd_room(22492,4096,9180));
    puts("WFD: portrait, four-way projection, immediate landscape restore and allocation checks passed");
    return 0;
}
