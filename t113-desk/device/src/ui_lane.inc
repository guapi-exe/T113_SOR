/* Uniform pitch in logical pixels. Guard two rows at both edges, in the
 * same pixel-space format as card-ui.lua, inclusive first/exclusive end. */
typedef struct {int first,end,y; cJSON *spec; double origin;} UiLane;
static int ui_last_scroll(Desk *d,const char *key){
    for(int i=0;i<DESK_SCROLL_HISTORY;i++){
        DeskScrollMark *m=&d->scroll.history[i];
        if(m->used&&m->portrait==(d->width<d->height)&&!strcmp(m->owner,"settings")&&!strcmp(m->key,key))return m->offset;
    }
    return 0;
}
static void ui_reset_scroll(Desk *d,const char *key){
    for(int i=0;i<DESK_SCROLL_HISTORY;i++){
        DeskScrollMark *m=&d->scroll.history[i];
        if(m->used&&!strcmp(m->owner,"settings")&&!strcmp(m->key,key))m->offset=0;
    }
}
static UiLane ui_begin_lane(SettingsCanvas *v,const char *key,int top,int height,int count,int pitch,int pos){
    UiLane w={0,count,top,NULL,v->c.offset};double k=v->c.sy;
    if(count*pitch<=height)return w;
    int hp=(int)lround(height*k),total=(int)lround(count*pitch*k),max=total-hp;
    pos=clamp(pos,0,max);
    int first=(int)floor(pos/(k*pitch))-2,end=(int)ceil((pos+hp)/(k*pitch))+2;
    w.first=clamp(first,0,count-1);w.end=clamp(end,w.first+1,count);
    w.y=top+w.first*pitch;
    cJSON *a=w.spec=cJSON_AddObjectToObject(v->scene,"scroll");
    cJSON_AddStringToObject(a,"key",key);cJSON_AddNumberToObject(a,"top",lround((top+v->c.offset)*k));
    cJSON_AddNumberToObject(a,"height",hp);cJSON_AddNumberToObject(a,"extent",total);
    cJSON_AddNumberToObject(a,"minOffset",w.first?lround((w.first+1)*pitch*k):0);
    cJSON_AddNumberToObject(a,"maxOffset",w.end<count?lround((w.end-1)*pitch*k)-hp:max);
    cJSON_AddNumberToObject(a,"offset",pos);
    cJSON_AddNumberToObject(a,"nodeStart",cJSON_GetArraySize(v->c.nodes));
    cJSON_AddNumberToObject(a,"actionStart",cJSON_GetArraySize(v->c.actions));
    /* Preserve odd physical-pixel offsets on scaled canvases. */
    v->c.offset-=pos/k;
    return w;
}
static void ui_end_lane(SettingsCanvas *v,UiLane w){
    v->c.offset=w.origin;
    if(!w.spec)return;
    cJSON_AddNumberToObject(w.spec,"nodeEnd",cJSON_GetArraySize(v->c.nodes));
    cJSON_AddNumberToObject(w.spec,"actionEnd",cJSON_GetArraySize(v->c.actions));
}
