#ifndef DESK_NATIVE_G2D_H
#define DESK_NATIVE_G2D_H
#include <stdint.h>
void *desk_g2d_open(int width,int height,uint16_t **screen,int defer,char *error);
int desk_g2d_activate(void *backend,int active);
int desk_g2d_phone(void *backend,int hold);
struct Desk;
int desk_g2d_cast_menu(void *backend,const struct Desk *desk);
int desk_g2d_tv(void *backend,int compact);
int desk_g2d_tv_park(void *backend,int park,uint16_t **pixels);
int desk_g2d_background_suppressed(void *backend);
int desk_g2d_freeze(void *backend,int solid);
int desk_g2d_hold_page(void *backend,int x,int y,int width,int height);
int desk_g2d_hold_expand(void *backend,int opening);
int desk_g2d_hold_grid(void *backend,int x,int y,int width,int height);
int desk_g2d_present(void *backend,const uint16_t *pixels,uint16_t **scanout);
int desk_g2d_overlay(void *backend,int x,int y,int w,int h,int dx,int dy,unsigned alpha);
typedef struct {int x,y,width,height;} DeskLayerRect;
enum { DESK_LAYER_FADE, DESK_LAYER_POPOVER, DESK_LAYER_EXPAND, DESK_LAYER_CONTENT, DESK_LAYER_TABS, DESK_LAYER_GRID, DESK_LAYER_PRESS };
typedef struct {
    int x,y,width,height,from_x,from_y,to_x,to_y,duration,opaque,linear;
    uint64_t start;
    int carousel,direction,inverted;
    DeskLayerRect old_center,new_center;
    int effect,opening;
    DeskLayerRect anchor,dock;
    double launch; /* initial speed / mean speed, aligned with the route */
} DeskLayerTransition;
typedef struct {
    unsigned frames;
    unsigned vsync_frames,sync_timeouts;
    unsigned batch_frames,batch_failures,serial_frames,submit_calls;
    int submit_errno;
    unsigned mapped_batch_frames,map_failures;
    uint64_t map_prepare_ms;
    int failed,x,y,carousel,effect,opening;
    uint64_t first_change,end,max_gap,compose_total,compose_max;
    double pan_speed; /* signed px/ms at the last submitted crop */
} DeskLayerTiming;
int desk_g2d_play(void *backend,const DeskLayerTransition *transition);
void desk_g2d_sync_dock(void *backend,const uint16_t *pixels,DeskLayerRect dirty);
double desk_g2d_tab_phase(void *backend);
void desk_g2d_expedite(void *backend);
int desk_g2d_target_expand(void *backend,int opening);
int desk_g2d_rebase_expand(void *backend,uint16_t **scanout);
int desk_g2d_finished(void *backend,DeskLayerTiming *timing);
void desk_g2d_stop(void *backend);
void desk_g2d_end_lead(void *backend,DeskLayerTiming *timing);
/* A borrowed snapshot is consumed synchronously. Its RLE spans the full panel. */
typedef struct {const uint32_t *runs;unsigned count;uint64_t key;} DeskDragPage;
/* Indices 0/1 are physical negative/positive travel, after rotation. */
typedef struct {DeskDragPage side[2];int direction,margin,warm;
    unsigned claim_ms,preview_ms,commit_ms;
} DeskDragPreview;
void desk_g2d_warm_grid(void *backend,DeskLayerRect band,const DeskDragPreview *grid,uint16_t background);
enum { DESK_DRAG_BUFFER=1, DESK_DRAG_NATIVE, DESK_DRAG_PREVIEW };
int desk_g2d_begin_drag(void *backend,int x,int y,int width,int height,uint16_t background,DeskDragPreview *grid);
int desk_g2d_drag_tick(void *backend,uint64_t now,uint64_t *sample);
int desk_g2d_drag_fd(void *backend);
/* Main-loop animations: 1 = fresh scanout, 0 = wait, -1 = use timer. */
int desk_g2d_ui_tick(void *backend,int enabled,uint64_t now,uint64_t *sample);
int desk_g2d_ui_fd(void *backend);
void desk_g2d_thaw(void *backend);
int desk_g2d_ripple(void *backend,int enabled,uint64_t start_ms,const uint16_t *still,uint64_t generation);
void desk_g2d_ripple_stats(void *backend,unsigned *frames,unsigned *failures,unsigned *bytes,uint64_t *max_work);
void desk_g2d_close(void *backend);
#endif
