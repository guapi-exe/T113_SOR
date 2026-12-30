#include "desk.h"
#include "pocket_internal.h"
#include "desk_music.h"
#include "desk_printers.h"
#include "desk_printer_editor.h"
#include "screen_terminal.h"
#include "desk_clock.h"
#include "home_layout.h"
#include "motion_timing.h"
#include "expand_motion.h"
#include "touch_motion.h"
#include "lvgl.h"
#include "desk_icons.h"
#include "weather_coast.h"
#include "whale_assets.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef DESK_WITH_G2D
#include "native_g2d.h"
#endif
#ifdef __linux__
#include <fcntl.h>
#include <linux/fb.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif
typedef struct {
    char card[96];
    int focus,panel,dock,option,display,rotation,notice,touch;
    unsigned revision;
    int control,section,subpage;
    int metric,layer,later,hour;
    uint32_t day;
} ViewState;
typedef struct {
    MotionKind kind,last_kind;
    int hw,soft,playing,released,resume,valid,steps,last_steps,duration,rows,dx,dy,x,y,w,h;
    int from_x,from_y,dragging,drag_x,drag_target,preparing,lead_x,lead_y,feedback_seen,lead_playing,cache_hit;
    uint64_t drag_next,drag_started,drag_last_frame,drag_max_gap,drag_pending_since,drag_max_wait;
    unsigned drag_frames,drag_ticks,drag_starts,drag_handoffs;
    unsigned drag_claim_ms,drag_preview_ms,drag_commit_ms,drag_resampled;
    DeskPanSample pan;
    double release_speed;
    DeskPanTrack track;
    unsigned drag_filtered;
    int drag_pending;
    int drag_mode,drag_preview_dir,drag_lead,drag_lead_duration,grid_turn;
    uint64_t drag_begin_ms,drag_lead_start;
    int drag_margin,drag_warm;
    unsigned lead_frames;
    unsigned vsync_frames,sync_timeouts;
    unsigned batch_frames,batch_failures,serial_frames,submit_calls;
    int submit_errno;
    unsigned mapped_batch_frames,map_failures;
    uint64_t map_prepare_ms;
    int carousel,last_carousel,direction;
    int effect,last_effect,opening,last_opening,last_tab_dx,last_grid_direction;
    DeskLayerRect old_center,new_center,anchor,dock,last_anchor;
    double soft_phase,soft_from;
    uint64_t compose_max,compose_total;
    uint64_t lead_gap;
    uint64_t lead_next,feedback_ms,last_feedback_ms,last_detail_frame;
    unsigned finished,interrupted,failures;
    uint64_t start,last,next,prepared,gap,last_gap,last_duration,last_prepare,paint_begin,setup_done,build_ms,paint_ms,setup_ms;
    ViewState view,expand_origin;
} Motion;
typedef struct {unsigned first,count;lv_obj_t *parent;} WidgetSpan;
typedef struct {
    lv_obj_t *object;
    double x,target,velocity,width,target_width,opacity,target_opacity;
    uint64_t updated,next,last_frame,start,last_gap,max_gap,max_work,last_work,max_idle,last_idle;
    unsigned frames,last_frames,completed;
    int running;
} DockMotion;
typedef struct {
    lv_area_t from,area,target;
    lv_color_t ink;
    int visible,running,anchored,radius,stroke,opacity,from_opacity,duration;
    uint64_t start,next,last,gap,work;
    unsigned frames,completed,retargets,paints;
} GridFocus;
typedef struct {
    char id[129];lv_obj_t *object;
    double x,y,width,height,opacity,tx,ty,tw,th,to,vx,vy;
    double tab_from_x,tab_from_y;
    uint64_t updated,start;
    int valid,running,follow_tab;
} SelectionMotion;
typedef struct {
    lv_obj_t *root;
    cJSON *nodes;
    WidgetSpan *spans;
    int index,length;
    uint64_t used;
} SavedDeck;
typedef struct {uint64_t hash;lv_area_t bounds;} RasterNode;
enum {
    RASTER_SLOTS=12, MAX_RASTER_RUNS=131072, RASTER_RUN_BUDGET=786432,
    LIVE_PREVIEW_MS=20000, HOME_PREVIEW_MS=120000
};
typedef struct {
    ViewState view;
    uint32_t *runs;
    RasterNode *nodes;
    unsigned node_count;
    uint64_t layout,weather_pixels;
    int live_plot,has_music;unsigned music_epoch;
    unsigned count;
    uint64_t saved,used,widget_generation,key;
} RasterPage;
typedef struct IconImage {
    const lv_img_dsc_t *mask;
    lv_img_dsc_t *pixels;
    struct IconImage *next;
} IconImage;
#include "spark_motion.h"
enum { SPARK_SLOTS=12 };
typedef enum { PLOT_NONE, PLOT_LINE, PLOT_METER, PLOT_BARS, PLOT_RING } PlotKind;
/* A draggable slider and a live audio waveform already follow an input
 * clock. Do not animate over the top of a touch report or a beat. */
static PlotKind plot_kind(const cJSON *n){
    const char *type=dj_str(n,"type","");
    if(!strcmp(type,"sparkline"))return PLOT_LINE;
    if(!strcmp(type,"progress")&&!dj_get(n,"knobRadius"))
        return !strcmp(dj_str(n,"variant",""),"ring") ? PLOT_RING : PLOT_METER;
    if(!strcmp(type,"bars")&&!dj_bool(n,"centered",0)&&cJSON_GetArraySize(dj_get(n,"values"))<=SPARK_LIVE)return PLOT_BARS;
    return PLOT_NONE;
}
typedef struct {
    uint64_t page,id;
    int width,height,count;
    SparkPoint points[SPARK_LIVE];
} SparkSnapshot;
typedef struct SparkPlot SparkPlot;
typedef struct {
    SparkPlot *slots[SPARK_SLOTS],*retained[SPARK_SLOTS];
    int retain,retained_count,carry_allowed;
    SparkSnapshot recent[SPARK_SLOTS];
    unsigned cursor;
    int running;
    uint64_t start,next,last,gap,work,last_gap,last_work;
    unsigned frames,last_frames,completed;
} SparkBank;
#include "digit_motion.h"
typedef struct DigitRoll DigitRoll;
typedef struct {
    DigitRoll *slots[DIGIT_LIMIT];
    int count;
    uint64_t start,next;
} DigitBank;
#include "scroll_timing.inc"
/* Small decoded card backdrops are shared by LVGL objects, including cards
 * temporarily parked for swipe reversals. Never evict a live object's pixels. */
enum { PHOTO_SLOTS=16, PHOTO_LIMIT=2304*1024 };
typedef struct {
    uint16_t *pixels,*cols;
    int w,h,wide,tall,radius,refs;
    size_t bytes;uint64_t last_use;
    char key[128];
} CardPhoto;

#include "glyph_fallback.inc"
typedef struct Renderer {
    LaneTiming lane_timing;
    CardPhoto photos[PHOTO_SLOTS];unsigned photo_decodes;
    uint16_t *wall_pixels,wall_x[4096];
    char wall_key[128];int wall_w,wall_h,wall_width;
    unsigned wall_decodes;int motion_style;
    DigitBank digits;
    SparkBank plots;
    struct MusicPlot *music_plots;
    uint64_t music_due,music_last;
    struct LyricRoll *lyrics;
    unsigned lyric_rolls,lyric_frames,lyric_gap,music_epoch,painted_music_epoch;
    IconImage *icons;
    lv_obj_t *terminal_drawer,*lane,*lane_bar;
    int lane_flat;
    lv_disp_draw_buf_t draw;lv_disp_drv_t driver;lv_disp_t *display;
    lv_color_t *strip;uint16_t *pixels;
    uint16_t *shadow;
    RasterPage cache[RASTER_SLOTS];
    RasterPage *restored,*rebase;
    unsigned damage_repaints,unchanged_restores,validated_restores,deck_hits;
    int preview_validated;
    uint64_t cache_due,raster_serial,warm_due;
    unsigned cache_hits,cache_misses;
    int pending_native,force_native,snapshot_matches_widgets;
    uint64_t refine_due,last_refine,refine_delay,widget_generation;
    unsigned refinements;
    int staging,queued,boot_pending;
    int data_refresh_pending;
    uint64_t data_hold;
    uint64_t queued_ready_at;
    double pending_drag;
    ViewState queued_view;
    unsigned presents,present_failures,coalesced;
    uint64_t last_navigation;
    int width,height,physical_width,physical_height,rotation;
    double scale_x,scale_y;
    void *g2d;
    Motion motion;
    DockMotion dock;
    GridFocus ring;
    SelectionMotion selectors[12];
    int touch_navigation;
    uint64_t selector_start,selector_next,selector_last,selector_gap,selector_last_gap,selector_max_work;
    unsigned selector_frames,selector_last_frames,selector_completed;
    unsigned ui_vsync_frames,ui_pending,ui_presents,ui_saved;
    lv_obj_t *pet_root,*pet_gif,*pet_label;const lv_img_dsc_t *pet_source;
    struct {
        lv_obj_t *layer;
        uint64_t started, next;
        double x,y;
        int level,from,leaving;
    } cue;
    lv_obj_t *toast,*toast_progress;
    uint64_t toast_next;
    unsigned toast_id;
    uint64_t last_poll;int active,pet_visible,pet_playing;char pet_layout[100],pet_text[193];
    cJSON *previous_scene;
    lv_obj_t *home_deck;
    WidgetSpan spans[256];lv_obj_t *groups[5];
    SavedDeck saved_deck[2];
    int previous_rotation,previous_focus,previous_status;
    unsigned full_frames,partial_frames,skipped_frames;
    int note_size; double note_widths[96];
    uint64_t last_render_ms,max_render_ms;
#if LV_USE_FREETYPE
    /* Hidden home decks retain font pointers across incremental updates. Keep
     * every supported size stable for their entire lifetime. The glyph cache
     * remains bounded by lv_freetype_init(). */
    lv_ft_info_t fonts[249];int freetype;
#ifdef DSC_FT_FALLBACK
    DeskGlyphs glyphs;DeskFace faces[249];
#endif
#endif
#ifdef __linux__
    int fb;uint8_t *map;size_t map_size,stride,offset;
#endif
} Renderer;
static int initialized;
static void outgoing_feedback(Renderer *r);
static void start_playback(Renderer *r);
static RasterPage *find_raster(Renderer *r,ViewState v);
static lv_color_t color(const char *s){
    unsigned value=0;if(s&&*s=='#')sscanf(s+1,"%x",&value);
    lv_color_t pixel=lv_color_hex(value);
#if LV_COLOR_DEPTH == 16 && !LV_COLOR_16_SWAP
    unsigned red=value>>16,green=(value>>8)&255,blue=value&255;
    /* Near-neutral surfaces can acquire a green tint when RGB565 rounds
     * red and blue to the same five-bit value. Match the green level. */
    if(red==green&&blue>=red&&blue-red<=8&&pixel.ch.red==pixel.ch.blue)
        pixel.ch.green=(pixel.ch.red<<1)|(pixel.ch.red>>4);
#endif
    return pixel;
}
static int coordinate(double n){if(n<-8192)return -8192;if(n>8192)return 8192;return (int)lround(n);}

#if defined(__ARM_NEON) && LV_COLOR_DEPTH == 16
#include <arm_neon.h>
/* Transpose eight RGB565 rows into eight columns. Negative row/column
 * strides cover both quarter turns without a second reversal pass. */
static inline void turn8(const lv_color_t *p,int stride,uint16_t *dst,int out){
    uint16x8x2_t a[4];uint32x4x2_t b[4];
    for(int k=0;k<4;k++){
        const lv_color_t *s=p+2*k*stride;
        a[k]=vtrnq_u16(vld1q_u16(&s[0].full),vld1q_u16(&s[stride].full));
    }
    for(int i=0;i<2;i++)for(int k=0;k<2;k++)
        b[2*i+k]=vtrnq_u32(vreinterpretq_u32_u16(a[2*i].val[k]),vreinterpretq_u32_u16(a[2*i+1].val[k]));
    for(int j=0;j<4;j++){
        uint16x8_t lo=vreinterpretq_u16_u32(b[j%2].val[j/2]),hi=vreinterpretq_u16_u32(b[2+j%2].val[j/2]);
        vst1q_u16(dst+out*j,vcombine_u16(vget_low_u16(lo),vget_low_u16(hi)));
        vst1q_u16(dst+out*(j+4),vcombine_u16(vget_high_u16(lo),vget_high_u16(hi)));
    }
}
#endif
static void flush(lv_disp_drv_t *driver,const lv_area_t *area,lv_color_t *pixels){
    Renderer *r=(Renderer*)driver->user_data;int y,w=area->x2-area->x1+1;
    if(r->motion.preparing)outgoing_feedback(r);
    if(!r->rotation){
        for(y=area->y1;y<=area->y2;y++){
            const void *src=pixels+(size_t)(y-area->y1)*w;
            size_t off=(size_t)y*r->physical_width+area->x1;
            if(r->shadow)memcpy(r->shadow+off,src,(size_t)w*2);
            if(!r->staging)memcpy(r->pixels+off,src,(size_t)w*2);
#ifdef __linux__
            if(r->active&&r->map&&!r->g2d&&!r->motion.soft)
                memcpy(r->map+r->offset+(size_t)y*r->stride+area->x1*2,src,(size_t)w*2);
#endif
        }
        goto flushed;
    }
    /* A half turn reverses contiguous scanlines. Write the reversed row
     * straight to its final cached address, then copy once to scanout. */
    if(r->rotation==180){
        int left=r->physical_width-1-area->x2;
        for(y=area->y2;y>=area->y1;y--){
            size_t py=r->physical_height-1-y,off=py*r->physical_width+left;
            const lv_color_t *s=pixels+(size_t)(y-area->y1)*w;
            uint16_t *dst=(r->shadow?r->shadow:r->pixels)+off;
            int x=0;
#if defined(__ARM_NEON) && LV_COLOR_DEPTH == 16
            for(;x+8<=w;x+=8){
                uint16x8_t v=vrev64q_u16(vld1q_u16(&s[w-x-8].full));
                vst1q_u16(dst+x,vextq_u16(v,v,4));
            }
#endif
            for(;x<w;x++)dst[x]=s[w-1-x].full;
            if(!r->staging&&r->shadow)memcpy(r->pixels+off,dst,(size_t)w*2);
#ifdef __linux__
            if(r->active&&r->map&&!r->g2d&&!r->motion.soft)memcpy(r->map+r->offset+py*r->stride+left*2,dst,(size_t)w*2);
#endif
        }
        goto flushed;
    }
    /* Transpose a small block at a time. Walking an entire 2K column evicts
     * the row from L1 before the next pixel. Write only contiguous spans to
     * the display, including when LVGL submits a clipped damage rectangle. */
    int left=r->rotation==90?r->physical_width-1-area->y2:area->y1;
    int top=r->rotation==90?area->x1:r->physical_height-1-area->x2;
    int pw=area->y2-area->y1+1,ph=w;
    uint16_t tile[16][64];
    for(int row=0;row<ph;row+=16)for(int col=0;col<pw;col+=64){
        int nr=ph-row<16?ph-row:16,nc=pw-col<64?pw-col:64;
        {
            int right=r->rotation==90;
            int j=0;
#if defined(__ARM_NEON) && LV_COLOR_DEPTH == 16
            if(nr==16)for(;j+8<=nc;j+=8){
                const lv_color_t *s=pixels+(size_t)(right?pw-1-col-j:col+j)*w+(right?row:ph-row-nr);
                int step=right?w*-1:w;
                turn8(s,step,&tile[right?0:15][j],right?64:-64);
                turn8(s+8,step,&tile[right?8:7][j],right?64:-64);
            }
#endif
            for(;j<nc;j++){
                int sy=right?pw-1-col-j:col+j;
                const lv_color_t *src=pixels+(size_t)sy*w+(right?row:ph-row-nr);
                if(right)for(int i=0;i<nr;i++)tile[i][j]=src[i].full;
                else for(int i=0;i<nr;i++)tile[nr-1-i][j]=src[i].full;
            }
        }
        for(int i=0;i<nr;i++){
            int py=top+row+i,x=left+col;
            size_t off=(size_t)py*r->physical_width+x;
            if(r->shadow)memcpy(r->shadow+off,tile[i],nc*2);
            if(!r->staging)memcpy(r->pixels+off,tile[i],nc*2);
#ifdef __linux__
            if(r->active&&r->map&&!r->g2d&&!r->motion.soft)memcpy(r->map+r->offset+(size_t)py*r->stride+x*2,tile[i],nc*2);
#endif
        }
    }
flushed:
#ifdef DESK_WITH_G2D
    if(r->motion.playing&&r->motion.effect==DESK_LAYER_POPOVER&&r->motion.opening){
        DeskLayerRect dirty={area->x1,area->y1,w,area->y2-area->y1+1};
        desk_g2d_sync_dock(r->g2d,r->shadow,home_panel_rect(dirty,r->rotation,r->physical_width,r->physical_height));
    }
#endif
    lv_disp_flush_ready(driver);
}
int desk_renderer_init(Desk *d,const char *framebuffer,char *error){
    Renderer *r;
    if(framebuffer!=d->renderer_framebuffer)
        snprintf(d->renderer_framebuffer,sizeof(d->renderer_framebuffer),"%s",framebuffer?framebuffer:"");
#ifdef __linux__
    if(framebuffer&&*framebuffer){struct fb_var_screeninfo info;int probe=open(framebuffer,O_RDONLY|O_CLOEXEC);if(probe<0||ioctl(probe,FBIOGET_VSCREENINFO,&info)){if(probe>=0)close(probe);snprintf(error,DESK_ERR,"Cannot inspect framebuffer dimensions");return 0;}close(probe);if(info.xres<64||info.yres<64||info.xres>4096||info.yres>4096){snprintf(error,DESK_ERR,"Framebuffer dimensions exceed runtime limits");return 0;}d->width=(int)info.xres;d->height=(int)info.yres;}
#endif
    r=(Renderer*)calloc(1,sizeof(*r));if(!r)return 0;r->width=r->physical_width=d->width;r->height=r->physical_height=d->height;
    /* A taller cached strip walks the widget tree fewer times on a 2K panel. */
    unsigned rows=!d->headless&&d->height>=768?256:64;
    unsigned strip_pixels=(unsigned)(d->width>d->height?d->width:d->height)*rows;
    r->pixels=(uint16_t*)calloc((size_t)d->width*d->height,2);r->strip=calloc(strip_pixels,sizeof(*r->strip));
    if(!r->pixels||!r->strip){free(r->pixels);free(r->strip);free(r);snprintf(error,DESK_ERR,"Framebuffer allocation failed");return 0;}
#ifdef __linux__
    r->fb=-1;
    if(framebuffer&&*framebuffer){struct fb_var_screeninfo v;struct fb_fix_screeninfo f;if(!desk_display_acquire(d,error))goto fail;r->fb=open(framebuffer,O_RDWR|O_CLOEXEC);if(r->fb<0||ioctl(r->fb,FBIOGET_VSCREENINFO,&v)||ioctl(r->fb,FBIOGET_FSCREENINFO,&f)){snprintf(error,DESK_ERR,"Cannot inspect fbdev");goto fail;}if(v.xres!=(unsigned)d->width||v.yres!=(unsigned)d->height||v.bits_per_pixel!=16||v.red.offset!=11||v.green.offset!=5||v.blue.offset!=0){snprintf(error,DESK_ERR,"fbdev must be native RGB565 2048x1536");goto fail;}r->stride=f.line_length;r->offset=(size_t)v.yoffset*r->stride+v.xoffset*2;r->map_size=f.smem_len;if(r->stride<(size_t)d->width*2||r->offset+(d->height-1)*r->stride+d->width*2>r->map_size){snprintf(error,DESK_ERR,"Invalid fbdev stride/size");goto fail;}r->map=(uint8_t*)mmap(NULL,r->map_size,PROT_READ|PROT_WRITE,MAP_SHARED,r->fb,0);if(r->map==MAP_FAILED){r->map=NULL;snprintf(error,DESK_ERR,"fbdev mmap failed");goto fail;}}
#else
    if(framebuffer&&*framebuffer){snprintf(error,DESK_ERR,"fbdev requires Linux");goto fail;}
#endif
 #ifdef DESK_WITH_G2D
    if(d->use_g2d&&!d->headless){uint16_t *dma_screen=NULL;r->boot_pending=d->backlight_owned;
        if(d->tv_backend){
            /* Reuse the same display lock and the suppressed fbdev plane. */
            if(desk_g2d_tv_park(d->tv_backend,0,&dma_screen)){
                r->g2d=d->tv_backend;r->boot_pending=0;
            }else desk_g2d_close(d->tv_backend);
            d->tv_backend=NULL;
        }
        if(!r->g2d)r->g2d=desk_g2d_open(d->width,d->height,&dma_screen,r->boot_pending,error);
        if(r->g2d){
            if(d->width>=1600&&d->height>=1000)r->shadow=r->pixels;
            else free(r->pixels);
            r->pixels=dma_screen;
        }else fprintf(stderr,"%s\n",error);
    }
 #endif
    if(!initialized){lv_init();initialized=1;}
    lv_disp_draw_buf_init(&r->draw,r->strip,NULL,strip_pixels);
    lv_disp_drv_init(&r->driver);r->driver.hor_res=d->width;r->driver.ver_res=d->height;r->driver.draw_buf=&r->draw;r->driver.flush_cb=flush;r->driver.user_data=r;
    r->display=lv_disp_drv_register(&r->driver);if(!r->display){snprintf(error,DESK_ERR,"LVGL display allocation failed");goto fail;}
#if LV_USE_FREETYPE
    if(*d->font_path)r->freetype=lv_freetype_init(2,16,1024*1024);
#endif
    r->active=1;r->last_poll=desk_millis();d->renderer=r;d->renderer_suspended=0;return 1;
fail:d->renderer=r;desk_renderer_close(d);return 0;
}
static const lv_font_t *font_for(Desk *d,Renderer *r,int size,const char *text){
    const unsigned char *p=(const unsigned char*)text;
    /* Cache keys and loaded weights must use the same normalized size. */
    size=size<8?8:size>256?256:size;
#if LV_USE_FREETYPE
    if(r->freetype){
        lv_ft_info_t *font=&r->fonts[size-8];
        if(!font->font){
            font->name=d->font_path;
            font->weight=(uint16_t)size;
            font->style=FT_FONT_STYLE_NORMAL;
            if(!lv_ft_font_init(font))memset(font,0,sizeof(*font));
        }
#ifdef DSC_FT_FALLBACK
        if(font->font)return glyph_view(&r->faces[size-8],&r->glyphs,font->font,(unsigned)size);
#else
        if(font->font)return font->font;
#endif
    }
#else
    (void)d;(void)r;
#endif
    while(*p)if(*p++>=128)return &lv_font_simsun_16_cjk;
    if(size>=44)return &lv_font_montserrat_48;if(size>=34)return &lv_font_montserrat_40;if(size>=24)return &lv_font_montserrat_28;if(size>=17)return &lv_font_montserrat_20;return &lv_font_montserrat_14;
}
/* A single 24-unit editor font. Measure printable ASCII once per size, plus
 * the full-width CJK cell. Layout and hit-testing share these advances. */
