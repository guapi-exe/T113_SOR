/* The editor keeps a small logical draft. Only Apply writes settings. */
/* Undo stores layout coordinates only (129 bytes for 64 cards), never
 * rendered pixels or card data. One ring is shared by undo and redo. */
#define GRID_STEPS 20
typedef struct {uint8_t selected,cell[DESK_MAX_CARDS],shape[DESK_MAX_CARDS];} GridMark;
typedef struct GridDraft {
    cJSON *ids,*base,*spans;
    TilePlan plan;
    GridMark history[GRID_STEPS];
    int selected,side,head,used,cursor,placing,from_center,was_grid;
} GridDraft;
static GridMark grid_mark(const GridDraft *g){
    GridMark m={0};m.selected=(uint8_t)g->selected;
    for(int i=0;i<g->plan.count;i++){
        m.cell[i]=(uint8_t)tile_number(&g->plan.t[i]);m.shape[i]=(uint8_t)g->plan.t[i].shape;
    }
    return m;
}
static void grid_push(GridDraft *g,GridMark before){
    GridMark after=grid_mark(g);
    if(!memcmp(&before,&after,sizeof(before)))return;
    if(g->cursor==GRID_STEPS){g->head=(g->head+1)%GRID_STEPS;g->cursor--;}
    g->history[(g->head+g->cursor)%GRID_STEPS]=before;
    g->used=++g->cursor;
}
static void grid_history(GridDraft *g,int redo){
    if(redo?g->cursor>=g->used:!g->cursor)return;
    int pos=redo?g->cursor++:--g->cursor;
    GridMark *m=&g->history[(g->head+pos)%GRID_STEPS],now=grid_mark(g);
    TilePlan *p=&g->plan;
    for(int i=0;i<p->count;i++){
        p->t[i].shape=m->shape[i];p->t[i].page=m->cell[i]/4;p->t[i].slot=m->cell[i]%4;
    }
    tile_resolve(p,g->side?597:0,-1);
    g->selected=m->selected;p->page=p->t[g->selected].page;g->placing=0;*m=now;
}
static void grid_free(GridDraft *g){if(g){cJSON_Delete(g->ids);cJSON_Delete(g->base);cJSON_Delete(g->spans);free(g);}}
static int grid_open(Desk *d,int src,char *err){
    int side=dj_num(d->frame,"height",768)>dj_num(d->frame,"width",1024);
    GridDraft *g=calloc(1,sizeof(*g));if(!g)return 0;
    g->ids=desk_card_order(d);
    const cJSON *axis=dj_get(dj_get(d->settings,"gridLayout"),grid_axis(side));
    if(axis&&axis->child)g->base=dj_clone(axis);
    if(dj_get(d->settings,"cardSpans"))g->spans=dj_clone(dj_get(d->settings,"cardSpans"));
    g->was_grid=grid_mode(d);g->side=side;g->from_center=d->settings_ui!=NULL;
    g->plan=tile_plan(d,g->ids,side?597:0);
    if(!g->plan.count){grid_free(g);return desk_render(d,err);}
    g->selected=src<0||src>=g->plan.count?active_index(g->ids,dj_str(d->settings,"activeCardId","")):src;
    if(g->selected<0)g->selected=0;
    g->plan.page=g->plan.t[g->selected].page;
    SettingsUI *u=d->settings_ui;if(!u)u=stage_alloc(d);
    if(!u){grid_free(g);snprintf(err,DESK_ERR,"内存不足");return 0;}
    u->grid=g;ui_page(d,UI_GRID);return desk_render(d,err);
}
static void grid_exit(Desk *d){
    SettingsUI *u=d->settings_ui;int back=u->grid->from_center;
    grid_free(u->grid);u->grid=NULL;
    if(back)ui_page(d,UI_CONTROL);else desk_ui_close(d);
}
static const char *grid_card_name(Desk *d,GridDraft *g,int i){
    const char *id=cJSON_GetArrayItem(g->ids,i)->valuestring;
    DeskCard *card=desk_find(d,id);return card?dj_str(card->manifest,"name",id):id;
}
/* Editing must not run all four cards' Lua renderers on every selection. */
static const char *grid_glyph(const GridDraft *g,int i){
    static const char *const map[][2]={
        {"clock","clock"},{"system","activity"},{"notes","file-text"},{"pc-monitor","monitor"},
        {"ai-usage","cpu"},{"weather","cloud-sun"},{"calendar","calendar-days"},{"printers","printer-3d"},
        {"servers","server"},{"smart-home","house"},{"github","github"},{"music","music"},
        {"pocket","gamepad-2"},{"conversations","message-square"},{"stocks","activity"}
    };
    const char *id=cJSON_GetArrayItem(g->ids,i)->valuestring;
    for(unsigned k=0;k<sizeof(map)/sizeof(map[0]);k++)if(!strcmp(id,map[k][0]))return map[k][1];
    return "layers";
}
static const char *shape_label(int shape){return shape==1?"小卡":shape==3?"横向":shape==5?"纵向":"整页";}
static int grid_changed(Desk *d,GridDraft *g){
    cJSON *ids=desk_card_order(d);int changed=!cJSON_Compare(ids,g->ids,1);cJSON_Delete(ids);
    const cJSON *now=dj_get(dj_get(d->settings,"gridLayout"),grid_axis(g->side));
    if(now&&!now->child)now=NULL;
    const cJSON *spans=dj_get(d->settings,"cardSpans");
    return changed||grid_mode(d)!=g->was_grid||((spans||g->spans)&&!cJSON_Compare(spans,g->spans,1))||
        ((now||g->base)&&!cJSON_Compare(now,g->base,1));
}
static void grid_scene(Desk *d,SettingsUI *u,SettingsCanvas *v){
    GridDraft *g=u->grid;TilePlan *p=&g->plan;int page=p->page;
    int tall=v->height>900,left=28,top=85,width=tall?968:620,height=tall?766:578;
    int col=(width-12)/2,row=(height-12)/2;
    int ax=tall?28:674,ay=tall?884:top,aw=tall?968:322;
    char id[48],desc[192];
    if(!*u->message)ui_text(v,NULL,(Box){324,13,244,44},g->side?"竖屏布局":"横屏布局",18,v->muted);
    /* Stable targets keep a second wheel press from landing on Apply. */
    for(int i=0;i<2;i++){
        Box b={620+110*i,12,100,47};const char *key=i?"grid-redo":"grid-undo";
        int available=i?g->cursor<g->used:g->cursor>0;
        if(available)rect(&v->c,b,11,v->fill);
        ui_label(&v->c,key,b,i?"重做":"撤销",20,available?v->fg:v->muted,"center");ui_hit(v,key,b);
    }
    ui_button(v,"grid-apply",(Box){842,12,154,47},"应用布局",1);
    int occupied=0;
    for(int slot=0;slot<4;slot++)for(int i=0;i<p->count;i++){
        Tile t=p->t[i];if(t.page!=page||t.slot!=slot)continue;
        occupied|=t.shape<<slot;
        int active=i==g->selected;
        Box b={left+slot%2*(col+12),top+slot/2*(row+12),(t.shape&2)?width:col,(t.shape&4)?height:row};
        rect(&v->c,b,20,active?v->ok:v->line);
        int edge=active?3:1;
        rect(&v->c,(Box){b.x+edge,b.y+edge,b.w-2*edge,b.h-2*edge},20-edge,v->panel);
        int mid=b.y+b.h/2;
        svg_icon(&v->c,grid_glyph(g,i),(Box){b.x+b.w/2-20,mid-65,40,40},active?v->ok:v->muted);
        if(active){
            rect(&v->c,(Box){b.x+b.w-48,b.y+16,32,32},16,v->ok);
            svg_icon(&v->c,"check",(Box){b.x+b.w-42,b.y+22,20,20},v->bg);
        }
        preview_line(grid_card_name(d,g,i),b.w>450?42:22,desc);
        ui_label(&v->c,NULL,(Box){b.x+12,mid-14,b.w-24,44},desc,23,v->fg,"center");
        ui_label(&v->c,NULL,(Box){b.x+12,mid+30,b.w-24,36},g->placing?(active?"原位置":"移到这里"):g->side&&t.shape==3?"半页":shape_label(t.shape),18,active?v->ok:v->muted,"center");
        snprintf(id,sizeof(id),"grid-pick-%d",i);ui_hit(v,id,b);
    }
    for(int s=0;s<4;s+=g->side?2:1)if(!(occupied&(1<<s))){
        Box b={left+s%2*(col+12),top+s/2*(row+12),g->side?width:col,row};
        rect(&v->c,b,20,v->panel);
        ui_label(&v->c,NULL,b,"移到这里",19,v->muted,"center");
        snprintf(id,sizeof(id),"grid-cell-%d",s);ui_hit(v,id,b);
    }
    int y=tall?ay+308:678;
    if(p->pages>1){
        ui_button(v,"grid-prev",(Box){left,y,138,57},"上一页",0);
        ui_button(v,"grid-next",(Box){left+width-138,y,138,57},"下一页",0);
    }
    snprintf(desc,sizeof desc,"%d / %d",page+1,p->pages);
    ui_label(&v->c,"grid-page",(Box){left+140,y,width-280,57},desc,20,v->muted,"center");
    preview_line(grid_card_name(d,g,g->selected),tall?54:22,desc);
    ui_text(v,"grid-selected",(Box){ax,ay,aw,60},desc,26,v->fg);
    ui_text(v,NULL,(Box){ax,ay+58,aw,44},g->placing?"点选目标位置，可切换页面":"选择卡片尺寸",18,v->muted);
    int num=g->side?2:4,cols=tall?num:2,w=(aw+10)/cols-10;
    for(int i=0;i<num;i++){
        int shape=g->side?(i?15:3):(int[]){1,3,5,15}[i];
        snprintf(id,sizeof(id),"grid-size-%d",shape);
        ui_button(v,id,(Box){ax+i%cols*(w+10),ay+116+76*(i/cols),w,62},g->side&&shape==3?"半页":shape_label(shape),shape==p->t[g->selected].shape);
    }
    int half=(aw-12)/2;
    ui_button(v,"grid-move",(Box){ax,ay+(tall?205:282),tall?half:aw,62},g->placing?"取消移动":"移动到…",g->placing);
    if(p->pages<p->count)ui_button(v,"grid-new",(Box){tall?ax+half+12:ax,ay+(tall?205:360),tall?half:aw,62},"移至新页面",0);
    if(!tall)ui_text(v,NULL,(Box){ax,ay+493,aw,54},"返回可放弃本次修改",17,v->muted);
    cJSON_AddNumberToObject(v->scene,"networkPage",page);
}
static int grid_action(Desk *d,SettingsUI *u,const char *id,char *err){
    GridDraft *g=u->grid;TilePlan *p=&g->plan;int src=g->selected;
    int shape=p->t[src].shape,target=-1;
    if(!strcmp(id,"back")){
        if(g->placing)g->placing=0;else grid_exit(d);
    }else if(!strcmp(id,"grid-apply")){
        if(grid_changed(d,g))snprintf(u->message,sizeof u->message,"布局已变化，请重新打开");
        else if(tile_save(d,g->ids,p,g->side,src,err))grid_exit(d);
        else snprintf(u->message,sizeof u->message,"未能保存，请重试");
    }else if(!strcmp(id,"grid-move"))g->placing=!g->placing;
    else if(!strcmp(id,"grid-undo")||!strcmp(id,"grid-redo")){
        grid_history(g,!strcmp(id,"grid-redo"));
    }else if(!strcmp(id,"grid-prev")||!strcmp(id,"grid-next")){
        p->page=wrap(p->page+(id[5]=='p'?-1:1),p->pages);
        if(!g->placing)g->selected=tile_page(p,p->page);
    }else if(!strncmp(id,"grid-pick-",10)){
        int i=atoi(id+10);
        if(i>=0&&i<p->count&&p->t[i].page==p->page){
            if(g->placing)target=tile_number(&p->t[i]);else g->selected=i;
        }
    }else if(!strncmp(id,"grid-cell-",10))target=p->page*4+clamp(atoi(id+10),0,3);
    else if(!strcmp(id,"grid-new")&&p->pages<p->count)target=p->pages*4;
    else if(!strncmp(id,"grid-size-",10)){
        int n=atoi(id+10);
        if(n==3||n==15||(!g->side&&(n==1||n==5))){shape=n;target=tile_number(&p->t[src]);}
    }
    if(target>=0){
        if(shape!=p->t[src].shape||tile_anchor(target,shape)!=tile_number(&p->t[src])){
            GridMark before=grid_mark(g);
            tile_move(p,src,target,shape,g->side?597:0);
            grid_push(g,before);
        }
        g->placing=0;p->page=p->t[src].page;
    }
    return desk_render(d,err);
}
