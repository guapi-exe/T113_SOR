/* Called with the display mutex held. Coordinates are native panel pixels. */
#include "font_blob.h"
static unsigned char *glyphs;
static const unsigned bg=0x1b1b1d,fg=0xefefee,muted=0xaaaaab,panel=0x242426,line=0x404043,sel=0xdadad8,selected_ink=0x242425;
struct menu_state { int valid;unsigned focus,mode,brightness,invert,profile,cap,hud,alpha,exiting; };
static const char *menu_labels[]={"有线副屏","无线副屏","背光亮度","滚轮方向","动态画质","帧率上限","性能监控","监控背景透明度","返回画面","退出副屏"};
static const char *profiles[]={"清晰","均衡","流畅","原画"},*hud_modes[]={"关闭","简洁","详细"};
static void option_label(unsigned item,unsigned value,char *s,size_t n){
    if(item==2)snprintf(s,n,"%u %%",value);
    else if(item==3)snprintf(s,n,"%s",value?"反向":"正向");
    else if(item==4)snprintf(s,n,"%s",profiles[value]);
    else if(item==5)snprintf(s,n,"%u FPS",rate_caps[value]);
    else if(item==6)snprintf(s,n,"%s",hud_modes[value]);
    else if(item==7)snprintf(s,n,"%u %%",transparency[value]);
}
static unsigned option_value(unsigned item){
    switch(item){case 2:return brightness;case 3:return invert;case 4:return profile;
      case 5:return cap_index;case 6:return hud;case 7:return alpha_index;default:return 0;}
}
static struct menu_state cached_menu,buffer_menu[2];
static void ui_canvas_release(void){
    if(canvas){free(canvas);canvas=NULL;}
    cached_menu.valid=0;
}
static int same_menu(struct menu_state a,struct menu_state b){
    return a.valid&&b.valid&&a.mode==b.mode&&a.brightness==b.brightness&&a.invert==b.invert&&
           a.profile==b.profile&&a.cap==b.cap&&a.hud==b.hud&&a.alpha==b.alpha&&a.exiting==b.exiting;
}
static uint16_t rgb(unsigned c){return ((c>>8)&0xf800)|((c>>5)&0x07e0)|((c>>3)&31);}
static void box(int x,int y,int w,int h,unsigned color){
    uint16_t v=rgb(color);
    for(int j=0;j<h;j++){uint16_t *p=canvas+(size_t)(y+j)*W+x;for(int i=0;i<w;i++)p[i]=v;}
}
static uint32_t next_char(const unsigned char **input){
    const unsigned char *s=*input;uint32_t c=*s++;
    if(c>=224){c=(c&15)<<12;c|=(*s++&63)<<6;c|=*s++&63;}
    else if(c>=192){c=(c&31)<<6;c|=*s++&63;}
    *input=s;return c;
}
static void label(int x,int y,const char *str,unsigned color,unsigned bg,int scale){
    const unsigned char *s=(const unsigned char*)str;
    while(*s){
        unsigned cp=next_char(&s);int lo=0,hi=FONT_COUNT;
        while(lo<hi){int mid=(lo+hi)/2;if(font_codes[mid]<cp)lo=mid+1;else hi=mid;}
        if(lo>=FONT_COUNT||font_codes[lo]!=cp){x+=24*scale;continue;}
        int advance=font_advances[lo];unsigned char *data=glyphs+(size_t)lo*FONT_W*FONT_H;
        unsigned mix[16];for(unsigned a=0;a<16;a++){
            unsigned r=(((color>>16)&255)*a+((bg>>16)&255)*(15-a))/15;
            unsigned g=(((color>>8)&255)*a+((bg>>8)&255)*(15-a))/15;
            unsigned b=((color&255)*a+(bg&255)*(15-a))/15;mix[a]=rgb((r<<16)|(g<<8)|b);
        }
        for(int j=0;j<FONT_H;j++)for(int i=0;i<FONT_W;i++){
            unsigned a=data[j*FONT_W+i];if(!a)continue;
            int dx=x+i*scale,dy=y+j*scale;if(dx<0||dy<0||dx+scale>W||dy+scale>H)continue;
            for(int yy=0;yy<scale;yy++)for(int xx=0;xx<scale;xx++)canvas[(size_t)(dy+yy)*W+dx+xx]=mix[a];
        }
        x+=advance*scale;
    }
}
static int text_width(const char *str){
    const unsigned char *s=(const unsigned char*)str;
    int width=0;
    while(*s){
        unsigned cp=next_char(&s);int lo=0,hi=FONT_COUNT;
        while(lo<hi){int mid=(lo+hi)/2;if(font_codes[mid]<cp)lo=mid+1;else hi=mid;}
        width+=(lo<FONT_COUNT&&font_codes[lo]==cp)?font_advances[lo]:24;
    }
    return width;
}
static void right_label(int right,int y,const char *text,unsigned ink,unsigned paper){
    label(right-text_width(text),y,text,ink,paper,1);
}
/* Scan only the small corner radius. The RGB565 canvas remains the only surface. */
static void round_box(int x,int y,int width,int height,int radius,unsigned color){
    box(x,y+radius,width,height-2*radius,color);
    for(int row=0;row<radius;row++){
        int dy=radius-row-1,dx=radius;
        while(dx*dx+dy*dy>radius*radius)dx--;
        int inset=radius-dx;
        box(x+inset,y+row,width-2*inset,1,color);
        box(x+inset,y+height-row-1,width-2*inset,1,color);
    }
}
static void draw_menu_row(unsigned i){
    int y=ROW_Y+i*ROW_STEP,focused=i==focus;
    unsigned paper=focused?sel:bg,ink=focused?selected_ink:fg;
    /* Clearing, drawing and partial presentation share [y-10, y-10+ROW_HEIGHT). */
    box(416,y-10,1520,ROW_HEIGHT,bg);
    if(focused)round_box(416,y-10,1520,ROW_HEIGHT,15,sel);
    label(452,y,menu_labels[i],ink,paper,1);
    if(i<=1)right_label(1896,y,i==mode?"使用中":"切换",focused?selected_ink:muted,paper);
    if(i==MENU_EXIT)right_label(1896,y,"返回卡片主页",focused?selected_ink:muted,paper);
    if(i>=2&&i<=7){
        char value[48];option_label(i,option_value(i),value,sizeof(value));
        right_label(1896,y,value,ink,paper);
    }
}
static void copy_scanout(uint8_t *dst,const uint8_t *src,size_t bytes){
#ifdef __ARM_NEON
    while(bytes>=64){
        uint8x16_t a=vld1q_u8(src),b=vld1q_u8(src+16),c=vld1q_u8(src+32),d=vld1q_u8(src+48);
        vst1q_u8(dst,a);vst1q_u8(dst+16,b);vst1q_u8(dst+32,c);vst1q_u8(dst+48,d);
        src+=64;dst+=64;bytes-=64;
    }
#endif
    if(bytes)memcpy(dst,src,bytes);
}
static void copy_rows(size_t dest,const uint16_t *src,int y,int h){
    while(h){
        int sy=src==shadow?(shadow_top+y)%H:y;
        int rows=(stride==W*2)?(h<H-sy?h:H-sy):1;
        copy_scanout(framebase+dest+y*stride,(const uint8_t*)(src+(size_t)sy*W),(size_t)rows*W*2);
        h-=rows;y+=rows;
    }
}
/* Tiles in the lossless desktop arrive in logical order. Write only the
 * affected physical span at 180 degrees; do not repan the same fb page. */
