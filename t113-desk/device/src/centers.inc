/* Shared system pages; no extra process, no full-frame overlay. */
static int center_open(Desk *d,int notices,char *error){
    if(d->settings_ui)return 1;
    SettingsUI *u=stage_alloc(d);if(!u){snprintf(error,DESK_ERR,"内存不足");return 0;}
    if(notices){ui_reset_scroll(d,"inbox");desk_toasts_clear(d);}
    ui_page(d,notices?UI_NOTICES:UI_CONTROL);return desk_render(d,error);
}
static DeskNotice *inbox_at(Desk *d,unsigned index){return &d->history[(d->history_next-1-index)%32];}
static DeskNotice *inbox_find(Desk *d,unsigned id){
    for(unsigned i=0;i<d->history_count;i++)if(inbox_at(d,i)->id==id)return inbox_at(d,i);
    return NULL;
}
static const char *inbox_icon(const DeskNotice *n){
    switch(n->source){
    case DSC_MSG_PRINTER:return "printer-3d";case DSC_MSG_NOTES:return "file-text";
    case DSC_MSG_PC:return "monitor";case DSC_MSG_CLOCK:return "timer";case DSC_MSG_SLOT:return "layers";
    default:return "bell";
    }
}
static const char *inbox_target(Desk *d,const DeskNotice *n){
    if(!n)return NULL;
    const char *target=n->source==DSC_MSG_PRINTER?"printers":n->source==DSC_MSG_CLOCK?"clock":n->source==DSC_MSG_NOTES?"notes":n->source==DSC_MSG_SLOT?"smart-slot":NULL;
    DeskCard *card=target?desk_find(d,target):NULL;
    return card&&card->builtin&&card->enabled?target:NULL;
}
static int inbox_jump(Desk *d,SettingsUI *u,char *err){
    const char *target=inbox_target(d,inbox_find(d,u->expanded));if(!target)return desk_render(d,err);
    cJSON *ids=desk_card_order(d);int i=0,ok=1;
    for(cJSON *it=ids->child;it;it=it->next,i++)if(!strcmp(it->valuestring,target)){
        desk_ui_close(d);d->focused=1;ok=select_card(d,ids,i,err);if(!ok)d->focused=0;break;
    }
    cJSON_Delete(ids);return ok;
}
static int inbox_match(const DeskNotice *entry,int filter){
    switch(filter){
    case 1:return !entry->seen;case 2:return entry->source==DSC_MSG_PRINTER;
    case 3:return entry->source==DSC_MSG_PC;
    case 4:return entry->source!=DSC_MSG_PRINTER&&entry->source!=DSC_MSG_PC;
    default:return 1;
    }
}
/* Only touch the exact messages shown when the command was requested.
 * Coalesced messages reuse an id, so compare occurrence information too. */
static void inbox_batch(Desk *d,const SettingsUI *u,int remove){
    for(unsigned i=0;i<u->batch_count;i++){
        DeskNotice *n=inbox_find(d,u->batch[i].id);
        if(!n||n->received!=u->batch[i].received||n->repeats!=u->batch[i].repeats)continue;
        if((remove||!n->seen)&&inbox_match(n,u->inbox_filter))desk_inbox_read(d,n->id,remove);
    }
}
static int center_action(Desk *d,SettingsUI *u,const char *id,int prev){
    if(!strcmp(id,"center-tab-0")||!strcmp(id,"center-tab-1")){
        ui_page(d,id[11]=='1'?UI_NOTICES:UI_CONTROL);u->notice_page=u->expanded=0;
        if(u->page==UI_NOTICES)desk_toasts_clear(d);
    }else if(u->page!=UI_NOTICES)return 0;
    else if(!strcmp(id,"back")&&u->expanded){u->expanded=0;d->home.option=0;}
    else if(!strncmp(id,"inbox-filter-",13)){
        u->inbox_filter=clamp(atoi(id+13),0,4);u->notice_anchor=u->expanded=0;d->home.option=0;ui_reset_scroll(d,"inbox");
    }else if(!strcmp(id,"inbox-read")){
        inbox_batch(d,u,0);
    }else if(!strcmp(id,"inbox-clear")){
        if(prev!=4||desk_millis()-u->armed>=4800){u->confirm=4;u->armed=desk_millis();return 1;}
        inbox_batch(d,u,1);
        u->notice_anchor=u->expanded=0;d->home.option=0;ui_reset_scroll(d,"inbox");
    }else if(!strncmp(id,"inbox-view-",11)||!strncmp(id,"inbox-hide-",11)){
        unsigned number=(unsigned)strtoul(id+11,NULL,10);
        if(!number||!inbox_find(d,number))return 1;
        int remove_entry=id[6]=='h';desk_inbox_read(d,number,remove_entry);
        if(remove_entry)u->expanded=0;else u->expanded=number;
        d->home.option=0;
    }else return 0;
    u->notice_page=!!u->expanded;return 1;
}
/* Touch uses the exact track rendered by LVGL, including portrait margins.
 * The two ends are also regular wheel targets. Only pointer-up commits flash. */
