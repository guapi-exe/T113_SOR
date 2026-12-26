#ifndef DSC_POCKET_INTERNAL_H
#define DSC_POCKET_INTERNAL_H
#include "pocket.h"
#include "pocket_core.h"
#define PK_LIMIT (128+PK_DEMOS)
#define PK_ROWS 5
#define PK_SHELF 4
#define PK_DIRS 8
#define PK_COVER_W 384
#define PK_COVER_H 256

#define PK_AUDIO_FRAMES 544
/* The UI and input share action indices; only scene-visible actions are active. */
enum PocketAction { PK_BACK=-1,PK_SCAN=-2,PK_PREV=-3,PK_NEXT=-4,PK_PAUSE=-5,
    PK_RESUME=-6,PK_SOUND=-7,PK_LIBRARY=-8,PK_DISCARD=-9,PK_NONE=-10,
    PK_VIEW=-11,PK_GALLERY=-12,PK_LIST=-13,PK_PLAY=-14,PK_ZOOM=-15,
    PK_FAVORITE=-16,PK_DETAILS=-17,PK_SHUFFLE=-18,PK_FILTER=-19,PK_ALL=-20,
    PK_RECENT=-21,PK_FAVORITES=-22,PK_RESET=-23,PK_SYSTEM=-24,PK_ALT_PLAY=-29,
    PK_ROW_FAV=-40,PK_ROW_INFO=-50, PK_QUICK=-60,PK_AWARDS=-61,PK_PANEL_ITEM=-70,PK_GRAB=-100,PK_PIN=-119,PK_RESTART=-120,PK_LOAD=-130 };
enum PocketPanel { PK_MAIN,PK_OPTIONS,PK_LAYOUT,PK_MAPPING,PK_BADGES,PK_PAD_TEST,PK_PERF };
enum PocketTool { PK_SLOT,PK_STORE,PK_RECALL,PK_VOL_DOWN,PK_VOL_UP,PK_DIM,PK_LIGHT,
    PK_FILTER_MODE,PK_ASPECT,PK_TURBO,PK_CODES,PK_ARRANGE,PK_REBIND,PK_DONE,
    PK_SMALLER,PK_LARGER,PK_FADE,PK_SOLID,PK_DEFAULT,PK_BIND,PK_APPLY,PK_SCOPE,PK_INHERIT,PK_PAD_LIVE,PK_STATS };
#define PK_GROUPS 7
#define PK_KEYS 10
typedef struct {int dx,dy,size,alpha;} PocketKey;
typedef struct {PocketKey keys[2][PK_GROUPS];} PocketLayout;
int pocket_tools(int panel,int *tools);
/* Master entries never move when a filter or a recent play changes their order. */
#define PK_HISTORY (PK_LIMIT*2)
typedef struct {
    char id[65],rom[65];
    uint64_t last,elapsed_ms;
    unsigned runs;
    int favorite,record_score;
} PocketHistory;
typedef struct {char name[256];int root;PocketPlatform kind;
    char id[65];int record,best;} PocketEntry;