static void copy_reversed(uint16_t *dst,const uint16_t *src,int n){
#ifdef __ARM_NEON
    while(n>=8){
        n-=8;
        uint16x8_t v=vrev64q_u16(vld1q_u16(src+n));
        vst1q_u16(dst,vextq_u16(v,v,4));dst+=8;
    }
#endif
    while(n)*dst++=src[--n];
}
/* Read the logical image, including any wrapped scroll rows, and write
 * contiguous physical rows to fbdev. Letterbox portrait without stretching. */
static void oriented_rows(size_t dest,const uint16_t *src){
    uint16_t linebuf[W];int quarter=orientation!=180;
    if(quarter)memset(linebuf,0,sizeof(linebuf));
    for(int y=0;y<H;y++){
        if(!quarter){int sy=src==shadow?(shadow_top+H-1-y)%H:H-1-y;
            const uint16_t *row=src+(size_t)sy*W;copy_reversed(linebuf,row,W);
        }else{
            int sx=(2*y+1)*W/(2*H);if(orientation==270)sx=W-1-sx;
            for(int i=0;i<DSC_STREAM_WIDTH;i++){
                int sy=(2*i+1)*H/(2*DSC_STREAM_WIDTH);if(orientation==90)sy=H-1-sy;
                if(src==shadow){sy+=shadow_top;if(sy>=H)sy-=H;}
                linebuf[DSC_STREAM_LEFT+i]=src[(size_t)sy*W+sx];
            }
        }
        copy_scanout(framebase+dest+(size_t)y*stride,(const uint8_t*)linebuf,W*2);
    }
}
static int present(const uint16_t *pixels,struct menu_state next){
    int target=double_buffer?1-front:front;
    size_t dest=double_buffer?(size_t)target*H*stride+fbvar.xoffset*2:offset;
    struct menu_state old=buffer_menu[target];
    if(orientation)oriented_rows(dest,pixels);
    else if(same_menu(old,next)){
        if(old.focus!=next.focus){
            copy_rows(dest,pixels,ROW_Y-10+ROW_STEP*old.focus,ROW_HEIGHT);
            copy_rows(dest,pixels,ROW_Y-10+ROW_STEP*next.focus,ROW_HEIGHT);
        }
        partial_menus++;
    }else copy_rows(dest,pixels,0,H);
    unsigned target_y=double_buffer?(unsigned)target*H:fbvar.yoffset;
    /* Also covers the lossless refinement commit while VI is still up. */
    if(pixels==shadow)cursor_gate(CURSOR_RGB,orientation);
    if(native_scanout_present(fb_fd,target_y)<0){
        /* Do not advance front/cache or acknowledge a supposedly shown frame. */
        buffer_menu[target].valid=0;ui_error=1;
        fprintf(stderr,"native scanout failed stage=%d\n",native_scanout_error());return -1;
    }
    showing888=0;offset=dest;front=target;if(double_buffer)flips++;
    buffer_menu[target]=next;ui_error=0;return 0;
}
static int present_desktop(int full_colour){
    if(!full_colour)return present(shadow,(struct menu_state){0});
    cursor_gate(CURSOR_RGB,orientation);
    showing888=1; /* Includes a failed readback: retire the surface safely. */
    if(desktop_rgb_show()<0){ui_error=1;return -1;}
    ui_error=0;flips++;return 0;
}
static uint32_t desktop_crc(void){
    if(showing888&&rgb888)return crc32(0,rgb888,NPIX*3);
    uint32_t crc=0;
    for(int y=0;y<H;y++)crc=crc32(crc,(const uint8_t*)display_row(y),W*2);
    return crc;
}
static void page_header(void){
    label(112,52,"DSC",fg,bg,1);
    right_label(1936,52,"2048 × 1536",muted,bg);
    box(112,147,1824,2,line);
}
static void page_footer(const char *left,const char *right){
    box(112,1320,1824,2,line);
    label(112,1365,left,muted,bg,1);
    if(right)right_label(1936,1365,right,muted,bg);
}
static void render_page(void){
    box(0,0,W,H,bg);page_header();
    if(page==0){
        label(112,219,mode?"无线副屏":"有线副屏",fg,bg,1);
        round_box(112,412,1824,630,22,panel);
        label(170,503,connected?"等待首帧":"等待电脑连接",fg,panel,1);
        box(170,640,1708,2,line);
        label(170,704,"连接方式",muted,panel,1);
        right_label(1878,704,mode?"Wi-Fi":"USB",fg,panel);
        if(mode){
            char address[128];wifi_address(address,sizeof(address));
            label(170,830,"网络地址",muted,panel,1);
            const char *ip=strrchr(address,' ');
            right_label(1878,830,ip&&ip[1]?ip+1:address,fg,panel);
        }else{
            label(170,830,"连接端口",muted,panel,1);
            right_label(1878,830,"DATA",fg,panel);
        }
        page_footer("点按左上角或短按滚轮打开设置",NULL);
        return;
    }
    label(112,213,page==1?"副屏设置":menu_labels[page],fg,bg,1);
    if(page==1){
        static const struct {unsigned row;const char *name;} groups[]={
            {0,"连接"},{2,"设备"},{4,"画面"},{6,"监控"}
        };
        for(unsigned j=0;j<sizeof(groups)/sizeof(groups[0]);j++){
            int y=ROW_Y+groups[j].row*ROW_STEP;
            label(112,y,groups[j].name,muted,bg,1);
            box(112,y-17,1824,2,line);
        }
        box(112,ROW_Y+8*ROW_STEP-17,1824,2,line);
        for(unsigned i=0;i<MENU_ITEMS;i++)draw_menu_row(i);
        page_footer(exit_requested?"正在返回卡片主页…":"点按选项　滚轮选择确认","点左上角返回");
        return;
    }
    if(page==2){
        char value[24];snprintf(value,sizeof(value),"%u %%",edit);
        label(112,507,"背光亮度",muted,bg,1);right_label(1936,507,value,fg,bg);
        box(112,653,1824,12,line);
        box(112,653,(edit-BRIGHT_MIN)*1824/(BRIGHT_MAX-BRIGHT_MIN),12,sel);
        label(112,704,"5 %",muted,bg,1);right_label(1936,704,"100 %",muted,bg);
    }else{
        unsigned count=choice_count(page);
        const int x=112,width=1824,gap=12;
        int cell=(width-gap*((int)count-1))/(int)count;
        for(unsigned i=0;i<count;i++){
            int left=x+i*(cell+gap);
            unsigned selected=choice_value(page,i)==edit;
            char value[48];option_label(page,choice_value(page,i),value,sizeof(value));
            unsigned paper=selected?sel:panel,ink=selected?selected_ink:fg;
            round_box(left,470,cell,110,15,paper);
            label(left+(cell-text_width(value))/2,490,value,ink,paper,1);
        }
        const char *hint="";
        if(page==4){
            static const char *sizes[]={"动态图像 1920 × 1080","动态图像 1280 × 960","动态图像 1024 × 768","动态图像 2048 × 1536"};
            hint=sizes[edit];
            if(connected&&edit==profile&&(edit==0||edit==PROFILE_ORIGINAL)){
                if(video_width()==1440)hint="动态图像 1440 × 1080";
                if(video_width()==1920)hint=sizes[0];
            }
        }
        if(page==5)hint="限制变化画面的传输帧率";
        if(page==6)hint="详细模式显示帧时间曲线、处理器和传输速率";
        if(page==7)hint="数值越大，背景越透明";
        label(112,668,hint,muted,bg,1);
    }
    page_footer("点按保存","取消");
}
static void draw_ui(void){
    struct menu_state next={page==1,focus,mode,brightness,invert,profile,cap_index,hud,alpha_index,exit_requested};
    if(page||!connected||!have_frame){
        cursor_gate(CURSOR_OFF,orientation);
        monitor_hide();
    }
    if(!page&&connected&&have_frame){
        if(video_content){
            if(video_show()==0){showing888=0;cursor_gate(CURSOR_VIDEO,orientation);ui_canvas_release();}
            else ui_error=2; /* A recycled RGB cache cannot serve as fallback. */
            return;
        }
        if(present_desktop(content888)==0){video_hide();if(video_visible())ui_error=2;else ui_canvas_release();}return;
    }
    if(!canvas){
        canvas=malloc((size_t)W*H*2);cached_menu.valid=0;
        if(!canvas){ui_error=3;fprintf(stderr,"Menu canvas unavailable\n");return;}
    }
    if(same_menu(cached_menu,next)){
        if(cached_menu.focus!=focus){draw_menu_row(cached_menu.focus);draw_menu_row(focus);}
    }else render_page();
    cached_menu=next;if(present(canvas,next)==0){video_hide();if(video_visible())ui_error=2;}
}

