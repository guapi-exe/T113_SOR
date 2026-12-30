#ifndef DESK_H
#define DESK_H
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include "cJSON.h"
#include "orientation.h"
#include "cast_touch.h"
#include "cast_menu.h"
#include "desk_direct.h"
#include "desk_lan.h"
#define DESK_VERSION "0.9.2-preview.1"
#define DESK_MAX_CARDS 64
#define DESK_MAX_BODY (1024U * 1024U)
#define DESK_MAX_SOURCE (128U * 1024U)
#define DESK_MAX_STATE (64U * 1024U)
#define DESK_PATH 1024
/* Shared bounded JPEG/PNG decoder. The caller owns the RGB565 result. */
uint16_t *desk_cover_decode(const uint8_t *,size_t,int,int);
#define DESK_ERR 256
#define DESK_WIDTH 2048
#define DESK_HEIGHT 1536
/* Bounded rolling tails; no allocation or sorting on the render path. */
#define DESK_CARD_TIMES 64
typedef struct DeskCardTimes {
    uint32_t us[DESK_CARD_TIMES];
} DeskCardTimes;
typedef struct {
    uint64_t renders, failed, hits, misses, last_us, total_us, peak_us, updated_ms, rate_at;
    uint64_t frames, frame_total, frame_peak, frame_last, slow_frames, scene_last;
    unsigned frame_budget;
    DeskCardTimes lua_times, frame_times;
    unsigned nodes, node_peak, heap, heap_peak, rate_count;
    double hz;
    int preview;
    char status[20];
} DeskCardPerf;
typedef struct DeskChunk { unsigned char *bytes;size_t size;uint64_t used_at; } DeskChunk;
typedef struct DeskCard {
    char id[49];
    char *source;
    cJSON *manifest, *settings, *state;
    int enabled, builtin;
    uint64_t next_refresh, preview_until;
    cJSON *preview_cache;
    int preview_light, preview_focus;
    unsigned preview_bytes;
    uint64_t preview_used;
    time_t preview_second;
    DeskChunk chunk;
    DeskCardPerf perf;
    char error[DESK_ERR];
} DeskCard;
#include "wheel_power.h"
enum DeskDisplayState { DESK_DISPLAY_ACTIVE, DESK_DISPLAY_CLOCK, DESK_DISPLAY_OFF };
enum DeskDisplayReason { DESK_REASON_ACTIVITY, DESK_REASON_IDLE, DESK_REASON_MANUAL };
typedef struct DeskDisplay {
    int initialized,standby,state,reason,target,effective,transition_from,clock_valid,brightness_request;
    uint64_t last_activity,now,last_update,transition_start,next_frame;
    time_t wall,last_frame_wall;
    int window_key; /* 0: unrestricted; positive: configured daily interval */
    int64_t window_day; /* local date owning the interval, or -1 outside */
    const char *idle_phase;
    char warning[DESK_ERR];
} DeskDisplay;
typedef struct DeskHome {
    int enabled, dock, panel, option, pressed, gesture, brightness, audio_visible, volume;
    int slider_cap, slider_source; /* Power state at pointer-down; never persist across supply changes. */
    double down_x, down_y;
    uint64_t down_ms, next_sample, next_preview, last_tap;
    double tap_x,tap_y;
    double levels[40];
    unsigned level_index;
    int direction,drop_target,drop_moved,volume_start;
    unsigned detail_revision,notice_revision;
    char notice[DESK_ERR];
} DeskHome;
#define DESK_SCROLL_HISTORY 16
#define DESK_DRAG_SCROLL 12
/* View state only. Never serialise a gesture or write offsets to flash. */
typedef struct DeskScrollMark {
    char owner[49],key[49];int offset,portrait;uint64_t used;
} DeskScrollMark;
typedef struct DeskScroll {
    DeskScrollMark history[DESK_SCROLL_HISTORY];uint64_t clock;
    int slot,live,visible,base,lo,hi,limit,top,height,scene_h,action_start,action_end;
    double position,velocity,start,last;
    uint64_t moved,frame,next;
    int tracking,coasting,dirty,recycling;
    unsigned shifts,rebinds,clipped,recycled;
} DeskScroll;
enum { DSC_MSG_SYSTEM, DSC_MSG_PRINTER, DSC_MSG_PC, DSC_MSG_NOTES, DSC_MSG_CLOCK, DSC_MSG_SLOT };
typedef struct DeskNotice {unsigned source;char title[80],message[256];time_t at;uint64_t received;unsigned id,repeats;int audible,seen;} DeskNotice;
typedef struct Desk {
    char state_dir[DESK_PATH], cards_dir[DESK_PATH], token[257], bind[64];
    char legacy[DESK_PATH], stock_key[256], stock_symbols[512], audio_device[128];
    char font_path[DESK_PATH];
    int audio_enabled, audio_channel; double audio_gain; unsigned audio_revision;
    char audio_error[DESK_ERR];
    cJSON *settings, *data, *frame;
    DeskCard cards[DESK_MAX_CARDS];
    size_t card_count;
    DeskChunk kit_chunk;
    uint64_t frame_cards; /* Which cards contributed to this composed frame. */
    uint64_t last_tick, next_carousel, next_provider;
    uint64_t selection_due;
    char selection_id[65];
    unsigned selection_events,selection_saves,selection_failures;
    time_t data_received;
    time_t stock_next_allowed;
    unsigned stock_next_index;
    int width, height, port, display_lock, focused, headless, use_g2d, backlight_owned;
    int physical_input, maintenance_requested;
    int backlight_last;unsigned backlight_writes;
    DeskDisplay display;
    DeskHome home;
    DeskScroll scroll;
    void *touch;
    uint64_t touch_retry,touch_sample_at;
    int legacy_watch_socket,legacy_hold_baseline,legacy_multi;
    unsigned legacy_holds;
    uint64_t legacy_poll_at,legacy_first_hold;
    void *encoder_reader;
    int gpio_requested, gpio_fd, gpio_prev, gpio_sum;
    WheelSwitch wheel;
    /* Temporary video grant and optional, physically sourced touch return. */
    DscCastTouch cast_touch;
    DeskCastMenu cast_menu;
    int cast_turn; /* Session only: follow, 90, 180, 270, 0. */
    char cast_session[65];
    DeskDirect direct;
    struct DeskTV *tv;
    void *tv_backend;
    uint64_t cast_deadline;
    unsigned cast_sequence;
    unsigned char *cast_jpeg;
    size_t cast_jpeg_bytes;
    int cast_angle;
    uint64_t cast_retry_at;
    int cast_avc,cast_usb_only;
    unsigned cast_presented,cast_recoveries;
    uint64_t cast_first_at;
    void *renderer, *providers, *companion;
    struct DeskWeather *weather;
    struct DeskLinks *links;
    /* Keep the resume descriptor outside the renderer so video mode can free
     * the complete 2K canvas, DMA surfaces, widget tree and font caches. */
    char renderer_framebuffer[DESK_PATH];
    int renderer_suspended;
    void *clock;
    uint64_t management_last_seen;
    int management_transport;
    int clock_notice_visible,clock_notice_focus;
    int clock_notice_down,clock_notice_button;
    double clock_notice_x,clock_notice_y;
    char clock_notice_ring[32];
    int clock_notice_dirty;
    int card_redraw_pending;
    char clock_action_error[DESK_ERR];
    uint64_t clock_notice_started;
    void *notes, *printers, *printer_editor;
    int touch_navigation;
    DeskNotice notices[16], history[32];
    unsigned history_next,history_count,unread,notice_revision,notice_serial;
    cJSON *agent_tasks;
    uint64_t agent_tasks_at;
    char agent_events[32][17];
    unsigned agent_event_next;
    cJSON *computer;
    uint64_t computer_at;
    int computer_phase;
    unsigned notice_head,notice_count;
    uint64_t notice_start;
    void *screen_terminal;
    struct DeskPocket *pocket;
    struct DeskMusic *music;
    DeskOrientation orientation;
    int orientation_contact,legacy_rotation;
    void *settings_ui;
    uint64_t hub_deadline,hub_notice_at;
    char hub_owner[65],hub_resume_owner[65];
    uint64_t hub_resume_until;
    int hub_confirmed;
    int panel_reopen_failed;
    DeskLan lan;
} Desk;
/* Keep the desktop policy and gravity samples live underneath a mirror override. */
static inline int desk_cast_rotation(const Desk *d){
    return d->cast_turn ? (d->cast_turn % 4) * 90 : desk_rotation(d);
}

