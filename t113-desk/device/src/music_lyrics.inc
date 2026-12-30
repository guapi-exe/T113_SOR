/* The Lua scene owns the final text and tap targets. Between two adjacent
 * cues only, draw a clipped strip over those labels, on the UI frame clock.
 * No scene pointers, framebuffer copies or Lua calls survive into a tick. */
typedef struct {
    int y,h,opacity;
    lv_color_t ink;
    const lv_font_t *font;
    lv_text_align_t align;
    char text[384];
} LyricCell;
typedef struct LyricRoll {
    Renderer *owner;
    lv_obj_t *strip,*labels[10];
    LyricCell before[10],after[10];
    int top,step,stack,mix;
    uint64_t start,due,last;
    unsigned frames,gap;
} LyricRoll;

/* Entries 4/5 are the active lyric and translation in every layout. */
static int lyric_slot(const cJSON *n){
    if(!cJSON_IsNumber(dj_get(n,"revision"))||strcmp(dj_str(n,"type",""),"text"))return -1;
    const char *id=dj_str(n,"id","");
    if(!strcmp(id,"home-music-lyric")||!strcmp(id,"lyric"))return 4;
    if(strncmp(id,"word-",5)||id[5]<'1'||id[5]>'5')return -1;
    int index=(id[5]-'1')*2;
    return !id[6]?index:!strcmp(id+6,"-tr")?index+1:-1;
}
static void lyric_paint(const LyricCell *v,const lv_area_t *box,const lv_area_t *clip,
                        int y,lv_color_t ink,int alpha){
    if(!v->text[0]||alpha<LV_OPA_MIN)return;
    lv_area_t line={box->x1,y,box->x2,y+v->h-1},mask;
    if(!_lv_area_intersect(&mask,&line,clip))return;
    lv_draw_label_dsc_t style;lv_draw_label_dsc_init(&style);
    style.font=v->font;style.color=ink;style.opa=(lv_opa_t)alpha;style.align=v->align;
    lv_draw_label(&line,&mask,&style,v->text,NULL);
}
static void lyric_draw(lv_event_t *e){
    LyricRoll *v=lv_event_get_user_data(e);
    if(lv_event_get_code(e)==LV_EVENT_DELETE){v->owner->lyrics=NULL;free(v);return;}
    if(lv_event_get_code(e)!=LV_EVENT_DRAW_MAIN)return;
    lv_area_t box,clip;lv_obj_get_coords(v->strip,&box);
    if(!_lv_area_intersect(&clip,&box,lv_event_get_param(e)))return;
    int t=v->mix,origin=box.y1-v->top;
    if(!v->stack){
        int rise=v->step*t/255;
        for(int i=4;i<=5;i++){
            const LyricCell *a=&v->before[i],*b=&v->after[i];
            lyric_paint(a,&box,&clip,origin+a->y-rise,a->ink,a->opacity*(255-t)/255);
            lyric_paint(b,&box,&clip,origin+b->y+v->step-rise,b->ink,b->opacity*t/255);
        }
        return;
    }
    for(int i=-2;i<10;i++){
        const LyricCell *a=i<8?&v->before[i+2]:NULL,*b=i>=0?&v->after[i]:NULL;
        int from=a?a->y:b->y+v->step,to=b?b->y:a->y-v->step;
        int y=origin+(from*(255-t)+to*t+127)/255;
        if(a&&b&&a->font==b->font&&!strcmp(a->text,b->text)){
            lyric_paint(b,&box,&clip,y,lv_color_mix(b->ink,a->ink,(uint8_t)t),
                        (a->opacity*(255-t)+b->opacity*t)/255);
        }else{
            if(a)lyric_paint(a,&box,&clip,y,a->ink,a->opacity*(255-t)/255);
            if(b)lyric_paint(b,&box,&clip,y,b->ink,b->opacity*t/255);
        }
    }
}
static void lyric_finish(Renderer *r){
    LyricRoll *v=r->lyrics;if(!v)return;
    for(int i=0;i<10;i++)if(v->labels[i])
        lv_obj_set_style_text_opa(v->labels[i],(lv_opa_t)v->after[i].opacity,0);
    r->lyric_frames=v->frames;r->lyric_gap=v->gap;
    lv_obj_del(v->strip); /* LV_EVENT_DELETE releases v. */
}
static int lyric_cells(const cJSON *scene,const cJSON **cells,unsigned *indices){
    const cJSON *nodes=dj_get(scene,"nodes");unsigned k=0;
    for(const cJSON *n=nodes?nodes->child:NULL;n;n=n->next,k++){
        int i=lyric_slot(n);if(i<0)continue;
        if(cells[i]||k>=256)return 0;
        cells[i]=n;if(indices)indices[i]=k;
    }
    return cells[4]?(int)dj_num(cells[4],"revision",0):0;
}
/* Another tile can tick in the middle of the transition. Preserve its
 * original deadline if the user, page and all lyric rows are unchanged. */
