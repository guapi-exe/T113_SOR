#ifndef DSC_HOME_LAYOUT_H
#define DSC_HOME_LAYOUT_H

#include "native_g2d.h"

enum {
    HOME_W = 1024, HOME_H = 768,
    HOME_CARD_W = 568, HOME_CARD_X = (HOME_W - HOME_CARD_W) / 2,
    HOME_SYSTEM_TOP = 150, HOME_SYSTEM_HEIGHT = 360,
    HOME_DECK_TOP = HOME_SYSTEM_TOP - 6,
    HOME_DECK_HEIGHT = HOME_SYSTEM_HEIGHT + 12,
    HOME_DECK_BOTTOM = HOME_DECK_TOP + HOME_DECK_HEIGHT,
    HOME_DOCK_TOP = 656, HOME_PAGER_Y = HOME_DOCK_TOP - 30
};

/* Portrait uses the width as its one unit of scale. The footer stays pinned to
 * the short edge; the preview keeps its authored 548:322 aspect ratio. */
typedef struct { int height,footer,top,hero_h,links,link_h; } HomeUpright;
static inline HomeUpright home_upright(int width,int height){
    int h=(int)((long long)height*HOME_W/width),room=h-768;
    int top=96+room/11,hero_h=562;
    if(top+hero_h+176>h-232)hero_h=h-232-top-176;
    if(hero_h<200)hero_h=200;
    return (HomeUpright){h,room,top,hero_h,top+hero_h+40,112};
}
static inline DeskLayerRect home_upright_face(HomeUpright p){
    int w=p.hero_h*548/322;return (DeskLayerRect){(HOME_W-w)/2,p.top,w,p.hero_h};
}
static inline DeskLayerRect home_upright_link(HomeUpright p,int right,int count){
    return (DeskLayerRect){count==2?34:(right?526:34),p.links,count==2?956:464,p.link_h};
}

static inline DeskLayerRect home_center_rect(int system) {
    return (DeskLayerRect){HOME_CARD_X, system ? HOME_SYSTEM_TOP : 166,
                           HOME_CARD_W, system ? HOME_SYSTEM_HEIGHT : 338};
}

/* The inner 30 pixels of the side card lie behind the front card. Only the
 * exposed portion contains that side card in a capture of the entire scene. */
static inline DeskLayerRect home_side_rect(int right, int full_surface) {
    int visible = HOME_CARD_X - 34;
    int overlap = full_surface ? 30 : 0;
    int x = right ? HOME_CARD_X + HOME_CARD_W - overlap : 34;
    return (DeskLayerRect){x,194,visible + overlap,272};
}

/* Rectangles use an exclusive far edge. Rotate the whole box, not just its
 * origin: the panel crop, collapsed anchor and moving dock must agree. */
static inline DeskLayerRect home_panel_rect(DeskLayerRect rect,int angle,int physical_w,int physical_h){
    switch(angle){
        case 90: return (DeskLayerRect){physical_w-rect.y-rect.height,rect.x,rect.height,rect.width};
        case 180:return (DeskLayerRect){physical_w-rect.x-rect.width,physical_h-rect.y-rect.height,rect.width,rect.height};
        case 270:return (DeskLayerRect){rect.y,physical_h-rect.x-rect.width,rect.height,rect.width};
        default: return rect;
    }
}

/* Use the same physical rows for allocation, idle prefetch, drag and release.
 * The multi-card grid extends beyond both edges of the single-card deck. */
static inline DeskLayerRect home_grid_band(int angle,int physical_w,int physical_h){
    int portrait=angle==90||angle==270;
    int w=portrait?physical_h:physical_w,h=portrait?physical_w:physical_h;
    int top=86*w/HOME_W,bottom=h-168*w/HOME_W;
    return home_panel_rect((DeskLayerRect){0,top,w,bottom-top},angle,physical_w,physical_h);
}

static inline DeskLayerRect home_scale_rect(DeskLayerRect rect, int width, int height) {
    return (DeskLayerRect){rect.x * width / HOME_W, rect.y * height / HOME_H,
                           rect.width * width / HOME_W, rect.height * height / HOME_H};
}

/* The home scene uses the short edge for both axes in portrait. Match its
 * pixel rounding before converting the preview to physical DE coordinates. */
static inline DeskLayerRect home_face_anchor(DeskLayerRect face,int angle,int physical_w,int physical_h){
    int sideways=angle==90||angle==270;
    int width=sideways?physical_h:physical_w,height=sideways?physical_w:physical_h;
    int scale_y=height>width?width:height,units_y=height>width?HOME_W:HOME_H;
    DeskLayerRect pixels={(face.x*width+HOME_W/2)/HOME_W,(face.y*scale_y+units_y/2)/units_y,
                          (face.width*width+HOME_W/2)/HOME_W,(face.height*scale_y+units_y/2)/units_y};
    return home_panel_rect(pixels,angle,physical_w,physical_h);
}

static inline DeskLayerRect home_detail_anchor(int system,int angle,int physical_w,int physical_h){
    int sideways=angle==90||angle==270;
    int width=sideways?physical_h:physical_w,height=sideways?physical_w:physical_h;
    DeskLayerRect face=height>width?home_upright_face(home_upright(width,height)):home_center_rect(system);
    return home_face_anchor(face,angle,physical_w,physical_h);
}

struct Desk;
int desk_grid_anchor(struct Desk *d,const char *id,int page,int angle,DeskLayerRect *anchor);

#endif
