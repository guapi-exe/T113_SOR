#ifndef DSC_CAST_MENU_H
#define DSC_CAST_MENU_H
#include <stdint.h>

/* Phone, photo and movie menus share a safe first row. */
enum { CAST_RETURN=0, CAST_PAUSE, CAST_STOP, CAST_EXIT, CAST_VIEW, CAST_TURN };
enum { CAST_PHONE_ROWS=4, CAST_MIRROR_ROWS=6 };
enum { CAST_PANEL_W=608, CAST_PANEL_TOP=96, CAST_ROW=96, CAST_INSET=20 };
typedef struct {
    int rows,focus,paused,angle,down;
    int has_view,view;
    uint64_t until;
} DeskCastMenu;
static inline int cast_panel_height(int rows){return CAST_PANEL_TOP+rows*CAST_ROW+CAST_INSET;}
static inline int cast_panel_action(int rows,int index){return index?index+4-rows:CAST_RETURN;}
static inline int cast_menu_action(const DeskCastMenu *m,int index){
    if(!m->has_view)return cast_panel_action(m->rows,index);
    if(index==1)return CAST_VIEW;
    if(index==2)return CAST_TURN;
    return cast_panel_action(m->rows-2,index>2?index-2:index);
}
#endif