static int lyric_can_continue(Desk *d,Renderer *r,const cJSON *scene){
    if(!r->previous_scene||!r->active||r->pending_native||r->force_native||
       d->home.pressed||d->home.panel||d->clock_notice_visible||
       changed_view(r->motion.view,current_view(d))!=STILL||
       !strcmp(dj_str(dj_get(d->settings,"appearance"),"motion","fluid"),"reduced"))return 0;
    const cJSON *old[10]={0},*next[10]={0};
    int rev=lyric_cells(scene,next,NULL);
    if(!rev||lyric_cells(r->previous_scene,old,NULL)!=rev)return 0;
    for(int i=0;i<10;i++)if((old[i]||next[i])&&!cJSON_Compare(old[i],next[i],1))return 0;
    return 1;
}
static void lyric_begin(Desk *d,Renderer *r,const cJSON *scene){
    if(!d->music||!r->plots.carry_allowed||r->motion_style==2||r->staging||r->lyrics||
       d->home.panel||d->home.pressed||d->settings_ui||d->clock_notice_visible||r->lane||
       r->rotation!=r->previous_rotation||d->display.state!=DESK_DISPLAY_ACTIVE)return;
    const cJSON *old[10]={0},*next[10]={0};unsigned index[10]={0};
    int rev=lyric_cells(scene,next,index);
    if(rev<=1||lyric_cells(r->previous_scene,old,NULL)!=rev-1||
       strcmp(dj_str(old[4],"id",""),dj_str(next[4],"id","")))return;
    int x=coordinate(dj_num(next[4],"x",0)*r->scale_x),w=coordinate(dj_num(next[4],"width",0)*r->scale_x);
    lv_obj_t *parent=r->spans[index[4]].parent;
    if(!parent||w<=0)return;
    LyricRoll *v=calloc(1,sizeof(*v));if(!v)return;
    int top=r->height,bottom=0;double scale=fmin(r->scale_x,r->scale_y);
    for(int i=0;i<10;i++){
        if(!old[i]&&!next[i])continue;
        if(!old[i]||!next[i])goto abort_roll;
        WidgetSpan *span=&r->spans[index[i]];
        if(span->parent!=parent||span->count!=1)goto abort_roll;
        v->labels[i]=lv_obj_get_child(parent,(int)span->first);
        if(!v->labels[i])goto abort_roll;
        for(int j=0;j<2;j++){
            const cJSON *n=j?next[i]:old[i];LyricCell *cell=j?&v->after[i]:&v->before[i];
            const char *text=dj_str(n,"text",""),*align=dj_str(n,"align","left");
            if(strlen(text)>=sizeof(cell->text)||coordinate(dj_num(n,"x",0)*r->scale_x)!=x||
               coordinate(dj_num(n,"width",0)*r->scale_x)!=w)goto abort_roll;
            strcpy(cell->text,text);
            cell->y=coordinate(dj_num(n,"y",0)*r->scale_y);
            cell->h=coordinate(dj_num(n,"height",40)*r->scale_y);
            cell->font=font_for(d,r,coordinate(dj_num(n,"fontSize",20)*scale),text);
            cell->ink=color(dj_str(n,"color","#E5E7EB"));
            cell->opacity=(int)(255*fmax(0,fmin(1,dj_num(n,"opacity",1))));
            cell->align=!strcmp(align,"center")?LV_TEXT_ALIGN_CENTER:!strcmp(align,"right")?LV_TEXT_ALIGN_RIGHT:LV_TEXT_ALIGN_LEFT;
            if(cell->y<top)top=cell->y;
            if(cell->y+cell->h>bottom)bottom=cell->y+cell->h;
        }
    }
    v->owner=r;v->top=top;v->stack=next[0]&&next[9];
    v->step=v->stack?(v->after[9].y-v->after[1].y+2)/4:(bottom-top)*3/4;
    if(v->step<=0)goto abort_roll;
    v->strip=lv_obj_create(parent);if(!v->strip)goto abort_roll;
    lv_obj_remove_style_all(v->strip);lv_obj_clear_flag(v->strip,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(v->strip,w,bottom-top);
    lv_obj_set_pos(v->strip,x,top-(parent==lv_disp_get_scr_act(r->display)?0:lv_obj_get_y(parent)));
    lv_obj_add_event_cb(v->strip,lyric_draw,LV_EVENT_ALL,v);
    for(int i=0;i<10;i++)if(v->labels[i])lv_obj_set_style_text_opa(v->labels[i],LV_OPA_TRANSP,0);
    v->start=UINT64_MAX;r->lyrics=v;r->lyric_rolls++;return;
abort_roll:
    free(v);
}
static int lyric_advance(Renderer *r,uint64_t sample,int hz,int synced){
    LyricRoll *v=r->lyrics;
    if(!v||sample<v->due||sample<=v->start)return 0;
    unsigned gap=(unsigned)(sample-v->last);v->last=sample;v->frames++;
    if(gap>v->gap)v->gap=gap;
    float u=(float)(sample-v->start)/motion_adjust_ms(v->stack?280:240,r->motion_style,0);
    if(u>=1){lyric_finish(r);return 1;}
    v->mix=(int)lroundf(255*(1-(1-u)*(1-u)*(1-u)));
    v->due=motion_data_next(v->start,sample,hz,synced);
    lv_obj_invalidate(v->strip);return 1;
}
