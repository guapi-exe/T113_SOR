/* The lane is a real LVGL clip, not a mask over neighbouring buttons. Keep
 * the thumb in its own gutter, outside the copied rectangle. */
static void lane_setup(Renderer *r,lv_obj_t *screen,const cJSON *lane){
    if(!lane)return;
    int top=coordinate(dj_num(lane,"top",0)*r->scale_y);
    int height=coordinate(dj_num(lane,"height",0)*r->scale_y);
    if(height<1||top<0||top+height>r->height+1)return;
    if(top+height>r->height)height=r->height-top;
    int gutter=LV_MAX(4,r->width/75),thick=LV_MAX(2,r->width/260);
    lv_obj_t *clip=r->lane=lv_obj_create(screen);
    lv_obj_remove_style_all(clip);lv_obj_set_scrollbar_mode(clip,LV_SCROLLBAR_MODE_OFF);
    lv_obj_clear_flag(clip,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(clip,0,top);lv_obj_set_size(clip,r->width-gutter,height);
    int thumb=LV_CLAMP(1,LV_MAX(height/16,coordinate(height*dj_num(lane,"height",0)/dj_num(lane,"extent",1))),height);
    int y=top+coordinate((height-thumb)*dj_num(lane,"offset",0)/(dj_num(lane,"extent",1)-dj_num(lane,"height",0)));
    r->lane_bar=rectangle(screen,r->width-(gutter+thick)/2,y,thick,thumb,color("#92969C"),thick,145);
    lv_obj_update_layout(screen);
}
/* Move the shared part in panel order. No extra framebuffer, including at
 * 90/270 degrees. Source and destination can overlap in either axis. */
static void lane_copy(Renderer *r,int top,int height,int width,int dy){
    int h=height-abs(dy),src=top+(dy<0?-dy:0);int stride=r->physical_width;
    DeskLayerRect a=home_panel_rect((DeskLayerRect){0,src,width,h},r->rotation,stride,r->physical_height);
    DeskLayerRect b=home_panel_rect((DeskLayerRect){0,src+dy,width,h},r->rotation,stride,r->physical_height);
    uint16_t *image=r->shadow?r->shadow:r->pixels;
    for(int row=0;row<a.height;row++){
        int i=b.y>a.y?a.height-1-row:row;
        size_t to=(size_t)(b.y+i)*stride+b.x,from=(size_t)(a.y+i)*stride+a.x;
        memmove(image+to,image+from,(size_t)a.width*2);
        if(r->shadow)memcpy(r->pixels+to,image+to,(size_t)a.width*2);
    }
}
/* Reuse only when the fixed content behind the clip is constant along Y.
 * An opaque or translucent rect may extend behind it, but none of its
 * rounded corners may intersect the strip. A floating badge, label or
 * unconstrained custom drawing takes the normal LVGL damage path. */
static int lane_uniform(const cJSON *scene,const cJSON *lane,int touch){
    if(!lane)return 0;
    int index=0,first=(int)dj_num(lane,"nodeStart",0),end=(int)dj_num(lane,"nodeEnd",0);
    double top=dj_num(lane,"top",0),bottom=top+dj_num(lane,"height",0);
    const cJSON *n;
    cJSON_ArrayForEach(n,dj_get(scene,"nodes")){
        int moving=index>=first&&index<end;index++;
        if(moving)continue;
        if(touch&&!strcmp(dj_str(n,"motion",""),"action-focus"))continue;
        double y=dj_num(n,"y",0),h=dj_num(n,"height",40);
        if(y>=bottom||y+h<=top)continue;
        double radius=dj_num(n,"radius",0)+dj_num(n,"strokeWidth",0);
        if(index>first||strcmp(dj_str(n,"type",""),"rect")||y+radius>top||y+h-radius<bottom)return 0;
    }
    return 1;
}
static int lane_ready(Desk *d,Renderer *r){
    if(!r->lane_flat||!r->pixels||!r->lane||r->rebase||r->staging||r->display->inv_p||r->ui_pending||
        d->notice_start||r->pet_visible||r->previous_status||r->plots.running||r->digits.count||
        selectors_running(r)||r->toast||r->motion.kind!=STILL)return 0;
#ifdef __linux__
    if(r->map&&!r->g2d)return 0;
#endif
    return 1;
}
/* Compare in list coordinates. Serial numbers of anonymous widgets vary
 * when a guard row appears, so compare their actual paint properties. */
static int lane_item_same(const cJSON *a,const cJSON *b,int delta){
    if(!a||!b)return 0;
    if(cJSON_GetArraySize(a)!=cJSON_GetArraySize(b))return 0;
    for(const cJSON *old=a->child;old;old=old->next){
        const cJSON *next=cJSON_GetObjectItemCaseSensitive(b,old->string);
        if(!next)return 0;
        if(!strcmp(old->string,"id"))continue;
        if(!strcmp(old->string,"y")){
            if(coordinate(old->valuedouble)+delta!=coordinate(next->valuedouble))return 0;
        }else if(!cJSON_Compare(old,next,1))return 0;
    }
    return 1;
}
static const cJSON *lane_intersect(const cJSON *node,int *left,int start,int stop){
    for(;node&&*left;node=node->next,(*left)--){
        int y=coordinate(dj_num(node,"y",0)),end=y+coordinate(dj_num(node,"height",40));
        if(y<stop+2&&end>start-2)return node;
    }
    return node;
}
static int lane_recycle(Desk *d,Renderer *r,const cJSON *scene){
    const cJSON *old=dj_get(r->previous_scene,"scroll"),*next=dj_get(scene,"scroll");
    int dy=d->scroll.recycling;
    if(!dy||!old||!next||!r->touch_navigation||r->scale_y!=1||r->scale_x!=1||!lane_ready(d,r))return 0;
    if(!cJSON_Compare(dj_get(r->previous_scene,"background"),dj_get(scene,"background"),1)||
       dj_num(scene,"width",0)!=r->width||dj_num(scene,"height",0)!=r->height)return 0;
    const char *keys[]={"top","height","extent","key","nodeStart"};
    for(unsigned i=0;i<sizeof(keys)/sizeof(*keys);i++)if(!cJSON_Compare(dj_get(old,keys[i]),dj_get(next,keys[i]),1))return 0;
    int delta=(int)(dj_num(old,"offset",0)-dj_num(next,"offset",0));
    int y=(int)dj_num(old,"top",0),height=(int)dj_num(old,"height",0),first=(int)dj_num(old,"nodeStart",0);
    if(abs(dy)>height/2||delta+lv_obj_get_scroll_y(r->lane)!=dy)return 0;
    const cJSON *a=dj_get(r->previous_scene,"nodes")->child,*b=dj_get(scene,"nodes")->child;
    for(int i=0;i<first;i++,a=a->next,b=b->next)if(!lane_item_same(a,b,0))return 0;
    int left=(int)dj_num(old,"nodeEnd",0)-first,right=(int)dj_num(next,"nodeEnd",0)-first;
    int lo=y+LV_MAX(dy,0),hi=y+height+LV_MIN(dy,0);
    while(left||right){
        a=lane_intersect(a,&left,lo-delta,hi-delta);b=lane_intersect(b,&right,lo,hi);
        if(!left&&!right)break;
        if(!left||!right||!lane_item_same(a,b,delta))return 0;
        left--;right--;a=a->next;b=b->next;
    }
    for(;a&&b;a=a->next,b=b->next)if(!lane_item_same(a,b,0))return 0;
    return !a&&!b?dy:0;
}
static void lane_expose(Renderer *r,int dy,int gutter){
    int y=lv_obj_get_y(r->lane),h=lv_obj_get_height(r->lane),w=lv_obj_get_width(r->lane);
    lane_copy(r,y,h,w,dy);
    lv_area_t exposed={0,dy<0?y+h+dy:y,w-1,dy<0?y+h-1:y+dy-1};
    _lv_inv_area(r->display,NULL);_lv_inv_area(r->display,&exposed);r->damage_repaints++;
    if(gutter){lv_area_t rail={w,y,r->width-1,y+h-1};_lv_inv_area(r->display,&rail);}
}
int desk_renderer_scroll(Desk *d,int offset){
    Renderer *r=d->renderer;DeskScroll *s=&d->scroll;
    if(!r||!r->lane||(d->touch_navigation&&!r->touch_navigation)||r->queued||r->staging||r->pending_native||r->motion.kind!=STILL||r->rebase)return 0;
    lv_disp_set_default(r->display);
    int delta=coordinate((offset-s->base)*r->scale_y),dy=lv_obj_get_scroll_y(r->lane)-delta;
    if(!dy)return 1;
    int y=lv_obj_get_y(r->lane),h=lv_obj_get_height(r->lane),w=lv_obj_get_width(r->lane);
    int reuse=abs(dy)<h&&lane_ready(d,r)&&y>=0&&y+h<=r->height&&w>0&&w<=r->width;
    lv_obj_scroll_by(r->lane,0,dy,LV_ANIM_OFF);
    if(reuse)lane_expose(r,dy,0);
    lv_obj_set_y(r->lane_bar,y+coordinate((double)(h-lv_obj_get_height(r->lane_bar))*offset/s->limit));
    r->ui_pending|=UI_SCROLL;r->partial_frames++;r->widget_generation++;
    return 1;
}