cJSON *desk_renderer_note_widths(Desk *d){
#if LV_USE_FREETYPE
    Renderer *r=d->renderer;
    if(r && r->freetype && r->width>0 && r->height>0){
        int angle=desk_rotation(d);
        int w=(int)((angle==90||angle==270)?fmin(d->height,d->width):fmax(d->height,d->width));
        int size=coordinate(24.*w/1024.);
        if(size<8||size>256)return NULL;
        if(r->note_size!=size){
            const lv_font_t *font=font_for(d,r,size,"字");
            for(int i=0;i<96;i++){
                int advance=lv_font_get_glyph_width(font,i==95?0x5b57:32+i,0);
                r->note_widths[i]=advance*1024./w;
            }
            r->note_size=size;
        }
        return cJSON_CreateDoubleArray(r->note_widths,96);
    }
#else
    (void)d;
#endif
    return NULL;
}
static lv_obj_t *rectangle(lv_obj_t *screen,int x,int y,int w,int h,lv_color_t c,int radius,int opacity){lv_obj_t *obj=lv_obj_create(screen);lv_obj_remove_style_all(obj);lv_obj_set_pos(obj,x,y);lv_obj_set_size(obj,w>0?w:1,h>0?h:1);lv_obj_set_style_bg_color(obj,c,0);lv_obj_set_style_bg_opa(obj,(lv_opa_t)opacity,0);lv_obj_set_style_radius(obj,radius,0);lv_obj_clear_flag(obj,LV_OBJ_FLAG_SCROLLABLE);return obj;}
static void companion_overlay(Desk *d,Renderer *r){
    const cJSON *config=desk_companion_config(d);const char *state=desk_companion_animation(d),*text=desk_companion_bubble(d),*pos=dj_str(config,"position","bottom-right");const lv_img_dsc_t *source=!strcmp(state,"thinking")?&whale_think:!strcmp(state,"happy")?&whale_celebrate:!strcmp(state,"error")?&whale_error_spiral:&whale_idle;int visible=r->active&&!strcmp(dj_str(d->settings,"mode","cards"),"cards")&&d->display.state!=DESK_DISPLAY_OFF&&dj_bool(config,"enabled",0)&&(d->display.state!=DESK_DISPLAY_CLOCK||dj_bool(config,"showOnScreensaver",0));int size=(int)dj_num(config,"size",128),playing=visible&&dj_bool(config,"animation",1);char layout[100];const lv_font_t *font;
    if(!r->pet_root&&!visible)return;
    if(!r->pet_root){r->pet_root=lv_obj_create(lv_disp_get_layer_top(r->display));lv_obj_remove_style_all(r->pet_root);lv_obj_clear_flag(r->pet_root,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);r->pet_gif=lv_gif_create(r->pet_root);lv_img_set_pivot(r->pet_gif,0,0);lv_img_set_antialias(r->pet_gif,0);r->pet_label=lv_label_create(r->pet_root);lv_label_set_long_mode(r->pet_label,LV_LABEL_LONG_WRAP);lv_obj_set_style_text_color(r->pet_label,lv_color_white(),0);lv_obj_set_style_bg_color(r->pet_label,lv_color_hex(0x182430),0);lv_obj_set_style_bg_opa(r->pet_label,220,0);lv_obj_set_style_pad_all(r->pet_label,5,0);lv_obj_set_style_radius(r->pet_label,6,0);lv_label_set_text(r->pet_label,"");}
    font=font_for(d,r,16,text);if(lv_obj_get_style_text_font(r->pet_label,LV_PART_MAIN)!=font)lv_obj_set_style_text_font(r->pet_label,font,0);
    if(visible!=r->pet_visible){if(visible)lv_obj_clear_flag(r->pet_root,LV_OBJ_FLAG_HIDDEN);else lv_obj_add_flag(r->pet_root,LV_OBJ_FLAG_HIDDEN);r->pet_visible=visible;}
    if(r->pet_source!=source){lv_gif_set_src(r->pet_gif,source);lv_img_set_pivot(r->pet_gif,0,0);{lv_gif_t *gif=(lv_gif_t*)r->pet_gif;if(gif->gif){/* Pinned decoder starts with an opaque background. Compose first frame over transparent canvas. */memset(gif->gif->canvas,0,(size_t)gif->gif->width*gif->gif->height*3);gd_render_frame(gif->gif,gif->gif->canvas);lv_img_cache_invalidate_src(&gif->imgdsc);}}r->pet_source=source;r->pet_playing=-1;lv_timer_set_period(((lv_gif_t*)r->pet_gif)->timer,100);}
    if(playing!=r->pet_playing){if(playing)lv_timer_resume(((lv_gif_t*)r->pet_gif)->timer);else lv_timer_pause(((lv_gif_t*)r->pet_gif)->timer);r->pet_playing=playing;}
    snprintf(layout,sizeof(layout),"%d:%d:%d:%s",r->width,r->height,size,pos);if(strcmp(layout,r->pet_layout)){int w=size>220?size:220,h=size+74,x=strstr(pos,"right")?r->width-w-12:12,y=strstr(pos,"bottom")?r->height-h-48:12;if(x<0)x=0;if(y<0)y=0;lv_obj_set_pos(r->pet_root,x,y);lv_obj_set_size(r->pet_root,w,h);lv_obj_set_pos(r->pet_gif,(w-size)/2,74);lv_img_set_zoom(r->pet_gif,(uint16_t)(size*256/320));lv_obj_set_size(r->pet_label,w,68);strcpy(r->pet_layout,layout);}
    if(!dj_bool(config,"bubble",1))text="";if(strcmp(text,r->pet_text)){lv_label_set_text(r->pet_label,text);snprintf(r->pet_text,sizeof(r->pet_text),"%s",text);}if(*text)lv_obj_clear_flag(r->pet_label,LV_OBJ_FLAG_HIDDEN);else lv_obj_add_flag(r->pet_label,LV_OBJ_FLAG_HIDDEN);
}
/* JSON object member ordering can change between Lua VMs. Hash state by value
 * rather than serialization order, so merely moving focus does not slide a page. */
static uint32_t control_hash(const cJSON *v){
    if(!v)return 0;uint32_t h=(uint32_t)(v->type&255)*16777619u;
    if(cJSON_IsString(v)){for(const unsigned char *p=(const unsigned char*)v->valuestring;*p;p++)h=(h^*p)*16777619u;}
    else if(cJSON_IsNumber(v)){const unsigned char *p=(const unsigned char*)&v->valuedouble;for(size_t i=0;i<sizeof(double);i++)h=(h^p[i])*16777619u;}
    else for(const cJSON *p=v->child;p;p=p->next){uint32_t entry=control_hash(p),key=2166136261u;if(p->string)for(const unsigned char *k=(const unsigned char*)p->string;*k;k++)key=(key^*k)*16777619u;h=cJSON_IsObject(v)?h+((entry^key)*16777619u):(h^entry)*16777619u;}
    return h;
}
static ViewState current_view(Desk *d){
    ViewState v={0};
    v.notice=d->clock_notice_visible;v.display=d->display.state;v.rotation=desk_rotation(d);
    if(v.notice)return v;
    if(d->settings_ui){
        strcpy(v.card,"@settings");v.focus=1;v.option=d->home.option;v.touch=d->touch_navigation;
        v.control=v.section=(int)dj_num(d->frame,"settingsPage",0);
        v.subpage=(int)dj_num(d->frame,"networkPage",0);return v;
    }
    if(d->pocket){strcpy(v.card,"@pocket");v.focus=1;return v;}
    if(d->screen_terminal){
        strcpy(v.card,"@terminal");v.focus=1;v.option=d->home.option;v.touch=d->touch_navigation;
        return v;
    }
    snprintf(v.card,sizeof(v.card),"%s",dj_str(d->settings,"activeCardId",""));
    v.focus=d->focused;v.panel=d->home.panel;v.dock=d->home.dock;v.option=d->home.option;
    v.touch=d->touch_navigation;
    v.revision=d->home.detail_revision;
    if(!v.focus&&dj_bool(d->frame,"grid",0)){
        v.control=(int)dj_num(d->frame,"gridFocus",0);
        snprintf(v.card,sizeof(v.card),"@grid:%d",(int)dj_num(d->frame,"pagerIndex",0));return v;
    }
    if(v.focus&&!strcmp(v.card,"pc-monitor"))return v;
    if(!v.panel&&!strcmp(v.card,"ai-usage")){
        DeskCard *card=desk_find(d,v.card);
        v.control=(int)(control_hash(card?card->state:NULL)&0x7fffffff);
        const char *section=card?dj_str(card->state,"section","overview"):"overview";
        v.section=!strcmp(section,"trends")?1:!strcmp(section,"sources")?2:0;
    }
    if(!v.panel&&(!strcmp(v.card,"clock")||!strcmp(v.card,"system"))){
        DeskCard *card=desk_find(d,v.card);const cJSON *state=card?card->state:NULL;
        uint32_t section=control_hash(dj_get(state,"section"));
        uint32_t detail=control_hash(dj_get(state,!strcmp(v.card,"clock")?"editor":"metric"));
        /* Pages and editors transition; changing seconds, an alarm digit, or
         * wheel focus only updates the affected widgets. */
        v.control=(int)((section^((detail<<1)|(detail>>31)))&0x7fffffff);
        const char *name=dj_str(state,"section","");
        if(!strcmp(v.card,"clock")){
            v.section=!strcmp(name,"timer")?1:!strcmp(name,"stopwatch")?2:!strcmp(name,"alarms")?3:0;
            if(dj_get(state,"editor"))v.section+=100;
        }else v.section=!strcmp(name,"connection")?1:!strcmp(name,"device")?2:0;
    }
    if(v.focus&&!v.panel&&!strcmp(v.card,"weather")){
        const DeskCard *card=desk_find(d,v.card);
        const cJSON *s=card?card->state:NULL;
        const char *section=dj_str(s,"section","forecast");
        v.section=!strcmp(section,"metrics")?1:!strcmp(section,"calendar")?2:
            !strcmp(section,"location")?3:!strcmp(section,"computer")?4:
            !strcmp(section,"network")?5:!strcmp(section,"keys")?6:0;
        if(v.section==0){
            v.metric=(int)dj_num(s,"metric",1);v.layer=(int)dj_num(s,"layer",1);
            v.later=dj_bool(s,"later",0);v.hour=(int)dj_num(s,"hour",0);
            v.subpage=v.layer*100+v.metric*10+v.later;
        }else if(v.section==2){
            /* The displayed month can be implicit (Today) or clamped to the
             * available dates. The calendar's pick actions carry ISO dates. */
            const cJSON *a=dj_get(d->frame,"actions");
            for(const cJSON *p=a?a->child:NULL;p;p=p->next){
                if(strncmp(dj_str(p,"id",""),"pick",4))continue;
                int year,month;
                if(sscanf(dj_str(p,"label",""),"%4d-%2d-",&year,&month)==2)v.subpage=12*year+month;
                break;
            }
            v.day=control_hash(dj_get(s,"date"));
        }
        v.control=v.section+1;
    }
    if(v.focus&&!v.panel&&(!strcmp(v.card,"servers")||!strcmp(v.card,"smart-home")||!strcmp(v.card,"github"))){
        const DeskCard *card=desk_find(d,v.card);
        const cJSON *actions=dj_get(d->frame,"actions");
        for(const cJSON *a=actions?actions->child:NULL;a;a=a->next){
            if(cJSON_IsTrue(dj_get(a,"tabSelected")))break;
            if(cJSON_IsFalse(dj_get(a,"tabSelected")))v.section++;
        }
        v.control=(int)(control_hash(card?card->state:NULL)&0x7fffffff);
    }
    if(v.focus&&!v.panel&&!strcmp(v.card,"printers")){
        DeskCard *card=desk_find(d,v.card);
        const cJSON *state=card?card->state:NULL;
        /* Use the rendered rail as the single source of page order, just like
         * desk_card_swipe_tab. Other actions (including play) are not tabs. */
        const cJSON *actions=dj_get(d->frame,"actions");
        for(const cJSON *a=actions?actions->child:NULL;a;a=a->next){
            const cJSON *tab=dj_get(a,"tabSelected");
            if(cJSON_IsTrue(tab))break;
            if(cJSON_IsFalse(tab))v.section++;
        }
        if(d->printer_editor)v.section=64+desk_printer_editor_cloud(d);
        /* Subpages change on navigation only. Telemetry, progress, and the
         * camera stream can repaint without restarting a slide. */
        const char *tab=dj_str(state,"section","fleet");
        const char *pageKey=!strcmp(tab,"fleet")?"fleetPage":!strcmp(tab,"ams")?"amsPage":
            !strcmp(tab,"history")?"logPage":!strcmp(tab,"connection")?"discoveryPage":NULL;
        if(pageKey)v.subpage=(int)fmin(999,fmax(1,dj_num(state,pageKey,1)));
        if(!strcmp(tab,"fleet")){
            if(dj_get(state,"managePage"))v.subpage=30000+(int)fmin(999,fmax(1,dj_num(state,"managePage",1)));
            else v.subpage+=1000*(int)fmin(5,fmax(0,dj_num(state,"groupFilter",0)))
                +6000*dj_bool(state,"onlyRunning",0)+12000*dj_bool(state,"onlyIssues",0);
        }else if(!strcmp(tab,"camera"))v.subpage=dj_bool(state,"cover",0);
        else if(!strcmp(tab,"connection")&&dj_bool(state,"connectionDevice",0))v.subpage+=1000;
        uint32_t selected=control_hash(dj_get(state,"selected"));
        uint32_t confirm=control_hash(dj_get(state,"confirm"));
        v.control=(int)((selected^(confirm<<1)^((uint32_t)v.section<<20))&0x7fffffff);
    }
    if(v.focus&&!v.panel&&!strcmp(v.card,"notes")){
        DeskCard *card=desk_find(d,v.card);const cJSON *state=card?card->state:NULL;
        const char *section=dj_str(state,"section","all");
        v.section=!strcmp(section,"pinned")?1:!strcmp(section,"tasks")?2:!strcmp(section,"archive")?3:0;
        v.control=(int)((control_hash(state))&0x7fffffff);
    }
    /* Slider values redraw in place. The microphone switch changes selection. */
    if(v.panel==4)v.control=d->audio_enabled;
    if(v.panel==5)v.control=dj_bool(dj_get(d->settings,"idleClock"),"enabled",0);
    if(v.panel==6)v.control=dj_bool(d->settings,"encoderReversed",0)*2+dj_bool(d->settings,"carouselEnabled",0);
    if(v.panel==7){const cJSON *s=dj_get(d->settings,"secondaryDisplay");const char *p=dj_str(s,"profile","balanced");
        v.control=(int)dj_num(s,"fpsLimit",60)+(!strcmp(dj_str(s,"mode","wired"),"wireless")?100:0)+(!strcmp(p,"quality")?200:!strcmp(p,"fast")?400:!strcmp(p,"original")?600:0);}
    return v;
}
static MotionKind changed_view(ViewState a,ViewState b){
    if(a.notice!=b.notice||a.display!=b.display)return AMBIENT;
    if(a.rotation!=b.rotation||a.focus!=b.focus)return DETAIL;
    if(strcmp(a.card,b.card))return b.focus?DETAIL:PAGE;
    if(a.panel!=b.panel)return SHEET;
    if(a.focus&&b.focus&&(a.control!=b.control||a.subpage!=b.subpage||a.hour!=b.hour||a.day!=b.day))return CONTENT;
    if(a.dock!=b.dock||a.option!=b.option||a.control!=b.control||(b.focus&&a.revision!=b.revision))return SELECTION;
    return STILL;
}
static void reveal_frame(Renderer *r,double phase){
#ifdef __linux__
    Motion *m=&r->motion;
    if(m->effect==DESK_LAYER_EXPAND){
        /* fbdev has no independent scale plane. Wipe from/to the physical
         * tile bounds; each scanout pixel is copied once per flight. */
        double progress=m->soft_from+(1-m->soft_from)*phase;
        DeskLayerRect outer,inner;
        motion_expand_band(m->anchor,r->physical_width,r->physical_height,
                           m->soft_phase,progress,m->opening,&outer,&inner);
        m->soft_phase=progress;
        for(int y=outer.y;y<outer.y+outer.height;y++){
            uint8_t *row=r->map+r->offset+(size_t)y*r->stride;
            const uint16_t *src=r->pixels+(size_t)y*r->physical_width;
            int left=outer.x,right=left+outer.width;
            if(y>=inner.y&&y<inner.y+inner.height){
                if(inner.x>left)memcpy(row+2*left,src+left,(inner.x-left)*2);
                left=inner.x+inner.width;
            }
            if(right>left)memcpy(row+2*left,src+left,(right-left)*2);
        }
        return;
    }
    int limit=(int)lround((1-(1-phase)*(1-phase)*(1-phase))*r->physical_height);
    for(int y=m->rows;y<limit;y++)memcpy(r->map+r->offset+(size_t)y*r->stride,r->pixels+(size_t)y*r->physical_width,r->physical_width*2);
    m->rows=limit;
#else
    (void)r;(void)phase;
#endif
}
enum { UI_RING=1, UI_DOCK=2, UI_SELECT=4, UI_TOAST=8, UI_DIGITS=16, UI_PLOT=32, UI_SCROLL=64, UI_CUE=128, UI_MUSIC=256 };
#include "grid_focus.h"
/* Input is in logical display coordinates; G2D crops are in panel coordinates. */
static int portrait_angle(int a){return a==90||a==270;}
static int horizontal_sign(int a){return a==180||a==270?-1:1;}
static void motion_band(Renderer *r,Motion *m,int a,int top,int bottom){
    int portrait=portrait_angle(a),extent=portrait?r->physical_width:r->physical_height;
    int start=(a==90||a==180)?extent-bottom:top;
    m->x=portrait?start:0;m->y=portrait?0:start;
    m->w=portrait?bottom-top:r->physical_width;m->h=portrait?r->physical_height:bottom-top;
}
static void home_band(Renderer *r,Motion *m,int a){
    if(!strncmp(m->view.card,"@grid:",6)){
        DeskLayerRect band=home_grid_band(a,r->physical_width,r->physical_height);
        m->x=band.x;m->y=band.y;m->w=band.width;m->h=band.height;return;
    }
    if(portrait_angle(a)){
        HomeUpright p=home_upright(r->physical_height,r->physical_width);
        motion_band(r,m,a,(p.top-2)*r->physical_height/HOME_W,(p.links+p.link_h+2)*r->physical_height/HOME_W);
    }else motion_band(r,m,a,HOME_DECK_TOP*r->physical_height/HOME_H,HOME_DECK_BOTTOM*r->physical_height/HOME_H);
}
static void end_motion(Renderer *r,int interrupted){
    Motion *m=&r->motion;if(!m->kind)return;
#ifdef DESK_WITH_G2D
    if(m->playing||m->lead_playing){desk_g2d_stop(r->g2d);m->playing=m->lead_playing=0;}
    if(m->hw)desk_g2d_thaw(r->g2d);
#endif
    if(m->soft)reveal_frame(r,1);
    if(interrupted)m->interrupted++;
    else{m->finished++;m->last_steps=m->steps;m->last_gap=m->gap;m->last_duration=m->last-m->start;m->last_kind=m->kind;m->last_feedback_ms=m->feedback_ms;}
    m->hw=m->soft=m->preparing=0;m->kind=STILL;
    /* Let a quick reversal join the queued input before starting another
     * complete page transition at the end of the current blend. */
    if(r->queued&&!interrupted)r->queued_ready_at=desk_millis()+4;
}
static void snap_position(void *obj,int32_t x){lv_obj_set_x((lv_obj_t*)obj,(lv_coord_t)x);}
static void advance_drag(Renderer *r,uint64_t now){
#ifdef DESK_WITH_G2D
    Motion *m=&r->motion;
    if(!m->dragging||m->released||now<m->drag_next)return;
    /* Drain scanout events during a hold too. A late MOVE must not spend a
     * stale tick and then move a second time within the same refresh. */
    uint64_t stamp=now;
    int tick=m->drag_frames?desk_g2d_drag_tick(r->g2d,now,&stamp):1;
    if(!tick)return;
    if(tick>0&&m->drag_frames)m->drag_ticks++;
    if(!m->drag_pending)return;
    /* Never coast during a hold or project into an unavailable neighbour. */
    int x=m->drag_target,grid=m->drag_mode>=DESK_DRAG_NATIVE;
    if(tick>0&&m->pan.at&&x){
        int preview=m->drag_mode==DESK_DRAG_PREVIEW&&
            (m->drag_preview_dir==2||m->drag_preview_dir==(x<0?-1:1));
        int limit=grid?(preview?r->width:m->drag_margin):r->width/4;
        int sample=desk_pan_position(&m->pan,stamp,m->drag_x,r->width);
        if(abs(sample)<=limit&&sample!=x&&sample*x>0){x=sample;m->drag_resampled++;}
    }
    DeskPanTrack track=m->track;
    x=desk_pan_visual(&track,x,m->drag_x,grid,r->width);
    if(x!=m->drag_x){
        if(!desk_g2d_overlay(r->g2d,m->x,m->y,m->w,m->h,portrait_angle(r->rotation)?0:x,portrait_angle(r->rotation)?x:0,255)){
            m->failures++;return;
        }
        uint64_t submitted=desk_millis(),wait=submitted-m->drag_pending_since;
        if(wait>m->drag_max_wait)m->drag_max_wait=wait;
        if(!m->drag_frames){
            m->drag_commit_ms+=(unsigned)(submitted-now);
            m->drag_begin_ms+=submitted-now;
        }
        m->track=track;m->drag_x=x;
        if(m->drag_last_frame&&now-m->drag_last_frame>m->drag_max_gap)
            m->drag_max_gap=now-m->drag_last_frame;
        m->drag_last_frame=now;
        m->drag_frames++;
    }else m->drag_filtered++;
    m->drag_pending=0;
    m->drag_next=tick>0?now+3:motion_next(m->drag_started,now);
#else
    (void)r;(void)now;
#endif
}
#ifdef DSC_PHONE_VIDEO
void desk_renderer_tv(Desk *d,int compact){
    Renderer *r=d->renderer;
    if(!r||!r->active)return;
    desk_renderer_interrupt(d);
    if(!r->g2d)return;
    desk_renderer_forget_pages(d);
    if(!desk_g2d_tv(r->g2d,compact))return;
    if(compact){
        free(r->shadow);r->shadow=NULL;
    }else if(!r->shadow&&r->physical_width>=1600&&r->physical_height>=1000){
        /* interrupt/forget_pages force a full repaint before the next motion. */
        r->shadow=calloc((size_t)r->physical_width*r->physical_height,2);
    }
}
int desk_renderer_tv_park(Desk *d,int park){
    if(park){
        if(d->tv_backend)return 1;
        Renderer *r=d->renderer;
        if(!r||!r->active||!desk_g2d_tv_park(r->g2d,1,&r->pixels))return 0;
        d->tv_backend=r->g2d;r->g2d=NULL;
        desk_renderer_close(d);d->renderer_suspended=1;
        return 1;
    }
    if(!d->tv_backend)return 1;
    char error[DESK_ERR]={0};
    if(!desk_renderer_activate(d,1,error)){
        fprintf(stderr,"TV: cannot restore display: %s\n",error);return 0;
    }
    desk_renderer_tv(d,1);
    return 1;
}
int desk_renderer_phone(Desk *d,int hold){
    if(d->tv_backend)return desk_g2d_phone(d->tv_backend,hold);
    Renderer *r=d->renderer;
    return r&&r->active&&desk_g2d_phone(r->g2d,hold);
}
int desk_renderer_cast_menu(Desk *d){
    Renderer *r=d->renderer;
    return desk_g2d_cast_menu(d->tv_backend?d->tv_backend:r&&r->active?r->g2d:NULL,d);
}
#endif
void desk_renderer_interrupt(Desk *d){
    Renderer *r=d->renderer;if(!r||!r->active)return;
    r->ring.visible=r->ring.running=0;
    r->queued=0;r->queued_ready_at=0;r->pending_drag=0;
    end_motion(r,1);
#ifdef DESK_WITH_G2D
    if(r->g2d)desk_g2d_thaw(r->g2d);
#endif
    r->motion.drag_lead=r->motion.dragging=r->motion.released=r->motion.resume=0;
    if(r->home_deck){lv_anim_del(r->home_deck,snap_position);lv_obj_set_x(r->home_deck,0);}
    r->dock.running=0;r->dock.velocity=0;r->dock.object=NULL;
    memset(r->selectors,0,sizeof(r->selectors));
    r->staging=0;r->pending_native=0;r->restored=r->rebase=NULL;
    r->snapshot_matches_widgets=0;r->preview_validated=0;r->refine_due=r->cache_due=0;
    r->force_native=1;r->motion.valid=0;
}
void desk_renderer_deck_press(Desk *d){
#ifdef DESK_WITH_G2D
    Renderer *r=d->renderer;
    /* The previous page is already committed. Let its final coast settle
     * during touch slop rather than occupying the mixer until the next MOVE. */
    if(r&&r->motion.playing&&(r->motion.kind==PAGE||r->motion.kind==SNAP)){
        r->motion.drag_handoffs++;desk_g2d_expedite(r->g2d);
    }
#else
    (void)d;
#endif
}
#ifdef DESK_WITH_G2D
static DeskDragPreview grid_neighbors(Renderer *r,const cJSON *frame,uint64_t now){
    DeskDragPreview result={0};
    if(portrait_angle(r->rotation)||r->pet_visible||r->data_refresh_pending)return result;
    int pages=(int)dj_num(frame,"pagerCount",1),index=(int)dj_num(frame,"pagerIndex",0);
    if(pages<2)return result;
    for(int i=0;i<2;i++){
        int step=(i?-1:1)*horizontal_sign(r->rotation);
        ViewState v=r->motion.view;
        v.control=0; /* A touch preview never borrows a wheel focus ring. */
        snprintf(v.card,sizeof(v.card),"@grid:%d",(index+step+pages)%pages);
        RasterPage *page=find_raster(r,v);
        if(page&&(!page->has_music||page->music_epoch==r->music_epoch)&&now>=page->saved&&now-page->saved<=HOME_PREVIEW_MS)
            result.side[i]=(DeskDragPage){page->runs,page->count,page->key};
    }
    return result;
}
#endif
void desk_renderer_home_drag(Desk *d,double offset){
    Renderer *r=d->renderer;if(!r||!r->active)return;
    if(!r->home_deck&&!(r->g2d&&d->home.enabled&&!d->focused))return;
    Motion *m=&r->motion;int pos=coordinate(offset*r->width/1024.);
#ifdef DESK_WITH_G2D
    if(r->g2d){
        r->pending_drag=0;
        pos*=horizontal_sign(r->rotation);
        if(pos&&!m->dragging){
            /* Drag and popover use the same VI plane. Keep the latest finger
             * position until it is free, even if no more MOVE reports arrive. */
            if(m->kind!=STILL||r->queued){
                if(d->home.pressed&&d->home.gesture==4)r->pending_drag=offset;
                if(m->playing&&!(m->kind==SHEET&&!m->view.panel))desk_g2d_expedite(r->g2d);
                return;
            }
            grid_focus_settle(r);
            home_band(r,m,r->rotation);
            if(!r->shadow)return;
            uint64_t started=desk_millis();
            int pages=(int)dj_num(d->frame,"pagerCount",1);
            int grid=pages>1&&!strncmp(m->view.card,"@grid:",6);
            DeskDragPreview preview={0};
            if(grid){preview=grid_neighbors(r,d->frame,started);preview.direction=pos<0?-1:1;}
            m->drag_mode=desk_g2d_begin_drag(r->g2d,m->x,m->y,m->w,m->h,
                r->shadow[(size_t)m->y*r->physical_width+m->x],grid?&preview:NULL);
            if(!m->drag_mode)return;
            m->drag_starts++;m->drag_lead=0;m->drag_preview_dir=preview.direction;
            m->drag_ticks=0;m->drag_begin_ms=desk_millis()-started;
            m->drag_claim_ms=preview.claim_ms;m->drag_preview_ms=preview.preview_ms;m->drag_commit_ms=preview.commit_ms;
            m->dragging=1;m->released=0;m->drag_x=0;m->drag_margin=preview.margin;m->drag_warm=preview.warm;
            m->drag_started=m->drag_next=desk_millis();
            m->drag_frames=0;m->drag_last_frame=0;m->drag_max_gap=m->drag_max_wait=0;
            m->pan=(DeskPanSample){0};m->track=(DeskPanTrack){0};
            m->drag_pending=0;m->drag_resampled=m->drag_filtered=0;
        }
        if(m->dragging){
            if(pos||(d->home.pressed&&d->home.gesture==4&&!m->released)){
                /* With no cached neighbour, leave some of the current page on
                 * screen. Use progressive resistance instead of a hard stop. */
                if(m->drag_mode==DESK_DRAG_NATIVE||(m->drag_mode==DESK_DRAG_PREVIEW&&
                   m->drag_preview_dir!=2&&m->drag_preview_dir!=(pos<0?-1:1))){
                    double distance=fabs((double)pos),knee=m->drag_margin*.875;
                    if(distance>knee)pos=coordinate(copysign(knee+(distance-knee)/(1+(distance-knee)/(m->drag_margin-knee)),pos));
                }
                desk_pan_sample(&m->pan,pos,d->touch_sample_at);
                uint64_t arrived=desk_millis();
                if(!m->drag_pending)m->drag_pending_since=arrived;
                m->drag_target=pos;m->drag_pending=1;
                advance_drag(r,arrived);return;
            }
            if(!pos){
                m->kind=SNAP;m->effect=m->carousel=m->opening=0;m->cache_hit=0;m->lead_frames=0;m->lead_gap=0;m->hw=1;m->from_x=portrait_angle(r->rotation)?0:m->drag_x;m->from_y=portrait_angle(r->rotation)?m->drag_x:0;m->dx=m->dy=0;m->duration=100+abs(m->drag_x)*95/r->width;
                m->steps=0;m->gap=0;m->dragging=0;m->released=0;
                m->prepared=m->start=m->next=m->last=desk_millis();m->last_prepare=m->setup_ms=m->build_ms=m->paint_ms=0;m->feedback_seen=0;m->feedback_ms=0;start_playback(r);return;
            }
        }
    }
#endif
    if(!r->home_deck)return;
    lv_anim_del(r->home_deck,snap_position);
    if(pos){lv_obj_set_x(r->home_deck,pos);return;}
    /* MOVE and UP may share a single LVGL tick. A zero layout coordinate
     * does not mean that the last requested style position was zero. */
    int previous=lv_obj_get_x(r->home_deck);
    if(!previous){lv_obj_set_x(r->home_deck,0);return;}
    lv_anim_t a;lv_anim_init(&a);lv_anim_set_var(&a,r->home_deck);lv_anim_set_exec_cb(&a,snap_position);
    lv_anim_set_values(&a,previous,0);lv_anim_set_time(&a,145);lv_anim_set_path_cb(&a,lv_anim_path_ease_out);lv_anim_start(&a);
}
void desk_renderer_drop(Desk *d,int direction){
    Renderer *r=d->renderer;
    if(direction&&r&&r->motion.dragging){
        Motion *m=&r->motion;m->released=1;
#ifdef DESK_WITH_G2D
        /* Do not wait for the settings fsync and Lua before the first release
         * frame. This worker reads only the borrowed front and its own preview. */
        if(m->drag_mode>=DESK_DRAG_NATIVE&&desk_g2d_hold_page(r->g2d,m->x,m->y,m->w,m->h)){
            int sign=direction*horizontal_sign(r->rotation),vertical=portrait_angle(r->rotation);
            int cached=m->drag_mode==DESK_DRAG_PREVIEW&&(m->drag_preview_dir==2||m->drag_preview_dir==sign);
            /* A cold release must continue forward, never retreat to an
             * old fixed lead-in distance on the way to a full transition. */
            int end=sign*(cached?r->width-1:m->drag_margin);
            DeskLayerTransition lead={.x=m->x,.y=m->y,.width=m->w,.height=m->h,
                .from_x=vertical?0:m->drag_x,.from_y=vertical?m->drag_x:0,
                .to_x=vertical?0:end,.to_y=vertical?end:0,.opaque=1,.start=desk_millis(),
                .effect=DESK_LAYER_GRID,
                .duration=cached?(int)lround(228*sqrt(fabs((double)end-m->drag_x)/r->width)):205};
            if(lead.duration<95)lead.duration=95;
            lead.launch=desk_pan_launch(&m->pan,lead.start,end-m->drag_x,lead.duration);
            m->drag_lead=desk_g2d_play(r->g2d,&lead);m->drag_lead_start=lead.start;
            m->drag_lead_duration=cached?lead.duration:0;
        }
#endif
        return;
    }
    if(direction&&r&&!r->g2d&&r->home_deck){
        lv_anim_del(r->home_deck,snap_position);lv_obj_set_x(r->home_deck,0);return;
    }
    desk_renderer_home_drag(d,0);
}
void desk_renderer_handoff(Desk *d){
#ifdef DESK_WITH_G2D
    Renderer *r=d->renderer;if(!r||!r->active||!r->g2d||!d->home.enabled)return;
    end_motion(r,1);r->motion.dragging=r->motion.released=0;
    if(!desk_g2d_freeze(r->g2d,2))return;
    for(int i=1;i<=6;i++){desk_sleep(16);if(!desk_g2d_overlay(r->g2d,0,0,r->physical_width,r->physical_height,0,0,(unsigned)(255*i/6)))break;}
#else
    (void)d;
#endif
}
int desk_renderer_notify_fd(const Desk *d){
#ifdef DESK_WITH_G2D
    const Renderer *r=d->renderer;
    if(r&&r->active&&!d->cast_sequence&&r->motion.kind==STILL){
        const Motion *m=&r->motion;
        if(!m->dragging)return desk_g2d_ui_fd(r->g2d);
        /* Wake on the same scanout as the animation worker. Only arm the
         * descriptor if advance_drag can drain it, including after a hold. */
        if(!m->released&&desk_millis()>=m->drag_next)
            return desk_g2d_drag_fd(r->g2d);
    }
#else
    (void)d;
#endif
    return -1;
}
/* Only periodic scene work may yield to a plot. Do not include plots in
 * desk_renderer_animating(): doing so blocks input, sampling and navigation.
 * A stream of new targets cannot defer a periodic tick indefinitely. */