/* This is the age of the last PC sample received over the link, not the PC clock. */
static inline int desk_pc_phase(const Desk *d,uint64_t now){
    if(!d->computer)return 0;
    uint64_t age=now>d->computer_at?now-d->computer_at:0;
    return age>=9000?0:age>=7000?2:1;
}
int desk_grid_step(Desk *d,const cJSON *ids,int index,int delta);
int desk_ui_begin(Desk *d);
int desk_local_event(Desk *d,const cJSON *event,char *error);
int desk_has_clients(void);
cJSON *desk_diagnostics(Desk *d);
void desk_ui_close(Desk *d);
cJSON *desk_ui_scene(Desk *d);
int desk_ui_refresh(Desk *d,uint64_t now);
int desk_ui_action(Desk *d,const char *id,char *err);
cJSON *desk_orientation_status(const Desk *d);
int desk_orientation_action(Desk *d,const cJSON *body,char *error);
int desk_touch_accel(const Desk *d,DeskAccel *sample);
void desk_notify_from(Desk *d,unsigned source,const char *title,const char *message,int audible);
void desk_notify(Desk *d,const char *title,const char *message,int audible);
void desk_inbox_read(Desk *d,unsigned id,int remove_entry);
void desk_toasts_clear(Desk *d);
void desk_notes_take_draft(Desk *d,cJSON *draft);
void desk_notes_editor_context(Desk *d,cJSON *ctx);
int desk_notes_editor_error(Desk *d,const char *message);
/* JSON helpers deliberately use exact, case-sensitive object keys. */
cJSON *dj_get(const cJSON *obj, const char *key);
const char *dj_str(const cJSON *obj, const char *key, const char *fallback);
double dj_num(const cJSON *obj, const char *key, double fallback);
int dj_bool(const cJSON *obj, const char *key, int fallback);
int dj_type(const cJSON *v, int type);
void dj_set(cJSON *obj, const char *key, cJSON *value);
cJSON *dj_clone(const cJSON *v);
cJSON *dj_parse(const char *text);
int desk_id_valid(const char *id);
int desk_manifest_valid(const cJSON *v, char *error);
int desk_settings_valid(const cJSON *v, char *error);
int desk_scene_valid(const cJSON *v, char *error);
int desk_data_valid(const cJSON *v, char *error);
int desk_permission(const DeskCard *card, const char *permission);
cJSON *desk_default_settings(void);
cJSON *desk_default_data(void);
int desk_settings_migrate(cJSON *settings);
int desk_display_settings_valid(const cJSON *settings,char *error);
int desk_local_time(const char *zone,time_t epoch,struct tm *local,int *offset);
void desk_display_init(Desk *d,uint64_t monotonic,time_t wall);
int desk_display_update_at(Desk *d,uint64_t monotonic,time_t wall);
int desk_display_poll(Desk *d);
int desk_display_input_at(Desk *d,uint64_t monotonic,time_t wall);
int desk_display_action_at(Desk *d,const char *action,uint64_t monotonic,time_t wall,char *error);
int desk_display_action(Desk *d,const char *action,char *error);
cJSON *desk_display_status(Desk *d);
cJSON *desk_display_scene(Desk *d,int width,int height);
cJSON *desk_context(Desk *d, DeskCard *card);
cJSON *desk_card_json(const DeskCard *card);
uint64_t desk_micros(void);
uint64_t desk_millis(void);
void desk_sleep(unsigned ms);
void desk_iso(time_t value, char out[32]);
int desk_mkdir(const char *path);
char *desk_read(const char *path, size_t limit);
int desk_write_atomic(const char *path, const char *text, char *error);
int desk_write_bytes_atomic(const char *path,const void *data,size_t length,char *error);
int desk_write_json(const char *path, const cJSON *json, char *error);
int desk_visit_dirs(const char *path, int (*visit)(const char *, void *), void *arg);
int desk_display_acquire(Desk *d, char *error);
void desk_display_release(Desk *d);
int desk_backlight_start(Desk *d, char *error);
int desk_backlight_level(Desk *d, unsigned brightness, char *error);
void desk_backlight_close(Desk *d);
int desk_cast_begin(Desk *d);
int desk_cast_menu_input(Desk *d,const cJSON *event,int rows,int paused);
void desk_cast_menu_open(Desk *d,int rows,int paused);
void desk_cast_menu_refresh(Desk *d,int rows,int paused,uint64_t now);
void desk_cast_menu_close(Desk *d);
int desk_tv_idle(const Desk *d);
/* A local, volatile display session. Never a persisted PC streaming mode. */
int desk_tv_supported(void);
const char *desk_tv_code(const Desk *d);
int desk_tv_open(Desk *d,char *error);
void desk_tv_close(Desk *d);
int desk_tv_poll(Desk *d,uint64_t now);
int desk_tv_event(Desk *d,const cJSON *event,char *error);
int desk_tv_visual(const Desk *d);
int desk_tv_mirroring(const Desk *d);
int desk_tv_mirror_size(const Desk *d,int *width,int *input_state);
cJSON *desk_tv_snapshot(const Desk *d);
cJSON *desk_tv_scene(Desk *d);
int desk_tv_player(void);
int desk_tv_owns_volume(const Desk *d);
void *desk_tv_sound_begin(void);
void *desk_tv_sound_start(int raw,int speaker);
int desk_tv_sound_pa(void *handle,int speaker);
int desk_tv_sound_gain(void *handle,int raw);
void desk_tv_sound_master(void *handle,int percent);
void desk_tv_sound_end(void *handle);
enum { DESK_PHONE_RESTORE, DESK_PHONE_VISIBLE, DESK_PHONE_PREPARE };
#ifdef DSC_PHONE_VIDEO
int desk_renderer_cast_menu(Desk *d);
int desk_renderer_phone(Desk *d,int hold);
void desk_renderer_tv(Desk *d,int compact);
int desk_renderer_tv_park(Desk *d,int park);
#endif
void desk_cast_end(Desk *d);
int desk_cast_picture(Desk *d,const unsigned char *jpeg,size_t size);
int desk_renderer_cast(Desk *d,const uint16_t *pixels,int width,int height);
int desk_renderer_boot_buffered(const Desk *d);
int desk_boot_secondary(Desk *d,const char *framebuffer,char *error);
int desk_set_mode(Desk *d, const char *mode, char *error);
int desk_set_mode_config(Desk *d, const char *mode, const cJSON *settings, char *error);
void desk_input_poll(Desk *d);
void desk_input_standby(Desk *d,int enabled);
int desk_input_notify_fd(const Desk *d);
void desk_input_close(Desk *d);
void desk_legacy_watch_close(Desk *d);
void desk_legacy_watch_poll(Desk *d);
void desk_legacy_touch(Desk *d, int phase, double x, double y);
#ifdef __linux__
int desk_touch_snapshot(const Desk *d,unsigned char *out,int size);
#endif
int desk_legacy_observe(Desk *d, const char *status, char *error);
int desk_legacy_home_requested(const char *status);
cJSON *desk_card_order(Desk *d);
cJSON *desk_card_scene(Desk *d, DeskCard *card);
int desk_card_event(Desk *d,DeskCard *card,const cJSON *event,char *error);
int desk_store_card_state(Desk *d,DeskCard *card,cJSON *owned,char *error);
/* Normalized logical scene coordinates; 1 handled, 0 no target, -1 error. */
cJSON *desk_card_target(Desk *d,double x,double y,int *index,double *hit_y);
int desk_card_touch(Desk *d,double x,double y,char *error);
void desk_renderer_touch_cue(Desk *d,const char *phase,double x,double y);
int desk_card_swipe_tab(Desk *d,int direction,char *error);
cJSON *desk_home_scene(Desk *d);
int desk_home_key(Desk *d,const char *key,int delta,char *error);
int desk_home_control(Desk *d,char *error);
int desk_home_touch(Desk *d,const char *phase,double x,double y,char *error);
int desk_home_dragging_slider(const Desk *d);
void desk_home_slider_sync(Desk *d,const cJSON *next);
int desk_home_sample(Desk *d,uint64_t now);
typedef struct { int id; double x,y; } DeskTouchPoint;
void desk_tv_contacts(Desk *d,const DeskTouchPoint *points,int count);
int desk_ui_touch_frame(Desk *d,const DeskTouchPoint *points,int count,int capacity);
void desk_touch_poll(Desk *d);
void desk_touch_close(Desk *d);
int desk_touch_connected(const Desk *d);
void desk_touch_timing(const Desk *d,cJSON *status);
int desk_touch_capacity(const Desk *d);
int desk_touch_rate(const Desk *d);
int desk_touch_notify_fd(const Desk *d);
cJSON *desk_lua_call(const char *source, const char *function, const cJSON *ctx,
                     const cJSON *event, char *error);