static void center_cancel_level(Desk *d,SettingsUI *u){
    if(!u->level)return;
    if(u->level==1){
        d->home.brightness=(int)dj_num(d->settings,"brightness",u->level_start);
        desk_display_poll(d);d->home.brightness=0;
    }
    else if(u->level_start>=0&&d->home.volume!=u->level_start){char ignored[DESK_ERR]={0};set_speaker_volume(d,u->level_start,ignored);}
    u->level=d->home.pressed=d->home.gesture=0;
}
static int center_touch(Desk *d,const char *phase,double x,double y,uint64_t now,char *err){
    SettingsUI *u=d->settings_ui;DeskHome *h=&d->home;
    if(!u||u->page!=UI_CONTROL)return -1;
    int down=!strcmp(phase,"down"),up=!strcmp(phase,"up");
    if(!down&&!u->level)return -1;
    if(u->level&&(down||!strcmp(phase,"cancel"))){
        center_cancel_level(d,u);if(!down)return desk_render(d,err);
    }
    double width=dj_num(d->frame,"width",1024),height=dj_num(d->frame,"height",768),scale=width/1024.;
    x*=width;y*=height;
    const cJSON *nodes=dj_get(d->frame,"nodes");
    for(const cJSON *a=nodes?nodes->child:NULL;a;a=a->next){
        const char *id=dj_str(a,"id","");int volume=!strcmp(id,"center-volume-slider");
        if(!volume&&strcmp(id,"center-light-slider"))continue;
        double left=dj_num(a,"x",0),w=dj_num(a,"width",0),cy=dj_num(a,"y",0)+dj_num(a,"height",0)/2;
        if(w<=0)continue;
        if(down){
            /* 19 units separate each end from the adjacent +/- button. */
            if(x<left-18*scale||x>left+w+18*scale||fabs(y-cy)>40*scale)continue;
            if(volume&&!speaker_start(d,err)){
                snprintf(u->message,sizeof u->message,"音量不可用");return desk_render(d,err);
            }
            u->level=volume?2:1;u->level_start=volume?h->volume:brightness(d);
            if(!volume){h->slider_cap=brightness_cap();h->slider_source=(int)desk_battery_view().source;}
            h->pressed=d->touch_navigation=1;h->gesture=0;h->down_ms=now;u->confirm=0;*u->message=0;
        }else if(u->level!=(volume?2:1))continue;
        if(!volume&&(h->slider_cap!=brightness_cap()||h->slider_source!=(int)desk_battery_view().source)){
            center_cancel_level(d,u);return desk_render(d,err);
        }
        int low=volume?0:5,n=clamp(low+(int)lround((x-left)*(100-low)/w),low,volume?100:brightness_cap());
        int prev=volume?h->volume:brightness(d);
        if(volume&&!speaker_preview(d,1,n,err)){
            center_cancel_level(d,u);snprintf(u->message,sizeof u->message,"音量不可用");return desk_render(d,err);
        }
        if(!volume)h->brightness=n;
        desk_display_input_at(d,now,time(NULL));
        if(!up){
            if(volume||prev==n)return 1;
            return desk_renderer_slider(d,"center-light-slider","center-light-value",(n-low)/(100.-low),n,err);
        }
        int start=u->level_start;h->pressed=h->gesture=h->brightness=u->level=0;
        if((volume?start:brightness(d))==n){
            if(!volume)desk_display_poll(d);
            return desk_render(d,err);
        }
        if(save_field(d,volume?"speakerVolume":"brightness",cJSON_CreateNumber(n),err))return 1;
        if(d->settings_ui==u){u->level=volume?2:1;center_cancel_level(d,u);snprintf(u->message,sizeof u->message,"保存失败");}
        return desk_render(d,err);
    }
    if(u->level){center_cancel_level(d,u);return desk_render(d,err);}
    return -1;
}
static void center_level(SettingsCanvas *v,Box b,int volume,int percent){
    int base=volume?0:5,cy=b.y+b.h*2/3;char buf[16];
    rect(&v->c,b,20,v->panel);
    svg_icon(&v->c,volume?"volume-2":"sun",(Box){b.x+24,b.y+b.h/4-15,30,30},v->fg);
    ui_text(v,NULL,(Box){b.x+66,b.y+b.h/4-24,196,48},volume?"播放音量":"屏幕亮度",22,v->fg);
    snprintf(buf,sizeof buf,"%d%%",percent);
    ui_label(&v->c,volume?"center-volume-value":"center-light-value",(Box){b.x+b.w-150,b.y+b.h/4-28,123,56},buf,29,v->fg,"right");
    for(int i=0;i<2;i++){
        int x=i?b.x+b.w-47:b.x+47;
        rect(&v->c,(Box){x-24,cy-24,48,48},24,v->fill);
        svg_icon(&v->c,i?"plus":"minus",(Box){x-11,cy-11,22,22},v->fg);
        ui_hit(v,volume?(i?"speakerVolume-plus":"speakerVolume-minus"):(i?"brightness-plus":"brightness-minus"),(Box){x-31,cy-33,62,66});
    }
    Box track={b.x+97,cy-5,b.w-194,10};
    cJSON *n=node(&v->c,"progress",volume?"center-volume-slider":"center-light-slider",track,v->fg);
    cJSON_AddNumberToObject(n,"value",(percent-base)/(100.-base));cJSON_AddStringToObject(n,"background",v->fill);
    cJSON_AddNumberToObject(n,"radius",5*v->c.scale);cJSON_AddNumberToObject(n,"knobRadius",13*v->c.scale);
    if(!volume)slider_cap_tail(&v->c,track,brightness_cap(),"center-light-disabled",v->panel);
}
static void center_tile(SettingsCanvas *v,Box b,const char *id,const char *icon,const char *name,const char *sub,int state){
    rect(&v->c,b,18,v->panel);
    int x=b.x+22,cy=b.y+b.h/2;
    rect(&v->c,(Box){x,cy-25,50,50},16,state==1?v->fg:v->fill);
    svg_icon(&v->c,icon,(Box){x+12,cy-13,26,26},state==1?v->bg:v->fg);
    ui_text(v,NULL,(Box){x+66,cy-38,b.w-137,44},name,22,v->fg);
    ui_text(v,NULL,(Box){x+66,cy+6,b.w-130,36},sub,17,v->muted);
    if(state<0)svg_icon(&v->c,"chevron-right",(Box){b.x+b.w-44,cy-11,22,22},v->muted);
    else{
        rect(&v->c,(Box){b.x+b.w-70,cy-14,48,28},14,state?v->fg:v->fill);
        rect(&v->c,(Box){b.x+b.w-(state?46:66),cy-10,20,20},10,state?v->bg:v->fg);
    }
    ui_hit(v,id,b);
}
static void control_scene(Desk *d,SettingsCanvas *v){
    cJSON *cfg=d->settings;const SettingsUI *u=d->settings_ui;
    int tall=v->height>900,hh=tall?198:180,top=84,y=top+hh+14;
    int vol=u->level==2?d->home.volume:(int)dj_num(cfg,"speakerVolume",d->home.volume<0?50:d->home.volume);
    ui_button(v,"power",(Box){464,12,140,48},u->confirm==3?"确认关机":"软关机",u->confirm==3);
    ui_button(v,"network",(Box){620,12,176,48},"无线网络  ›",0);
    ui_button(v,"settings-tab-0",(Box){812,12,184,48},"全部设置  ›",0);
    center_level(v,(Box){28,top,tall?968:477,hh},0,brightness(d));
    if(u->battery.state!=DESK_BATTERY_NONE){
        char label[48];
        if(power_limited(&u->battery))
            snprintf(label,sizeof label,"上限 %d%%  ›",u->battery.brightness_cap);
        else strcpy(label,"电池管理  ›");
        ui_button(v,"battery",(Box){222,top+hh/4-25,134,50},label,0);
    }
    center_level(v,(Box){tall?28:519,tall?y:top,tall?968:477,hh},1,clamp(vol,0,100));
    if(tall)y+=hh+14;
    int h=(v->height-y-108)/3,left=28,right=519;char secs[40];
    int grid=grid_mode(d),automatic=dj_bool(cfg,"carouselEnabled",0),quiet=dj_bool(cfg,"quietNotifications",0);
    snprintf(secs,sizeof secs,"每 %d 秒",(int)dj_num(cfg,"carouselSeconds",20));
    center_tile(v,(Box){left,y,477,h},grid?"layout-0":"layout-1","layers","多卡桌面",grid?"已开启":"单卡模式",grid);
    center_tile(v,(Box){right,y,477,h},"edit-grid","layout-grid","编辑布局",tall?"竖屏 · 半页与整页":"横屏 · 自由排布",-1);
    y+=h+14;
    center_tile(v,(Box){left,y,477,h},"carouselEnabled","repeat","自动轮播",automatic?secs:"手动换页",automatic);
    center_tile(v,(Box){right,y,477,h},"quietNotifications","moon","勿扰模式",quiet?"仅保留通知记录":"允许弹出提醒",quiet);
    y+=h+14;
    center_tile(v,(Box){left,y,477,h},v->dark?"theme-1":"theme-0","sun","深色外观",v->dark?"深色":"浅色",v->dark);
    center_tile(v,(Box){right,y,477,h},"skin-open","settings","主页外观","壁纸、配色与动效",-1);
}
static void inbox_stamp(Desk *d,const DeskNotice *n,char text[40]){
    struct tm t;text[0]=0;
    if(desk_local_time(dj_str(d->settings,"timeZone","UTC"),n->at,&t,NULL))strftime(text,40,"%m/%d  %H:%M",&t);
}
static void inbox_detail(Desk *d,SettingsCanvas *v,DeskNotice *entry){
    char stamp[40],id[44],summary[64];inbox_stamp(d,entry,stamp);
    snprintf(id,sizeof(id),"inbox-hide-%u",entry->id);
    ui_button(v,id,(Box){844,12,152,48},"删除此条",0);
    if(inbox_target(d,entry))ui_button(v,"inbox-open",(Box){656,12,172,48},"打开卡片  ›",1);
    rect(&v->c,(Box){28,84,968,v->height-186},20,v->panel);
    svg_icon(&v->c,inbox_icon(entry),(Box){68,127,38,38},v->ok);
    ui_text(v,"notice-title",(Box){128,115,826,66},entry->title,26,v->fg);
    if(entry->repeats>1)snprintf(summary,sizeof(summary),"%s    ·    收到 %u 次",stamp,entry->repeats);
    else snprintf(summary,sizeof(summary),"%s",stamp);
    ui_text(v,NULL,(Box){128,172,780,40},summary,18,v->muted);
    rect(&v->c,(Box){70,235,884,1},0,v->line);
    label(&v->c,"notice-body",(Box){70,269,884,v->height-398},entry->message,22,v->fg,"left");
}
static void inbox_scene(Desk *d,SettingsUI *u,SettingsCanvas *v){
    int n=0,unread=0;DeskNotice *rows[32];
    for(unsigned i=0;i<d->history_count;i++){
        DeskNotice *entry=inbox_at(d,i);if(!inbox_match(entry,u->inbox_filter))continue;
        rows[n++]=entry;if(!entry->seen)unread++;
    }
    char text[192];u->notices_seen=d->notice_revision;
    DeskNotice *selected=u->expanded?inbox_find(d,u->expanded):NULL;
    if(selected){inbox_detail(d,v,selected);return;}
    u->expanded=u->notice_page=0;
    if(u->confirm!=4){
        u->batch_count=(unsigned)n;
        for(int i=0;i<n;i++){
            u->batch[i].id=rows[i]->id;u->batch[i].received=rows[i]->received;u->batch[i].repeats=rows[i]->repeats;
        }
    }
    snprintf(text,sizeof(text),"%d 条  ·  %d 未读",n,unread);
    for(int i=0;i<5;i++){
        char key[24];snprintf(key,sizeof(key),"inbox-filter-%d",i);
        ui_button(v,key,(Box){28+i*122,v->height-127,112,46},(const char*[]){"全部","未读","打印机","电脑","本机"}[i],u->inbox_filter==i);
    }
    int quiet=dj_bool(d->settings,"quietNotifications",0);
    ui_button(v,"quietNotifications",(Box){812,v->height-127,184,46},quiet?"勿扰已开启":"开启勿扰",quiet);
    ui_text(v,"inbox-count",(Box){328,14,224,40},text,18,unread?v->ok:v->muted);
    if(!n){
        int y=v->height/2-90;
        svg_icon(&v->c,"square-check",(Box){488,y,48,48},v->muted);
        ui_label(&v->c,NULL,(Box){32,y+64,960,48},u->inbox_filter==1?"没有未读通知":"暂无通知",26,v->fg,"center");
        ui_label(&v->c,NULL,(Box){32,y+113,960,40},u->inbox_filter?"切换到全部可查看其他消息":"打印、电脑和便签的消息会显示在这里",18,v->muted,"center");
        ui_reset_scroll(d,"inbox");u->notice_anchor=0;return;
    }
    if(unread)ui_button(v,"inbox-read",(Box){620,12,192,48},u->inbox_filter?"本组已读":"全部已读",0);
    ui_button(v,"inbox-clear",(Box){828,12,168,48},u->confirm==4?"确认清空":u->inbox_filter?"清空本组":"清空",u->confirm==4);
    int pitch=v->height>1000?116:105,height=v->height-222;
    int pos=ui_last_scroll(d,"inbox");
    if(pos>0&&u->notice_anchor){
        for(int i=0;i<n;i++)if(rows[i]->id==u->notice_anchor){pos+=(int)lround(i*pitch*v->c.sy);break;}
    }
    u->notice_anchor=rows[0]->id;
    UiLane window=ui_begin_lane(v,"inbox",84,height,n,pitch,pos);
    for(int i=window.first;i<window.end;i++){
        DeskNotice *entry=rows[i];int y=window.y+(i-window.first)*pitch,h=pitch-8,cy=y+h/2;
        char id[48],stamp[40];inbox_stamp(d,entry,stamp);
        rect(&v->c,(Box){28,y,968,h},14,v->panel);
        if(!entry->seen)rect(&v->c,(Box){44,cy-4,8,8},4,v->ok);
        svg_icon(&v->c,inbox_icon(entry),(Box){70,cy-16,32,32},entry->seen?v->muted:v->ok);
        preview_line(entry->title,48,text);
        ui_text(v,NULL,(Box){124,cy-(*entry->message?39:20),520,40},text,22,entry->seen?v->muted:v->fg);
        if(*entry->message){preview_line(entry->message,74,text);ui_text(v,NULL,(Box){124,cy+1,741,36},text,18,v->muted);}
        ui_label(&v->c,NULL,(Box){758,cy-37,155,36},stamp,17,v->muted,"right");
        if(entry->repeats>1){snprintf(text,sizeof(text),"×%u",entry->repeats);ui_label(&v->c,NULL,(Box){661,cy-37,76,36},text,18,v->ok,"right");}
        snprintf(id,sizeof(id),"inbox-view-%u",entry->id);ui_hit(v,id,(Box){28,y,897,h});
        svg_icon(&v->c,"x",(Box){948,cy-11,22,22},v->muted);
        snprintf(id,sizeof(id),"inbox-hide-%u",entry->id);ui_hit(v,id,(Box){926,y,70,h});
    }
    ui_end_lane(v,window);
}
static void center_scene(Desk *d,SettingsUI *u,SettingsCanvas *v){
    if(u->page==UI_CONTROL)control_scene(d,v);else inbox_scene(d,u,v);
    ui_rail(v,(const char*[]){"控制中心","通知中心"},2,u->page==UI_NOTICES,"center-tab");
}
