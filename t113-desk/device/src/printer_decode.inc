#undef LV_USE_PNG
#define LV_USE_PNG 1
#define LODEPNG_NO_COMPILE_ENCODER
#define LODEPNG_NO_COMPILE_DISK
#define LODEPNG_NO_COMPILE_ANCILLARY_CHUNKS
#define LODEPNG_MAX_ALLOC (6u*1024u*1024u)
#define lv_mem_alloc malloc
#define lv_mem_free free
#define lv_mem_realloc realloc
#include "../../vendor/lvgl/src/extra/libs/png/lodepng.c"
#undef lv_mem_alloc
#undef lv_mem_free
#undef lv_mem_realloc
#undef LV_USE_PNG
#define LV_USE_PNG 0

static int printer_decode(PrinterImage *i,const unsigned char *bytes,size_t n){
    if(!bytes||n<32||n>REPLY_MAX)return 0;
    if(bytes[0]==255&&bytes[1]==216)return desk_decode_jpeg(i,bytes,n);
    if(memcmp(bytes,"\x89PNG\r\n\x1a\n",8))return 0;
    unsigned w=lodepng_read32bitInt(bytes+16),h=lodepng_read32bitInt(bytes+20);
    if(!print_dimensions(w,h))return 0;
    unsigned char *rgba=NULL;
    if(lodepng_decode32(&rgba,&w,&h,bytes,n)||!rgba){free(rgba);return 0;}
    unsigned step=(w>800||h>600)?2:1;
    i->width=(w+step-1)/step;i->height=(h+step-1)/step;
    i->data=malloc(i->width*i->height*2);
    if(i->data)for(unsigned y=0;y<i->height;y++)for(unsigned x=0;x<i->width;x++){
        unsigned char *v=rgba+4*step*(y*w+x),alpha=v[3];
        for(unsigned j=0;j<3;j++)v[j]=(v[j]*alpha+241*(255-alpha))/255;
        i->data[y*i->width+x]=print_rgb(v);
    }
    free(rgba);return i->data!=NULL;
}
