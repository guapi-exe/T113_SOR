/* Virtual lane, in scene pixels. One motion integrator for touch, encoder and
 * inertial scrolling; LVGL only receives the most recent position per vsync. */
static const char *scroll_owner(const Desk *d){
    return d->settings_ui?"settings":dj_str(d->settings,"activeCardId","");
}
cJSON *desk_scroll_offsets(Desk *d,const char *owner){
    cJSON *map=cJSON_CreateObject();
    for(int i=0;i<DESK_SCROLL_HISTORY;i++){
        DeskScrollMark *m=&d->scroll.history[i];
        if(m->used&&m->portrait==(d->width<d->height)&&!strcmp(m->owner,owner))
            cJSON_AddNumberToObject(map,m->key,m->offset);
    }
    return map;
}
static void scroll_stop(DeskScroll *s){
    s->velocity=0;s->dirty=s->coasting=s->tracking=0;s->position=s->visible;s->next=0;
}
static void scroll_bind(Desk *d){
    DeskScroll *s=&d->scroll;const cJSON *lane=dj_get(d->frame,"scroll");
    if(!lane||!d->focused){scroll_stop(s);s->live=0;return;}
    const char *key=dj_str(lane,"key",""),*owner=scroll_owner(d);
    int portrait=dj_num(d->frame,"width",0)<dj_num(d->frame,"height",0),slot=0;
    for(int i=0;i<DESK_SCROLL_HISTORY;i++){
        DeskScrollMark *m=&s->history[i];
        if(m->used&&m->portrait==portrait&&!strcmp(m->owner,owner)&&!strcmp(m->key,key)){slot=i;break;}
        if(m->used<s->history[slot].used)slot=i;
    }
    int offset=(int)dj_num(lane,"offset",0),limit=(int)(dj_num(lane,"extent",0)-dj_num(lane,"height",0));
    int keep=s->live&&slot==s->slot&&s->limit==limit&&s->visible==offset;
    DeskScrollMark *m=&s->history[slot];snprintf(m->owner,sizeof(m->owner),"%s",owner);snprintf(m->key,sizeof(m->key),"%s",key);
    m->used=++s->clock;m->portrait=portrait;m->offset=offset;
    s->live=1;s->slot=slot;s->limit=limit;s->base=s->visible=offset;
    s->lo=(int)dj_num(lane,"minOffset",0);s->hi=(int)dj_num(lane,"maxOffset",0);
    s->top=(int)dj_num(lane,"top",0);s->height=(int)dj_num(lane,"height",0);s->scene_h=(int)dj_num(d->frame,"height",0);
    s->action_start=(int)dj_num(lane,"actionStart",0);s->action_end=(int)dj_num(lane,"actionEnd",0);
    if(!keep)scroll_stop(s);
}
static int scroll_item(const DeskScroll *s,int index){return s->live&&index>=s->action_start&&index<s->action_end;}
static double scroll_bound(const DeskScroll *s,double v){return fmax(0,fmin(s->limit,v));}
int desk_scroll_input(Desk *d,const char *phase,double dx,double dy,uint64_t now){
    DeskScroll *s=&d->scroll;DeskHome *h=&d->home;
    if(!strcmp(phase,"cancel")){scroll_stop(s);return 0;}
    if(!s->live||!d->focused||!dj_get(d->frame,"scroll"))return 0;
    const double scale=s->scene_h/768.;
    if(!strcmp(phase,"down")){
        int braking=s->coasting;scroll_stop(s);
        if(h->down_y*scale<s->top||h->down_y*scale>=s->top+s->height)return 0;
        s->tracking=1;s->start=s->last=s->visible;s->moved=now;
        if(braking)h->gesture=DESK_DRAG_SCROLL; /* A braking tap never opens an item. */
        return braking;
    }
    int up=!strcmp(phase,"up");
    if(!s->tracking)return 0;
    if(!h->gesture&&fabs(dy)>5&&fabs(dy)>fabs(dx)*1.12)h->gesture=DESK_DRAG_SCROLL;
    if(h->gesture!=DESK_DRAG_SCROLL){if(up||h->gesture)s->tracking=0;return 0;}
    double target=scroll_bound(s,s->start-dy*scale);
    if(target!=s->last){
        double dt=now>s->moved?(double)(now-s->moved):1.;
        double v=fmax(-3.5*scale,fmin(3.5*scale,(target-s->last)/fmax(4.,dt)));
        double mix=dt>80?1.:1.-exp(-dt/19.);
        s->velocity+=mix*(v-s->velocity);s->moved=now;s->last=target;
        s->position=target;s->dirty=1;
    }
    if(up){
        h->pressed=h->gesture=0;s->tracking=0;s->frame=now;
        s->coasting=now<=s->moved+68&&fabs(s->velocity)>.18*scale;
    }
    return 1;
}