typedef struct {
    int handle, neutral, kind;
    unsigned model;
    unsigned button_base, button_count;
    int axis_min[2], axis_max[2];
    void *usb;
    unsigned buttons, previous, axes;
    uint64_t again, scan_after, repeat_at;
} PocketPad;
enum { PK_FINGERS=16, PK_MENU_CAP=5 };
enum PocketPadKind { PK_NO_PAD,PK_XINPUT,PK_WINMM,PK_EVDEV,PK_EVDEV_USB,PK_USB_HID,PK_USB_360 };
typedef struct { uint32_t id; double x,y; } PocketFinger;
enum PocketPhase { PK_DOWN_EVENT,PK_MOVE_EVENT,PK_UP_EVENT };
typedef struct { PocketFinger point; enum PocketPhase phase; } PocketContactChange;
int pocket_contact_changes(Desk *d,const PocketContactChange *changes,int n);
#define PK_SHOT_W 144
#define PK_SHOT_H 96
typedef struct {
    int valid;
    uint64_t stamp,frames,serial;
    uint16_t pixels[PK_SHOT_W*PK_SHOT_H];
} PocketShot;
typedef struct DeskPocket {
    PocketPad pad;
    struct {int game;uint16_t *pixels;} covers[PK_ROWS];
    unsigned generation;
    PocketEntry games[PK_LIMIT];int count,roots,limited,rescan_pending;
    char path[PK_DIRS][DESK_PATH],save[DESK_PATH];
    PocketCore *core;
    char rom_id[65];
    PocketShot shots[4];
    int shot_game,shot_detail,auto_dirty,auto_bank,auto_error;
    uint64_t auto_serial;
    unsigned shot_revision;char shot_zone[80];
    int slot,filter,aspect,fast,cheats,patch_count;
    int panel,tool,group,drag,bind,confirm,slot_used;
    PocketLayout layout,prior;
    int map[PK_KEYS],draft[PK_KEYS];
    unsigned map_model;int map_kind,game_map,edit_game;
    int global_map[PK_KEYS];unsigned test_raw,test_seen;
    struct {
        uint64_t last_ms,last_draw,elapsed_ms,updates,frames,drawn,skipped,late,stalls,disconnects,underruns,drops;
        uint64_t timed_frames,timed_draws;
        uint64_t core_ms,render_ms,save_ms;unsigned peak_ms,gaps[120],cursor,count;
    } perf;
    struct {uint32_t addr;uint8_t value;} patch[32];
    int selected,page,focus,paused,muted,fault,save_error;
    int list,toolbar,zoom,swipe,pin_available,pinned;
    int order[PK_LIMIT],visible,cursor,tab,system,filter_open,details;
    int totals[3],platforms[5],history_count,history_error,history_dirty;
    PocketHistory history[PK_HISTORY];
    uint64_t sequence,started;
    uint32_t rng;
    int pressed,tapped;
    double down_x,down_y;
    PocketFinger fingers[PK_FINGERS];
    int finger_count;
    unsigned held,keyboard,latched,visual;
    char message[156];
    uint64_t next_us,save_at;unsigned remainder;
    unsigned char *saved;int dirty;
    void *pcm,*amp;int dc[2],audio_failed;
    uint64_t frames;
#ifdef _WIN32
    PocketAudio preview_audio;
    int preview_motion;
#endif
} DeskPocket;
static inline int pocket_capacity(const DeskPocket *p){return p->list?PK_ROWS:PK_SHELF;}
static inline const PocketHistory *pocket_stats(const DeskPocket *p,int game){
    int slot=p->games[game].record;return slot<0?NULL:&p->history[slot];
}
int pocket_navigate_direction(Desk *d,unsigned input,char *error);
void pocket_pad_attached(Desk *d);
int pocket_pad_apply(Desk *d,int attached,unsigned input,uint64_t now);
int pocket_pad_poll(Desk *d,uint64_t now);
void pocket_pad_close(PocketPad *pad);
static inline unsigned pocket_directions(unsigned keys){
    if((keys&3)==3)keys&=~3u;
    if((keys&12)==12)keys&=~12u;
    return keys;
}
static inline unsigned pocket_pressed(const DeskPocket *p){return pocket_directions(p->held|p->keyboard|p->pad.buttons);}
int pocket_hit(Desk *d,double x,double y,unsigned *buttons);
void pocket_place_key(DeskPocket *,int,int,int,int);
int pocket_slot(Desk *d,int load);
void pocket_previews(Desk *d);
int pocket_from_card(Desk *d,int resume,char *error);
int pocket_menu(DeskPocket *p,int *actions);
#ifdef _WIN32
const uint16_t *desk_pocket_preview_pixels(Desk *d);
#endif
#endif
