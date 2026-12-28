/* The same critically damped movement as the home dock, shared by card controls.
 * Fixed-size state; selectors redraw only their old/new LVGL damage regions. */
static int is_selector(const cJSON *n){
    const char *s=dj_str(n,"motion","");return !strcmp(s,"selection")||!strcmp(s,"action-focus");
}
static int selectors_running(Renderer *r){
    for(int i=0;i<12;i++)if(r->selectors[i].object&&r->selectors[i].running)return 1;
    return 0;
}
static void selection_deleted(lv_event_t *e){
    SelectionMotion *m=lv_event_get_user_data(e);
    if(m->object==lv_event_get_target(e))m->object=NULL;
}
static void selection_place(SelectionMotion *m){
    lv_obj_set_pos(m->object,(lv_coord_t)lround(m->x),(lv_coord_t)lround(m->y));
    lv_obj_set_size(m->object,(lv_coord_t)fmax(1,lround(m->width)),(lv_coord_t)fmax(1,lround(m->height)));
    lv_obj_set_style_bg_opa(m->object,(lv_opa_t)lround(fmax(0,fmin(255,m->opacity))),0);
}
static void selection_target(Desk *d,Renderer *r,lv_obj_t *obj,const cJSON *n){
    const char *id=dj_str(n,"id","");SelectionMotion *m=NULL;
    for(int i=0;i<12;i++)if(!strcmp(r->selectors[i].id,id)){m=&r->selectors[i];break;}
    if(!m){
        const cJSON *nodes=dj_get(d->frame,"nodes");
        for(int i=0;i<12;i++){
            SelectionMotion *slot=&r->selectors[i];
            if(slot->object)continue;
            /* A rebuilt page can introduce a body marker before reattaching
             * its existing footer. Reserve detached IDs used by this scene. */
            const cJSON *n=nodes?nodes->child:NULL;
            while(slot->valid&&n&&strcmp(dj_str(n,"id",""),slot->id))n=n->next;
            if(slot->valid&&n)continue;
            m=slot;memset(m,0,sizeof(*m));snprintf(m->id,sizeof(m->id),"%s",id);break;
        }
    }
    if(!m)return;
    lv_obj_t *parent=lv_obj_get_parent(obj);
    double x=coordinate(dj_num(n,"x",0)*r->scale_x),y=coordinate(dj_num(n,"y",0)*r->scale_y);
    if(parent!=lv_disp_get_scr_act(r->display)){
        x-=parent==r->terminal_drawer?coordinate((DSC_DRAWER_LEFT-14)*r->width/1024.):lv_obj_get_x(parent);
        y-=parent==r->terminal_drawer?coordinate(DSC_DRAWER_TOP*r->height/768.):lv_obj_get_y(parent);
    }
    double w=fmax(1,coordinate(dj_num(n,"width",1)*r->scale_x)),h=fmax(1,coordinate(dj_num(n,"height",1)*r->scale_y));
    double opacity=255*fmax(0,fmin(1,dj_num(n,"opacity",1)));uint64_t now=desk_millis();
    int hide_focus=d->touch_navigation&&!strcmp(dj_str(n,"motion",""),"action-focus");
    if(hide_focus)opacity=0;
    int moving=selectors_running(r),changed=!m->valid||fabs(x-m->tx)>.01||fabs(y-m->ty)>.01||fabs(w-m->tw)>.01||fabs(h-m->th)>.01||fabs(opacity-m->to)>.01;
    if(m->object!=obj){m->object=obj;lv_obj_add_event_cb(obj,selection_deleted,LV_EVENT_DELETE,m);}
    lv_obj_set_style_bg_color(obj,color(dj_str(n,"color","#323235")),0);
    lv_obj_set_style_radius(obj,coordinate(dj_num(n,"radius",10)*fmin(r->scale_x,r->scale_y)),0);
    int weather=r->motion.preparing&&r->motion.kind==CONTENT&&!strcmp(r->motion.view.card,"weather");
    /* New pages and months already carry their final body highlight. Never
     * fly an old date through the incoming month's text or a hidden control. */
    int anchor=weather&&r->motion.effect==DESK_LAYER_TABS&&strcmp(id,"weather-tabs-marker");
    int animated=!d->headless&&r->g2d;
#ifdef _WIN32
    /* The live Pocket window also pumps local LVGL frames, unlike snapshots. */
    if(d->pocket&&d->pocket->preview_motion)animated=1;
#endif
    if(anchor||hide_focus||!m->valid||!r->active||!animated){
        m->x=x;m->y=y;m->width=w;m->height=h;m->opacity=opacity;m->vx=m->vy=0;m->running=m->follow_tab=0;
    }else if(changed){
        if(m->opacity<1){m->x=x;m->y=y;m->width=w;m->height=h;m->vx=m->vy=0;}
        m->follow_tab=r->motion.preparing&&!strcmp(dj_str(n,"motion",""),"selection")&&
            ((r->motion.effect==DESK_LAYER_TABS&&y>r->height*.88)||
             (weather&&r->motion.effect==DESK_LAYER_CONTENT));
        m->tab_from_x=m->x;m->tab_from_y=m->y;
        m->running=1;m->start=m->updated=now;
        if(!moving){r->selector_frames=0;r->selector_gap=0;r->selector_last=r->selector_start=r->selector_next=now;}
    }
    m->tx=x;m->ty=y;m->tw=w;m->th=h;m->to=opacity;m->valid=1;
    selection_place(m);
}
static void selector_spring(double *position,double *velocity,double target,double dt){
    double omega=44.,decay=exp(-omega*dt),distance=*position-target,v=*velocity+omega*distance;
    *position=target+(distance+v*dt)*decay;*velocity=(*velocity-omega*v*dt)*decay;
}
static void advance_selectors(Renderer *r,uint64_t now,uint64_t sample){
    if(!selectors_running(r)||!r->active||now<r->selector_next)return;
    lv_disp_set_default(r->display);
    for(int i=0;i<12;i++){
        SelectionMotion *m=&r->selectors[i];if(!m->object||!m->running)continue;
        double dt=motion_dt(sample,m->updated),mix=1-exp(-35*dt);
        if(m->follow_tab){
            double phase=1;
#ifdef DESK_WITH_G2D
            if(r->motion.playing&&(r->motion.effect==DESK_LAYER_TABS||r->motion.effect==DESK_LAYER_CONTENT))
                phase=desk_g2d_tab_phase(r->g2d);
#endif
            m->x=m->tab_from_x+(m->tx-m->tab_from_x)*phase;m->vx=0;
            m->y=m->tab_from_y+(m->ty-m->tab_from_y)*phase;m->vy=0;
        }else{
            selector_spring(&m->x,&m->vx,m->tx,dt);
            selector_spring(&m->y,&m->vy,m->ty,dt);
        }
        m->width+=(m->tw-m->width)*mix;m->height+=(m->th-m->height)*mix;m->opacity+=(m->to-m->opacity)*mix;
        if((fabs(m->x-m->tx)<.45&&fabs(m->y-m->ty)<.45&&fabs(m->vx)<8&&fabs(m->vy)<8&&fabs(m->width-m->tw)<.45&&fabs(m->height-m->th)<.45&&fabs(m->opacity-m->to)<1)||now-m->start>1000){
            m->x=m->tx;m->y=m->ty;m->width=m->tw;m->height=m->th;m->opacity=m->to;m->vx=m->vy=0;m->running=0;
        }
        if(sample>m->updated)m->updated=sample;
        selection_place(m);
    }
    r->ui_pending|=UI_SELECT;uint64_t finished=desk_millis();
    if(r->selector_frames&&finished-r->selector_last>r->selector_gap)r->selector_gap=finished-r->selector_last;
    if(finished-now>r->selector_max_work)r->selector_max_work=finished-now;
    r->selector_last=finished;r->selector_frames++;
    r->selector_next=motion_next(r->selector_start,now);
    if(!selectors_running(r)){r->selector_last_frames=r->selector_frames;r->selector_last_gap=r->selector_gap;r->selector_completed++;}
}
