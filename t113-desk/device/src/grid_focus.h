/* Grid focus lives on the deck, above its tiles but below sheets and the dock.
 * Use LVGL's logical coordinates so rotation, capture and scanout share a path. */
static int grid_ring_node(const cJSON *n){
    return !strncmp(dj_str(n,"id",""),"home-grid-ring-",15);
}
static void grid_focus_draw(lv_event_t *e){
    GridFocus *f=lv_event_get_user_data(e);
    if(!f->visible)return;
    lv_area_t clip;
    if(!_lv_area_intersect(&clip,&f->area,lv_event_get_param(e)))return;
    lv_draw_rect_dsc_t pen;lv_draw_rect_dsc_init(&pen);
    pen.bg_opa=LV_OPA_TRANSP;pen.radius=f->radius;
    pen.border_color=f->ink;pen.border_width=f->stroke;pen.border_opa=f->opacity;
    lv_draw_rect(&f->area,&clip,&pen);f->paints++;
}
/* Damage only straight strips and the four rounded corners. Invalidating the
 * bounding box would repaint every chart and text run underneath the ring. */
static void grid_focus_damage(Renderer *r){
    const GridFocus *f=&r->ring;if(!f->visible)return;
    int x=f->area.x1,y=f->area.y1,u=f->area.x2,v=f->area.y2;
    int a=f->radius+1,b=f->stroke;
    lv_area_t parts[]={
        {x,y,x+a,y+a},{u-a,y,u,y+a},{x,v-a,x+a,v},{u-a,v-a,u,v},
        {x+a+1,y,u-a-1,y+b},{x+a+1,v-b,u-a-1,v},
        {x,y+a+1,x+b,v-a-1},{u-b,y+a+1,u,v-a-1}
    };
    for(unsigned i=0;i<sizeof(parts)/sizeof(*parts);i++)_lv_inv_area(r->display,&parts[i]);
}
static void grid_focus_settle(Renderer *r){
    GridFocus *f=&r->ring;if(!f->running)return;
    grid_focus_damage(r);f->area=f->target;f->opacity=LV_OPA_COVER;f->running=0;
    grid_focus_damage(r);lv_disp_set_default(r->display);lv_refr_now(r->display);
}
static const cJSON *grid_focus_stop(const cJSON *scene){
    if(!dj_bool(scene,"grid",0))return NULL;
    const char *background=dj_str(scene,"background","");
    char origin[32];snprintf(origin,sizeof(origin),"home-grid-ring-%d",(int)dj_num(scene,"gridCursor",0));
    const cJSON *n,*hidden=NULL;
    cJSON_ArrayForEach(n,dj_get(scene,"nodes")){
        if(!grid_ring_node(n))continue;
        if(strcmp(dj_str(n,"color",""),background))return n; /* includes drag targets */
        if(!strcmp(dj_str(n,"id",""),origin))hidden=n;
    }
    return hidden;
}
static int grid_same_area(lv_area_t a,lv_area_t b){
    return a.x1==b.x1&&a.y1==b.y1&&a.x2==b.x2&&a.y2==b.y2;
}
/* Include both edges: adjacent slots can have different spans. */
static int grid_focus_distance(lv_area_t a,lv_area_t b){
    return abs(a.x1-b.x1)+abs(a.y1-b.y1)+abs(a.x2-b.x2)+abs(a.y2-b.y2);
}
static void grid_focus_target(Renderer *r,const cJSON *scene,int rotation,int slide){
    GridFocus *f=&r->ring;
    const cJSON *n=grid_focus_stop(scene);
    if(!n){
        grid_focus_damage(r);f->anchored=f->visible=f->running=0;return;
    }
    int portrait=rotation==90||rotation==270;
    double sx=(portrait?r->physical_height:r->physical_width)/dj_num(scene,"width",1024);
    double sy=(portrait?r->physical_width:r->physical_height)/dj_num(scene,"height",768);
    int x=coordinate(dj_num(n,"x",0)*sx),y=coordinate(dj_num(n,"y",0)*sy);
    lv_area_t to={x,y,x+coordinate(dj_num(n,"width",1)*sx)-1,y+coordinate(dj_num(n,"height",1)*sy)-1};
    if(!strcmp(dj_str(n,"color",""),dj_str(scene,"background",""))){
        grid_focus_damage(r);f->visible=f->running=f->opacity=0;
        f->anchored=1;f->area=f->target=to;return;
    }
    int radius=coordinate(dj_num(n,"radius",23)*fmin(sx,sy));
    lv_color_t ink=color(dj_str(n,"color","#ffffff"));
    if(f->visible&&grid_same_area(to,f->target)&&f->ink.full==ink.full&&f->radius==radius)return;
    if(!slide)grid_focus_damage(r);
    lv_area_t previous=f->target;
    f->ink=ink;f->radius=radius;f->stroke=coordinate(fmax(1,3.*radius/23));f->target=to;
    if(slide&&f->anchored&&!grid_same_area(to,f->area)){
        f->duration=220;
        if(f->running){
            /* A quick reversal has only part of a slot left to travel. Don't
             * pay another full interval or restart at the old destination. */
            int step=grid_focus_distance(previous,to),remaining=grid_focus_distance(f->area,to);
            if(step)f->duration=100+90*fmin(1.,sqrt((double)remaining/step));
            f->retargets++;
        }
        f->from=f->area;f->from_opacity=f->opacity;f->visible=f->running=1;
        /* Start at the first actual paint, after any page cache rebind. */
        f->start=f->next=f->last=f->gap=f->work=0;f->frames=0;
    }else{
        f->anchored=f->visible=1;f->area=to;f->opacity=LV_OPA_COVER;f->running=0;
        grid_focus_damage(r);
    }
}
static void advance_grid_focus(Renderer *r,uint64_t now,uint64_t sample){
    GridFocus *f=&r->ring;
    if(!f->running||now<f->next||!r->active||r->motion.kind!=STILL||r->motion.dragging||r->pending_native)return;
    if(!f->start)f->start=sample;
    uint64_t elapsed=sample>f->start?sample-f->start:0;
    /* Advance on the first scanout; a retarget starts at the painted box. */
    double t=fmin(1.,(elapsed+8.)/f->duration),p=t*(1+t*(1-t));
    /* Interpolate both edges: a wide card can occupy two small-card slots. */
    lv_area_t a=f->from,b=f->target;
    lv_area_t step={coordinate(a.x1+(b.x1-a.x1)*p),coordinate(a.y1+(b.y1-a.y1)*p),
                    coordinate(a.x2+(b.x2-a.x2)*p),coordinate(a.y2+(b.y2-a.y2)*p)};
    grid_focus_damage(r);f->area=step;
    /* A touch handoff starts transparent. Reverse turns keep their current ink. */
    f->opacity=coordinate(fmin(255-320*p*(1-p),f->from_opacity+750*p));
    grid_focus_damage(r);
    lv_disp_set_default(r->display);lv_refr_now(r->display);
    uint64_t end=desk_millis();
    if(f->frames&&end-f->last>f->gap)f->gap=end-f->last;
    if(end-now>f->work)f->work=end-now;
    f->last=end;f->frames++;
    f->next=motion_next(f->start,now);
    if(t>=1){f->running=0;f->completed++;}
}
