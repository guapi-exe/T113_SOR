/* Offline city picker. Share the touch lane with onboarding and Wi-Fi. */
static void zone_caption(char *out,size_t length,const DeskZone *z,time_t wall){
    char suffix[8];desk_zone_suffix(desk_zone_offset(z,wall),suffix);
    if(!z||!strcmp(z->id,"UTC"))snprintf(out,length,"协调世界时  ·  UTC");
    else snprintf(out,length,"%s  ·  UTC%s",z->city,suffix[0]=='Z'?"+00:00":suffix);
}
static void ui_zone_row(SettingsCanvas *v,int row,const cJSON *cfg){
    char title[96];const DeskZone *z=desk_zone_find(dj_str(cfg,"timeZone","UTC"));
    int y=ui_row_y(v,row),h=ui_row_y(v,row+1)-y;
    ui_row(v,row,"时区");zone_caption(title,sizeof(title),z,time(NULL));
    ui_label(&v->c,"zone-value",(Box){264,y,642,h},title,21,v->fg,"right");
    ui_label(&v->c,NULL,(Box){914,y,55,h},"›",29,v->muted,"center");
    ui_hit(v,"zone-open",(Box){38,y+4,948,h-8});
}
static void ui_zone_scene(Desk *d,SettingsUI *u,SettingsCanvas *v){
    const DeskZone *active=desk_zone_find(dj_str(d->settings,"timeZone","UTC"));
    time_t now=time(NULL);char text[128];const char *tabs[8];
    int height=v->height,groups=desk_zone_group_count();
    for(int i=0;i<groups;i++)tabs[i]=desk_zone_group(i);
    zone_caption(text,sizeof(text),active,now);
    ui_label(&v->c,"zone-active",(Box){570,12,421,48},text,19,v->muted,"right");
    const int gap=12,top=83,pitch=height>1000?126:100;
    int rows=(desk_zone_count(u->region)+1)/2,room=height-166;
    char key[32];snprintf(key,sizeof(key),"zones-%d",u->region);
    int offset=ui_last_scroll(d,key);
    if(u->zone_focus>=0){
        int y=(u->zone_focus/2)*pitch;
        offset=(int)lround((y+pitch>room?y-(room-pitch)/2:0)*v->c.sy);
        u->zone_focus=-1;
    }
    UiLane lane=ui_begin_lane(v,key,top,room,rows,pitch,offset);
    for(int pos=2*lane.first;pos<2*lane.end;pos++){
        const DeskZone *z=desk_zone_item(u->region,pos);
        if(!z)break;
        int x=28+(pos%2)*491,y=lane.y+(pos/2-lane.first)*pitch,h=pitch-gap,selected=z==active;
        Box box={x,y,477,h};char id[32];struct tm tm;
        rect(&v->c,box,14,selected?v->fill:v->panel);
        if(selected)rect(&v->c,(Box){x+12,y+h/2-13,4,26},2,v->ok);
        int cy=y+h/2;
        snprintf(id,sizeof(id),"zone-pick-%d",pos);
        ui_text(v,id,(Box){x+26,cy-30,276,35},z->city,22,selected?v->ok:v->fg);
        const char *sub=z->country;
        if(!*sub)sub="UTC";
        ui_text(v,NULL,(Box){x+26,cy+3,283,28},sub,16,v->muted);
        if(desk_local_time(z->id,now,&tm,NULL))strftime(text,sizeof(text),"%H:%M",&tm);
        else strcpy(text,"--:--");
        ui_label(&v->c,NULL,(Box){x+304,cy-31,148,36},text,24,v->fg,"right");
        char suffix[8];desk_zone_suffix(desk_zone_offset(z,now),suffix);
        snprintf(text,sizeof(text),"UTC%s",suffix[0]=='Z'?"+00:00":suffix);
        ui_label(&v->c,NULL,(Box){x+297,cy+4,155,26},text,16,v->muted,"right");
        ui_hit(v,id,box);
    }
    ui_end_lane(v,lane);
    ui_rail(v,tabs,groups,u->region,"zone-region");
    u->zone_minute=(int64_t)now/60;
}
static void ui_zone_action(Desk *d,SettingsUI *u,const char *id,char *err){
    if(!strcmp(id,"back")){ui_page(d,u->zone_from);return;}
    if(!strncmp(id,"zone-region-",12)){
        int group=atoi(id+12);
        if(group>=0&&group<desk_zone_group_count()){u->region=group;u->zone_focus=-1;}
    }
    else if(!strncmp(id,"zone-pick-",10)){
        int pos=atoi(id+10);if(pos<0||pos>=desk_zone_count(u->region))return;
        const DeskZone *z=desk_zone_item(u->region,pos);
        if(!z)return;
        ui_page(d,u->zone_from);
        if(!strcmp(z->id,dj_str(d->settings,"timeZone","")))return;
        cJSON *next=dj_clone(d->settings);dj_set(next,"timeZone",cJSON_CreateString(z->id));
        int ok=desk_save_settings(d,next,err);cJSON_Delete(next);
        if(!ok){ui_page(d,UI_ZONES);snprintf(u->message,sizeof(u->message),"未能保存，请重试");}
    }
    d->home.option=0;
}
