/* Compile only the bundled decoders. The media thread must never use LVGL's
 * global allocator. Memory is bounded before either decoder sees a raster. */
#include "lvgl.h"
#undef LV_USE_SJPG
#define LV_USE_SJPG 1
#include "../../vendor/lvgl/src/extra/libs/sjpg/tjpgd.c"
#undef LV_USE_SJPG
#define LV_USE_SJPG 0
typedef struct {
    unsigned width,height;
    uint16_t *data;
    const unsigned char *bytes;
    size_t left;
} PrinterImage;
static unsigned short print_rgb(const unsigned char *rgb){
    return ((rgb[0] & 248u) << 8) | ((rgb[1] & 252u) << 3) | (rgb[2] >> 3);
}
static size_t printer_read_jpeg(JDEC *jd,uint8_t *buf,size_t n){
    PrinterImage *i=jd->device;if(n>i->left)n=i->left;
    if(buf)memcpy(buf,i->bytes,n);
    i->bytes+=n;i->left-=n;return n;
}
static int printer_jpeg_block(JDEC *jd,void *data,JRECT *rect){
    PrinterImage *i=jd->device;const unsigned char *rgb=data;
    if(rect->right>=i->width||rect->bottom>=i->height)return 0;
    for(unsigned y=rect->top;y<=rect->bottom;y++){
        uint16_t *p=i->data+y*i->width+rect->left;
        for(unsigned x=rect->left;x<=rect->right;x++,rgb+=3)*p++=print_rgb(rgb);
    }
    return 1;
}
static int print_dimensions(unsigned w,unsigned h){return w>0&&h>0&&w<=1920&&h<=1280&&w*h<=1280u*960;}
static int sized_jpeg(PrinterImage *i,const unsigned char *bytes,size_t n,int photo){
    if(!bytes||n<32||n>(photo?4194304U:REPLY_MAX))return 0;
    if(bytes[0]==255&&bytes[1]==216){
        JDEC jd;unsigned char arena[8192];i->bytes=bytes;i->left=n;
        if(jd_prepare(&jd,printer_read_jpeg,arena,sizeof(arena),i)!=JDR_OK)return 0;
        int half=0;
        if(photo){
            if(!jd.width||!jd.height||jd.width>4608||jd.height>4608||jd.width*jd.height>16777216)return 0;
            while((jd.width>>half)>2048||(jd.height>>half)>2048||(jd.width>>half)*(jd.height>>half)>2097152)half++;
            if(!(jd.width>>half)||!(jd.height>>half))return 0;
        }else{
            if(!print_dimensions(jd.width,jd.height))return 0;
            half=jd.width>800||jd.height>600;
        }
        i->width=jd.width>>half;i->height=jd.height>>half;
        i->data=calloc(i->width*i->height,2);
        if(i->data&&jd_decomp(&jd,printer_jpeg_block,half)==JDR_OK){i->bytes=NULL;return 1;}
        free(i->data);i->data=NULL;return 0;
    }
    return 0;
}
static int desk_decode_jpeg(PrinterImage *i,const unsigned char *bytes,size_t n){return sized_jpeg(i,bytes,n,0);}
int desk_cast_picture(Desk *d,const unsigned char *jpeg,size_t size){
    PrinterImage frame={0};
    if(!sized_jpeg(&frame,jpeg,size,d->tv!=NULL))return 0;
    int ok=frame.width&&frame.height&&desk_renderer_cast(d,frame.data,(int)frame.width,(int)frame.height);
    free(frame.data);return ok;
}
