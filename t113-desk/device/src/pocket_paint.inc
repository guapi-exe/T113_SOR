/* Art is resolved at draw time; LVGL does not own pointers into a previous page. */
#include "pocket_art.h"

static void pocket_art_select(lv_obj_t *obj,const cJSON *n){
    unsigned i=(unsigned)dj_num(n,"revision",0);
    lv_obj_set_user_data(obj,(void *)(uintptr_t)(1+(i&255u)+(dj_bool(n,"feature",0)?256:0)+(unsigned)dj_num(n,"snapshot",0)*512));
    lv_obj_invalidate(obj);
}
static uint16_t pk_blend565(uint16_t front,uint16_t back,unsigned weight){
    uint32_t a=(front|((uint32_t)front<<16))&0x07e0f81fu;
    uint32_t b=(back |((uint32_t)back <<16))&0x07e0f81fu;
    uint32_t r=((a*weight+b*(32-weight)+0x02008010u)>>5)&0x07e0f81fu;
    return (uint16_t)(r|(r>>16));
}
/* Logical sprite 96 x 64. Shapes and palettes of the fallback are generated
 * in the same strip as the illustrations; no full-size thumbnail cache. */
static uint16_t pk_cartridge(int kind,int x,int y){
    static const uint16_t swatch[4][4]={
        {0x0925,0x1a6a,0x55d3,0xb7f4},{0x18e8,0x396f,0x93bf,0xed7b},
        {0x28e3,0x6265,0xf347,0xfe11},{0x08e6,0x11ed,0x2458,0x663e}};
    const uint16_t *c=swatch[kind];
    int u=x-52,v=y-13;
    uint16_t paper=(x+y/2>82||x+y/2<45)?c[0]:c[1];
    if((x-68)*(x-68)+(y-31)*(y-31)<625)paper=c[2];
    if((x+2*y)%91<3&&(v<-3||v>38||u<-5||u>37))paper=c[1];
    if(u<0||v<0||u>=33||v>=38||u-v>28)return (u>=3&&u<=35&&v>3&&v<=40)?0x1083:paper;
    if(u==32||v>=36)return 0x840f;
    if(!u||!v)return 0xffff;
    if(v>=4&&v<=9&&(u<9||u>22))return v&1?0x8c71:0xffff;
    if(u>=4&&u<28&&v>=12&&v<=31){
        if(u==4||u==27||v==12||v==31)return 0x4208;
        if(v>=28)return c[3];
        int f=(u-4)+(v-12)/2;
        return f<12?c[0]:f<17?c[1]:f<22?c[2]:c[3];
    }
    if(v>=33&&v<=35&&abs(u-16)<=35-v)return 0x8430;
    return 0xdedb;
}
static void pocket_art_draw(lv_event_t *event){
    lv_obj_t *obj=lv_event_get_target(event);
    Desk *d=lv_event_get_user_data(event);if(!d)return;
    unsigned key=(unsigned)(uintptr_t)lv_obj_get_user_data(obj)-1;
    int game=key&255,large=(key&256)!=0;DeskPocket *p=d->pocket;if(game>=PK_DEMOS&&(!p||game>=p->count))return;
    int slot=game<4?game:4+(int)p->games[game].kind;
    const uint16_t *cover=NULL;
    if(game>=4)for(int i=0;i<PK_ROWS;i++)if(p->covers[i].game==game)cover=p->covers[i].pixels;
    lv_area_t box,clip,part;lv_obj_get_coords(obj,&box);
    lv_disp_draw_buf_t *buf=lv_disp_get_draw_buf(lv_obj_get_disp(obj));
    if(!buf||!buf->buf_act||!_lv_area_intersect(&part,&box,lv_event_get_param(event))||!_lv_area_intersect(&clip,&part,&buf->area))return;
    const int w=lv_area_get_width(&box),h=lv_area_get_height(&box),pitch=lv_area_get_width(&buf->area);
    if(w<1||h<1)return;
    int radius=lv_obj_get_style_radius(obj,0);if(radius>h/2)radius=h/2;
    unsigned shot=key>>9;
    if(shot>=1&&shot<=4){
        if(!p)return;
        const PocketShot *saved=p->shots+shot-1;
        if(!p->details||p->shot_game!=game||saved->valid!=2)return;
        for(int y=clip.y1;y<=clip.y2;y++){
            int edge=y-box.y1;if(box.y2-y<edge)edge=box.y2-y;
            int inset=0;if(edge<radius){double k=radius-edge-.5;inset=radius-(int)lround(sqrt(radius*radius-k*k));}
            lv_color_t *dst=(lv_color_t*)buf->buf_act+(size_t)(y-buf->area.y1)*pitch+clip.x1-buf->area.x1;
            const uint16_t *row=saved->pixels+((y-box.y1)*PK_SHOT_H/h)*PK_SHOT_W;
            for(int x=clip.x1;x<=clip.x2;x++,dst++)if(x-box.x1>=inset&&box.x2-x>=inset)dst->full=row[(x-box.x1)*PK_SHOT_W/w];
        }
        return;
    }
    const int img_w=large?(w*79/100>h*3/2?w*79/100:h*3/2):w;
    const int img_h=img_w*2/3>h?img_w*2/3:h;
    const int origin=w-img_w;
    static const int anchor[]={18,24,70,16,50,50,50,50};
    static const uint16_t shade[]={0x08c4,0x10a4,0x18c4,0x10a5,0x0925,0x18e8,0x28e3,0x08e6};
    const int crop=(img_h-h)*anchor[slot]/100;
    const PocketArt *tile=slot<4?pk_art+slot:NULL;
    int sw=cover?PK_COVER_W:tile?PK_ART_W:96,sh=cover?PK_COVER_H:tile?PK_ART_H:64;
    int prev_y=-1,prev_cut=-1;
    for(int y=clip.y1;y<=clip.y2;y++){
        int inset=0,edge=y-box.y1;if(box.y2-y<edge)edge=box.y2-y;
        if(edge<radius){double k=radius-edge-.5;inset=radius-(int)lround(sqrt(radius*radius-k*k));}
        int x0=clip.x1-box.x1,x1=clip.x2-box.x1+1;
        if(x0<inset)x0=inset;if(x1>w-inset)x1=w-inset;if(x0>=x1)continue;
        int sy=(y-box.y1+crop)*sh/img_h;
        lv_color_t *dst=(lv_color_t*)buf->buf_act+(size_t)(y-buf->area.y1)*pitch+box.x1+x0-buf->area.x1;
        if(sy==prev_y&&inset==prev_cut){memcpy(dst,dst-pitch,(x1-x0)*sizeof(*dst));continue;}
        prev_y=sy;prev_cut=inset;
        int x=x0;
        if(large)while(x<x1&&x<origin){(dst++)->full=shade[slot];x++;}
        int sx=(x-origin)*sw/img_w;
        for(;x<x1;sx++){
            int stop=origin+((sx+1)*img_w+sw-1)/sw;if(stop>x1)stop=x1;
            if(stop<=x)continue;
            uint16_t color=cover?cover[sy*sw+sx]:tile?tile->colors[tile->image[sy*sw+sx]]:pk_cartridge(slot-4,sx,sy);
            if(large&&x*100<w*57){
                int mix=(x*100-w*21)*32/(w*36);
                if(mix<0)mix=0;
                /* Ease the seam into the dark caption area, including on RGB565. */
                unsigned fade=(unsigned)(mix*mix*(96-2*mix)+512)>>10;
                color=pk_blend565(color,shade[slot],fade);
            }
            while(x<stop){(dst++)->full=color;x++;}
        }
    }
}
