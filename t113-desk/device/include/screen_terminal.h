#ifndef DSC_SCREEN_TERMINAL_H
#define DSC_SCREEN_TERMINAL_H
#include "desk.h"
enum { DSC_TERMINAL_COLS=80, DSC_TERMINAL_ROWS=34, DSC_CELL_CHARS=6 };
enum { DSC_DRAWER_LEFT=350, DSC_DRAWER_TOP=164, DSC_DRAWER_HEIGHT=440, DSC_DRAWER_TRAVEL=644 };
typedef struct {
    uint32_t chars[DSC_CELL_CHARS],foreground,background;
    unsigned char width,bold,underline,strike,cursor;
} DeskTerminalCell;
int desk_screen_terminal_open(Desk *d,char *error);
void desk_screen_terminal_close(Desk *d);
cJSON *desk_screen_terminal_scene(Desk *d);
int desk_screen_terminal_action(Desk *d,const char *id,char *error);
int desk_screen_terminal_tick(Desk *d,uint64_t now);
void desk_screen_terminal_feed(Desk *d,const char *bytes,size_t length);
void desk_screen_terminal_row(Desk *d,int row,DeskTerminalCell cells[DSC_TERMINAL_COLS]);
int desk_screen_terminal_touch(Desk *d,const char *phase,double x,double y,char *error);
void desk_renderer_terminal_drawer(Desk *d,int offset);
int desk_screen_terminal_offset(const Desk *d);
cJSON *desk_frame_snapshot(Desk *d);
#endif