int desk_renderer_plot_busy(const Desk *d,uint64_t now){
    const Renderer *r=d->renderer;
    return r&&r->active&&r->plots.running&&!r->pending_native&&
        now>=r->plots.start&&now-r->plots.start<SPARK_DURATION_MS+34; /* let the final 30 Hz vsync land */
}
int desk_renderer_animating(Desk *d){
    Renderer *r=d->renderer;if(!r)return 0;
    for(int i=0;i<12;i++)if(r->selectors[i].object&&r->selectors[i].running)return 1;
    return d->scroll.dirty||d->scroll.coasting||d->home.gesture==DESK_DRAG_SCROLL||r->motion.kind!=STILL||r->motion.dragging||r->dock.running||r->ring.running;
}
int desk_renderer_defer_data(Desk *d){
    Renderer *r=d->renderer;if(!r||!desk_renderer_animating(d))return 0;
    r->data_refresh_pending=1;return 1;
}
/* The dock is an independent moving background behind fixed SVG icons/text.
 * Retarget the spring from its current position and velocity, including reversal. */
static void dock_target(Desk *d,Renderer *r,lv_obj_t *obj,const cJSON *n){
    DockMotion *m=&r->dock;double target=dj_num(n,"x",0)*r->scale_x;
    double opacity=255*fmax(0,fmin(1,dj_num(n,"opacity",1)));
    if(!m->object||d->headless||!r->active||!r->g2d||r->motion_style==2){
        m->object=obj;m->x=m->target=target;m->width=m->target_width=dj_num(n,"width",1)*r->scale_x;
        m->opacity=m->target_opacity=opacity;m->velocity=0;m->running=0;
        lv_obj_set_x(obj,(lv_coord_t)lround(target));lv_obj_set_width(obj,(lv_coord_t)lround(m->width));
        lv_obj_set_style_bg_opa(obj,(lv_opa_t)lround(opacity),0);return;
    }
    uint64_t now=desk_millis();
    if(m->opacity<1&&!m->running)m->x=target;
    if(opacity<1)target=m->x;
    m->object=obj;m->target=target;m->target_width=dj_num(n,"width",1)*r->scale_x;m->target_opacity=opacity;
    if(!m->running){m->start=m->updated=m->last_frame=now;m->next=now;m->frames=0;m->max_gap=m->max_work=m->max_idle=0;}
    m->running=1;
}
static void advance_dock(Renderer *r,uint64_t now,uint64_t sample){
    DockMotion *m=&r->dock;if(!m->running||!m->object||now<m->next)return;
    if(sample<=m->updated)return;
    if(m->frames&&sample-m->updated>m->max_idle)m->max_idle=sample-m->updated;
    double dt=motion_dt(sample,m->updated),omega=r->motion_style?58.:44.,decay=exp(-omega*dt);
    double distance=m->x-m->target,velocity=m->velocity+omega*distance;
    m->x=m->target+(distance+velocity*dt)*decay;m->velocity=(m->velocity-omega*velocity*dt)*decay;
    double mix=1-exp(-35*dt);
    m->width+=(m->target_width-m->width)*mix;m->opacity+=(m->target_opacity-m->opacity)*mix;
    int done=(fabs(m->x-m->target)<.45&&fabs(m->velocity)<8&&fabs(m->opacity-m->target_opacity)<1)||now-m->start>1500;
    if(done){m->x=m->target;m->width=m->target_width;m->opacity=m->target_opacity;m->velocity=0;}
    lv_disp_set_default(r->display);lv_obj_set_x(m->object,(lv_coord_t)lround(m->x));
    lv_obj_set_width(m->object,(lv_coord_t)lround(m->width));lv_obj_set_style_bg_opa(m->object,(lv_opa_t)lround(m->opacity),0);
    r->ui_pending|=UI_DOCK;
    uint64_t finished=desk_millis();if(m->frames&&finished-m->last_frame>m->max_gap)m->max_gap=finished-m->last_frame;
    if(finished-now>m->max_work)m->max_work=finished-now;
    m->last_frame=finished;m->updated=sample;m->frames++;
    m->next=motion_next(m->start,now);
    if(done){m->running=0;m->last_frames=m->frames;m->last_gap=m->max_gap;m->last_work=m->max_work;m->last_idle=m->max_idle;m->completed++;}
}
#include "selection_motion.h"
/* Give input a visible response while LVGL constructs the incoming page. The
 * old snapshot stays opaque over the content being redrawn underneath it. */
static void outgoing_feedback(Renderer *r){
#ifdef DESK_WITH_G2D
    Motion *m=&r->motion;
    if(!m->hw||m->kind==CONTENT||m->effect==DESK_LAYER_TABS||m->effect==DESK_LAYER_GRID||m->lead_playing||(!m->dx&&!m->dy))return;
    uint64_t now=desk_millis();
    if(now<m->lead_next)return;
    m->lead_next=now+16;
    double t=fmin(1.0,(now-m->setup_done+12)/150.0);
    double offset=(1.0-(1.0-t)*(1.0-t))*.18;
    int x=m->from_x+(int)lround((m->dx-m->from_x)*offset);
    int y=m->from_y+(int)lround((m->dy-m->from_y)*offset);
    if(x==m->lead_x&&y==m->lead_y)return;
    if(desk_g2d_overlay(r->g2d,m->x,m->y,m->w,m->h,x,y,255)){
        m->lead_x=x;m->lead_y=y;
        if(!m->feedback_seen){m->feedback_ms=desk_millis()-m->prepared;m->feedback_seen=1;}
    }
#else
    (void)r;
#endif
}
/* Keep lossless native pixels of recently visited pages. Cards update from
 * live state once navigation settles; the cache never touches storage. */
static int cacheable(ViewState v){
    return !(v.focus&&(!strcmp(v.card,"servers")||!strcmp(v.card,"smart-home")||!strcmp(v.card,"github")||!strcmp(v.card,"printers")))&&!v.notice&&v.display==DESK_DISPLAY_ACTIVE&&!v.dock&&!v.panel&&strcmp(v.card,"@settings")&&strcmp(v.card,"@terminal");
}
static int same_page(ViewState a,ViewState b){
    return a.rotation==b.rotation&&a.notice==b.notice&&a.focus==b.focus&&a.control==b.control&&a.subpage==b.subpage
        &&(!a.focus||(a.revision==b.revision&&a.touch==b.touch&&a.option==b.option))&&!strcmp(a.card,b.card);
}
static RasterPage *find_raster(Renderer *r,ViewState v){
    for(int i=0;i<RASTER_SLOTS;i++)
        if(r->cache[i].runs&&same_page(r->cache[i].view,v))return &r->cache[i];
    return NULL;
}
static uint64_t hash_bytes(uint64_t h,const void *data,size_t len){
    const unsigned char *p=data;
    for(size_t i=0;i<len;i++)h=(h^p[i])*UINT64_C(1099511628211);
    return h;
}
static uint64_t hash_item(uint64_t h,const cJSON *v){
    int type=v->type&255;h=hash_bytes(h,&type,sizeof(type));
    if(v->string)h=hash_bytes(h,v->string,strlen(v->string)+1);
    if(cJSON_IsNumber(v))h=hash_bytes(h,&v->valuedouble,sizeof(v->valuedouble));
    else if(cJSON_IsString(v)&&v->valuestring)h=hash_bytes(h,v->valuestring,strlen(v->valuestring)+1);
    else for(const cJSON *p=v->child;p;p=p->next)h=hash_item(h,p);
    return h;
}
static uint64_t raster_layout(const cJSON *scene){
    uint64_t h=UINT64_C(14695981039346656037);
    for(const cJSON *p=scene->child;p;p=p->next){
        const char *key=p->string;
        /* The nodes already describe all pixels of the indicator and dock.
         * Their logical selection does not change the coordinate system. */
        if(strcmp(key,"nodes")&&strcmp(key,"pagerIndex")&&strcmp(key,"pagerCount")&&strcmp(key,"dockSelection"))h=hash_item(h,p);
    }
    return h;
}
static int music_channel(const cJSON *n);
static int raster_matches_scene(const RasterPage *page,const cJSON *scene){
    if(!page||!page->nodes||page->layout!=raster_layout(scene))return 0;
    const cJSON *nodes=dj_get(scene,"nodes");
    unsigned i=0;
    for(const cJSON *v=nodes->child;v;v=v->next,i++){
        if(music_channel(v)||i>=page->node_count||page->nodes[i].hash!=hash_item(UINT64_C(14695981039346656037),v))return 0;
    }
    return i==page->node_count;
}
/* Use logical bounds even for presently empty bars: shrinking a bar needs to
 * restore all the pixels that belonged to its previous height. */
static lv_area_t raster_bounds(Renderer *r,const cJSON *n){
    int x=coordinate(dj_num(n,"x",0)*r->scale_x),y=coordinate(dj_num(n,"y",0)*r->scale_y);
    int w=coordinate(dj_num(n,"width",r->width/r->scale_x-dj_num(n,"x",0))*r->scale_x);
    int h=coordinate(dj_num(n,"height",40)*r->scale_y);
    int padding=3+coordinate(fmax(dj_num(n,"strokeWidth",2),dj_num(n,"knobRadius",0)*fmin(r->scale_x,r->scale_y)));
    lv_area_t box={x+(w<0?w:0)-padding,y+(h<0?h:0)-padding,
                   x+(w>0?w:0)+padding,y+(h>0?h:0)+padding};
    return box;
}
static int plot_points(const cJSON *n,int w,int h,SparkPoint *points);
static uint64_t spark_id(const cJSON *v){
    const char *id=dj_str(v,"id","");
    const char *ink=dj_str(v,"color","");
    uint64_t h=hash_bytes(UINT64_C(14695981039346656037),id,strlen(id));
    return hash_bytes(h,ink,strlen(ink))^(uint64_t)plot_kind(v);
}
/* A small ring for the last visible traces, independent of the full raster
 * cache. A recycled slot simply means this chart binds directly to live data. */
static void remember_plot(Renderer *r,RasterPage *page,const cJSON *v){
    if(music_channel(v)){page->live_plot=1;return;}
    if(!plot_kind(v))return;
    page->live_plot=1;
    if(cJSON_GetArraySize(dj_get(v,"values"))>SPARK_LIVE)return;
    SparkSnapshot *s=&r->plots.recent[r->plots.cursor++%SPARK_SLOTS];
    s->id=spark_id(v);s->page=page->key;
    s->width=coordinate(dj_num(v,"width",0)*r->scale_x);
    s->height=coordinate(dj_num(v,"height",0)*r->scale_y);
    s->count=plot_points(v,s->width,s->height,s->points);
}
static void remember_raster_nodes(Renderer *r,RasterPage *page){
    const cJSON *scene=r->previous_scene;
    if(!scene||r->pet_visible)return;
    const cJSON *nodes=dj_get(scene,"nodes");
    unsigned n=(unsigned)cJSON_GetArraySize(nodes);
    if(!n||n>256)return;
    /* A grid page need not have music as its selected card. Mark it from
     * its actual widgets, even if the node-index allocation fails. */
    for(const cJSON *v=nodes->child;v;v=v->next){
        if(!strcmp(dj_str(v,"id",""),"home-music-song")||!strcmp(page->view.card,"music")){
            page->has_music=1;page->music_epoch=r->painted_music_epoch;break;
        }
    }
    page->nodes=calloc(n,sizeof(*page->nodes));if(!page->nodes)return;
    page->node_count=n;page->layout=raster_layout(scene);
    unsigned i=0;
    for(const cJSON *v=nodes->child;v;v=v->next,i++){
        page->nodes[i].hash=hash_item(UINT64_C(14695981039346656037),v);
        page->nodes[i].bounds=raster_bounds(r,v);
        remember_plot(r,page,v);
    }
}
/* Lua object keys have no stable iteration order. Hash each node by value,
 * in paint order; an invisible encoder focus never changes a touch frame. */
static uint64_t weather_pixels(const cJSON *scene){
    uint64_t sig=UINT64_C(14695981039346656037);
    const char *keys[]={"width","height","background"};
    for(int i=0;i<3;i++)sig=hash_item(sig,dj_get(scene,keys[i]));
    const cJSON *nodes=dj_get(scene,"nodes");
    for(const cJSON *n=nodes?nodes->child:NULL;n;n=n->next){
        if(!strcmp(dj_str(n,"motion",""),"action-focus"))continue;
        uint32_t part=control_hash(n);
        sig=hash_bytes(sig,&part,sizeof(part));
    }
    return sig;
}
static void unpack_raster(Renderer *r,const RasterPage *page){
    uint16_t *dst=r->shadow;
    for(unsigned i=0;i<page->count;i++){
        uint32_t run=page->runs[i];unsigned n=run>>16;uint16_t value=(uint16_t)run;
        for(unsigned j=0;j<n;j++)dst[j]=value;
        dst+=n;
    }
}
static void save_raster(Renderer *r,ViewState v,uint64_t now){
    if(r->lane||r->toast||r->plots.running||r->digits.count||r->lyrics||(r->ui_pending&UI_MUSIC))return;
    if(!r->shadow||r->pending_native||r->pet_visible||r->dock.running||r->ring.running||!cacheable(v))return;
    RasterPage *slot=find_raster(r,v);
    if(slot&&slot->widget_generation==r->widget_generation){
        slot->saved=slot->used=now;return;
    }
    if(slot&&(!slot->has_music||slot->music_epoch==r->music_epoch)&&now-slot->saved<1500)return;
    size_t pixels=(size_t)r->physical_width*r->physical_height;
    unsigned count=0,capacity=4096;
    uint32_t *runs=malloc(capacity*sizeof(*runs));
    if(!runs)return;
    for(size_t i=0;i<pixels;){
        uint16_t value=r->shadow[i];size_t first=i++;
        size_t end=first+65535;if(end>pixels)end=pixels;
        while(i<end&&r->shadow[i]==value)i++;
        if(count==capacity){
            if(capacity==MAX_RASTER_RUNS){free(runs);return;}
            capacity*=2;
            uint32_t *larger=realloc(runs,capacity*sizeof(*runs));
            if(!larger){free(runs);return;}
            runs=larger;
        }
        runs[count++]=((uint32_t)(i-first)<<16)|value;
    }
    if(!slot){
        slot=&r->cache[0];
        for(int i=0;i<RASTER_SLOTS;i++){
            if(!r->cache[i].runs){slot=&r->cache[i];break;}
            if(r->cache[i].used<slot->used)slot=&r->cache[i];
        }
    }
    /* A detailed portrait may need more runs than a simple clock. Share the
     * previous 3 MiB cap across pages rather than rejecting a large page. */
    unsigned used=count;
    for(int i=0;i<RASTER_SLOTS;i++)if(&r->cache[i]!=slot)used+=r->cache[i].count;
    while(used>RASTER_RUN_BUDGET){
        RasterPage *oldest=NULL;
        for(int i=0;i<RASTER_SLOTS;i++){
            RasterPage *p=&r->cache[i];
            if(p!=slot&&p->runs&&(!oldest||p->used<oldest->used))oldest=p;
        }
        if(!oldest){free(runs);return;}
        used-=oldest->count;free(oldest->runs);free(oldest->nodes);*oldest=(RasterPage){0};
    }
    uint32_t *compact=realloc(runs,count*sizeof(*runs));
    free(slot->nodes);free(slot->runs);
    *slot=(RasterPage){.view=v,.runs=compact?compact:runs,.count=count,.saved=now,
        .used=now,.widget_generation=r->widget_generation,.key=++r->raster_serial};
    if(v.focus&&v.touch&&v.section<3&&!strcmp(v.card,"weather")&&r->previous_scene)
        slot->weather_pixels=weather_pixels(r->previous_scene);
    remember_raster_nodes(r,slot);
}
static int show_raster(Renderer *r,ViewState v,uint64_t now){
    if(!r->shadow||r->pet_visible||!cacheable(v))return 0;
    RasterPage *page=find_raster(r,v);
    if(!page||(page->has_music&&page->music_epoch!=r->music_epoch))return 0;
    uint64_t age=now-page->saved;
    /* Reuse only a short absence we can bridge with the retained samples. */
    if(age>(page->live_plot?6000:v.focus?LIVE_PREVIEW_MS:HOME_PREVIEW_MS))return 0;
    unpack_raster(r,page);
    if(!r->staging)memcpy(r->pixels,r->shadow,(size_t)r->physical_width*r->physical_height*2);
    /* If we navigated back before the intermediate page rebuilt its widgets,
     * the restored pixels and the retained LVGL tree are still the same frame. */
    r->snapshot_matches_widgets=r->previous_scene&&page->widget_generation==r->widget_generation;
    r->refine_delay=page->live_plot||age>LIVE_PREVIEW_MS?75:450;
    r->restored=page;r->preview_validated=0;page->used=now;return 1;
}
static void clear_saved_decks(Renderer *r){
    for(int i=0;i<2;i++){
        SavedDeck *deck=&r->saved_deck[i];
        if(deck->root)lv_obj_del(deck->root);
        cJSON_Delete(deck->nodes);free(deck->spans);*deck=(SavedDeck){0};
    }
}
/* Don't free raster memory possibly in use by a touch transition. */
void desk_renderer_music_changed(Desk *d){
    Renderer *r=d->renderer;if(r)r->music_epoch++;
}
void desk_renderer_forget_pages(Desk *d){
    Renderer *r=d->renderer;if(!r)return;
    for(int i=0;i<RASTER_SLOTS;i++){free(r->cache[i].runs);free(r->cache[i].nodes);r->cache[i]=(RasterPage){0};}
    clear_saved_decks(r);r->restored=r->rebase=NULL;
    r->pending_native=0;r->cache_due=0;r->force_native=1;r->motion.valid=0;
}
static void sheet_region(Renderer *r,const cJSON *scene,lv_area_t *area,int *valid){
    int first=(int)dj_num(scene,"sheetStart",-1);
    const cJSON *node=first>=0?cJSON_GetArrayItem(dj_get(scene,"nodes"),first):NULL;
    if(!node)return;
    lv_area_t next=raster_bounds(r,node);
    if(*valid)_lv_area_join(area,area,&next);else{*area=next;*valid=1;}
}
/* Layout bounds are in LVGL space. Compute the lift before rotating so that
 * it always ends just short of the visible dock, even on an inverted panel. */
