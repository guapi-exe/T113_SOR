/* Masks cover a 2x2 page: bit zero is top left. Keep the solver aligned with desktop/src/tilePlan.ts. */
typedef struct {int page,slot,shape;Box rect;} Tile;
typedef struct {Tile t[DESK_MAX_CARDS];int count,page,pages;} TilePlan;
static int grid_mode(Desk *d){return !strcmp(dj_str(d->settings,"layout","single"),"grid");}
static const char *grid_axis(int side){return side?"portrait":"landscape";}
static const char *tile_name(int shape){return shape==15?"full":shape==5?"tall":shape==3?"wide":"small";}
static int tile_anchor(int pos,int shape){return shape==15?pos&~3:shape==5?pos&~2:shape==3?pos&~1:pos;}
static int tile_mark(Tile *t,unsigned char *used,int pos){
    if(pos<0||pos>=4*DESK_MAX_CARDS||tile_anchor(pos,t->shape)!=pos)return 0;
    int page=pos/4,slot=pos%4,mask=t->shape<<slot;
    if(used[page]&mask)return 0;
    used[page]|=(unsigned char)mask;t->page=page;t->slot=slot;return 1;
}
static Box tile_rect(int slot,int shape,int footer){
    int row=(504+footer-14)/2;
    return (Box){34+(slot%2)*485,92+(slot/2)*(row+14),shape==1||shape==5?471:956,shape==15||shape==5?504+footer:row};
}
static void tile_resolve(TilePlan *p,int footer,int priority){
    unsigned char used[DESK_MAX_CARDS]={0},number[DESK_MAX_CARDS]={0};int manual=0,cursor=0;
    for(int pass=-1;pass<p->count;pass++){
        int i=pass==-1?priority:pass;
        if(i<0||(pass>=0&&i==priority))continue;
        Tile *t=&p->t[i];
        if(t->page>=0&&tile_mark(t,used,t->page*4+t->slot))manual=1;
        else t->page=-1;
    }
    for(int i=0;i<p->count;i++){
        Tile *t=&p->t[i];if(t->page>=0)continue;
        for(int k=manual?0:cursor;k<4*DESK_MAX_CARDS;k++)if(tile_mark(t,used,k)){
            cursor=k+(t->shape==15?4:t->shape==3?2:1);break;
        }
    }
    p->pages=0;
    for(int i=0;i<DESK_MAX_CARDS;i++)if(used[i])number[i]=(unsigned char)p->pages++;
    for(int i=0;i<p->count;i++){
        Tile *t=&p->t[i];t->page=number[t->page];t->rect=tile_rect(t->slot,t->shape,footer);
    }
}
static TilePlan tile_plan(Desk *d,const cJSON *ids,int footer){
    TilePlan plan={0};int current=0;
    const cJSON *sizes=dj_get(d->settings,"cardSpans"),*cells=dj_get(dj_get(d->settings,"gridLayout"),grid_axis(footer));
    const char *selected=dj_str(d->settings,"activeCardId","");
    for(const cJSON *it=ids->child;it&&plan.count<DESK_MAX_CARDS;it=it->next){
        if(!strcmp(it->valuestring,selected))current=plan.count;
        Tile *t=&plan.t[plan.count++];const cJSON *row=dj_get(cells,it->valuestring);
        int span=(int)dj_num(sizes,it->valuestring,1),position=(int)dj_num(row,"cell",-1);
        const char *shape=dj_str(row,"size",span==4?"full":footer||span==2?"wide":"small");
        t->shape=!strcmp(shape,"full")?15:!strcmp(shape,"tall")?5:!strcmp(shape,"wide")?3:1;
        t->page=position<0?-1:position/4;t->slot=position<0?0:position%4;
    }
    tile_resolve(&plan,footer,-1);plan.page=plan.t[current].page;return plan;
}
static int tile_number(const Tile *t){return t->page*4+t->slot;}
/* Wheel and automatic page selection must follow visual order, not installation order. */
static int tile_wheel(Desk *d,const cJSON *ids,int index,int delta){
    int angle=desk_rotation(d),side=angle==90||angle==270;
    TilePlan plan=tile_plan(d,ids,side?home_upright(d->height,d->width).footer:0);
    int ordered[DESK_MAX_CARDS],rank=index;
    for(int i=0;i<plan.count;i++){
        int j=i;while(j>0&&tile_number(&plan.t[ordered[j-1]])>tile_number(&plan.t[i])){ordered[j]=ordered[j-1];j--;}
        ordered[j]=i;
    }
    for(int i=0;i<plan.count;i++)if(ordered[i]==index)rank=i;
    rank=wrap(rank+delta,plan.count+7);return rank<plan.count?ordered[rank]:rank;
}
static int tile_at(TilePlan *plan,double x,double y){
    for(int i=0;i<plan->count;i++)if(plan->t[i].page==plan->page&&inside(plan->t[i].rect,x,y))return i;
    return -1;
}
static int tile_page(TilePlan *plan,int page){
    int pick=0,slot=4;
    for(int i=0;i<plan->count;i++)if(plan->t[i].page==page&&plan->t[i].slot<slot){pick=i;slot=plan->t[i].slot;}
    return pick;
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
        if(d->home.gesture==9)focus=inside(b,d->home.down_x,d->home.down_y);
        /* Keep a static backing in exported previews. The panel uses these
         * same bounds as stops for a single moving, hollow outline. */
        char id[32];snprintf(id,sizeof(id),"home-grid-ring-%d",t->slot+1);
        cJSON *ring=node(c,"rect",id,(Box){b.x-3,b.y-3,b.w+6,b.h+6},focus?c->palette->focus:c->palette->page);
        cJSON_AddNumberToObject(ring,"radius",(c->radius+3)*c->scale);
        surface(c,b,c->radius,c->palette->paper,c->palette->edge);
        /* Avoid stretching the icons of fixed-aspect Lua previews. */
        int native_portrait=0;
        if(card) {
            const cJSON *setting;
            cJSON_ArrayForEach(setting,dj_get(card->manifest,"settings")) {
                if(!strcmp(dj_str(setting,"key",""),"dscDensity")){native_portrait=1;break;}
            }
        }
        if(!native_portrait&&card&&card->builtin&&t->shape==15&&b.h>b.w&&!strcmp(card->id,"weather")){
            int major=0,minor=0;
            native_portrait=sscanf(dj_str(card->manifest,"version",""),"%d.%d",&major,&minor)==2&&
                (major>1||(major==1&&minor>=1));
        }
        if(!native_portrait&&b.h>b.w*2/3){int h=b.w*322/548;b.y+=(b.h-h)/2;b.h=h;}
        if(card)usage_preview(d,c,card,b,1);
    }
    if(d->home.gesture==9&&d->home.drop_target>=0){
        int src=tile_at(plan,d->home.down_x,d->home.down_y),shape=src>=0?plan->t[src].shape:1;
        Box b=tile_rect(tile_anchor(d->home.drop_target%4,shape),shape,d->height>d->width?home_upright(d->width,d->height).footer:0);
        cJSON *target=node(c,"rect","grid-drop",b,c->palette->focus);
        cJSON_AddNumberToObject(target,"radius",c->radius*c->scale);cJSON_AddNumberToObject(target,"opacity",.24);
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
/* When a drop covers more than one card, only those cards are re-packed. */
static int tile_overlap(Tile a,Tile b){return a.page==b.page&&((a.shape<<a.slot)&(b.shape<<b.slot));}
static void tile_move(TilePlan *plan,int src,int cell,int shape,int footer){
    Tile old=plan->t[src];cell=tile_anchor(cell,shape);
    Tile target={cell/4,cell%4,shape,{0}};int dest=-1,n=0;
    plan->t[src]=target;
    for(int i=0;i<plan->count;i++)if(i!=src&&tile_overlap(target,plan->t[i])){n++;dest=i;}
    if(n==1){
        Tile other=plan->t[dest];other.page=old.page;other.slot=tile_anchor(old.slot,other.shape);
        int available=1;
        for(int i=0;i<plan->count;i++)if(i!=dest&&tile_overlap(other,plan->t[i]))available=0;
        if(available)plan->t[dest]=other;
    }
    tile_resolve(plan,footer,src);plan->page=plan->t[src].page;
}
static int tile_save(Desk *d,const cJSON *ids,const TilePlan *p,int side,int selected,char *error){
    cJSON *next=dj_clone(d->settings),*both=dj_get(next,"gridLayout");
    if(!both)both=cJSON_AddObjectToObject(next,"gridLayout");
    const char *key=grid_axis(side);cJSON *cells=dj_get(both,key);
    if(!cells)cells=cJSON_AddObjectToObject(both,key);
    /* Drop removed package anchors but retain disabled cards. */
    cJSON *item=cells->child;
    while(item){cJSON *after=item->next;if(!desk_find(d,item->string))cJSON_Delete(cJSON_DetachItemViaPointer(cells,item));item=after;}
    int i=0;
    for(cJSON *it=ids->child;it&&i<p->count;it=it->next,i++){
        const Tile *t=&p->t[i];cJSON *pos=cJSON_CreateObject();
        cJSON_AddNumberToObject(pos,"cell",tile_number(t));cJSON_AddStringToObject(pos,"size",tile_name(t->shape));
        dj_set(cells,it->valuestring,pos);
        if(i==selected)dj_set(next,"activeCardId",dj_clone(it));
    }
    dj_set(next,"layout",cJSON_CreateString("grid"));
    int ok=desk_save_settings(d,next,error);cJSON_Delete(next);return ok;
}
static int tile_target(int page,int footer,double x,double y){
    if(x<34||x>=990||y<92||y>=596+footer)return -1;
    int slot=(y>=344+footer/2?2:0)+(!footer&&x>=512);
    return page*4+slot;
}
static int grid_open(Desk *d,int src,char *error);