static int scroll_present(Desk *d,int offset,const char *focus,char *error){
    DeskScroll *s=&d->scroll;
    if(!s->live)return 1;
    int old=s->visible;
    s->history[s->slot].offset=s->visible=offset;
    if(!focus&&offset>=s->lo&&offset<=s->hi&&(!d->renderer||desk_renderer_scroll(d,offset))){
        s->shifts++;return 1;
    }
    /* Rebuild only after the guard rows are consumed, or on an encoder jump.
     * Gesture samples are absolute so a slow rebuild cannot accumulate a queue. */
    s->rebinds++;
    s->recycling=focus?0:old-offset;
    int rendered=render_with_focus(d,focus,error);s->recycling=0;
    if(rendered)return 1;
    s->history[s->slot].offset=s->visible=old;scroll_stop(s);return 0;
}
int desk_scroll_tick(Desk *d,uint64_t now){
    DeskScroll *s=&d->scroll;
    if(!s->live||(!s->coasting&&!s->dirty)||now<s->next)return 0;
    if(!d->focused||!dj_get(d->frame,"scroll")||d->display.state!=DESK_DISPLAY_ACTIVE||d->cast_sequence){scroll_stop(s);return 0;}
    if(s->coasting&&now>s->frame){
        const double tau=185.,dt=fmin(54.,(double)(now-s->frame)),decay=exp(-dt/tau);
        s->position=scroll_bound(s,s->position+s->velocity*tau*(1.-decay));s->velocity*=decay;s->frame=now;
        if(fabs(s->velocity)<.018*s->scene_h/768.||s->position<=0||s->position>=s->limit)s->coasting=0;
    }
    int pixels=(int)floor(s->position+.5);s->dirty=0;s->next=now+8;
    if(pixels==s->visible)return 0;
    char error[DESK_ERR]={0};return scroll_present(d,pixels,NULL,error);
}
/* Keep focus by action id across remounts. Only bring the first obscured edge
 * into view, rather than snapping to the top of a whole page. */
static int scroll_wheel(Desk *d,int delta,char *error){
    DeskScroll *s=&d->scroll;if(!s->live||!dj_get(d->frame,"scroll"))return -1;
    scroll_stop(s);
    cJSON *actions=dj_get(d->frame,"actions");int total=cJSON_GetArraySize(actions),old=d->home.option;
    if(s->action_start==s->action_end){
        int offset=(int)scroll_bound(s,s->visible+delta*s->height*.26);
        if(offset!=s->visible){s->position=offset;return scroll_present(d,offset,NULL,error);}
        return -1;
    }
    if(!total)return -1;
    int index=((old+delta)%total+total)%total;
    if(!scroll_item(s,index)){
        if(!scroll_item(s,old)||(delta>0?s->visible==s->limit:s->visible==0))return -1;
        index=delta>0?s->action_end-1:s->action_start;
    }
    cJSON *a=cJSON_GetArrayItem(actions,index);if(!a)return -1;
    int top=(int)floor(dj_num(a,"y",0)+s->base-s->top),bottom=(int)ceil(dj_num(a,"height",0))+top;
    int offset=(int)scroll_bound(s,top<s->visible?top:bottom>s->visible+s->height?bottom-s->height:s->visible);
    if(offset==s->base&&s->visible==s->base&&index==((old+delta)%total+total)%total)return -1;
    char id[65];snprintf(id,sizeof(id),"%s",dj_str(a,"id",""));d->home.detail_revision++;
    s->position=offset;return scroll_present(d,offset,id,error);
}
