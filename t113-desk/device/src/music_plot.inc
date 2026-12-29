/* Keep the CardScene bars as the initial image and preview fallback. Once
 * visible, each channel has a single LVGL object driven by fresh samples. */
typedef struct MusicPlot {
    Renderer *owner;
    struct MusicPlot *next;
    lv_obj_t *object;
    lv_color_t ink;
    int channel,radius,opacity,bars[24];
} MusicPlot;

static int music_channel(const cJSON *n){
    const char *id=dj_str(n,"id","");
    if(!strncmp(id,"home-music-",11))id+=11;
    if(strncmp(id,"level-",6)||!dj_bool(n,"centered",0)||strcmp(dj_str(n,"type",""),"bars")||
       cJSON_GetArraySize(dj_get(n,"values"))!=24)return 0;
    return !strcmp(id,"level-L")?1:!strcmp(id,"level-R")?2:0;
}
static void music_plot_event(lv_event_t *event){
    MusicPlot *p=lv_event_get_user_data(event);
    if(lv_event_get_code(event)==LV_EVENT_DELETE){
        MusicPlot **link=&p->owner->music_plots;
        while(*link&&*link!=p)link=&(*link)->next;
        if(*link)*link=p->next;
        if(!p->owner->music_plots)p->owner->music_last=0;
        free(p);return;
    }
    if(lv_event_get_code(event)!=LV_EVENT_DRAW_MAIN)return;
    lv_area_t a,clip;lv_obj_get_coords(p->object,&a);
    if(!_lv_area_intersect(&clip,&a,lv_event_get_param(event)))return;
    int w=lv_area_get_width(&a),h=lv_area_get_height(&a);
    int gap=LV_MAX(1,w/96);
    for(int i=0;i<24;i++){
        int x=i*w/24,width=LV_MAX(1,(i+1)*w/24-x-gap);
        int bar=p->bars[i];
        dense_box(&clip,a.x1+x+gap/2,a.y1+(h-bar)/2,width,bar,p->ink,p->radius,p->opacity,0);
    }
}
static void music_seed(MusicPlot *p,const cJSON *n,int height){
    int i=0;const cJSON *v;
    cJSON_ArrayForEach(v,dj_get(n,"values"))p->bars[i++]=(int)lround(height*fmin(1,fmax(0,v->valuedouble)));
}
static void music_plot_create(Renderer *r,lv_obj_t *screen,const cJSON *n,int x,int y,int w,int h,
                              lv_color_t fg,int radius,int opacity){
    MusicPlot *p=calloc(1,sizeof(*p));if(!p)return;
    p->owner=r;p->channel=music_channel(n)-1;p->ink=fg;p->radius=radius;p->opacity=opacity;
    p->next=r->music_plots;r->music_plots=p;r->music_due=r->music_last=0;
    lv_obj_t *obj=p->object=lv_obj_create(screen);lv_obj_remove_style_all(obj);
    lv_obj_clear_flag(obj,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(obj,x,y);lv_obj_set_size(obj,LV_MAX(1,w),LV_MAX(1,h));
    lv_obj_set_user_data(obj,p);lv_obj_add_event_cb(obj,music_plot_event,LV_EVENT_ALL,p);
    music_seed(p,n,LV_MAX(1,h));
}
static void music_plot_update(Desk *d,Renderer *r,lv_obj_t *obj,const cJSON *n){
    if(d->headless||!d->music||r->rebase||r->motion.preparing){
        music_seed(lv_obj_get_user_data(obj),n,lv_obj_get_height(obj));
        lv_obj_invalidate(obj);
    }
    r->music_due=0;
}

static void music_advance(Desk *d,Renderer *r,uint64_t now){
    int dt=r->music_last&&now-r->music_last<150?(int)(now-r->music_last):0;
    r->music_due=now+80;r->music_last=0;
    if(!d->music||d->display.state!=DESK_DISPLAY_ACTIVE||d->display.standby||d->home.panel||d->settings_ui||
       d->screen_terminal||d->clock_notice_visible||d->pocket||d->tv||d->cast_sequence)return;
    if((d->focused||!d->home.enabled)&&strcmp(dj_str(d->settings,"activeCardId",""),"music"))return;
    unsigned char levels[2][24];int live=-1,changed=0;
    for(MusicPlot *p=r->music_plots;p;p=p->next){
        /* The carousel parks hidden decks for quick reversals. */
        lv_obj_t *parent=lv_obj_get_parent(p->object);
        if(parent!=lv_disp_get_scr_act(r->display)&&parent!=r->home_deck)continue;
        if(live<0)live=desk_music_levels(d,levels);
        lv_area_t bounds;lv_obj_get_coords(p->object,&bounds);
        int width=lv_area_get_width(&bounds),height=lv_area_get_height(&bounds);
        int first=24,last=-1,peak=0;
        for(int i=0;i<24;i++){
            int v=live?levels[p->channel][p->channel?i:23-i]:0;
            int target=(v*height+127)/255,old=p->bars[i];
            if(old==target)continue;
            int next=target;
            if(dt&&r->motion_style!=2){
                int lag=target>old?9:58;
                next=target+(old-target)*lag/(dt+lag);
            }
            p->bars[i]=next;first=LV_MIN(first,i);last=i;
            peak=LV_MAX(peak,LV_MAX(old,next));
        }
        if(last<0)continue;
        lv_area_t area={bounds.x1+first*width/24,bounds.y1+(height-peak)/2,
                        bounds.x1+(last+1)*width/24-1,bounds.y1+(height+peak)/2};
        lv_obj_invalidate_area(p->object,&area);changed=1;
    }
    if(live<0)return;
    if(changed)r->ui_pending|=UI_MUSIC;
    if(live||changed){
        int hz=r->motion_style==2?15:(int)dj_num(d->settings,"fpsLimit",30);
        unsigned period=1000u/LV_MAX(10,LV_MIN(hz,60));
        if(changed)r->music_last=now;
        r->music_due=now+period-2;
    }
}
