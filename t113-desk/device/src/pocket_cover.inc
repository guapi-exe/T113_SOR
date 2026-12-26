/* Decode once on page changes. Five RGB565 covers at most, including misses. */
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_MAX_DIMENSIONS 2048
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include "../../vendor/stb/stb_image.h"
uint16_t *desk_cover_decode(const uint8_t *bytes,size_t n,int width,int height){
    int w,h,comp;
    if(!bytes||n>1048576||n<32||!stbi_info_from_memory(bytes,(int)n,&w,&h,&comp)||w<1||h<1||
        w>2048||h>2048||w*h>1280*960)return NULL;
    uint8_t *image=stbi_load_from_memory(bytes,(int)n,&w,&h,&comp,4);if(!image)return NULL;
    int cw=w,ch=h;
    if(w*height>h*width)cw=h*width/height;else ch=w*height/width;
    uint16_t *out=malloc(width*height*sizeof(*out));
    if(out)for(int y=0;y<height;y++){
        uint8_t *row=image+4*(((h-ch)/2+y*ch/height)*w+(w-cw)/2);
        for(int x=0;x<width;x++){
            uint8_t *rgb=row+4*(x*cw/width);unsigned a=rgb[3];
            unsigned r=(rgb[0]*a+24*(255-a))/255,g=(rgb[1]*a+24*(255-a))/255,b=(rgb[2]*a+26*(255-a))/255;
            out[y*width+x]=(uint16_t)(((r&248)<<8)|((g&252)<<3)|(b>>3));
        }
    }
    stbi_image_free(image);return out;
}
static uint16_t *read_cover(DeskPocket *p,int index){
    static const char *extensions[]={".png",".jpg",".jpeg",".PNG",".JPG",".JPEG"};
    char path[DESK_PATH];PocketEntry *g=&p->games[index];
    if(g->root<0||snprintf(path,sizeof path,"%s/%s",p->path[g->root],g->name)>=DESK_PATH-6)return NULL;
    char *ext=strrchr(path,'.');if(!ext)return NULL;
    for(unsigned i=0;i<sizeof extensions/sizeof extensions[0];i++){
        strcpy(ext,extensions[i]);FILE *f=regular(path);long n;if(!f)continue;
        if(fseek(f,0,SEEK_END)||(n=ftell(f))<32||n>1048576||fseek(f,0,SEEK_SET)){fclose(f);continue;}
        uint8_t *bytes=malloc(n);uint16_t *pixels=NULL;
        if(read_all(f,bytes,n))pixels=desk_cover_decode(bytes,n,PK_COVER_W,PK_COVER_H);
        free(bytes);if(pixels)return pixels;
    }
    return NULL;
}
static void cover_clear(DeskPocket *p){
    for(int i=0;i<PK_ROWS;i++){free(p->covers[i].pixels);p->covers[i].pixels=NULL;p->covers[i].game=-1;}
    p->generation=(p->generation+1)&65535;
}
static void cover_page(DeskPocket *p){
    int cap=pocket_capacity(p),first=p->page*cap;
    for(int i=0;i<PK_ROWS;i++){
        int game=i<cap&&first+i<p->visible?p->order[first+i]:-1;
        if(game<PK_DEMOS)game=-1;
        if(p->covers[i].game==game)continue;
        free(p->covers[i].pixels);p->covers[i].pixels=game<0?NULL:read_cover(p,game);p->covers[i].game=game;
    }
}
