#include "lvgl.h"
#include "wfd_media.h"
#include <wchar.h>
#if LV_USE_FREETYPE
#include <ft2build.h>
#include FT_FREETYPE_H
#endif
typedef struct {
    uint16_t *pixels;
    int h,angle;
#if LV_USE_FREETYPE
    FT_Face face;
#endif
} CastCanvas;
static void cast_pixel(CastCanvas *c,int x,int y,uint16_t color){
    if((unsigned)x>=CAST_PANEL_W||(unsigned)y>=(unsigned)c->h)return;
    int index=c->angle==90?x*c->h+c->h-1-y:c->angle==270?(CAST_PANEL_W-1-x)*c->h+y:
        c->angle==180?(c->h-1-y)*CAST_PANEL_W+CAST_PANEL_W-1-x:y*CAST_PANEL_W+x;
    c->pixels[index]=color;
}
static uint16_t cast_rgb(unsigned color){return (color>>8&0xf800)|(color>>5&0x7e0)|(color>>3&31);}
static void cast_label(CastCanvas *c,int baseline,const wchar_t *zh,const char *en,unsigned ink,unsigned paper){
    uint16_t shade[16];
    for(int i=0;i<16;i++){
        unsigned v=0;
        for(int j=0;j<=16;j+=8)v|=(((ink>>j&255)*i+(paper>>j&255)*(15-i))/15)<<j;
        shade[i]=cast_rgb(v);
    }
    int left=50;
#if LV_USE_FREETYPE
    if(c->face){
        while(*zh){
            if(FT_Load_Char(c->face,*zh++,FT_LOAD_RENDER|FT_LOAD_NO_BITMAP))continue;
            FT_GlyphSlot g=c->face->glyph;FT_Bitmap *bm=&g->bitmap;
            if(bm->pixel_mode!=FT_PIXEL_MODE_GRAY||bm->pitch<0)continue;
            for(unsigned y=0;y<bm->rows;y++)for(unsigned x=0;x<bm->width;x++){
                unsigned a=bm->buffer[(int)y*bm->pitch+x]>>4;
                if(a)cast_pixel(c,left+g->bitmap_left+x,baseline-g->bitmap_top+y,shade[a]);
            }
            left+=g->advance.x>>6;
        }
        return;
    }
#else
    (void)zh;
#endif
    /* Flash images without the CJK asset still have a usable built-in menu. */
    const lv_font_t *font=&lv_font_montserrat_28;
    for(;*en;en++){
        lv_font_glyph_dsc_t g;
        if(!lv_font_get_glyph_dsc(font,&g,*en,en[1]))continue;
        const uint8_t *bm=lv_font_get_glyph_bitmap(font,*en);
        if(bm&&g.bpp==4)for(int y=0;y<g.box_h;y++)for(int x=0;x<g.box_w;x++){
            int p=y*g.box_w+x,a=bm[p/2]>>(p%2?0:4)&15;
            if(a)cast_pixel(c,left+g.ofs_x+x,baseline-g.box_h-g.ofs_y+y,shade[a]);
        }
        left+=g.adv_w;
    }
}
static void cast_draw_panel(uint16_t *pixels,const Desk *d){
    DeskCastMenu m=d->cast_menu;
    CastCanvas c={.pixels=pixels,.h=cast_panel_height(m.rows),.angle=m.angle};
    int light=!strcmp(dj_str(d->settings,"theme","dark"),"light");
    unsigned paper=light?0xffffff:0x232325,ink=light?0x232322:0xefefee;
    unsigned muted=light?0x60605d:0xacacab,edge=light?0xc6c6c3:0x49494d;
    unsigned selected=light?0xdededd:0xdadad8;
    static const wchar_t *const ratio_zh[]={L"画面比例   ·   自动去黑边",L"画面比例   ·   等比裁切",L"画面比例   ·   拉伸铺满",L"画面比例   ·   原始画面"};
    static const char *const ratio_en[]={"View: Auto fit","View: Crop to fill","View: Stretch","View: Original"};
    unsigned ratio=(unsigned)m.view<4?(unsigned)m.view:0;
    static const wchar_t *const turn_zh[]={L"画面方向   ·   跟随屏幕",L"画面方向   ·   90°",L"画面方向   ·   180°",L"画面方向   ·   270°",L"画面方向   ·   0°"};
    static const char *const turn_en[]={"Rotate: Follow screen","Rotate: 90","Rotate: 180","Rotate: 270","Rotate: 0"};
    unsigned turn=(unsigned)d->cast_turn<5?(unsigned)d->cast_turn:0;
    const wchar_t *zh[]={L"返回画面",m.paused?L"继续播放":L"暂停播放",L"停止播放",L"退出投屏",ratio_zh[ratio],turn_zh[turn]};
    const char *en[]={"Return",m.paused?"Resume":"Pause","Stop playback","Exit cast",ratio_en[ratio],turn_en[turn]};
#if LV_USE_FREETYPE
    FT_Library lib=NULL;
    if(*d->font_path&&!FT_Init_FreeType(&lib)&&!FT_New_Face(lib,d->font_path,0,&c.face)){
        if(FT_Set_Pixel_Sizes(c.face,0,36)||!FT_Get_Char_Index(c.face,L'屏')){FT_Done_Face(c.face);c.face=NULL;}
    }
#endif
    for(int y=0;y<c.h;y++){
        int row=y-CAST_PANEL_TOP-m.focus*CAST_ROW;
        int dy=row<16?16-row:row>CAST_ROW-17?row-(CAST_ROW-17):0;
        int padding=CAST_INSET+12;
        while(padding>CAST_INSET&&(CAST_INSET+13-padding)*(CAST_INSET+13-padding)+dy*dy<=144)padding--;
        for(int x=0;x<CAST_PANEL_W;x++){
            int border=y<2||y>=c.h-2||x<2||x>=CAST_PANEL_W-2;
            unsigned color=border?edge:dy<=12&&x>=padding&&x<CAST_PANEL_W-padding?selected:paper;
            cast_pixel(&c,x,y,cast_rgb(color));
        }
    }
    int state=0,width=0,height=desk_tv_mirror_size(d,&width,&state);
    if(!height&&d->cast_avc){
        width=d->cast_touch.viewport.source_w;height=d->cast_touch.viewport.source_h;
        state=d->cast_touch.connected?WFD_READY:WFD_NO_INPUT;
    }
    if(height){
        const wchar_t *mode=state==WFD_READY?L"触控可用":state==WFD_DISABLED?L"反控已关闭":
            state==WFD_FAILED?L"反控未连接":state==WFD_NO_INPUT?L"仅镜像":L"协商反控中";
        const char *status=state==WFD_READY?"Touch":state==WFD_DISABLED?"Input off":
            state==WFD_FAILED?"Input failed":state==WFD_NO_INPUT?"View only":"Connecting";
        wchar_t zh_title[32];char en_title[32];
        swprintf(zh_title,32,L"%d × %d  ·  %ls",width,height,mode);
        snprintf(en_title,sizeof en_title,"%dx%d  /  %s",width,height,status);
        cast_label(&c,65,zh_title,en_title,muted,paper);
    }else cast_label(&c,65,d->tv?L"无线投屏":L"手机投屏",d->tv?"Wireless cast":"Phone mirror",muted,paper);
    for(int i=0;i<m.rows;i++){
        int action=cast_menu_action(&m,i);
        cast_label(&c,CAST_PANEL_TOP+i*CAST_ROW+61,zh[action],en[action],i==m.focus?0x232322:ink,i==m.focus?selected:paper);
    }
#if LV_USE_FREETYPE
    if(c.face)FT_Done_Face(c.face);
    if(lib)FT_Done_FreeType(lib);
#endif
}
