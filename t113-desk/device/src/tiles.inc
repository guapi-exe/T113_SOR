/* The same packed cells drive painting, hit testing and automatic paging.
 * Keep order stable: a wide card always starts on a new row. */
typedef struct {int page,slot,span;Box rect;} Tile;
typedef struct {Tile t[DESK_MAX_CARDS];int count,page,pages;} TilePlan;
static int grid_mode(Desk *d){return !strcmp(dj_str(d->settings,"layout","single"),"grid");}
static TilePlan tile_plan(Desk *d,const cJSON *ids,int footer){
    TilePlan plan={0};int cursor=0,portrait=footer>0;
    const cJSON *sizes=dj_get(d->settings,"cardSpans");
    int row=(504+footer-14)/2;
    const char *selected=dj_str(d->settings,"activeCardId","");
    for(const cJSON *it=ids->child;it&&plan.count<DESK_MAX_CARDS;it=it->next){
        int span=(int)dj_num(sizes,it->valuestring,1);
        if(portrait&&span==1)span=2;
        cursor=(cursor+span-1)/span*span;
        Tile *t=&plan.t[plan.count++];t->page=cursor/4;t->slot=cursor%4;t->span=span;
        t->rect=(Box){34+(t->slot%2)*485,92+(t->slot/2)*(row+14),span==1?471:956,span==4?504+footer:row};
        if(!strcmp(it->valuestring,selected))plan.page=t->page;
        plan.pages=t->page+1;cursor+=span;
    }
    return plan;
}
static int tile_at(TilePlan *plan,double x,double y){
    for(int i=0;i<plan->count;i++)if(plan->t[i].page==plan->page&&inside(plan->t[i].rect,x,y))return i;
    return -1;
}
static int tile_page(TilePlan *plan,int page){
    for(int i=0;i<plan->count;i++)if(plan->t[i].page==page)return i;
    return 0;
}
int desk_grid_step(Desk *d,const cJSON *ids,int index,int delta){
    int angle=desk_rotation(d),side=angle==90||angle==270;
    TilePlan plan=tile_plan(d,ids,side?home_upright(d->height,d->width).footer:0);
    if(plan.pages<2)return index;
    return tile_page(&plan,wrap(plan.page+delta,plan.pages));
}
/* Resolve the focused card on the visible grid page. The selected tile may
 * have changed in the same tap that opened it, even on a cached page. */
int desk_grid_anchor(Desk *d,const char *id,int page,int angle,DeskLayerRect *anchor){
    if(!grid_mode(d)||page<0||!id||!*id||*id=='@')return 0;
    cJSON *ids=desk_card_order(d);
    if(!ids)return 0;
    int side=angle==90||angle==270;
    TilePlan plan=tile_plan(d,ids,side?home_upright(d->height,d->width).footer:0);
    int i=0,found=0;
    for(const cJSON *it=ids->child;it&&i<plan.count;it=it->next,i++){
        const Tile *tile=&plan.t[i];
        if(tile->page!=page||strcmp(it->valuestring,id))continue;
        Box b=tile->rect;
        *anchor=home_face_anchor((DeskLayerRect){b.x,b.y,b.w,b.h},angle,d->width,d->height);
        found=1;break;
    }
    cJSON_Delete(ids);return found;
}
static void tile_draw(Desk *d,Canvas *c,const cJSON *ids,TilePlan *plan,int index){
    cJSON *actions=c->actions;c->inline_actions=actions;c->actions=NULL;
    for(int i=0;i<plan->count;i++){
        Tile *t=&plan->t[i];if(t->page!=plan->page)continue;
        DeskCard *card=desk_find(d,cJSON_GetArrayItem(ids,i)->valuestring);
        Box b=t->rect;int focus=!d->touch_navigation&&!d->home.dock&&i==index;
        if(d->home.gesture==9)focus=d->home.drop_target==i;
        /* Keep a static backing in exported previews. The panel uses these
         * same bounds as stops for a single moving, hollow outline. */
        char id[32];snprintf(id,sizeof(id),"home-grid-ring-%d",t->slot+1);
        cJSON *ring=node(c,"rect",id,(Box){b.x-3,b.y-3,b.w+6,b.h+6},focus?c->palette->ink:c->palette->page);
        cJSON_AddNumberToObject(ring,"radius",23*c->scale);
        surface(c,b,21,c->palette->paper,c->palette->edge);
        /* Avoid stretching the icons of fixed-aspect Lua previews. */
        if(b.h>b.w*2/3){int h=b.w*322/548;b.y+=(b.h-h)/2;b.h=h;}
        if(card)usage_preview(d,c,card,b,1);
    }
    c->actions=actions;c->inline_actions=NULL;
}
/* Only the built-in range picker is actionable inside a tile. The active
 * card can be a different tile, so route the event to its actual owner. */
static int tile_period_touch(Desk *d,double x,double y,char *error){
    DeskCard *card=desk_find(d,"ai-usage");if(!card||!card->builtin)return 0;
    const cJSON *actions=dj_get(d->frame,"actions");double scale=dj_num(d->frame,"width",1024)/1024.;
    x*=scale;y*=scale;
    for(const cJSON *a=actions?actions->child:NULL;a;a=a->next){
        const char *id=dj_str(a,"id","");double ax=dj_num(a,"x",0),ay=dj_num(a,"y",0);
        if(!tile_period(id)||x<ax||y<ay||x>=ax+dj_num(a,"width",0)||y>=ay+dj_num(a,"height",0))continue;
        cJSON *ev=cJSON_CreateObject();cJSON_AddStringToObject(ev,"type","action");cJSON_AddStringToObject(ev,"id",id);
        int ok=desk_card_event(d,card,ev,error);cJSON_Delete(ev);
        return ok&&desk_render(d,error)?1:-1;
    }
    return 0;
}
/* One write per completed gesture. Preserve disabled entries when editing. */
static int tile_edit(Desk *d,cJSON *ids,int src,int dest,char *error){
    if(src<0||dest<0)return desk_render(d,error);
    cJSON *next=dj_clone(d->settings),*a=cJSON_GetArrayItem(ids,src),*b=cJSON_GetArrayItem(ids,dest);
    dj_set(next,"activeCardId",dj_clone(a));
    if(src==dest){
        cJSON *sizes=dj_get(next,"cardSpans");if(!sizes)sizes=cJSON_AddObjectToObject(next,"cardSpans");
        int size=(int)dj_num(sizes,a->valuestring,1);
        dj_set(sizes,a->valuestring,cJSON_CreateNumber(size==4?1:size==2||dj_num(d->frame,"height",0)>dj_num(d->frame,"width",0)?4:2));
    }else{
        cJSON *order=cJSON_CreateArray();
        for(cJSON *it=ids->child;it;it=it->next)cJSON_AddItemToArray(order,dj_clone(it==a?b:it==b?a:it));
        const cJSON *old=dj_get(next,"cardOrder");
        for(const cJSON *it=old->child;it&&cJSON_GetArraySize(order)<DESK_MAX_CARDS;it=it->next){
            DeskCard *card=desk_find(d,it->valuestring);
            if(!card||!card->enabled)cJSON_AddItemToArray(order,dj_clone(it));
        }
        dj_set(next,"cardOrder",order);
    }
    int ok=desk_save_settings(d,next,error);cJSON_Delete(next);return ok;
}