static void place_sheet(Renderer *r,Motion *m,const cJSON *scene,lv_area_t area){
    if(area.x1<0)area.x1=0;if(area.y1<0)area.y1=0;
    if(area.x2>=r->width)area.x2=r->width-1;
    if(area.y2>=r->height)area.y2=r->height-1;
    DeskLayerRect box={area.x1,area.y1,area.x2-area.x1+1,area.y2-area.y1+1};
    if(box.width<1||box.height<1){m->effect=0;return;}
    DeskLayerRect crop=home_panel_rect(box,r->rotation,r->physical_width,r->physical_height);
    m->x=crop.x;m->y=crop.y;m->w=crop.width;m->h=crop.height;
    if(m->effect!=DESK_LAYER_POPOVER)return;
    int first=(int)dj_num(scene,"dockStart",-1);
    const cJSON *rail=first>=0?cJSON_GetArrayItem(dj_get(scene,"nodes"),first):NULL;
    if(!rail){m->effect=0;return;}
    int top=raster_bounds(r,rail).y1;
    if(top<=0||top>=r->height){m->effect=0;return;}
    int lift=18*r->width/HOME_W,room=top-box.y-box.height-4;
    if(lift>room)lift=room;if(lift<0)lift=0;
    int w=(int)lround(.94*box.width),h=(int)lround(.94*box.height);
    DeskLayerRect start={box.x+(box.width-w)/2,box.y+box.height-h+lift,w,h};
    DeskLayerRect dock={0,top,r->width,r->height-top};
    m->anchor=home_panel_rect(start,r->rotation,r->physical_width,r->physical_height);
    m->dock=home_panel_rect(dock,r->rotation,r->physical_width,r->physical_height);
}
static int detail_tabs_top(Renderer *r,const cJSON *scene){
    int top=r->height;
    const cJSON *actions=dj_get(scene,"actions");
    double scale=r->height/dj_num(scene,"height",r->height);
    for(const cJSON *a=actions?actions->child:NULL;a;a=a->next){
        if(!cJSON_IsBool(dj_get(a,"tabSelected")))continue;
        int y=coordinate(dj_num(a,"y",r->height)*scale);
        if(y<top)top=y;
    }
    return top;
}
/* Anchor partial transitions to the rendered nodes. Their positions already
 * include the portrait layout, but the mixer needs physical scanout pixels. */
static int weather_rect(Renderer *r,const cJSON *scene,const char *id,DeskLayerRect *box){
    const cJSON *nodes=dj_get(scene,"nodes");
    for(const cJSON *n=nodes?nodes->child:NULL;n;n=n->next){
        if(strcmp(dj_str(n,"id",""),id))continue;
        double sx=r->width/dj_num(scene,"width",1),sy=r->height/dj_num(scene,"height",1);
        *box=(DeskLayerRect){coordinate(dj_num(n,"x",0)*sx),coordinate(dj_num(n,"y",0)*sy),
            coordinate(dj_num(n,"width",0)*sx),coordinate(dj_num(n,"height",0)*sy)};
        return box->x>=0&&box->y>=0&&box->width>0&&box->height>0&&
            box->x+box->width<=r->width&&box->y+box->height<=r->height;
    }
    return 0;
}
static void weather_motion(Renderer *r,const cJSON *scene,ViewState old,ViewState now,int repeat){
    Motion *m=&r->motion;
    DeskLayerRect box={0},rail={0};
    int slide=0;
    if(old.section!=now.section){
        /* The three main tabs use the shared header/body/footer geometry.
         * Location mode replaces the header and has no bottom rail. */
        if(now.section<3&&old.section<3){m->duration=repeat?200:250;return;}
        if(now.section<3||old.section<3||now.section==6||old.section==6){
            motion_band(r,m,now.rotation,0,r->height);
            m->effect=DESK_LAYER_TABS;m->duration=220;return;
        }
        if(!weather_rect(r,scene,"right",&box))return;
    }else if(now.section==2){
        if(old.subpage!=now.subpage){m->duration=repeat?190:235;return;}
        if(!weather_rect(r,scene,"summary",&box))return;
    }else if(now.section==0){
        if(old.layer!=now.layer){
            /* Keep the outlook switch live, fade only the graph below it. */
            if(!weather_rect(r,scene,"outlook",&box)||!weather_rect(r,scene,"layer-rail",&rail))return;
        }else if(old.later!=now.later||old.metric!=now.metric){
            if(!weather_rect(r,scene,"hourly",&box)||!weather_rect(r,scene,"measure-rail",&rail))return;
            slide=old.later!=now.later;
        }else if(!weather_rect(r,scene,"period",&box))return;
        if(rail.height){
            int top=rail.y+rail.height;
            if(top<box.y||top>=box.y+box.height)return;
            box.height-=top-box.y;box.y=top;
            if(slide){int pad=12*r->width/1024;box.x+=pad;box.width-=2*pad;box.height-=pad/2;}
        }
    }else return;
    DeskLayerRect crop=home_panel_rect(box,now.rotation,r->physical_width,r->physical_height);
    m->x=crop.x;m->y=crop.y;m->w=crop.width;m->h=crop.height;
    m->effect=slide?DESK_LAYER_TABS:DESK_LAYER_CONTENT;
    m->duration=slide?215:165;
    if(!slide)m->dx=m->dy=0;
}
static int prepare_motion(Desk *d,Renderer *r){
    Motion *m=&r->motion;ViewState old=m->view,now=current_view(d);
    MotionKind kind=m->resume?RESUME:(m->valid?changed_view(old,now):STILL);
    m->view=now;m->valid=1;m->resume=0;
    /* A focused card's moving marker handles wheel navigation locally. Do not
     * freeze and crossfade the entire page merely to move that marker. */
    if(kind==SELECTION&&old.focus&&now.focus&&old.control==now.control&&old.panel==now.panel){
        const cJSON *selection_nodes=dj_get(d->frame,"nodes");
        for(const cJSON *n=selection_nodes?selection_nodes->child:NULL;n;n=n->next)
            if(is_selector(n)){kind=STILL;break;}
    }
    if(old.focus!=now.focus||old.rotation!=now.rotation||strcmp(old.card,now.card))
        for(int i=0;i<12;i++){r->selectors[i].valid=0;r->selectors[i].running=0;}
    /* Same-page encoder steps retarget one outline, not a snapshot of two
     * selected tiles. Commit a moving outline before freezing a page. */
    int grid_step=kind==SELECTION&&!strncmp(now.card,"@grid:",6)&&
        !now.panel&&!old.panel&&!now.dock&&!old.dock&&old.control!=now.control;
    if(r->motion_style==2&&!m->dragging&&!m->drag_lead){
        if(r->pending_native){r->pending_native=0;r->refine_due=0;r->force_native=1;}
        grid_focus_settle(r);grid_focus_target(r,d->frame,now.rotation,0);return 0;
    }
    int slide=grid_step&&now.control&&r->active&&!d->headless&&!m->dragging;
    if(kind!=STILL&&!slide)grid_focus_settle(r);
    grid_focus_target(r,d->frame,now.rotation,slide);
    if(grid_step||(kind==SELECTION&&old.dock!=now.dock&&!old.panel&&!now.panel&&!old.focus&&!now.focus)){
        kind=STILL;
        if(r->pending_native){
            r->pending_native=0;r->refine_due=0;
            r->rebase=!r->snapshot_matches_widgets?r->restored:NULL;
            r->force_native=!r->snapshot_matches_widgets&&(!r->rebase||!r->rebase->nodes);
        }
    }
    if(m->drag_lead&&kind!=PAGE)desk_renderer_interrupt(d);
    if(!kind&&m->dragging&&m->released)desk_renderer_home_drag(d,0);
    if(!kind||!d->home.enabled||!r->active||d->headless)return 0;
    double resume_phase=0;
    if(m->soft&&m->effect==DESK_LAYER_EXPAND&&kind==DETAIL&&now.focus!=old.focus&&
       now.rotation==old.rotation&&!strcmp(m->expand_origin.card,now.card)){
        resume_phase=1-m->soft_phase;m->soft=0;
    }
    end_motion(r,1);
    m->soft_from=resume_phase;m->soft_phase=0;
    m->prepared=desk_millis();m->x=m->y=0;m->w=r->physical_width;m->h=r->physical_height;m->dx=m->dy=m->from_x=m->from_y=0;m->feedback_seen=m->cache_hit=0;m->feedback_ms=m->lead_gap=m->lead_frames=0;
    int repeat=r->last_navigation&&m->prepared-r->last_navigation<320;
    m->duration=motion_base_ms(kind,repeat,kind==SHEET?!!now.panel:!!now.focus);
    if(kind==SHEET&&!now.panel&&d->home.pressed&&d->home.gesture==4)m->duration=64;
    m->effect=0;m->opening=0;m->grid_turn=0;m->release_speed=0;
    if(old.rotation==now.rotation&&old.display==DESK_DISPLAY_ACTIVE&&now.display==DESK_DISPLAY_ACTIVE){
        if(r->g2d&&r->shadow&&kind==SHEET&&(!old.panel||!now.panel)){
            m->effect=DESK_LAYER_POPOVER;m->opening=now.panel!=0;
        }else if(r->g2d&&r->shadow&&kind==CONTENT){
            m->effect=DESK_LAYER_CONTENT;m->opening=1;
        }else if((!r->g2d||r->shadow)&&kind==DETAIL&&old.focus!=now.focus){
            const char *home=now.focus?old.card:now.card,*detail=now.focus?now.card:old.card;
            int matched=!strcmp(home,detail);
            if(matched)m->anchor=home_detail_anchor(!strcmp(detail,"system"),now.rotation,r->physical_width,r->physical_height);
            else if(!strncmp(home,"@grid:",6))matched=desk_grid_anchor(d,detail,atoi(home+6),now.rotation,&m->anchor);
            if(matched){
                m->expand_origin=old;
                m->effect=DESK_LAYER_EXPAND;m->opening=now.focus;
                m->duration=now.focus?DSC_OPEN_MS:DSC_CLOSE_MS;
            }
        }
    }
    int settings_route=!strcmp(now.card,"@settings")||!strcmp(old.card,"@settings");
    if(kind==DETAIL&&old.rotation==now.rotation&&settings_route&&old.focus!=now.focus){
        /* Enter/leave system pages with the same directional slide as tabs. */
        m->effect=DESK_LAYER_TABS;
        int travel=(now.focus?-1:1)*horizontal_sign(now.rotation)*r->width/80;
        if(portrait_angle(now.rotation))m->dy=travel;else m->dx=travel;
        m->duration=motion_system_ms(0,repeat,now.focus);
    }
    m->carousel=kind==PAGE&&strncmp(now.card,"@grid:",6)&&strncmp(old.card,"@grid:",6)&&now.rotation==old.rotation&&!portrait_angle(now.rotation);
    m->direction=(d->home.direction<0?-1:1)*horizontal_sign(now.rotation);
    if(m->carousel){
        m->old_center=home_scale_rect(home_center_rect(!strcmp(old.card,"system")),r->physical_width,r->physical_height);
        m->new_center=home_scale_rect(home_center_rect(!strcmp(now.card,"system")),r->physical_width,r->physical_height);
    }
    if(kind==PAGE||kind==DETAIL||kind==CONTENT)r->last_navigation=m->prepared;
    if(old.rotation==now.rotation&&kind==PAGE){
        home_band(r,m,now.rotation);
        int distance=(d->home.direction<0?1:-1)*horizontal_sign(now.rotation)*r->width/9;
        if(portrait_angle(now.rotation))m->dy=distance;else m->dx=distance;
    }else if(kind==SELECTION&&!now.panel&&!now.dock&&!strncmp(now.card,"@grid:",6)){
        /* Other changes to the grid leave the surrounding chrome alone. */
        home_band(r,m,now.rotation);
    }else if(old.rotation==now.rotation&&kind==CONTENT){
        int top=(portrait_angle(now.rotation)?84:64)*r->width/1024,bottom=r->height;
        int route=now.section!=old.section?now.section-old.section:now.subpage-old.subpage;
        int old_tabs=detail_tabs_top(r,r->previous_scene),new_tabs=detail_tabs_top(r,d->frame);
        if(old_tabs<r->height&&new_tabs<r->height){
            int cutoff=(old_tabs<new_tabs?old_tabs:new_tabs)-10*r->width/1024;
            if(cutoff>top&&cutoff<bottom)bottom=cutoff;
            if(m->effect==DESK_LAYER_CONTENT&&route)m->effect=DESK_LAYER_TABS;
        }
        if(settings_route&&route){
            if(now.section>=4||old.section>=4)top=0;
            m->effect=DESK_LAYER_TABS;
            m->duration=motion_system_ms(1,repeat,route>0);
        }
        motion_band(r,m,now.rotation,top,bottom);
        if(route){
            int delta=(route>0?-1:1)*horizontal_sign(now.rotation)*r->width/80;
            if(portrait_angle(now.rotation))m->dy=delta;else m->dx=delta;
        }else if(!now.rotation)m->dy=-r->height/150;
        if(m->effect&&!strcmp(now.card,"weather"))weather_motion(r,d->frame,old,now,repeat);
    }else if(now.rotation==old.rotation&&(kind==SHEET||(kind==SELECTION&&now.panel&&now.panel==old.panel))){
        lv_area_t area={0};int valid=0;
        sheet_region(r,r->previous_scene,&area,&valid);
        sheet_region(r,d->frame,&area,&valid);
        if(valid)place_sheet(r,m,d->frame,area);
        else m->effect=0;
    }else if(!now.rotation&&!old.rotation&&kind==DETAIL&&!m->effect)m->dy=(now.focus?-1:1)*r->physical_height/32;
    else if(!now.rotation&&!old.rotation&&kind==AMBIENT&&old.display!=DESK_DISPLAY_OFF&&now.display!=DESK_DISPLAY_OFF)
        m->dy=(now.display==DESK_DISPLAY_ACTIVE?-1:1)*r->physical_height/60;
#ifdef DESK_WITH_G2D
    int can_stage=r->g2d&&r->shadow;
    if(m->dragging){
        if(kind==PAGE){
            m->hw=1;
            if(portrait_angle(old.rotation))m->from_y=m->drag_x;else m->from_x=m->drag_x;
            if(can_stage)r->staging=m->drag_lead||desk_g2d_hold_page(r->g2d,m->x,m->y,m->w,m->h);
            if(r->staging&&m->drag_mode>=DESK_DRAG_NATIVE){
                m->lead_playing=m->drag_lead;m->drag_lead=0;
                if(m->lead_playing)m->prepared=m->drag_lead_start;
                m->effect=DESK_LAYER_GRID;
                int end=-m->direction*(r->width-1);
                if(portrait_angle(old.rotation))m->dy=end;else m->dx=end;
            }else{
                if(abs(m->from_x)>abs(m->dx))m->dx=m->from_x+m->dx/2;
                if(abs(m->from_y)>abs(m->dy))m->dy=m->from_y+m->dy/2;
            }
        }
        else desk_g2d_thaw(r->g2d);
        m->dragging=m->released=0;
    }
    if(r->g2d&&!m->hw){
        int solid=kind==RESUME||old.display==DESK_DISPLAY_OFF;
        if(can_stage&&!solid&&kind==PAGE&&!strncmp(old.card,"@grid:",6)&&!strncmp(now.card,"@grid:",6)&&
           !old.panel&&!now.panel&&old.display==DESK_DISPLAY_ACTIVE&&now.display==DESK_DISPLAY_ACTIVE&&
           desk_g2d_hold_grid(r->g2d,m->x,m->y,m->w,m->h)){
            m->hw=r->staging=m->grid_turn=1;m->effect=DESK_LAYER_GRID;
            if(portrait_angle(now.rotation))m->dy=-m->direction*m->h;
            else m->dx=-m->direction*m->w;
        }else if(can_stage&&!solid){
            if(m->effect==DESK_LAYER_EXPAND)m->hw=r->staging=desk_g2d_hold_expand(r->g2d,m->opening);
            if(!m->hw)m->hw=r->staging=desk_g2d_hold_page(r->g2d,m->x,m->y,m->w,m->h);
        }
        if(!m->hw)m->hw=desk_g2d_freeze(r->g2d,solid);
    }
#endif
#ifdef __linux__
    if(!r->g2d&&r->map)m->soft=1;
#endif
    if(!m->hw&&!m->soft){fprintf(stderr,"Transition unavailable: %d\n",kind);m->failures++;return 0;}
    m->kind=kind;m->steps=0;m->gap=0;m->rows=0;m->setup_done=desk_millis();m->paint_begin=m->setup_done;
    m->lead_x=m->from_x;m->lead_y=m->from_y;m->lead_next=0;m->preparing=1;
    outgoing_feedback(r);
    if(m->hw&&!old.notice&&!now.notice&&(kind==PAGE||kind==DETAIL||kind==AMBIENT)&&r->shadow){
        if(!r->pending_native){
            RasterPage *present=find_raster(r,old);
            if(!present||present->widget_generation==r->widget_generation)save_raster(r,old,m->prepared);
        }
        /* An in-flight opening can coalesce directly into a page turn. Sync
         * the outgoing dock widgets before allowing deferred frame restores. */
        int dismissing=kind==PAGE&&(old.panel||old.dock);
        if(!dismissing&&old.rotation==now.rotation&&show_raster(r,now,desk_millis())){
            r->pending_native=1;r->cache_hits++;m->cache_hit=1;
            m->paint_begin=desk_millis();return 2;
        }
        if(cacheable(now))r->cache_misses++;
    }
    if(r->pending_native){
        r->pending_native=0;
        if(!r->snapshot_matches_widgets&&r->staging&&!r->pet_visible&&r->restored&&r->restored->nodes&&
           !old.focus&&!now.focus&&old.rotation==now.rotation&&old.display==DESK_DISPLAY_ACTIVE&&now.display==DESK_DISPLAY_ACTIVE)
            r->rebase=r->restored;
        r->force_native=!r->snapshot_matches_widgets&&!r->rebase;
    }
#ifdef DESK_WITH_G2D
    /* A cache miss can take several refreshes to paint. Start within the
     * grid's clear side gutter (31 of 1024 logical pixels). Both crops read
     * the same front until ready_motion joins the worker and swaps buffers. */
    if(m->effect==DESK_LAYER_EXPAND&&m->opening&&r->staging&&!r->pet_visible&&!r->toast){
        DeskLayerTransition press={.effect=DESK_LAYER_PRESS,.anchor=m->anchor,.start=desk_millis(),
            .duration=4000/DSC_PANEL_HZ,.opaque=1};
        m->lead_playing=desk_g2d_play(r->g2d,&press);
    }else if(m->grid_turn&&!old.notice&&!now.notice&&r->width>=512){
        int sign=-m->direction,edge=sign*(r->width/40);
        DeskLayerTransition lead={.x=m->x,.y=m->y,.width=m->w,.height=m->h,
            .from_x=m->dx?sign*8:0,.from_y=m->dy?sign*8:0,
            .to_x=m->dx?edge:0,.to_y=m->dy?edge:0,.effect=DESK_LAYER_GRID,
            .duration=150,.linear=1,.start=desk_millis()};
        m->lead_playing=desk_g2d_play(r->g2d,&lead);
    }else if(m->hw&&!m->lead_playing&&kind!=CONTENT&&m->effect!=DESK_LAYER_TABS&&m->effect!=DESK_LAYER_GRID&&(m->dx||m->dy)){
        DeskLayerTransition lead={.x=m->x,.y=m->y,.width=m->w,.height=m->h,.from_x=m->lead_x,.from_y=m->lead_y,
            .to_x=m->from_x+(m->dx-m->from_x)*3/4,.to_y=m->from_y+(m->dy-m->from_y)*3/4,
            .duration=380,.opaque=1,.linear=1,.start=desk_millis()};
        m->lead_playing=desk_g2d_play(r->g2d,&lead);
    }
#endif
    return 1;
}
static void start_playback(Renderer *r){
#ifdef DESK_WITH_G2D
    Motion *m=&r->motion;
    if(m->hw){
        DeskLayerTransition t={.x=m->x,.y=m->y,.width=m->w,.height=m->h,.from_x=m->from_x,.from_y=m->from_y,
            .to_x=m->dx,.to_y=m->dy,.duration=m->duration,.opaque=m->kind==SNAP,.start=m->start};
        t.effect=m->effect;t.opening=m->opening;
        int distance=t.to_x+t.to_y-t.from_x-t.from_y;
        if(m->effect==DESK_LAYER_GRID&&distance){
            t.launch=m->lead_frames?m->release_speed*t.duration/distance:
                m->grid_turn?0:desk_pan_launch(&m->pan,t.start,distance,t.duration);
        }
        t.anchor=m->anchor;t.dock=m->dock;
        if(m->kind==PAGE&&m->carousel){
            t.carousel=1;t.direction=m->direction;t.inverted=m->view.rotation==180;
            if(t.from_x&&m->drag_last_frame&&t.start-m->drag_last_frame<=32)
                t.launch=desk_pan_launch(&m->pan,t.start,-t.direction*360*r->width/1024-t.from_x,t.duration);
            t.old_center=m->old_center;
            t.new_center=m->new_center;
            if(t.inverted){
                t.old_center.y=r->physical_height-t.old_center.y-t.old_center.height;
                t.new_center.y=r->physical_height-t.new_center.y-t.new_center.height;
            }
        }
        m->playing=desk_g2d_play(r->g2d,&t);
    }
#else
    (void)r;
#endif
}
static void present_staged(Renderer *r){
    if(!r->staging)return;
#ifdef DESK_WITH_G2D
    if(desk_g2d_present(r->g2d,r->shadow,&r->pixels))r->presents++;
    else{
        r->present_failures++;
        memcpy(r->pixels,r->shadow,(size_t)r->physical_width*r->physical_height*2);
    }
#endif
    r->staging=0;
}
/* Fit without distortion in the current physical orientation. Submit one
 * complete raster; no LVGL objects or per-frame page snapshots. */
