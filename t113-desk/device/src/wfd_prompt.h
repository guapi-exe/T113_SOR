#ifndef DSC_WFD_PROMPT_H
#define DSC_WFD_PROMPT_H
#include "desk.h"
#include <string.h>

typedef struct { int focus,down,angle; uint64_t deadline; } WfdPrompt;
enum { WFD_PROMPT_IGNORE=-2, WFD_PROMPT_PAINT=-1, WFD_PROMPT_NO=0, WFD_PROMPT_YES=1 };

/* Use the actual rounded, scaled rectangles in the visible scene. The driver
 * already corrects panel mounting. Inverse rotation yields a top-left origin. */
static inline int tv_scene_hit(const Desk *d,const cJSON *event,int angle,const char *first,const char *second){
    double x=dj_num(event,"x",-1),y=dj_num(event,"y",-1);
    if(!(x>=0&&x<=1&&y>=0&&y<=1))return 0;
    desk_rotation_inverse(angle,&x,&y);
    x*=dj_num(d->frame,"width",0);y*=dj_num(d->frame,"height",0);
    const cJSON *nodes=dj_get(d->frame,"nodes");
    for(const cJSON *n=nodes?nodes->child:NULL;n;n=n->next){
        const char *id=dj_str(n,"id","");
        int hit=!strcmp(id,first)?1:second&&!strcmp(id,second)?2:0;
        if(!hit)continue;
        double u=x-dj_num(n,"x",0),v=y-dj_num(n,"y",0);
        double w=dj_num(n,"width",0),h=dj_num(n,"height",0),r=dj_num(n,"radius",0);
        if(!(u>=0&&v>=0&&u<w&&v<h))continue;
        double dx=u<r?r-u:u>w-r?u-w+r:0,dy=v<r?r-v:v>h-r?v-h+r:0;
        if(dx*dx+dy*dy<=r*r)return hit;
    }
    return 0;
}
static inline int tv_options_hit(const Desk *d,const cJSON *event){
    int angle=desk_rotation(d);
    return !desk_tv_visual(d)&&dj_num(d->frame,"tvOptionsAngle",-1)==angle&&
           tv_scene_hit(d,event,angle,"tv-options-box",NULL);
}
static inline int wfd_prompt_input(WfdPrompt *p,const Desk *d,const cJSON *event,const char *key,
                                   uint64_t deadline,uint64_t now){
    if(!d->physical_input)return WFD_PROMPT_IGNORE;
    if(now>=deadline||!strcmp(key,"back"))return WFD_PROMPT_NO;
    int angle=desk_rotation(d);
    if(dj_num(d->frame,"mirrorPromptAngle",-1)!=angle){p->down=0;return WFD_PROMPT_IGNORE;}
    if(!strcmp(key,"rotate")){
        if(!dj_num(event,"delta",0))return WFD_PROMPT_IGNORE;
        p->down=0;p->focus=!p->focus;return WFD_PROMPT_PAINT;
    }
    if(!strcmp(key,"click"))return p->focus;
    if(strcmp(key,"touch"))return WFD_PROMPT_IGNORE;
    const char *phase=dj_str(event,"phase","");
    int hit=tv_scene_hit(d,event,angle,"mirror-no-box","mirror-yes-box");
    if(!strcmp(phase,"down")){
        /* A frame sampled before the dialog was drawn cannot authorize it. */
        p->down=d->touch_sample_at&&d->touch_sample_at<dj_num(d->frame,"mirrorPromptAt",0)?0:hit;
        p->deadline=deadline;p->angle=angle;
    }else if(!hit||p->down!=hit||p->angle!=angle||p->deadline!=deadline){
        p->down=0;
    }else if(!strcmp(phase,"up")){
        p->down=0;return hit==2?WFD_PROMPT_YES:WFD_PROMPT_NO;
    }else if(strcmp(phase,"move"))p->down=0;
    return WFD_PROMPT_IGNORE;
}
#endif