cJSON *desk_lua_measured(const char *source,const char *function,const cJSON *ctx,
                         const cJSON *event,char *error,size_t *peak);
cJSON *desk_run_card(Desk *d,DeskCard *card,const char *fn,const cJSON *ctx,
                     const cJSON *event,char *error,size_t *peak);
cJSON *desk_card_metrics(Desk *d);
void desk_card_invalidate(Desk *d,const char *id);
void desk_card_invalidate_auto(Desk *d,const char *id);
void desk_card_open(Desk *d,DeskCard *card);
int desk_init(Desk *d, const char *cards, const char *state, char *error);
void desk_close(Desk *d);
DeskCard *desk_find(Desk *d, const char *id);
int desk_install(Desk *d, const char *id, const cJSON *package, char *error);
int desk_remove(Desk *d, const char *id, char *error);
int desk_save_settings(Desk *d, const cJSON *settings, char *error);
const char *desk_wall_id(const cJSON *settings);
int desk_wall_slot(const Desk *d,const char *id);
void desk_wall_prune(Desk *d,int keep);
unsigned char *desk_wall_load(const Desk *d,const char *id,size_t *length);
cJSON *desk_wall_exchange(Desk *d,const cJSON *body,int *status,char *error);
cJSON *desk_card_wall_exchange(Desk *d,const char *name,const cJSON *body,int *status,char *error);
unsigned char *desk_card_photo(Desk *d,const char *name,const char *id,size_t *n);
void desk_card_decorate(const DeskCard *card,cJSON *node);
int desk_save_data(Desk *d, const cJSON *data, char *error);
int desk_renderer_defer_data(Desk *d);
int desk_save_integration(Desk *d, const cJSON *settings, char *error);
int desk_event(Desk *d, const cJSON *event, char *error);
void desk_tick(Desk *d);
int desk_clock_notice_poll(Desk *d);
cJSON *desk_clock_notice_scene(Desk *d);
int desk_clock_notice_event(Desk *d,const cJSON *event,char *error);
cJSON *desk_state(Desk *d);
cJSON *desk_health(Desk *d);
int desk_render(Desk *d, char *error);
cJSON *desk_scroll_offsets(Desk *d,const char *owner);
int desk_scroll_input(Desk *d,const char *phase,double dx,double dy,uint64_t now);
int desk_scroll_tick(Desk *d,uint64_t now);
int desk_renderer_scroll(Desk *d,int offset);
void desk_notes_load(Desk *d);
void desk_notes_close(Desk *d);
cJSON *desk_notes_snapshot(Desk *d);
/* Borrowed immutable document; valid until the next notes action on this loop. */
const cJSON *desk_notes_readonly(const Desk *d);
int desk_notes_action(Desk *d,const cJSON *action,char *error);
int desk_renderer_init(Desk *d, const char *framebuffer, char *error);
int desk_renderer_scene(Desk *d, const cJSON *scene, char *error);
cJSON *desk_renderer_note_widths(Desk *d);
int desk_renderer_slider(Desk *d,const char *bar_id,const char *label_id,double fraction,int percent,char *error);
int desk_renderer_stopwatch(Desk *d,uint64_t elapsed);
int desk_renderer_ppm(Desk *d, const char *path, char *error);
cJSON *desk_renderer_status(Desk *d);
void desk_renderer_close(Desk *d);
int desk_renderer_activate(Desk *d, int active, char *error);
void desk_audio_load(Desk *d);
int desk_audio_save(Desk *d,const cJSON *config,char *error);
int desk_speaker_level(int requested,int *level,char *error);
cJSON *desk_audio_status(Desk *d);
void desk_audio_analyze(const int16_t *samples,unsigned frames,unsigned channels,unsigned channel,double gain,double *rms,double *peak,double bands[8]);
void desk_providers_tick(Desk *d);
void desk_providers_pause(Desk *d);
void desk_providers_close(Desk *d);
void desk_stock_budget_load(Desk *d);
int desk_stock_claim(Desk *d, time_t now, char *error);
int desk_stock_defer(Desk *d, time_t until, char *error);
int desk_stock_is_rate_limit(const cJSON *response);
int desk_https_available(void);
int desk_http_run(Desk *d, volatile int *stopping, char *error);
void desk_companion_load(Desk *d);
void desk_companion_close(Desk *d);
void desk_companion_tick(Desk *d);
cJSON *desk_companion_status(Desk *d);
cJSON *desk_companion_memory(Desk *d);
int desk_companion_memory_clear(Desk *d,char *error);
int desk_companion_save(Desk *d,const cJSON *body,char *error);
int desk_companion_message(Desk *d,const cJSON *body,char *error);
int desk_companion_credential(Desk *d,const cJSON *body,char *error);
int desk_companion_cancel(Desk *d,char *error);
int desk_companion_clear(Desk *d,char *error);
int desk_companion_complete(Desk *d,long status,const char *response,char *error);
int desk_companion_parse_reply(const char *response,char **text,char *error);
const cJSON *desk_companion_config(Desk *d);
const char *desk_companion_animation(Desk *d);
const char *desk_companion_bubble(Desk *d);
void desk_renderer_poll(Desk *d);
unsigned desk_renderer_wait_ms(const Desk *d,unsigned ceiling);
int desk_renderer_notify_fd(const Desk *d);
void desk_renderer_forget_pages(Desk *d);
void desk_renderer_deck_press(Desk *d);
void desk_renderer_home_drag(Desk *d,double offset);
void desk_renderer_drop(Desk *d,int direction);
void desk_renderer_handoff(Desk *d);
void desk_renderer_interrupt(Desk *d);
int desk_renderer_animating(Desk *d);
int desk_renderer_plot_busy(const Desk *d,uint64_t now);
#endif