int desk_renderer_cast(Desk *d,const uint16_t *src,int sw,int sh){
    Renderer *r=d->renderer;
    if(!r||!r->pixels||!src||sw<1||sh<1||!r->active)return 0;
    int angle=desk_rotation(d),pw=r->physical_width,ph=r->physical_height;
    int side=angle==90||angle==270,uw=side?sh:sw,uh=side?sw:sh;
    int dw=pw,dh=uh*pw/uw;
    if(dh>ph){dh=ph;dw=uw*ph/uh;}
    if(!dw||!dh||dw>4096)return 0;
    int left=(pw-dw)/2,top=(ph-dh)/2;
    if(*d->cast_touch.key){
        d->cast_touch.viewport=(DscCastViewport){pw,ph,left,top,dw,dh,sw,sh};
    }
    int column[4096];
    for(int x=0;x<dw;x++){
        int u=x*uw/dw;
        if(angle==180||angle==90)u=uw-1-u;
        column[x]=side?u*sw:u;
    }
    uint16_t *out=r->shadow?r->shadow:r->pixels;
    memset(out,0,(size_t)pw*top*2);
    memset(out+(size_t)(top+dh)*pw,0,(size_t)(ph-top-dh)*pw*2);
    int last=-1;
    for(int y=0;y<dh;y++){
        uint16_t *row=out+(size_t)(top+y)*pw;
        int v=y*uh/dh;
        if(angle==180||angle==270)v=uh-1-v;
        if(v==last&&r->shadow){memcpy(row,row-pw,pw*2);continue;}
        last=v;
        const uint16_t *s=src+(side?v:v*sw);
        memset(row,0,left*2);
        for(int x=0;x<dw;x++)row[x+left]=s[column[x]];
        memset(row+left+dw,0,(pw-left-dw)*2);
    }
    if(r->shadow){r->staging=1;present_staged(r);}
#ifdef __linux__
    if(r->map&&!r->g2d)for(int y=0;y<ph;y++)
        memcpy(r->map+r->offset+(size_t)y*r->stride,out+(size_t)y*pw,pw*2);
#endif
    return 1;
}
static void ready_motion(Renderer *r,int prepared){
    if(!prepared){present_staged(r);r->rebase=NULL;return;}
    Motion *m=&r->motion;
#ifdef DESK_WITH_G2D
    /* If both pages are already on the mixer the worker can finish the exact
     * trajectory it started at UP. Only the base swaps underneath the crops. */
    if(m->effect==DESK_LAYER_GRID&&!m->grid_turn&&m->lead_playing&&m->drag_lead_duration&&m->cache_hit){
        m->lead_playing=0;m->playing=1;m->preparing=0;
        m->start=m->next=m->last=m->drag_lead_start;m->duration=m->drag_lead_duration;
        unsigned failures=r->present_failures;
        present_staged(r);r->rebase=NULL;
        if(r->present_failures!=failures){end_motion(r,1);return;}
        uint64_t ready=desk_millis();
        m->last_prepare=ready-m->prepared;m->setup_ms=m->setup_done-m->prepared;
        m->build_ms=m->paint_begin-m->setup_done;m->paint_ms=ready-m->paint_begin;
        r->refine_due=m->start+m->duration+r->refine_delay;
        return;
    }
    if(m->lead_playing){
        DeskLayerTiming lead={0};
        desk_g2d_end_lead(r->g2d,&lead);m->lead_playing=0;
        m->lead_frames=lead.frames;m->lead_gap=lead.max_gap;
        if(lead.failed)m->failures++;
        if(lead.frames){m->lead_x=lead.x;m->lead_y=lead.y;m->release_speed=lead.pan_speed;}
        if(lead.first_change){m->feedback_seen=1;m->feedback_ms=lead.first_change-m->prepared;}
        if(m->grid_turn){
            if(lead.frames&&m->duration>200)m->duration=200;
        }else if(m->effect==DESK_LAYER_EXPAND){
            /* Budget the visible feedback as part of the flight. */
            if(lead.frames>=2)m->duration=185;
        }else if(desk_millis()-m->prepared>110)m->duration=130;
    }
#endif
    if(m->effect==DESK_LAYER_GRID&&!m->grid_turn&&(m->lead_x||m->lead_y)){
        int remaining=abs(m->dx-m->lead_x)+abs(m->dy-m->lead_y);
        m->duration=(int)lround(228*sqrt((double)remaining/r->width));
        if(m->duration<32)m->duration=32;
    }
    /* Do not retime a trajectory that is already on the display mixer. */
    m->duration=motion_adjust_ms(m->duration,r->motion_style,m->drag_lead_duration||m->kind==RESUME);
    if(m->soft&&m->effect==DESK_LAYER_EXPAND)m->duration=(int)fmax(1,lround((1-m->soft_from)*m->duration));
    unsigned failures=r->present_failures;
    present_staged(r);r->rebase=NULL;
    if((m->effect==DESK_LAYER_GRID||m->effect==DESK_LAYER_EXPAND)&&r->present_failures!=failures){end_motion(r,1);return;}
    m->preparing=0;m->from_x=m->lead_x;m->from_y=m->lead_y;
    m->start=m->last=desk_millis();m->next=m->start;
    if(m->kind==CONTENT){
        for(int i=0;i<12;i++)if(r->selectors[i].object&&r->selectors[i].running)
            r->selectors[i].start=r->selectors[i].updated=m->start;
    }
    m->last_prepare=m->start-m->prepared;m->setup_ms=m->setup_done-m->prepared;
    m->build_ms=m->paint_begin-m->setup_done;m->paint_ms=m->start-m->paint_begin;
    if(r->pending_native)r->refine_due=m->start+m->duration+r->refine_delay;
    start_playback(r);
}
static void advance_motion(Renderer *r,uint64_t now){
    Motion *m=&r->motion;if(!m->kind||now<m->next)return;
#ifdef DESK_WITH_G2D
    if(m->playing){
        DeskLayerTiming timing;
        if(!desk_g2d_finished(r->g2d,&timing))return;
        m->steps=(int)timing.frames;m->gap=timing.max_gap;m->last=timing.end;
        m->vsync_frames=timing.vsync_frames;m->sync_timeouts=timing.sync_timeouts;
        m->batch_frames=timing.batch_frames;m->batch_failures=timing.batch_failures;
        m->serial_frames=timing.serial_frames;m->submit_calls=timing.submit_calls;m->submit_errno=timing.submit_errno;
        m->mapped_batch_frames=timing.mapped_batch_frames;m->map_failures=timing.map_failures;m->map_prepare_ms=timing.map_prepare_ms;
        m->last_carousel=timing.carousel;
        m->last_effect=timing.effect;m->last_opening=timing.opening;
        if(timing.effect==DESK_LAYER_EXPAND){
            m->last_anchor=m->anchor;
            m->last_detail_frame=timing.first_change>=m->prepared?timing.first_change-m->prepared:0;
            if(timing.opening!=m->opening&&desk_g2d_rebase_expand(r->g2d,&r->pixels)){
                /* Widgets/shadow still describe the abandoned destination.
                 * Keep the returned front visible through one complete redraw
                 * of the latest queued scene; never cache the stale shadow. */
                m->playing=0;m->valid=0;
                r->pending_native=0;r->refine_due=r->cache_due=0;
                r->restored=r->rebase=NULL;r->snapshot_matches_widgets=0;
                r->force_native=r->staging=1;
            }
        }
        m->last_grid_direction=timing.effect==DESK_LAYER_GRID&&m->kind==PAGE?
            m->direction*horizontal_sign(m->view.rotation):0;
        m->last_tab_dx=timing.effect==DESK_LAYER_TABS?horizontal_sign(m->view.rotation)*(portrait_angle(m->view.rotation)?m->dy:m->dx):0;
        m->compose_max=timing.compose_max;m->compose_total=timing.compose_total;
        if(!m->feedback_seen&&timing.first_change)m->feedback_ms=timing.first_change-m->prepared;
        if(timing.failed)m->failures++;
        end_motion(r,timing.failed);return;
    }
#endif
    uint64_t elapsed=now-m->start,gap=now-m->last;if(gap>m->gap)m->gap=gap;
    double t=fmin(1.0,(double)elapsed/m->duration),eased=1.0-(1.0-t)*(1.0-t)*(1.0-t);
    if(m->soft)reveal_frame(r,t);
#ifdef DESK_WITH_G2D
    if(m->hw&&t<1&&!desk_g2d_overlay(r->g2d,m->x,m->y,m->w,m->h,
        (int)lround(m->from_x+(m->dx-m->from_x)*eased),(int)lround(m->from_y+(m->dy-m->from_y)*eased),(m->kind==SNAP?255:(unsigned)lround(255*(1-eased))))){
        m->failures++;end_motion(r,1);return;
    }
#endif
    if(t>0&&!m->feedback_seen){m->feedback_ms=now-m->prepared;m->feedback_seen=1;}
    m->steps++;m->last=now;
    m->next=motion_next(m->start,now);
    if(t>=1)end_motion(r,0);
}
static void notification_overlay(Desk *d,Renderer *r,uint64_t now){
    const unsigned duration=4800,slide=210;
    int visible=r->active&&!dj_bool(d->frame,"center",0)&&!dj_bool(d->settings,"quietNotifications",0)&&d->display.state==DESK_DISPLAY_ACTIVE&&!d->clock_notice_visible&&
        !strcmp(dj_str(d->settings,"mode","cards"),"cards");
    /* Keep the inbox even if a popup is cancelled, or was queued while
     * another surface owned the screen. Do not replay a burst on wake. */
    while(d->notice_count){
        DeskNotice *front=&d->notices[d->notice_head];
        if(d->notice_start){if(visible&&now-d->notice_start<duration)break;}
        else if(now<front->received||now-front->received<30000)break;
        d->notice_start=0;d->notice_head=(d->notice_head+1)%16;d->notice_count--;
    }
    if(r->toast&&(!visible||!d->notice_count||r->toast_id!=d->notices[d->notice_head].id)){
        lv_obj_del(r->toast);r->toast=NULL;r->toast_progress=NULL;r->toast_next=0;r->ui_pending|=UI_TOAST;
    }
    if(!visible||!d->notice_count||r->motion.kind!=STILL||r->pending_native||r->queued||now<r->toast_next)return;
    if(!r->toast&&(d->home.pressed||d->scroll.coasting))return;
    double scale=fmin(r->width/1024.,r->height/768.);
    int w=coordinate(348*scale),pad=coordinate(16*scale);
    if(!r->toast){
        int light=!strcmp(dj_str(d->settings,"theme","dark"),"light");
        r->toast_id=d->notices[d->notice_head].id;
        r->toast=rectangle(lv_disp_get_layer_top(r->display),-w,coordinate(80*scale),w,coordinate(92*scale),color(light?"#F6F6F7":"#27272A"),coordinate(13*scale),255);
        lv_obj_clear_flag(r->toast,LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_border_width(r->toast,1,0);lv_obj_set_style_border_color(r->toast,color(light?"#D3D3D7":"#49494E"),0);
        for(int i=0;i<2;i++){
            lv_obj_t *label=lv_label_create(r->toast);
            const char *s=i?d->notices[d->notice_head].message:d->notices[d->notice_head].title;
            lv_obj_set_pos(label,pad,coordinate((i?43:11)*scale));lv_obj_set_size(label,w-2*pad,coordinate((i?27:32)*scale));
            lv_label_set_long_mode(label,LV_LABEL_LONG_DOT);
            lv_obj_set_style_text_font(label,font_for(d,r,coordinate((i?16:21)*scale),s),0);
            lv_obj_set_style_text_color(label,color(i?(light?"#54545B":"#BCBCC3"):(light?"#161619":"#FAFAFB")),0);
            lv_label_set_text(label,s);
        }
        rectangle(r->toast,pad,coordinate(78*scale),w-2*pad,coordinate(3*scale),color(light?"#D6D6D8":"#424247"),2,255);
        r->toast_progress=rectangle(r->toast,pad,coordinate(78*scale),w-2*pad,coordinate(3*scale),color(light?"#4D8874":"#9ACAAD"),2,255);
        if(!d->notice_start){
            d->notice_start=now;
            if(d->notices[d->notice_head].audible)desk_clock_notification_tone(d->clock,d->notices[d->notice_head].audible);
        }
    }
    unsigned age=(unsigned)(now-d->notice_start);
    int reduced=!strcmp(dj_str(dj_get(d->settings,"appearance"),"motion",""),"reduced");
    double t=reduced?1:age<slide?(double)age/slide:age>duration-slide?(double)(duration-age)/slide:1;
    double ease=1-(1-t)*(1-t)*(1-t);
    lv_obj_set_x(r->toast,coordinate(-w+(w+30*scale)*ease));
    lv_obj_set_width(r->toast_progress,coordinate((w-2*pad)*(1-(double)age/duration)));
    r->toast_next=motion_next(d->notice_start,now);
    r->ui_pending|=UI_TOAST;
}
#include "digit_roll.h"
#include "music_lyrics.inc"
static void music_advance(Desk *d,Renderer *r,uint64_t now);
static void resume_data_motion(Renderer *r,uint64_t now);
static int spark_advance(Renderer *r,uint64_t now,uint64_t sample,int hz,int synced);
/* Keep one display transaction per UI tick, including the final sample. The
 * hardware overlay worker owns page motion; never flush through its snapshot. */
#include "scroll_render.inc"
#include "touch_cue.inc"
static void ui_present(Renderer *r,uint64_t now){
    unsigned dirty=r->ui_pending;
    if(!dirty)return;
    r->ui_pending=0;r->ui_presents++;
    for(unsigned extras=dirty&(dirty-1);extras;extras&=extras-1)r->ui_saved++;
    lv_refr_now(r->display);
    uint64_t cost=desk_millis()-now;
    if((dirty&UI_RING)&&cost>r->ring.work)r->ring.work=cost;
    if((dirty&UI_SELECT)&&cost>r->selector_max_work)r->selector_max_work=cost;
    if(dirty&UI_DOCK){
        if(cost>r->dock.max_work)r->dock.max_work=cost;
        if(!r->dock.running)r->dock.last_work=r->dock.max_work;
    }
    if(dirty&UI_PLOT){
        if(cost>r->plots.work)r->plots.work=cost;
        if(!r->plots.running)r->plots.last_work=r->plots.work;
    }
}
/* The fallback select loop normally sleeps 10 ms. Shorten only the
 * last wait before a data frame, without marking it as navigation. */
unsigned desk_renderer_wait_ms(const Desk *d,unsigned ceiling){
    const Renderer *r=d->renderer;
    if(r&&r->active&&(d->scroll.dirty||d->scroll.coasting))return ceiling>3?3:ceiling;
    if(!r||(!r->digits.count&&!r->plots.running&&!r->music_last&&!r->lyrics)||!r->active||r->pending_native||r->queued||
       r->staging||d->home.pressed||d->display.state!=DESK_DISPLAY_ACTIVE)return ceiling;
    uint64_t now=desk_millis(),due=now+ceiling;
    if(r->digits.count&&r->digits.next<due)due=r->digits.next;
    if(r->plots.running&&r->plots.next<due)due=r->plots.next;
    if(r->music_last&&r->music_due<due)due=r->music_due;
    if(r->lyrics&&r->lyrics->due<due)due=r->lyrics->due;
    return due>now?(unsigned)(due-now):1;
}
void desk_renderer_poll(Desk *d){
    Renderer *r=d->renderer;if(!r)return;
    uint64_t now=desk_millis();
    advance_drag(r,now);
    advance_motion(r,now);
    now=desk_millis();
    if(!r->digits.count&&!r->plots.running)r->data_hold=0;
    else if(d->home.pressed){if(!r->data_hold)r->data_hold=now;}
    else if(r->data_hold)resume_data_motion(r,now);
    uint64_t sample=now;
    int tick=-1;
#ifdef DESK_WITH_G2D
    if(r->g2d){
        int glowing=d->clock_notice_visible&&r->active&&!r->rotation&&r->motion.view.notice&&r->motion.kind==STILL&&!r->queued;
        int data_live=(r->plots.running||r->digits.count||r->music_last||r->lyrics)&&r->active&&!r->pending_native&&d->display.state==DESK_DISPLAY_ACTIVE;
        int local=(r->cue.layer&&r->cue.next!=UINT64_MAX)||d->scroll.dirty||d->scroll.coasting||data_live||r->ring.running||r->dock.running||selectors_running(r)||glowing||d->notice_start;
        if(!r->motion.dragging&&r->motion.kind==STILL)
            tick=desk_g2d_ui_tick(r->g2d,local,now,&sample);
        if(!glowing||tick)desk_g2d_ripple(r->g2d,glowing,d->clock_notice_started,r->shadow,(uint64_t)r->full_frames+r->partial_frames);
    }
#endif
    if(tick>0){
        r->ui_vsync_frames++;
        r->ring.next=r->dock.next=r->selector_next=r->toast_next=0;
    }
    uint64_t lane_start=0;
    unsigned before_rebinds=d->scroll.rebinds;
    if(!d->scroll.coasting||d->scroll.tracking)r->lane_timing.previous=0;
    if(tick){
        if(r->active&&!r->pending_native&&!r->queued&&!r->staging&&r->motion.kind==STILL&&
           d->scroll.live&&(d->scroll.coasting||d->scroll.dirty)){
            lane_start=desk_micros();
            if(!desk_scroll_tick(d,now))lane_start=0;
        }
        step_cue(r,now);
        advance_grid_focus(r,now,sample);
        advance_dock(r,now,sample);
        advance_selectors(r,now,sample);
    }
    if(r->queued&&r->motion.kind==STILL&&!r->motion.dragging&&now>=r->queued_ready_at&&r->active&&d->frame){
        ui_present(r,now);
        char error[DESK_ERR];r->queued=0;
        desk_renderer_scene(d,d->frame,error);
        now=desk_millis();
    }
    if(r->pending_drag&&r->motion.kind==STILL&&!r->queued){
        ui_present(r,now);
        double target=r->pending_drag;r->pending_drag=0;
        if(d->home.pressed&&d->home.gesture==4&&!d->home.panel&&!d->focused)
            desk_renderer_home_drag(d,target);
    }
    lv_disp_set_default(r->display);
    if(tick||!d->notice_start)notification_overlay(d,r,now);
    if(!r->active||strcmp(dj_str(d->settings,"mode","cards"),"cards")||d->display.state==DESK_DISPLAY_OFF){
        r->music_last=0;
        ui_present(r,now);companion_overlay(d,r);r->last_poll=now;return;
    }
    if(now>r->last_poll){
        uint64_t elapsed=now-r->last_poll;
        lv_tick_inc((uint32_t)(elapsed>1000?1000:elapsed));r->last_poll=now;
    }
    int music_due=r->music_plots&&now>=r->music_due;
    if(tick&&r->motion.kind==STILL&&!r->motion.dragging&&(r->plots.running||r->digits.count||music_due||r->lyrics)&&
       !r->pending_native&&!r->queued&&!r->staging&&!d->home.pressed){
        int hz=(int)dj_num(d->settings,"fpsLimit",60);
        if(music_due)music_advance(d,r,now);
        if(lyric_advance(r,sample,hz,tick>0))r->ui_pending|=UI_MUSIC;
        if(digit_advance(&r->digits,sample,hz,tick>0,r->motion_style))r->ui_pending|=UI_DIGITS;
        if(r->plots.running)spark_advance(r,now,sample,hz,tick>0);
    }
    ui_present(r,now);
    if(lane_start)lane_sample(&r->lane_timing,lane_start,before_rebinds!=d->scroll.rebinds,d->scroll.coasting);
    if(desk_renderer_animating(d))return;
    if(r->data_refresh_pending&&!d->home.pressed){
        char error[DESK_ERR];r->data_refresh_pending=0;
        desk_renderer_forget_pages(d);desk_render(d,error);return;
    }
    if(!r->lyrics&&!r->digits.count&&!r->plots.running&&r->cache_due&&now>=r->cache_due&&!r->pending_native&&!d->home.pressed){
        r->cache_due=0;save_raster(r,r->motion.view,now);
    }
    if(r->pending_native&&r->refine_due&&now>=r->refine_due&&!d->home.pressed&&d->frame&&
       !r->snapshot_matches_widgets&&!r->pet_visible&&raster_matches_scene(r->restored,d->frame)){
        /* A static page already shows every current pixel. Bind widgets when a
         * value changes, keeping the input loop free while the page is idle. */
        if(!r->preview_validated){
            r->validated_restores++;r->refinements++;r->last_refine=desk_millis()-now;r->preview_validated=1;
        }
        r->restored->saved=now;r->refine_due=now+150;
    }
    if(r->pending_native&&r->refine_due&&now>=r->refine_due&&!d->home.pressed&&d->frame){
        char error[DESK_ERR];r->pending_native=0;r->refine_due=0;
        r->rebase=!r->snapshot_matches_widgets?r->restored:NULL;
        r->force_native=!r->snapshot_matches_widgets&&(!r->rebase||!r->rebase->nodes);
#ifdef DESK_WITH_G2D
        r->staging=!r->snapshot_matches_widgets&&r->g2d&&r->shadow;
#endif
        if(desk_renderer_scene(d,d->frame,error)){r->refinements++;r->last_refine=desk_millis()-now;}
        present_staged(r);r->rebase=NULL;
    }
#ifdef DESK_WITH_G2D
    if(r->g2d&&!r->lyrics&&!r->digits.count&&!r->plots.running&&!d->home.pressed&&!d->focused&&!r->queued&&!r->motion.view.panel&&
       !r->motion.view.dock&&r->motion.valid&&!strncmp(r->motion.view.card,"@grid:",6)&&
       now>=r->warm_due&&now>=r->last_navigation+80&&d->frame){
        r->warm_due=now+60;
        DeskDragPreview preview=grid_neighbors(r,d->frame,now);
        if(r->shadow&&!portrait_angle(r->rotation)&&dj_num(d->frame,"pagerCount",1)>1){
            DeskLayerRect band=home_grid_band(r->rotation,r->physical_width,r->physical_height);
            desk_g2d_warm_grid(r->g2d,band,&preview,
                               r->shadow[(size_t)band.y*r->physical_width+band.x]);
        }
    }
#endif
    companion_overlay(d,r);
    lv_timer_handler();
}
static void free_line_points(lv_event_t *event);
#include "dense_plot.h"
#include "music_plot.inc"
#include "spark_plot.h"
/* Numeric reels and plots yield to touch. Time under a finger is not a
 * missed animation deadline: resume each live item at its last phase. A
 * replacement born during the hold can be paused only since its own birth. */
static void resume_data_motion(Renderer *r,uint64_t now){
    uint64_t hold=r->data_hold;r->data_hold=0;
    if(!hold||now<=hold)return;
    DigitBank *digits=&r->digits;SparkBank *plots=&r->plots;
    for(int i=0;i<digits->count;i++){
        uint64_t *start=&digits->slots[i]->start;
        if(*start<now)*start=*start<hold?*start+(now-hold):now;
    }
    for(int i=0;i<plots->running;i++){
        uint64_t *start=&plots->slots[i]->start;
        if(*start<now)*start=*start<hold?*start+(now-hold):now;
    }
    if(digits->count){digits->start=now;digits->next=0;}
    if(plots->running){plots->start=now;plots->next=plots->last=0;}
}


/* LVGL 8 decodes A8 a scanline at a time. Its transform path needs the
 * whole source image. Expand each used SVG mask once, shared by all sizes. */
static const lv_img_dsc_t *icon_source(Renderer *r,const lv_img_dsc_t *mask){
    if(!mask)return NULL;
    for(IconImage *entry=r->icons;entry;entry=entry->next)
        if(entry->mask==mask)return entry->pixels;
    IconImage *entry=calloc(1,sizeof(*entry));
    if(!entry)return NULL;
    entry->pixels=lv_img_buf_alloc(mask->header.w,mask->header.h,LV_IMG_CF_TRUE_COLOR_ALPHA);
    if(!entry->pixels){free(entry);return NULL;}
    for(unsigned y=0;y<mask->header.h;y++)for(unsigned x=0;x<mask->header.w;x++){
        lv_img_buf_set_px_color(entry->pixels,x,y,lv_color_white());
        lv_img_buf_set_px_alpha(entry->pixels,x,y,mask->data[y*mask->header.w+x]);
    }
    entry->mask=mask;entry->next=r->icons;r->icons=entry;return entry->pixels;
}
/* One widget per PTY row. Store a snapshot so an outgoing frame can finish
 * drawing after the terminal detaches. A busy shell allocates no per-cell widgets. */
typedef struct {
    const lv_font_t *font;
    DeskTerminalCell cells[DSC_TERMINAL_COLS];
} TerminalRow;

static void terminal_row_draw(lv_event_t *event){
    TerminalRow *row=lv_event_get_user_data(event);
    if(lv_event_get_code(event)==LV_EVENT_DELETE){free(row);return;}
    if(lv_event_get_code(event)!=LV_EVENT_DRAW_MAIN)return;
    lv_area_t area,clip;
    lv_obj_get_coords(lv_event_get_target(event),&area);
    if(!_lv_area_intersect(&clip,&area,lv_event_get_param(event)))return;
    int w=lv_area_get_width(&area),h=lv_area_get_height(&area);
    for(int col=0;col<DSC_TERMINAL_COLS;col++){
        const DeskTerminalCell *c=&row->cells[col];
        if(!c->width)continue;
        int x=area.x1+w*col/DSC_TERMINAL_COLS;
        int width=area.x1+w*(col+c->width)/DSC_TERMINAL_COLS-x;
        lv_area_t bounds={x,area.y1,x+width-1,area.y2},cell_clip;
        if(!_lv_area_intersect(&cell_clip,&bounds,&clip))continue;
        lv_color_t fg=lv_color_hex(c->foreground);
        if(c->background!=0x101215)
            dense_box(&cell_clip,x,area.y1,width,h,lv_color_hex(c->background),0,255,0);
        if(c->chars[0]&&c->chars[0]!=' '){
            lv_font_glyph_dsc_t glyph;
            int advance=lv_font_get_glyph_dsc(row->font,&glyph,c->chars[0],0)?glyph.adv_w:width;
            lv_point_t pos={x+(width-advance)/2,area.y1+(h-row->font->line_height)/2};
            for(unsigned i=0;i<DSC_CELL_CHARS&&c->chars[i];i++){
                lv_draw_letter(&pos,&cell_clip,row->font,c->chars[i],fg,255,LV_BLEND_MODE_NORMAL);
                if(c->bold){
                    lv_point_t bold={pos.x+1,pos.y};
                    lv_draw_letter(&bold,&cell_clip,row->font,c->chars[i],fg,175,LV_BLEND_MODE_NORMAL);
                }
            }
        }
        int stroke=h>=32?2:1;
        if(c->underline||c->cursor==2)dense_box(&cell_clip,x,area.y2-stroke,width,stroke,fg,0,255,0);
        if(c->strike)dense_box(&cell_clip,x,area.y1+h/2,width,stroke,fg,0,255,0);
        if(c->cursor==3)dense_box(&cell_clip,x,area.y1,stroke,h,fg,0,255,0);
    }
}
static void terminal_row_create(Desk *d,Renderer *r,lv_obj_t *screen,const cJSON *n,int x,int y,int w,int h,double scale){
    lv_obj_t *obj=lv_obj_create(screen);
    lv_obj_remove_style_all(obj);lv_obj_clear_flag(obj,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(obj,x,y);lv_obj_set_size(obj,w,h);
    TerminalRow *row=calloc(1,sizeof(*row));
    if(!row)return;
    row->font=font_for(d,r,coordinate(dj_num(n,"fontSize",18)*scale),"终端");
    desk_screen_terminal_row(d,(int)dj_num(n,"terminalRow",-1),row->cells);
    lv_obj_set_user_data(obj,row);lv_obj_add_event_cb(obj,terminal_row_draw,LV_EVENT_ALL,row);
}
/* Printer images stay native. An LVGL object owns a copy until its last
 * animation has finished; the worker is free to replace its latest frame. */
static void media_picture_free(lv_event_t *e){
    lv_img_dsc_t *img=lv_event_get_user_data(e);
    lv_img_cache_invalidate_src(img);free((void *)img->data);free(img);
}
static int music_picture_id(const cJSON *n){
    const char *id=dj_str(n,"id","");
    return !strcmp(id,"music-cover")||!strcmp(id,"home-music-music-cover");
}
static int media_node(const cJSON *n){return music_picture_id(n)||!strcmp(dj_str(n,"id",""),"printer-media");}
static void media_picture(Desk *d,lv_obj_t *parent,const cJSON *n,int w,int h){
    int music=music_picture_id(n);
    if(!music&&(!d->focused||strcmp(dj_str(d->settings,"activeCardId",""),"printers")))return;
    if(music&&d->focused&&strcmp(dj_str(d->settings,"activeCardId",""),"music"))return;
    unsigned iw=0,ih=0,rev=(unsigned)dj_num(n,"revision",0);
    uint16_t *pixels=music?desk_music_pixels(d,rev,&iw,&ih):desk_printer_pixels(d,rev,&iw,&ih);
    if(music)lv_obj_set_style_clip_corner(parent,1,0);
    if(!pixels)return;
    lv_img_dsc_t *img=lv_obj_get_user_data(parent);lv_obj_t *view;
    if(!img){
        img=calloc(1,sizeof(*img));if(!img){free(pixels);return;}
        view=lv_img_create(parent);lv_obj_set_user_data(parent,img);
        lv_obj_add_event_cb(view,media_picture_free,LV_EVENT_DELETE,img);
        lv_img_set_pivot(view,0,0);lv_img_set_antialias(view,1);
    }else{
        view=lv_obj_get_child(parent,0);lv_img_cache_invalidate_src(img);free((void *)img->data);
    }
    img->header.w=iw;img->header.h=ih;img->header.cf=LV_IMG_CF_TRUE_COLOR;
    img->data=(const uint8_t *)pixels;img->data_size=iw*ih*2;
    int zoom=(int)fmin(8192,fmin(w*256./iw,h*256./ih));
    lv_img_set_src(view,img);lv_img_set_zoom(view,zoom);
    if(music)lv_img_set_size_mode(view,LV_IMG_SIZE_MODE_REAL);
    lv_obj_set_pos(view,(w-(int)iw*zoom/256)/2,(h-(int)ih*zoom/256)/2);lv_obj_invalidate(parent);
}
/* Version 4 QR. Draw on the physical pixel grid, including a four-module
 * quiet zone. No resizing, dithering or individual LVGL objects per cell. */
static void tv_matrix(lv_event_t *e){
    char *bits=lv_event_get_user_data(e);
    if(lv_event_get_code(e)==LV_EVENT_DELETE){free(bits);return;}
    if(lv_event_get_code(e)!=LV_EVENT_DRAW_MAIN)return;
    lv_area_t box,clip;lv_obj_get_coords(lv_event_get_target(e),&box);
    if(!_lv_area_intersect(&clip,&box,lv_event_get_param(e)))return;
    int w=lv_area_get_width(&box),h=lv_area_get_height(&box),step=(w<h?w:h)/41;
    int left=box.x1+(w-step*33)/2,top=box.y1+(h-step*33)/2;
    if(step<1)return;
    for(int j=0;j<33;j++){
        int y=top+j*step;if(y>clip.y2||y+step<=clip.y1)continue;
        for(int i=0;i<33;){
            if(bits[j*33+i]!='1'){i++;continue;}
            int start=i++;while(i<33&&bits[j*33+i]=='1')i++;
            dense_box(&clip,left+start*step,y,(i-start)*step,step,lv_color_hex(0x101315),0,255,0);
        }
    }
}
#include "pocket_paint.inc"
#include "wall_draw.inc"
#include "card_photo_draw.inc"
/* Write only the LCD's intersection with this LVGL strip. Reuse each scaled
 * row for consecutive lines; never allocate a panel-sized game framebuffer. */
static void pocket_draw(lv_event_t *event){
    Desk *d=lv_event_get_user_data(event);
    const uint32_t *lcd=desk_pocket_pixels(d);if(!lcd)return;
    int source_w=pocket_width(d->pocket->core),source_h=pocket_height(d->pocket->core);
    lv_obj_t *obj=lv_event_get_target(event);lv_area_t box,clip,part;lv_obj_get_coords(obj,&box);
    lv_disp_draw_buf_t *buf=lv_disp_get_draw_buf(lv_obj_get_disp(obj));
    if(!buf||!buf->buf_act||!_lv_area_intersect(&part,&box,lv_event_get_param(event))||!_lv_area_intersect(&clip,&part,&buf->area))return;
    int pitch=lv_area_get_width(&buf->area),w=lv_area_get_width(&box),h=lv_area_get_height(&box);
    int filter=d->pocket->filter,prev=-1,span=lv_area_get_width(&clip);
    if(w<=0||h<=0)return;
    for(int y=clip.y1;y<=clip.y2;y++){
        lv_color_t *to=(lv_color_t*)buf->buf_act+(size_t)(y-buf->area.y1)*pitch+(clip.x1-buf->area.x1);
        int sy=(y-box.y1)*source_h/h;
        int shade=filter&&h>=2*source_h&&((y-box.y1+1)*source_h/h!=sy);
        int line=sy*2+shade;
        if(prev==line){memcpy(to,to-pitch,span*sizeof(*to));continue;}
        const uint32_t *row=lcd+sy*source_w;prev=line;
        int sx=(clip.x1-box.x1)*source_w/w;
        for(int x=clip.x1;x<=clip.x2;sx++){
            uint32_t v=row[sx];uint16_t rgb=(uint16_t)(((v&248)<<8)|((v>>5)&2016)|((v>>19)&31));
            int stop=box.x1+((sx+1)*w+source_w-1)/source_w;
            if(stop>clip.x2+1)stop=clip.x2+1;
            if(shade)rgb=pk_blend565(rgb,0,filter==2?20:24);
            int grid=filter==1&&w>=2*source_w&&stop==box.x1+((sx+1)*w+source_w-1)/source_w;
            while(x<stop-grid){(to++)->full=rgb;x++;}
            if(grid){(to++)->full=pk_blend565(rgb,0,24);x++;}
        }
    }
}
#include "avatar.h"
static void node(Desk *d,Renderer *r,lv_obj_t *screen,const cJSON *n){
    const char *type=dj_str(n,"type","rect"),*text=dj_str(n,"text","");double scale=fmin(r->scale_x,r->scale_y);int x=coordinate(dj_num(n,"x",0)*r->scale_x),y=coordinate(dj_num(n,"y",0)*r->scale_y),w=coordinate(dj_num(n,"width",r->width/r->scale_x-dj_num(n,"x",0))*r->scale_x),h=coordinate(dj_num(n,"height",40)*r->scale_y);int opacity=(int)(255*fmax(0,fmin(1,dj_num(n,"opacity",1)))),radius=coordinate(dj_num(n,"radius",0)*scale);lv_color_t fg=color(dj_str(n,"color","#E5E7EB")),bg=color(dj_str(n,"background","#263244"));lv_obj_t *obj;int i,count;lv_point_t *points;cJSON *values,*v;double low=0,high=1,sample;
    if(screen==r->terminal_drawer){
        x-=coordinate((DSC_DRAWER_LEFT-14)*r->width/1024.);
        y-=coordinate(DSC_DRAWER_TOP*r->height/768.);
    }else if(screen!=lv_disp_get_scr_act(r->display))y-=lv_obj_get_y(screen);
    if(!strcmp(type,"avatar")){avatar_create(screen,n,x,y,w,h,opacity);return;}
    if(!strcmp(type,"heatmap")||!strcmp(type,"usage-chart")){dense_create(screen,n,x,y,w,h,scale);return;}
    if(!strcmp(type,"icon")){
        if(!strcmp(dj_str(n,"icon",""),"wx-coast")){
            const lv_img_dsc_t *coast=&weather_coast;
            obj=lv_img_create(screen);lv_img_set_src(obj,coast);
            lv_img_set_antialias(obj,1);lv_img_set_size_mode(obj,LV_IMG_SIZE_MODE_REAL);
            lv_img_set_zoom(obj,(uint16_t)fmax(1,lround(w*256./coast->header.w)));
            lv_obj_set_pos(obj,x,y+(h-(int)lround(w*coast->header.h/(double)coast->header.w))/2);return;
        }
        const lv_img_dsc_t *image=icon_source(r,desk_icon_image(dj_str(n,"icon","")));if(!image)return;
        int side=w<h?w:h;
        obj=lv_img_create(screen);lv_img_set_src(obj,image);
        if(d->pocket&&!strcmp(dj_str(n,"id",""),"pocket-up"))lv_img_set_angle(obj,1800);
        lv_img_set_antialias(obj,1);lv_img_set_zoom(obj,(uint16_t)fmax(1,lround(side*256./image->header.w)));
        lv_img_set_size_mode(obj,LV_IMG_SIZE_MODE_REAL);lv_obj_set_pos(obj,x+(w-side)/2,y+(h-side)/2);
        lv_obj_set_style_img_recolor(obj,fg,0);lv_obj_set_style_img_recolor_opa(obj,LV_OPA_COVER,0);lv_obj_set_style_img_opa(obj,opacity,0);return;
    }
    if(music_channel(n)){music_plot_create(r,screen,n,x,y,w,h,fg,radius,opacity);return;}
    if(plot_kind(n)){spark_create(d,r,screen,n,x,y,w,h,fg,bg,radius,opacity);return;}
    if(!strcmp(type,"text")){
        if(d->screen_terminal&&cJSON_IsNumber(dj_get(n,"terminalRow"))){
            terminal_row_create(d,r,screen,n,x,y,w,h,scale);return;
        }
        const lv_font_t *font=font_for(d,r,coordinate(dj_num(n,"fontSize",20)*scale),text);
        obj=lv_label_create(screen);lv_obj_set_pos(obj,x,y);lv_obj_set_size(obj,w>0?w:1,h>0?h:1);
        lv_label_set_long_mode(obj,d->pocket?LV_LABEL_LONG_DOT:LV_LABEL_LONG_WRAP);
        lv_obj_set_style_text_font(obj,font,0);lv_obj_set_style_text_color(obj,fg,0);lv_obj_set_style_text_opa(obj,opacity,0);
        lv_obj_set_style_text_align(obj,!strcmp(dj_str(n,"align","left"),"center")?LV_TEXT_ALIGN_CENTER:!strcmp(dj_str(n,"align","left"),"right")?LV_TEXT_ALIGN_RIGHT:LV_TEXT_ALIGN_LEFT,0);
        const char *old=lyric_slot(n)>=0?NULL:digit_previous(d,r,n);
        if(old)digit_update(d,r,obj,n,w,old);else lv_label_set_text(obj,text);
        return;
    }
    if(!strcmp(type,"rect")){
        if(screen==r->home_deck&&grid_ring_node(n))return;
        obj=rectangle(screen,x,y,w,h,fg,radius,opacity);
        if(dj_get(n,"cardPhoto"))photo_attach(d,r,obj,n,fg,w,h,radius);
        if(d->pocket&&!strcmp(dj_str(n,"id",""),"pocket-lcd"))lv_obj_add_event_cb(obj,pocket_draw,LV_EVENT_DRAW_MAIN,d);
        if((d->pocket||!strcmp(dj_str(n,"id",""),"home-pocket-pocket-banner"))&&dj_bool(n,"pocketArt",0)){
            pocket_art_select(obj,n);
            lv_obj_add_event_cb(obj,pocket_art_draw,LV_EVENT_DRAW_MAIN,d);
        }
        if((d->tv&&!strcmp(dj_str(n,"id",""),"tv-code"))||
           (d->settings_ui&&d->direct.phase==DIRECT_READY&&!strcmp(dj_str(n,"id",""),"direct-qr"))){
            const char *modules=dj_str(n,"modules","");
            if(strlen(modules)==33*33){
                char *copy=malloc(33*33);
                if(copy){memcpy(copy,modules,33*33);lv_obj_add_event_cb(obj,tv_matrix,LV_EVENT_ALL,copy);}
            }
        }
        if(media_node(n))media_picture(d,obj,n,w,h);
        if(!strcmp(dj_str(n,"id",""),"home-dock-focus")){r->dock.object=NULL;dock_target(d,r,obj,n);}
        else if(is_selector(n))selection_target(d,r,obj,n);
        return;
    }
    if(!strcmp(type,"progress")){double progress=fmax(0,fmin(1,dj_num(n,"value",0)));rectangle(screen,x,y,w,h,bg,radius,opacity);obj=rectangle(screen,x,y,(int)(w*progress),h,fg,radius,opacity);if(progress<=0)lv_obj_add_flag(obj,LV_OBJ_FLAG_HIDDEN);
        if(dj_get(n,"knobRadius")){int k=coordinate(dj_num(n,"knobRadius",0)*scale);rectangle(screen,x+(int)(w*progress)-k,y+h/2-k,k*2,k*2,fg,k,opacity);}
        return;}
    if(!strcmp(type,"line")){count=2;points=(lv_point_t*)calloc(2,sizeof(*points));if(!points)return;points[0].x=w<0?-w:0;points[0].y=h<0?-h:0;points[1].x=w>0?w:0;points[1].y=h>0?h:0;if(w<0)x+=w;if(h<0)y+=h;}
    else{
        values=dj_get(n,"values");count=cJSON_GetArraySize(values);if(count<1)return;
        if(!strcmp(type,"bars")){for(v=values->child;v;v=v->next)if(v->valuedouble>high)high=v->valuedouble;for(i=0,v=values->child;v;v=v->next,i++){int bar=(int)(h*fmax(0,v->valuedouble)/high),bw=w/count;obj=rectangle(screen,x+i*bw,dj_bool(n,"centered",0)?y+(h-bar)/2:y+h-bar,bw>3?bw-2:1,bar,fg,radius,opacity);if(bar<=0)lv_obj_add_flag(obj,LV_OBJ_FLAG_HIDDEN);}return;}
        if(count<2)return;low=1e300;high=-1e300;for(v=values->child;v;v=v->next){if(v->valuedouble<low)low=v->valuedouble;if(v->valuedouble>high)high=v->valuedouble;}if(high==low){low-=.5;high+=.5;}
        points=(lv_point_t*)calloc((size_t)count,sizeof(*points));if(!points)return;for(i=0,v=values->child;v;v=v->next,i++){sample=(v->valuedouble-low)/(high-low);points[i].x=(lv_coord_t)((double)i*w/(count-1));points[i].y=(lv_coord_t)(h*(1-sample));}
    }
    obj=lv_line_create(screen);lv_obj_add_event_cb(obj,free_line_points,LV_EVENT_DELETE,points);lv_obj_set_pos(obj,x,y);lv_line_set_points(obj,points,(uint16_t)count);lv_obj_set_style_line_color(obj,fg,0);lv_obj_set_style_line_width(obj,coordinate(dj_num(n,"strokeWidth",2)),0);lv_obj_set_style_line_opa(obj,opacity,0);lv_obj_set_style_line_rounded(obj,1,0);
}
/* Reuse widgets when only their values change. Validate the entire scene
 * before mutating any widget, so a structural change gets one clean rebuild. */
static const char *dynamic_field(const cJSON *n){
    if(lyric_slot(n)>=0)return "music-cue";
    if(dj_get(n,"cardPhoto"))return NULL;
    const char *type=dj_str(n,"type","");
    if(!strcmp(type,"rect")&&(dj_bool(n,"pocketArt",0)||media_node(n)))return "revision";
    if(cJSON_IsNumber(dj_get(n,"terminalRow")))return "terminal-cells";
    if(!strcmp(dj_str(n,"id",""),"home-dock-focus"))return "dock-focus";
    if(!strcmp(type,"rect")&&is_selector(n))return "selection-motion";
    if(!strcmp(type,"heatmap")||!strcmp(type,"usage-chart"))return "dense";
    return !strcmp(type,"text")?"text":(!strcmp(type,"rect")||!strcmp(type,"icon"))?"color":!strcmp(type,"progress")?"value":!strcmp(type,"bars")?"values":!strcmp(type,"sparkline")?"plot":NULL;
}
static int skip_dynamic(const char *field,const char *key){return field&&(!strcmp(field,key)||((!strcmp(field,"terminal-cells")||!strcmp(field,"music-cue"))&&(!strcmp(key,"revision")||!strcmp(key,"text")))||(!strcmp(field,"dense")&&(!strcmp(key,"values")||!strcmp(key,"series")))||(!strcmp(field,"plot")&&(!strcmp(key,"values")||!strcmp(key,"xValues")||!strcmp(key,"rangeMin")||!strcmp(key,"rangeMax")))||(!strcmp(field,"dock-focus")&&(!strcmp(key,"x")||!strcmp(key,"width")||!strcmp(key,"opacity")))||(!strcmp(field,"selection-motion")&&(!strcmp(key,"x")||!strcmp(key,"y")||!strcmp(key,"width")||!strcmp(key,"height")||!strcmp(key,"opacity")||!strcmp(key,"color")||!strcmp(key,"radius"))));}
static int same_except(const cJSON *a,const cJSON *b,const char *field){
    const cJSON *left=a->child,*right=b->child;
    while(left&&right&&!strcmp(left->string,right->string)){
        if(!skip_dynamic(field,left->string)&&!cJSON_Compare(left,right,1))return 0;
        left=left->next;right=right->next;
    }
    if(!left||!right){
        if(!left&&!right)return 1;
        if(!field)return 0;
    }
    const cJSON *it;
    for(it=a->child;it;it=it->next)if(!skip_dynamic(field,it->string))
        if(!cJSON_Compare(it,dj_get(b,it->string),1))return 0;
    for(it=b->child;it;it=it->next)if(!skip_dynamic(field,it->string))
        if(!dj_get(a,it->string))return 0;
    return 1;
}
static int can_update(Renderer *r,const cJSON *scene){
    const cJSON *a,*b;
    if(!r->previous_scene||!same_except(r->previous_scene,scene,"nodes"))return 0;
    a=dj_get(r->previous_scene,"nodes")->child;b=dj_get(scene,"nodes")->child;
    for(;a&&b;a=a->next,b=b->next){
        const char *field=dynamic_field(b);
        if(!same_except(a,b,field))return 0;
        if(field&&!strcmp(field,"values")&&cJSON_GetArraySize(dj_get(a,field))!=cJSON_GetArraySize(dj_get(b,field)))return 0;
    }
    return !a&&!b;
}
static void update_value(Desk *d,Renderer *r,lv_obj_t *screen,unsigned slot,const cJSON *n){
    const char *type=dj_str(n,"type","");unsigned first=r->spans[slot].first;
    int w=coordinate(dj_num(n,"width",r->width/r->scale_x-dj_num(n,"x",0))*r->scale_x);
    int h=coordinate(dj_num(n,"height",40)*r->scale_y);
    if(screen==r->home_deck&&grid_ring_node(n))return;
    if((d->pocket||!strcmp(dj_str(n,"id",""),"home-pocket-pocket-banner"))&&dj_bool(n,"pocketArt",0))pocket_art_select(lv_obj_get_child(screen,(int)first),n);
    else if(!strcmp(type,"rect")&&media_node(n))media_picture(d,lv_obj_get_child(screen,(int)first),n,w,h);
    else if(!strcmp(dj_str(n,"id",""),"home-dock-focus"))dock_target(d,r,lv_obj_get_child(screen,(int)first),n);
    else if(is_selector(n))selection_target(d,r,lv_obj_get_child(screen,(int)first),n);
    else if(!strcmp(type,"heatmap")||!strcmp(type,"usage-chart")){
        lv_obj_t *obj=lv_obj_get_child(screen,(int)first);DensePlot *p=lv_obj_get_user_data(obj);
        if(p){dense_load(p,n,fmin(r->scale_x,r->scale_y));lv_obj_invalidate(obj);}
    }
    else if(d->screen_terminal&&cJSON_IsNumber(dj_get(n,"terminalRow"))){
        lv_obj_t *obj=lv_obj_get_child(screen,(int)first);
        TerminalRow *row=lv_obj_get_user_data(obj);
        if(row){desk_screen_terminal_row(d,(int)dj_num(n,"terminalRow",-1),row->cells);lv_obj_invalidate(obj);}
    }
    else if(!strcmp(type,"text")){
        lv_obj_t *label=lv_obj_get_child(screen,(int)first);
        if(lyric_slot(n)>=0)lv_label_set_text(label,dj_str(n,"text",""));
        else digit_update(d,r,label,n,w,NULL);
    }
    else if(!strcmp(type,"icon"))lv_obj_set_style_img_recolor(lv_obj_get_child(screen,(int)first),color(dj_str(n,"color","#F4F4F5")),0);
    else if(music_channel(n)){
        if(r->spans[slot].count)music_plot_update(d,r,lv_obj_get_child(screen,(int)first),n);
    }
    else if(plot_kind(n)){if(r->spans[slot].count)spark_update(d,r,lv_obj_get_child(screen,(int)first),n);}
    else if(!strcmp(type,"rect"))lv_obj_set_style_bg_color(lv_obj_get_child(screen,(int)first),color(dj_str(n,"color","#E5E7EB")),0);
    else if(!strcmp(type,"progress")){
        double progress=fmax(0,fmin(1,dj_num(n,"value",0)));lv_obj_t *obj=lv_obj_get_child(screen,(int)first+1);
        lv_obj_set_width(obj,(int)(w*progress)>0?(int)(w*progress):1);
        if(progress>0)lv_obj_clear_flag(obj,LV_OBJ_FLAG_HIDDEN);else lv_obj_add_flag(obj,LV_OBJ_FLAG_HIDDEN);
        if(dj_get(n,"knobRadius")){lv_obj_t *knob=lv_obj_get_child(screen,(int)first+2);lv_obj_set_x(knob,lv_obj_get_x(obj)+(int)(w*progress)-lv_obj_get_width(knob)/2);}
    }else if(!strcmp(type,"bars")){
        const cJSON *values=dj_get(n,"values"),*v;double high=1;unsigned i=0;
        int y=coordinate(dj_num(n,"y",0)*r->scale_y);
        if(screen!=lv_disp_get_scr_act(r->display))y-=lv_obj_get_y(screen);
        lv_area_t parent;lv_obj_get_coords(screen,&parent);
        int x=parent.x1+coordinate(dj_num(n,"x",0)*r->scale_x);
        lv_area_t area={x-2,parent.y1+y-2,x+w+2,parent.y1+y+h+2};
        _lv_inv_area(r->display,&area); /* Forty bars share one damage rectangle. */
        for(v=values?values->child:NULL;v;v=v->next)if(v->valuedouble>high)high=v->valuedouble;
        for(v=values?values->child:NULL;v;v=v->next,i++){
            int bar=(int)(h*fmax(0,v->valuedouble)/high);lv_obj_t *obj=lv_obj_get_child(screen,(int)(first+i));
            lv_obj_set_y(obj,dj_bool(n,"centered",0)?y+(h-bar)/2:y+h-bar);lv_obj_set_height(obj,bar>0?bar:1);
            if(bar>0)lv_obj_clear_flag(obj,LV_OBJ_FLAG_HIDDEN);else lv_obj_add_flag(obj,LV_OBJ_FLAG_HIDDEN);
        }
    }
}
enum {HOME_GROUPS=5};
static int group_ranges(const cJSON *scene,int bounds[HOME_GROUPS+1]){
    const char *key[]={"deckStart","deckEnd","dockStart","sheetStart"};
    if(!scene||!dj_get(scene,"sheetStart"))return 0;
    bounds[0]=0;bounds[5]=cJSON_GetArraySize(dj_get(scene,"nodes"));
    for(int i=0;i<4;i++){bounds[i+1]=(int)dj_num(scene,key[i],-1);if(bounds[i+1]<bounds[i]||bounds[i+1]>bounds[5])return 0;}
    return 1;
}
static lv_obj_t *home_group(Renderer *r,lv_obj_t *screen,int group,int grid){
    static const int y[]={0,HOME_DECK_TOP,HOME_DECK_BOTTOM,650,330};
    static const int bottom[]={HOME_DECK_TOP,HOME_DECK_BOTTOM,HOME_DOCK_TOP,747,645};
    lv_obj_t *obj=lv_obj_create(screen);lv_obj_remove_style_all(obj);
    int top_px,bottom_px;
    if(r->height>r->width){
        HomeUpright p=home_upright(r->width,r->height);
        int top[]={0,p.top-2,p.links+p.link_h,650+p.footer,260+p.footer};
        int end[]={p.top,p.links+p.link_h+2,HOME_DOCK_TOP+p.footer,747+p.footer,645+p.footer};
        top_px=top[group]*r->width/HOME_W;bottom_px=end[group]*r->width/HOME_W;
    }else{
        top_px=(group==4?260:y[group])*r->height/HOME_H;bottom_px=bottom[group]*r->height/HOME_H;
    }
    if(grid&&group<3){
        int bounds[]={0,86*r->width/HOME_W,r->height-168*r->width/HOME_W,r->height-112*r->width/HOME_W};
        top_px=bounds[group];bottom_px=bounds[group+1];
    }
    if(group==4)top_px=r->height-596*r->width/HOME_W;
    lv_obj_set_pos(obj,0,top_px);
    lv_obj_set_size(obj,r->width,bottom_px-top_px+2);
    if(grid&&group==1)lv_obj_add_event_cb(obj,grid_focus_draw,LV_EVENT_DRAW_POST,&r->ring);
    lv_obj_clear_flag(obj,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
    return obj;
}
static void set_slot(Desk *d,Renderer *r,lv_obj_t *parent,int index,const cJSON *item){
    if(r->motion.preparing)outgoing_feedback(r);
    r->spans[index].parent=parent;r->spans[index].first=lv_obj_get_child_cnt(parent);
    node(d,r,parent,item);
    r->spans[index].count=lv_obj_get_child_cnt(parent)-r->spans[index].first;
}
/* Keep two recently used carousel widget groups. The five visible groups
 * keep their draw order, so a restored preview remains under the open sheet. */
static int switch_deck(Renderer *r,int old_index,int index,const cJSON *old_node,
                       const WidgetSpan *old_spans,int count,SavedDeck *incoming){
    SavedDeck *slot=NULL;
    for(int i=0;i<2;i++){
        SavedDeck *candidate=&r->saved_deck[i];
        if(!candidate->root)continue;
        if(candidate->nodes&&candidate->index==index){slot=candidate;break;}
        if(!slot||candidate->used<slot->used)slot=candidate;
    }
    if(!slot||!count)return 0;
    SavedDeck outgoing={.root=r->groups[1],.nodes=cJSON_CreateArray(),
        .spans=malloc((size_t)count*sizeof(*old_spans)),.length=count,.index=old_index,.used=desk_millis()};
    if(!outgoing.nodes||!outgoing.spans)goto failed;
    memcpy(outgoing.spans,old_spans,(size_t)count*sizeof(*old_spans));
    for(int i=0;i<count;i++,old_node=old_node->next){
        cJSON *copy=dj_clone(old_node);
        if(!copy)goto failed;
        cJSON_AddItemToArray(outgoing.nodes,copy);
    }
    *incoming=*slot;*slot=outgoing;
    if(incoming->nodes&&incoming->index==index)r->deck_hits++;
    else{
        if(incoming->length)lv_obj_clean(incoming->root);
        cJSON_Delete(incoming->nodes);free(incoming->spans);
        incoming->nodes=NULL;incoming->spans=NULL;incoming->length=0;
    }
    /* A retained, hidden deck must not schedule frames behind the new page.
     * Its next comparison is against the settled samples in outgoing.nodes. */
    for(int i=r->plots.running-1;i>=0;i--){
        SparkPlot *p=r->plots.slots[i];
        if(lv_obj_get_parent(p->object)==slot->root){
            p->count=spark_sample(p->slide,1,p->points);spark_stop(p);
        }
    }
    digit_settle(&r->digits,slot->root);
    lv_obj_add_flag(slot->root,LV_OBJ_FLAG_HIDDEN);
    r->groups[1]=r->home_deck=incoming->root;
    lv_obj_clear_flag(incoming->root,LV_OBJ_FLAG_HIDDEN);
    if(!incoming->length)lv_obj_update_layout(incoming->root);
    return 1;
failed:
    cJSON_Delete(outgoing.nodes);free(outgoing.spans);return 0;
}
static int sync_home(Desk *d,Renderer *r,const cJSON *scene){
    int before[6],after[6],changed=0;
    if(dj_bool(scene,"grid",0)!=dj_bool(r->previous_scene,"grid",0))return -1;
    if(!r->groups[0]||!group_ranges(r->previous_scene,before)||!group_ranges(scene,after))return -1;
    WidgetSpan old[256];memcpy(old,r->spans,sizeof(old));
    const cJSON *old_nodes=dj_get(r->previous_scene,"nodes"),*nodes=dj_get(scene,"nodes");
    for(int g=0;g<HOME_GROUPS;g++){
        int length=after[g+1]-after[g],previous=before[g+1]-before[g],compatible=length==previous;
        int same_dock=g==3&&dj_get(scene,"dockSelection")&&dj_num(scene,"dockSelection",-1)==dj_num(r->previous_scene,"dockSelection",-2);
        if(compatible&&same_dock){
            memcpy(r->spans+after[g],old+before[g],(size_t)length*sizeof(*old));
            continue;
        }
        const cJSON *first=cJSON_GetArrayItem(old_nodes,before[g]),*target=cJSON_GetArrayItem(nodes,after[g]);
        const WidgetSpan *spans=old+before[g];SavedDeck incoming={0};
        if(g==1&&r->saved_deck[0].root){
            int from=(int)dj_num(r->previous_scene,"pagerIndex",-1),to=(int)dj_num(scene,"pagerIndex",-1);
            if(from>=0&&to>=0&&from!=to&&switch_deck(r,from,to,first,spans,previous,&incoming)){
                first=incoming.nodes?incoming.nodes->child:NULL;spans=incoming.spans;
                previous=incoming.length;compatible=length==previous;changed=1;
            }
        }
        const cJSON *a=first,*b=target;
        for(int j=0;compatible&&j<length;j++,a=a->next,b=b->next){
            const char *field=dynamic_field(b);
            if(!same_except(a,b,field)||(field&&!strcmp(field,"values")&&cJSON_GetArraySize(dj_get(a,field))!=cJSON_GetArraySize(dj_get(b,field))))compatible=0;
        }
        lv_obj_t *root=r->groups[g];b=target;a=first;
        if(!compatible){
            if(g==4){
                /* The sheet parent covers half the display. Invalidate only
                 * its actual children when uncovering the deck underneath. */
                while(lv_obj_get_child_cnt(root))lv_obj_del(lv_obj_get_child(root,-1));
            }else{
                lv_area_t area;lv_obj_get_coords(root,&area);_lv_inv_area(r->display,&area);
                if(g==3){r->dock.object=NULL;r->dock.running=0;}
                r->plots.retain=r->plots.carry_allowed;
                if(previous)lv_obj_clean(root);
                r->plots.retain=0;
            }
            for(int j=0;j<length;j++,b=b->next)set_slot(d,r,root,after[g]+j,b);
            spark_release_retained(&r->plots);
            changed=1;
        }else{
            for(int j=0;j<length;j++,a=a->next,b=b->next){
                unsigned slot=(unsigned)(after[g]+j);r->spans[slot]=spans[j];
                if(!cJSON_Compare(a,b,1)){update_value(d,r,root,slot,b);changed=1;}
            }
        }
        cJSON_Delete(incoming.nodes);free(incoming.spans);
    }
    return changed;
}
static void free_line_points(lv_event_t *event){free(lv_event_get_user_data(event));}
/* Bind live widgets first. Only after a complete visual match, restore the
 * cached pixels behind the moving crop and redraw active selector tracks.
 * Do not use pending_native: that shortcut would leave the old tab attached. */
static int weather_restore(Renderer *r,const cJSON *scene){
    const ViewState *v=&r->motion.view;
    if(v->section>=3)return 0;
    uint64_t sig=weather_pixels(scene);
    for(int i=0;i<RASTER_SLOTS;i++){
        RasterPage *p=&r->cache[i];
        if(!p->runs||!p->weather_pixels||p->weather_pixels!=sig||p->view.rotation!=v->rotation)continue;
        lv_obj_update_layout(lv_disp_get_scr_act(r->display));
        unpack_raster(r,p);
        _lv_inv_area(r->display,NULL);
        for(int j=0;j<12;j++){
            SelectionMotion *s=&r->selectors[j];
            if(!s->object||!s->running)continue;
            lv_area_t start={s->x-3,s->y-3,s->x+s->width+3,s->y+s->height+3};
            lv_area_t end={s->tx-3,s->ty-3,s->tx+s->tw+3,s->ty+s->th+3};
            _lv_inv_area(r->display,&start);_lv_inv_area(r->display,&end);
        }
        lv_refr_now(r->display);
        p->used=desk_millis();r->cache_hits++;r->motion.cache_hit=1;
        return 1;
    }
    return 0;
}
/* Weather changes can replace a curve with bars or a different number of
 * icons. A rebuilt LVGL tree invalidates the entire screen. Its old pixels
 * are still intact in the back buffer: discard equal prefixes and suffixes,
 * then cover both versions of the changed run, including removed widgets. */
static int weather_damage(Renderer *r,const cJSON *scene){
    const Motion *m=&r->motion;
    if(!r->staging||!m->preparing||m->kind!=CONTENT||strcmp(m->view.card,"weather")||
       !r->previous_scene||!r->touch_navigation||r->pet_visible||r->toast)return 0;
    if(weather_restore(r,scene))return 1;
    if(!cJSON_Compare(dj_get(r->previous_scene,"background"),dj_get(scene,"background"),1)||
       !cJSON_Compare(dj_get(r->previous_scene,"width"),dj_get(scene,"width"),1)||
       !cJSON_Compare(dj_get(r->previous_scene,"height"),dj_get(scene,"height"),1))return 0;
    const cJSON *a=dj_get(r->previous_scene,"nodes")->child,*b=dj_get(scene,"nodes")->child;
    if(!a||!b)return 0;
    const cJSON *az=a->prev,*bz=b->prev;
    while(a&&b&&cJSON_Compare(a,b,1)){a=a->next;b=b->next;}
    if(!a||!b)return 0;
    while(az!=a&&bz!=b&&(cJSON_Compare(az,bz,1)||
        (!strcmp(dj_str(az,"motion",""),"action-focus")&&!strcmp(dj_str(bz,"motion",""),"action-focus")))){
        az=az->prev;bz=bz->prev;
    }
    lv_obj_update_layout(lv_disp_get_scr_act(r->display));
    _lv_inv_area(r->display,NULL);
    /* A new date moves two small rectangles and changes the summary. Keep
     * those islands separate instead of repainting every day between them. */
    lv_area_t dirty={0};int changed=0;
    while(a!=az&&b!=bz&&!strcmp(dj_str(a,"id",""),dj_str(b,"id",""))){
        if(!cJSON_Compare(a,b,1)){
            lv_area_t before=raster_bounds(r,a),after=raster_bounds(r,b);
            if(changed==0)dirty=before;
            _lv_area_join(&dirty,&dirty,&before);_lv_area_join(&dirty,&dirty,&after);
            if(++changed<=8){_lv_inv_area(r->display,&before);_lv_inv_area(r->display,&after);}
        }
        a=a->next;b=b->next;
    }
    if(changed>8){_lv_inv_area(r->display,NULL);_lv_inv_area(r->display,&dirty);}
    dirty=raster_bounds(r,a);
    for(int pass=0;pass<2;pass++){
        for(const cJSON *n=pass?b:a;n;n=n->next){
            lv_area_t extent=raster_bounds(r,n);
            _lv_area_join(&dirty,&dirty,&extent);
            if(n==(pass?bz:az))break;
        }
    }
    _lv_inv_area(r->display,&dirty);
    lv_refr_now(r->display);r->damage_repaints++;return 1;
}
/* The LCD already shows the complete cached frame. Recreating LVGL objects
 * can invalidate their whole parents, even when every pixel is unchanged.
 * Account for both old and new bounds before replacing that damage list. */
static void refresh_widgets(Desk *d,Renderer *r,const cJSON *scene){
    lyric_begin(d,r,scene);
    RasterPage *source=r->rebase;
    if(!source){if(!weather_damage(r,scene))lv_refr_now(r->display);return;}
    lv_obj_update_layout(lv_disp_get_scr_act(r->display));
    if(!source->nodes||!r->staging||r->pet_visible||source->layout!=raster_layout(scene)){
        lv_area_t all={0,0,r->width-1,r->height-1};
        _lv_inv_area(r->display,&all);lv_refr_now(r->display);return;
    }
    _lv_inv_area(r->display,NULL);
    unsigned i=0,changed=0;
    const cJSON *nodes=dj_get(scene,"nodes");
    for(const cJSON *v=nodes->child;v;v=v->next,i++){
        if(i<source->node_count&&source->nodes[i].hash==hash_item(UINT64_C(14695981039346656037),v))continue;
        lv_area_t rect=raster_bounds(r,v);
        if(i<source->node_count)_lv_area_join(&rect,&rect,&source->nodes[i].bounds);
        _lv_inv_area(r->display,&rect);changed++;
    }
    for(;i<source->node_count;i++){_lv_inv_area(r->display,&source->nodes[i].bounds);changed++;}
    if(changed){lv_refr_now(r->display);r->damage_repaints++;}
    else{r->staging=0;r->unchanged_restores++;}
}
static void start_new_digits(Renderer *r,uint64_t painted){
    if(r->digits.count&&!r->digits.next)r->digits.start=painted;
    for(int i=0;i<r->digits.count;i++)if(r->digits.slots[i]->start==UINT64_MAX)r->digits.slots[i]->start=painted;
}
static void remember_frame(Renderer *r,const cJSON *scene,uint64_t start){
    /* Synchronize all newly animated plots with the first painted frame.
     * A layout rebuild can take a substantial part of a tween on the board.
     * An existing tween on an unrelated plot keeps its own deadline. */
    SparkBank *bank=&r->plots;
    uint64_t painted=desk_millis();
    r->painted_music_epoch=r->music_epoch;
    start_new_digits(r,painted);
    if(r->lyrics&&r->lyrics->start==UINT64_MAX)r->lyrics->start=r->lyrics->last=r->lyrics->due=painted;
    if(bank->running){
        int started=0;
        for(int i=0;i<bank->running;i++)if(bank->slots[i]->start==UINT64_MAX){
            bank->slots[i]->start=painted;started++;
        }
        if(started==bank->running){bank->start=painted;bank->next=0;}
    }
    r->widget_generation++;
    cJSON_Delete(r->previous_scene);r->previous_scene=dj_clone(scene);
    r->cache_due=r->motion.preparing&&r->motion.kind==CONTENT&&r->motion.cache_hit?0:desk_millis()+70;
    r->last_render_ms=desk_millis()-start;if(r->last_render_ms>r->max_render_ms)r->max_render_ms=r->last_render_ms;
}
#ifdef _WIN32
const uint16_t *desk_pocket_preview_pixels(Desk *d){
    Renderer *r=d->renderer;return r?r->pixels:NULL;
}
#endif
void desk_renderer_pocket(Desk *d){
    Renderer *r=d->renderer;DeskPocket *p=d->pocket;
    if(!p||!r||!r->active||r->queued||r->pending_native||r->rebase||r->force_native||desk_renderer_animating(d))return;
    if(strcmp(dj_str(r->previous_scene,"id",""),"pocket-game"))return;
    cJSON *nodes=dj_get(r->previous_scene,"nodes");unsigned slot=0;int drawn=0;
    for(const cJSON *n=nodes?nodes->child:NULL;n&&slot<256;n=n->next,slot++){
        WidgetSpan *s=r->spans+slot;if(s->count!=1||!s->parent)continue;
        if(!strcmp(dj_str(n,"id",""),"pocket-lcd")){
            lv_obj_invalidate(lv_obj_get_child(s->parent,(int)s->first));drawn=1;
        }else if(pocket_pressed(p)!=p->visual){
            unsigned key=(unsigned)dj_num(n,"buttonMask",0);
            if(key&(pocket_pressed(p)^p->visual))lv_obj_set_style_bg_color(lv_obj_get_child(s->parent,(int)s->first),
                color(dj_str(n,pocket_pressed(p)&key?"pressedColor":"color","#525256")),0);
        }
    }
    p->visual=pocket_pressed(p);
    if(drawn){lv_refr_now(r->display);r->widget_generation++;r->partial_frames++;p->perf.drawn++;}
}
int desk_renderer_stopwatch(Desk *d,uint64_t elapsed){
    Renderer *r=d->renderer;
    if(!r||!r->active||r->queued||r->pending_native||r->rebase||r->force_native||desk_renderer_animating(d))return 0;
    unsigned sec=(unsigned)(elapsed/1000),cs=(unsigned)(elapsed/10%100);
    char text[20];
    if(sec>=3600)snprintf(text,sizeof(text),"%u:%02u:%02u.%02u",sec/3600,sec/60%60,sec%60,cs);
    else snprintf(text,sizeof(text),"%02u:%02u.%02u",sec/60,sec%60,cs);
    cJSON *nodes=dj_get(d->frame,"nodes"),*previous=dj_get(r->previous_scene,"nodes");
    cJSON *a=nodes?nodes->child:NULL,*b=previous?previous->child:NULL;
    unsigned slot=0;
    while(a&&b&&strcmp(dj_str(a,"id",""),"watch-digit-1")){a=a->next;b=b->next;slot++;}
    size_t length=strlen(text),i=0;
    for(cJSON *n=a;n&&!strncmp(dj_str(n,"id",""),"watch-digit-",sizeof("watch-digit-")-1);n=n->next)i++;
    if(!a||!b||i!=length)return 0;
    unsigned changed=0;
    for(i=0;i<length;i++,a=a->next,b=b->next,slot++){
        if(!b||strcmp(dj_str(a,"id",""),dj_str(b,"id","")))return 0;
        char digit[2]={text[i],0};
        if(!strcmp(dj_str(a,"text",""),digit))continue;
        if(!cJSON_SetValuestring(dj_get(a,"text"),digit)||!cJSON_SetValuestring(dj_get(b,"text"),digit))return 0;
        update_value(d,r,r->spans[slot].parent,slot,a);changed++;
    }
    if(changed){
        lv_refr_now(r->display);
        /* The stopwatch updates in place and skips remember_frame. */
        start_new_digits(r,desk_millis());r->widget_generation++;r->partial_frames++;
    }
    return 1;
}
int desk_renderer_slider(Desk *d,const char *bar_id,const char *label_id,double fraction,int percent,char *error){
    /* Home sheets and the control center update just a track and a caption. */
    Renderer *r=d->renderer;
    int first=dj_bool(d->frame,"center",0)?0:(int)dj_num(d->frame,"sheetStart",-1),bar_slot=-1,label_slot=-1;
    cJSON *nodes=dj_get(d->frame,"nodes"),*bar=NULL,*label=NULL;
    uint64_t start=desk_millis();
    char caption[12];
    if(first>=0){
        int i=first;
        for(cJSON *n=cJSON_GetArrayItem(nodes,first);n;n=n->next,i++){
            const char *id=dj_str(n,"id","");
            if(!strcmp(id,bar_id)){bar=n;bar_slot=i;}
            else if(!strcmp(id,label_id)){label=n;label_slot=i;}
        }
    }
    snprintf(caption,sizeof(caption),"%d%%",percent);
    if(!cJSON_IsNumber(dj_get(bar,"value"))||!cJSON_SetValuestring(dj_get(label,"text"),caption))
        return desk_render(d,error);
    cJSON_SetNumberValue(dj_get(bar,"value"),fraction);
    if(!r)return 1;
    if(!r->active||r->queued||r->rebase||r->pending_native||r->force_native||
       desk_renderer_animating(d)||r->motion.view.panel!=d->home.panel||bar_slot<0||label_slot<0||bar_slot>=256||label_slot>=256)
        return desk_renderer_scene(d,d->frame,error);
    cJSON *prior=dj_get(r->previous_scene,"nodes");
    cJSON *old_bar=cJSON_GetArrayItem(prior,bar_slot),*old_label=cJSON_GetArrayItem(prior,label_slot);
    if(strcmp(dj_str(old_bar,"id",""),bar_id)||strcmp(dj_str(old_label,"id",""),label_id)||
       !r->spans[bar_slot].parent||!r->spans[label_slot].parent||
       !cJSON_IsNumber(dj_get(old_bar,"value"))||!cJSON_SetValuestring(dj_get(old_label,"text"),caption))
        return desk_renderer_scene(d,d->frame,error);
    cJSON_SetNumberValue(dj_get(old_bar,"value"),fraction);
    update_value(d,r,r->spans[bar_slot].parent,bar_slot,bar);
    update_value(d,r,r->spans[label_slot].parent,label_slot,label);
    lv_refr_now(r->display);
    r->partial_frames++;r->widget_generation++;
    uint64_t now=desk_millis();
    r->cache_due=now+70;r->last_render_ms=now-start;
    if(r->last_render_ms>r->max_render_ms)r->max_render_ms=r->last_render_ms;
    return 1;
}
void desk_renderer_terminal_drawer(Desk *d,int offset){
    Renderer *r=d->renderer;
    if(r&&r->terminal_drawer)
        lv_obj_set_x(r->terminal_drawer,coordinate((DSC_DRAWER_LEFT-14+offset)*r->width/1024.));
}
int desk_renderer_scene(Desk *d,const cJSON *scene,char *error){
    Renderer *r=(Renderer*)d->renderer;lv_obj_t *screen;cJSON *nodes,*it;int i,rotation,status;uint64_t start=desk_millis();if(!r||!desk_scene_valid(scene,error))return 0;
    if(r->cue.layer)forget_cue(r);
#ifdef DESK_WITH_G2D
    if(r->g2d&&!d->clock_notice_visible)desk_g2d_ripple(r->g2d,0,0,NULL,0);
#endif
    if(r->motion.soft&&r->motion.effect==DESK_LAYER_EXPAND){
        ViewState next=current_view(d);
        if(changed_view(r->motion.view,next)==STILL){r->queued_view=next;r->queued=1;return 1;}
        r->queued=0;
    }
    /* Leave the visible blend intact on quick reversals. The logical card and
     * its event handlers already advanced; present only the latest queued view. */
    if(r->active&&d->home.enabled&&(r->motion.playing||(r->queued&&start<r->queued_ready_at))){
        ViewState next=current_view(d);
        if(changed_view(r->queued?r->queued_view:r->motion.view,next)){
            r->coalesced++;
#ifdef DESK_WITH_G2D
            Motion *m=&r->motion;
            ViewState target=m->view.focus==next.focus?m->view:m->expand_origin;
            if(m->effect!=DESK_LAYER_EXPAND||next.rotation!=target.rotation||next.notice||
               next.display!=DESK_DISPLAY_ACTIVE||strcmp(target.card,next.card)||
               !desk_g2d_target_expand(r->g2d,next.focus))desk_g2d_expedite(r->g2d);
#endif
        }
        r->queued_view=next;r->queued=1;return 1;
    }
    if(r->lyrics&&!lyric_can_continue(d,r,scene)){
        lyric_finish(r);r->ui_pending|=UI_MUSIC;
    }
    rotation=desk_rotation(d);
    status=!d->clock_notice_visible&&d->display.state==DESK_DISPLAY_ACTIVE&&
        (!d->focused||cJSON_GetArraySize(dj_get(scene,"actions"))==0)&&
        (d->home.enabled?d->focused:dj_bool(d->settings,"showStatusBar",1));
    if(r->touch_navigation!=d->touch_navigation){
        r->touch_navigation=d->touch_navigation;
        const cJSON *previous_nodes=dj_get(r->previous_scene,"nodes");
        for(const cJSON *n=previous_nodes?previous_nodes->child:NULL;n;n=n->next){
            if(strcmp(dj_str(n,"motion",""),"action-focus"))continue;
            for(int j=0;j<12;j++)if(r->selectors[j].object&&!strcmp(r->selectors[j].id,dj_str(n,"id","")))
                selection_target(d,r,r->selectors[j].object,n);
        }
    }
    ViewState prior=r->motion.view;
    const char *style=dj_str(dj_get(d->settings,"appearance"),"motion","fluid");
    r->motion_style=!strcmp(style,"reduced")?2:!strcmp(style,"quick")?1:0;
    int prepared=prepare_motion(d,r);
    r->plots.carry_allowed=!prepared&&!d->headless&&r->active&&!r->rebase&&!r->staging&&
        r->previous_scene&&same_page(prior,r->motion.view)&&prior.display==r->motion.view.display;
    if(prepared==2){ready_motion(r,1);return 1;}
    if(!prepared&&r->pending_native)return 1;
    const cJSON *lane=d->focused?dj_get(scene,"scroll"):NULL;
    int recycled=lane&&!prepared&&!r->force_native&&rotation==r->previous_rotation&&status==r->previous_status?
        lane_recycle(d,r,scene):0;
    int canvas_changed=r->force_native||r->lane||lane;r->force_native=0;
    if(!canvas_changed&&rotation==r->previous_rotation&&d->focused==r->previous_focus&&status==r->previous_status){
        int changes=sync_home(d,r,scene);
        if(changes>=0){
            if(changes||r->rebase){if(prepared)r->motion.paint_begin=desk_millis();refresh_widgets(d,r,scene);r->partial_frames++;remember_frame(r,scene,start);}
            else{r->skipped_frames++;r->last_render_ms=desk_millis()-start;}
            ready_motion(r,prepared);return 1;
        }
    }
    if(!canvas_changed&&rotation==r->previous_rotation&&d->focused==r->previous_focus&&status==r->previous_status&&can_update(r,scene)){
        const cJSON *old=dj_get(r->previous_scene,"nodes")->child;int changed=0;
        lv_disp_set_default(r->display);screen=lv_disp_get_scr_act(r->display);
        for(it=dj_get(scene,"nodes")->child,i=0;it;it=it->next,old=old->next,i++)if(!cJSON_Compare(old,it,1)){update_value(d,r,r->spans[i].parent,(unsigned)i,it);changed=1;}
        if(changed||r->rebase){if(prepared)r->motion.paint_begin=desk_millis();refresh_widgets(d,r,scene);r->partial_frames++;remember_frame(r,scene,start);}
        else{r->skipped_frames++;r->last_render_ms=desk_millis()-start;}
        ready_motion(r,prepared);return 1;
    }
#ifdef __linux__
    if(r->map&&!r->g2d&&r->active&&d->display_lock>=0){struct fb_var_screeninfo current;if(!ioctl(r->fb,FBIOGET_VSCREENINFO,&current)){size_t offset=(size_t)current.yoffset*r->stride+current.xoffset*2;if(offset+(r->physical_height-1)*r->stride+r->physical_width*2<=r->map_size)r->offset=offset;}}
#endif
    if(!r->boot_pending&&r->g2d&&r->shadow&&(rotation!=r->previous_rotation||
       (!prepared&&r->previous_scene&&strcmp(dj_str(r->previous_scene,"background",""),dj_str(scene,"background","")))))r->staging=1;
    r->rotation=rotation;r->width=(r->rotation==90||r->rotation==270)?r->physical_height:r->physical_width;r->height=(r->rotation==90||r->rotation==270)?r->physical_width:r->physical_height;
    r->scale_x=r->width/dj_num(scene,"width",r->width);r->scale_y=r->height/dj_num(scene,"height",r->height);
    if(r->driver.hor_res!=r->width||r->driver.ver_res!=r->height){r->driver.hor_res=r->width;r->driver.ver_res=r->height;lv_disp_drv_update(r->display,&r->driver);}lv_disp_set_default(r->display);screen=lv_disp_get_scr_act(r->display);clear_saved_decks(r);r->dock.object=NULL;r->dock.running=0;
    r->plots.retain=r->plots.carry_allowed&&!r->staging;
    lv_obj_clean(screen);r->lane=r->lane_bar=NULL;r->plots.retain=0;r->home_deck=NULL;memset(r->groups,0,sizeof(r->groups));
    companion_overlay(d,r);
    lv_obj_clear_flag(screen,LV_OBJ_FLAG_SCROLLABLE);lv_obj_set_style_bg_color(screen,color(dj_str(scene,"background","#111827")),0);lv_obj_set_style_bg_opa(screen,LV_OPA_COVER,0);nodes=dj_get(scene,"nodes");
    r->terminal_drawer=NULL;
    int drawer_start=d->screen_terminal?(int)dj_num(scene,"terminalDrawerStart",-1):-1;
    int bounds[6],group=0,grouped=d->home.enabled&&!d->focused&&group_ranges(scene,bounds);
    if(!*desk_wall_id(d->settings)||d->pocket||d->tv||d->display.state!=DESK_DISPLAY_ACTIVE)wall_release(r);
    if(d->pocket||d->tv||d->display.state!=DESK_DISPLAY_ACTIVE)photo_trim(r,0);
    if(!grouped&&dj_get(scene,"cardPhoto")){
        lv_obj_t *layer=lv_obj_create(screen);lv_obj_remove_style_all(layer);
        lv_obj_clear_flag(layer,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_size(layer,r->width,r->height);
        photo_attach(d,r,layer,scene,color(dj_str(scene,"background","#111827")),r->width,r->height,0);
    }
    if(grouped){
        wall_attach(d,r,screen,scene);
        for(i=0;i<5;i++){
            r->groups[i]=home_group(r,screen,i,dj_bool(scene,"grid",0));
            if(i==1&&r->shadow)for(int j=0;j<2;j++){
                r->saved_deck[j].root=home_group(r,screen,i,dj_bool(scene,"grid",0));
                lv_obj_add_flag(r->saved_deck[j].root,LV_OBJ_FLAG_HIDDEN);
            }
        }
        lv_obj_update_layout(screen);r->home_deck=r->groups[1];
    }
    r->lane_flat=lane_uniform(scene,lane,r->touch_navigation);
    int begin=(int)dj_num(lane,"nodeStart",-1),end=(int)dj_num(lane,"nodeEnd",-1);
    for(it=nodes?nodes->child:NULL,i=0;it;it=it->next,i++){
        lv_obj_t *parent=screen;
        if(i==begin)lane_setup(r,screen,lane);
        if(r->lane&&((i>=begin&&i<end)||(!strcmp(dj_str(it,"motion",""),"action-focus")&&
           d->home.option>=dj_num(lane,"actionStart",0)&&d->home.option<dj_num(lane,"actionEnd",0))))parent=r->lane;
        if(grouped){while(group<4&&i>=bounds[group+1])group++;parent=r->groups[group];}
        if(i==drawer_start){
            lv_obj_t *drawer=r->terminal_drawer=lv_obj_create(screen);
            lv_obj_remove_style_all(drawer);lv_obj_clear_flag(drawer,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_y(drawer,coordinate(DSC_DRAWER_TOP*r->height/768.));
            lv_obj_set_size(drawer,coordinate((1024-DSC_DRAWER_LEFT+14)*r->width/1024.),coordinate(DSC_DRAWER_HEIGHT*r->height/768.));
            desk_renderer_terminal_drawer(d,desk_screen_terminal_offset(d));
        }
        if(r->terminal_drawer)parent=r->terminal_drawer;
        set_slot(d,r,parent,i,it);
    }
    spark_release_retained(&r->plots);
    if(status){
        const char *status=d->home.enabled?"‹  返回主页":d->focused?
            "DSC  ·  卡片操作中  ·  转动/短按操作  ·  长按返回":
            "DSC  ·  转动换卡  ·  短按进入  ·  长按返回";
        double ui_scale=fmax(.75,r->width/1024.0);
        int margin=coordinate(12*ui_scale),padding=coordinate(6*ui_scale);
        int bar_height=coordinate((d->home.enabled?56:36)*ui_scale);
        const lv_font_t *font=font_for(d,r,coordinate(18*ui_scale),status);
        lv_obj_t *label;
        if(bar_height<(int)font->line_height+2*padding)bar_height=font->line_height+2*padding;
        rectangle(screen,0,r->height-bar_height,d->home.enabled?coordinate(154*ui_scale):r->width,bar_height,color(d->home.enabled?"#232327":"#101820"),d->home.enabled?coordinate(10*ui_scale):0,255);
        label=lv_label_create(screen);
        lv_obj_set_pos(label,margin,r->height-bar_height+padding);
        lv_obj_set_size(label,r->width-2*margin,bar_height-2*padding);
        lv_label_set_long_mode(label,LV_LABEL_LONG_CLIP);
        lv_obj_set_style_text_font(label,font,0);
        lv_obj_set_style_text_color(label,color("#A0B0BC"),0);
        lv_label_set_text(label,status);
    }
    if(recycled&&r->lane&&r->lane_flat&&!r->plots.running&&!r->digits.count&&!selectors_running(r)){
        lv_obj_update_layout(screen);lane_expose(r,recycled,1);d->scroll.recycled++;
    }
    if(prepared)r->motion.paint_begin=desk_millis();refresh_widgets(d,r,scene);
#ifdef DESK_WITH_G2D
    if(r->boot_pending){
        r->boot_pending=0;
        __sync_synchronize();
        if(r->g2d&&!desk_g2d_activate(r->g2d,1)){
            /* The complete image is also in cached RAM. Fall back to the
             * verified framebuffer, never a half-painted scanout. */
            if(!r->shadow){snprintf(error,DESK_ERR,"No boot framebuffer");return 0;}
            desk_g2d_close(r->g2d);r->g2d=NULL;r->pixels=r->shadow;r->shadow=NULL;
            for(int y=0;y<r->physical_height;y++)
                memcpy(r->map+r->offset+y*r->stride,r->pixels+(size_t)y*r->physical_width,r->physical_width*2);
        }
    }
#endif
    r->previous_rotation=rotation;r->previous_focus=d->focused;r->previous_status=status;r->full_frames++;remember_frame(r,scene,start);ready_motion(r,prepared);
    return 1;
}
 cJSON *desk_renderer_status(Desk *d){Renderer *r=d->renderer;cJSON *v=cJSON_CreateObject();if(!r)return v;cJSON_AddBoolToObject(v,"g2d",r->g2d!=NULL);cJSON_AddBoolToObject(v,"cachedFrameVisible",r->pending_native);cJSON_AddNumberToObject(v,"pageCacheHits",r->cache_hits);cJSON_AddNumberToObject(v,"pageCacheMisses",r->cache_misses);size_t cache_bytes=0;for(int i=0;i<RASTER_SLOTS;i++)cache_bytes+=(size_t)r->cache[i].count*sizeof(uint32_t);cJSON_AddNumberToObject(v,"pageCacheBytes",cache_bytes);cJSON_AddNumberToObject(v,"canvasWidth",r->width);cJSON_AddNumberToObject(v,"canvasHeight",r->height);cJSON_AddNumberToObject(v,"nativeRefinements",r->refinements);cJSON_AddNumberToObject(v,"lastNativeRefineMs",r->last_refine);cJSON_AddNumberToObject(v,"fullFrames",r->full_frames);cJSON_AddNumberToObject(v,"partialFrames",r->partial_frames);cJSON_AddNumberToObject(v,"skippedFrames",r->skipped_frames);cJSON_AddNumberToObject(v,"lastRenderMs",(double)r->last_render_ms);cJSON_AddNumberToObject(v,"maxRenderMs",(double)r->max_render_ms);
    Motion *m=&r->motion;const char *names[]={"none","page","sheet","selection","detail","screensaver","resume","snap","content"};
    cJSON_AddNumberToObject(v,"pageFlips",r->presents);
    cJSON *plots=cJSON_AddObjectToObject(v,"sparkMotion");
    cJSON_AddBoolToObject(v,"lyricRolling",r->lyrics!=NULL);
    cJSON_AddNumberToObject(v,"lyricRolls",r->lyric_rolls);
    cJSON_AddNumberToObject(v,"lastLyricFrames",r->lyric_frames);
    cJSON_AddNumberToObject(v,"lastLyricGapMs",r->lyric_gap);
    cJSON_AddNumberToObject(v,"rollingLabels",r->digits.count);
    cJSON_AddNumberToObject(plots,"active",r->plots.running);
    cJSON_AddNumberToObject(plots,"completed",r->plots.completed);
    cJSON_AddNumberToObject(plots,"lastFrames",r->plots.last_frames);
    cJSON_AddNumberToObject(plots,"lastMaxGapMs",r->plots.last_gap);
    cJSON_AddNumberToObject(plots,"lastMaxWorkMs",r->plots.last_work);
#ifdef DESK_WITH_G2D
    cJSON_AddBoolToObject(v,"backgroundLayerSuppressed",desk_g2d_background_suppressed(r->g2d));
#else
    cJSON_AddBoolToObject(v,"backgroundLayerSuppressed",0);
#endif
    cJSON_AddNumberToObject(v,"pageFlipFailures",r->present_failures);
    cJSON_AddNumberToObject(v,"coalescedTransitions",r->coalesced);
    cJSON_AddNumberToObject(v,"selectionEvents",d->selection_events);
    cJSON_AddNumberToObject(v,"selectionSaves",d->selection_saves);
    cJSON_AddNumberToObject(v,"selectionFailures",d->selection_failures);
#ifdef DSC_FT_FALLBACK
    cJSON_AddNumberToObject(v,"glyphBitmapBytes",(double)r->glyphs.bytes);
    cJSON_AddNumberToObject(v,"glyphCacheHits",(double)r->glyphs.hits);
    cJSON_AddNumberToObject(v,"glyphRequests",(double)r->glyphs.requests);
#endif
    cJSON_AddNumberToObject(v,"cardPhotoDecodes",r->photo_decodes);
    cJSON_AddNumberToObject(v,"cardPhotoBytes",(double)photo_bytes(r));
    cJSON_AddNumberToObject(v,"wallpaperDecodes",r->wall_decodes);
    cJSON_AddNumberToObject(v,"wallpaperBytes",r->wall_pixels?r->wall_w*r->wall_h*2:0);
    lane_report(v,&r->lane_timing);
    cJSON_AddNumberToObject(v,"scrollShifts",d->scroll.shifts);
    cJSON_AddNumberToObject(v,"scrollRecycles",d->scroll.recycled);
    cJSON_AddNumberToObject(v,"scrollRebinds",d->scroll.rebinds);
    cJSON_AddNumberToObject(v,"scrollOffset",d->scroll.live?d->scroll.visible:0);
    cJSON_AddNumberToObject(v,"damageOnlyRestores",r->damage_repaints);
    cJSON_AddNumberToObject(v,"validatedRestores",r->validated_restores);
    cJSON_AddNumberToObject(v,"retainedDeckHits",r->deck_hits);
    cJSON_AddNumberToObject(v,"unchangedPixelRestores",r->unchanged_restores);
    cJSON_AddBoolToObject(v,"transitionQueued",r->queued);
    cJSON *drag=cJSON_AddObjectToObject(v,"touchDrag");
    cJSON_AddBoolToObject(drag,"running",m->dragging&&!m->released);
    cJSON_AddBoolToObject(drag,"nativePan",m->drag_mode>=DESK_DRAG_NATIVE);
    cJSON_AddBoolToObject(drag,"adjacent",m->drag_mode==DESK_DRAG_PREVIEW);
    cJSON_AddNumberToObject(drag,"syncTicks",m->drag_ticks);
    cJSON_AddBoolToObject(drag,"bothSides",m->drag_mode==DESK_DRAG_PREVIEW&&m->drag_preview_dir==2);
    cJSON_AddBoolToObject(drag,"prewarmed",m->drag_warm);
    cJSON_AddNumberToObject(drag,"gestures",m->drag_starts);
    cJSON_AddNumberToObject(drag,"earlySettles",m->drag_handoffs);
    cJSON_AddNumberToObject(drag,"prepareMs",m->drag_begin_ms);
    cJSON_AddNumberToObject(drag,"claimMs",m->drag_claim_ms);
    cJSON_AddNumberToObject(drag,"previewMs",m->drag_preview_ms);
    cJSON_AddNumberToObject(drag,"commitMs",m->drag_commit_ms);
    /* Exclude holds and ignored jitter from the dispatch wait. */
    cJSON_AddNumberToObject(drag,"maxPendingMs",(double)m->drag_max_wait);
    cJSON_AddNumberToObject(drag,"x",m->drag_x);
    cJSON_AddNumberToObject(drag,"targetX",m->drag_target);
    cJSON_AddNumberToObject(drag,"frames",m->drag_frames);
    cJSON_AddNumberToObject(drag,"resampledFrames",m->drag_resampled);
    cJSON_AddNumberToObject(drag,"filteredMoves",m->drag_filtered);
    cJSON_AddNumberToObject(drag,"maxGapMs",(double)m->drag_max_gap);
#ifdef DESK_WITH_G2D
    {unsigned frames=0,failures=0,bytes=0;uint64_t max_work=0;desk_g2d_ripple_stats(r->g2d,&frames,&failures,&bytes,&max_work);cJSON_AddNumberToObject(v,"rippleFrames",frames);cJSON_AddNumberToObject(v,"rippleFailures",failures);cJSON_AddNumberToObject(v,"rippleBytes",bytes);cJSON_AddNumberToObject(v,"rippleMaxWorkMs",(double)max_work);}
#endif
    cJSON_AddNumberToObject(v,"uiVsyncFrames",r->ui_vsync_frames);
    cJSON_AddNumberToObject(v,"uiPresents",r->ui_presents);
    cJSON_AddNumberToObject(v,"uiMerged",r->ui_saved);
    DockMotion *dock=&r->dock;cJSON *dm=cJSON_AddObjectToObject(v,"dockAnimation");
    cJSON_AddBoolToObject(dm,"running",dock->running);cJSON_AddNumberToObject(dm,"x",dock->x);cJSON_AddNumberToObject(dm,"targetX",dock->target);
    cJSON_AddNumberToObject(dm,"opacity",dock->opacity);cJSON_AddNumberToObject(dm,"frames",dock->frames);
    cJSON_AddNumberToObject(dm,"lastFrames",dock->last_frames);cJSON_AddNumberToObject(dm,"lastMaxGapMs",dock->last_gap);cJSON_AddNumberToObject(dm,"completed",dock->completed);cJSON_AddNumberToObject(dm,"maxWorkMs",dock->last_work);cJSON_AddNumberToObject(dm,"maxIdleMs",dock->last_idle);
    GridFocus *f=&r->ring;cJSON *fm=cJSON_AddObjectToObject(v,"gridFocusAnimation");
    cJSON_AddBoolToObject(fm,"running",f->running);cJSON_AddBoolToObject(fm,"visible",f->visible);
    cJSON_AddNumberToObject(fm,"x",f->area.x1);cJSON_AddNumberToObject(fm,"y",f->area.y1);
    cJSON_AddNumberToObject(fm,"width",lv_area_get_width(&f->area));cJSON_AddNumberToObject(fm,"height",lv_area_get_height(&f->area));
    cJSON_AddNumberToObject(fm,"targetX",f->target.x1);cJSON_AddNumberToObject(fm,"targetY",f->target.y1);
    cJSON_AddNumberToObject(fm,"frames",f->frames);cJSON_AddNumberToObject(fm,"completed",f->completed);
    cJSON_AddNumberToObject(fm,"retargets",f->retargets);cJSON_AddNumberToObject(fm,"paints",f->paints);
    cJSON_AddNumberToObject(fm,"elapsedMs",f->last>=f->start?f->last-f->start:0);
    cJSON_AddNumberToObject(fm,"maxGapMs",f->gap);cJSON_AddNumberToObject(fm,"maxWorkMs",f->work);
    cJSON *sm=cJSON_AddObjectToObject(v,"selectionAnimation"),*markers=cJSON_AddArrayToObject(sm,"markers");
    cJSON_AddBoolToObject(sm,"running",selectors_running(r));cJSON_AddNumberToObject(sm,"completed",r->selector_completed);
    cJSON_AddNumberToObject(sm,"lastFrames",r->selector_last_frames);cJSON_AddNumberToObject(sm,"lastMaxGapMs",r->selector_last_gap);cJSON_AddNumberToObject(sm,"maxWorkMs",r->selector_max_work);
    for(int i=0;i<12;i++)if(r->selectors[i].object){SelectionMotion *s=&r->selectors[i];cJSON *item=cJSON_CreateObject();cJSON_AddItemToArray(markers,item);
        cJSON_AddStringToObject(item,"id",s->id);cJSON_AddNumberToObject(item,"x",s->x);cJSON_AddNumberToObject(item,"y",s->y);cJSON_AddNumberToObject(item,"targetX",s->tx);cJSON_AddNumberToObject(item,"targetY",s->ty);cJSON_AddBoolToObject(item,"running",s->running);}
    cJSON *a=cJSON_AddObjectToObject(v,"animation");cJSON_AddStringToObject(a,"last",names[m->last_kind]);
    cJSON_AddBoolToObject(a,"running",m->kind!=STILL||r->dock.running||r->ring.running||selectors_running(r));cJSON_AddNumberToObject(a,"completed",m->finished);
    cJSON_AddNumberToObject(a,"interrupted",m->interrupted);cJSON_AddNumberToObject(a,"fallbacks",m->failures);
    cJSON_AddNumberToObject(a,"lastFrames",m->last_steps);cJSON_AddNumberToObject(a,"lastDurationMs",(double)m->last_duration);
    cJSON_AddNumberToObject(a,"vsyncFrames",m->vsync_frames);cJSON_AddNumberToObject(a,"syncTimeouts",m->sync_timeouts);
    cJSON_AddNumberToObject(a,"batchFrames",m->batch_frames);cJSON_AddNumberToObject(a,"batchFailures",m->batch_failures);
    cJSON_AddNumberToObject(a,"serialFrames",m->serial_frames);cJSON_AddNumberToObject(a,"submitCalls",m->submit_calls);cJSON_AddNumberToObject(a,"lastSubmitErrno",m->submit_errno);
    cJSON_AddNumberToObject(a,"mappedBatchFrames",m->mapped_batch_frames);cJSON_AddNumberToObject(a,"mapFailures",m->map_failures);cJSON_AddNumberToObject(a,"mapPrepareMs",m->map_prepare_ms);
    cJSON_AddStringToObject(a,"geometryEffect",m->last_effect==DESK_LAYER_GRID?"grid":m->last_effect==DESK_LAYER_TABS?"tabs":m->last_effect==DESK_LAYER_CONTENT?"content":m->last_effect==DESK_LAYER_EXPAND?"expand":m->last_effect==DESK_LAYER_POPOVER?"popover":"none");
    cJSON_AddNumberToObject(a,"gridPageDirection",m->last_grid_direction);
    cJSON_AddNumberToObject(a,"tabContentDirection",(m->last_tab_dx>0)-(m->last_tab_dx<0));
    cJSON_AddBoolToObject(a,"opening",m->last_opening);
    if(m->last_effect==DESK_LAYER_EXPAND){
        cJSON_AddNumberToObject(a,"detailFirstFrameMs",(double)m->last_detail_frame);
        const DeskLayerRect b=m->last_anchor;
        int rect[]={b.x,b.y,b.width,b.height};
        cJSON_AddItemToObject(a,"expandAnchor",cJSON_CreateIntArray(rect,4));
    }
    cJSON_AddNumberToObject(a,"lastMaxGapMs",(double)m->last_gap);cJSON_AddNumberToObject(a,"lastPreparationMs",(double)m->last_prepare);
    cJSON_AddBoolToObject(a,"fromPageCache",m->cache_hit);cJSON_AddBoolToObject(a,"independentCards",m->last_carousel);cJSON_AddNumberToObject(a,"maxComposeMs",m->compose_max);cJSON_AddNumberToObject(a,"meanComposeMs",m->last_steps?(double)m->compose_total/m->last_steps:0);cJSON_AddNumberToObject(a,"preparationFrames",m->lead_frames);cJSON_AddNumberToObject(a,"preparationMaxGapMs",m->lead_gap);cJSON_AddNumberToObject(a,"firstMotionMs",(double)m->last_feedback_ms);cJSON_AddNumberToObject(a,"snapshotMs",(double)m->setup_ms);cJSON_AddNumberToObject(a,"widgetsMs",(double)m->build_ms);cJSON_AddNumberToObject(a,"paintMs",(double)m->paint_ms);return v;}
int desk_renderer_ppm(Desk *d,const char *path,char *error){Renderer *r=(Renderer*)d->renderer;FILE *file;size_t i,count;if(!r){snprintf(error,DESK_ERR,"Renderer unavailable");return 0;}file=fopen(path,"wb");if(!file){snprintf(error,DESK_ERR,"Cannot write image");return 0;}fprintf(file,"P6\n%d %d\n255\n",r->physical_width,r->physical_height);count=(size_t)r->physical_width*r->physical_height;for(i=0;i<count;i++){uint16_t p=r->pixels[i];unsigned char rgb[3]={(unsigned char)(((p>>11)&31)*255/31),(unsigned char)(((p>>5)&63)*255/63),(unsigned char)((p&31)*255/31)};if(fwrite(rgb,1,3,file)!=3){fclose(file);return 0;}}return fclose(file)==0;}
void desk_renderer_close(Desk *d){Renderer *r=(Renderer*)d->renderer;int i;if(!r)return;lyric_finish(r);desk_renderer_forget_pages(d);if(r->display)lv_disp_remove(r->display);
    while(r->icons){
        IconImage *entry=r->icons;r->icons=entry->next;
        lv_img_cache_invalidate_src(entry->pixels);lv_img_buf_free(entry->pixels);free(entry);
    }
#if LV_USE_FREETYPE
#ifdef DSC_FT_FALLBACK
    glyph_close(&r->glyphs);
#endif
    for(i=0;i<249;i++)if(r->fonts[i].font)lv_ft_font_destroy(r->fonts[i].font);if(r->freetype)lv_freetype_destroy();
#endif
#ifdef __linux__
    if(r->map)munmap(r->map,r->map_size);if(r->fb>=0)close(r->fb);
#endif
#ifdef DESK_WITH_G2D
    if(r->g2d)desk_g2d_close(r->g2d);else
#endif
    {free(r->pixels);}photo_trim(r,1);wall_release(r);free(r->shadow);free(r->strip);cJSON_Delete(r->previous_scene);free(r);d->renderer=NULL;
}
int desk_renderer_boot_buffered(const Desk *d){
    const Renderer *r=d->renderer;return r&&r->g2d&&r->boot_pending;
}
int desk_renderer_activate(Desk *d,int active,char *error){Renderer *r=(Renderer*)d->renderer;(void)r;(void)active;(void)error;
    if(active&&d->renderer_suspended){
        /* The legacy receiver has released its buffers and the display lock
         * has been reacquired by the caller before allocating the card view. */
        return desk_renderer_init(d,*d->renderer_framebuffer?d->renderer_framebuffer:NULL,error);
    }
#ifdef DESK_WITH_G2D
    if(r&&r->g2d&&!desk_g2d_activate(r->g2d,active)){snprintf(error,DESK_ERR,"Unable to transfer the G2D display layer");return 0;}
#endif
    if(r){lyric_finish(r);forget_cue(r);r->ring.visible=r->ring.running=0;r->pending_drag=0;r->dock.running=0;for(int i=0;i<12;i++){r->selectors[i].running=0;r->selectors[i].valid=0;}r->queued=0;r->motion.dragging=r->motion.released=0;if(!active){end_motion(r,1);wall_release(r);}else if(!r->active)r->motion.resume=1;r->active=active;cJSON_Delete(r->previous_scene);r->previous_scene=NULL;}
    if(!active&&r){desk_renderer_close(d);d->renderer_suspended=1;}
    return 1;
}
