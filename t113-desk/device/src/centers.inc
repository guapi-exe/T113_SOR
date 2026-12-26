/* Shared system pages; no extra process, no full-frame overlay. */
static int center_open(Desk *d,int notices,char *error){
    if(d->settings_ui)return 1;
    SettingsUI *u=stage_alloc(d);if(!u){snprintf(error,DESK_ERR,"内存不足");return 0;}
    ui_page(d,notices?UI_NOTICES:UI_CONTROL);return desk_render(d,error);
}
static int center_action(Desk *d,SettingsUI *u,const char *id){
    if(!strcmp(id,"center-tab-0")||!strcmp(id,"center-tab-1")){
        ui_page(d,id[11]=='1'?UI_NOTICES:UI_CONTROL);u->notice_page=0;
    }else if(!strcmp(id,"inbox-read"))d->unread=0;
    else if(!strcmp(id,"inbox-clear")){
        memset(d->history,0,sizeof(d->history));d->history_count=d->history_next=d->unread=0;
        d->notice_count=d->notice_head=0;d->notice_start=0;u->notice_page=0;d->home.option=0;
    }else if(!strcmp(id,"inbox-older"))u->notice_page++;
    else if(!strcmp(id,"inbox-newer"))u->notice_page--;
    else return 0;
    return 1;
}
static void control_scene(Desk *d,SettingsCanvas *v){
    cJSON *cfg=d->settings;
    const SettingsUI *settings=d->settings_ui;
    ui_button(v,"power",(Box){464,12,140,48},settings->confirm==3?"确认关机":"软关机",settings->confirm==3);
    ui_button(v,"network",(Box){620,12,176,48},"无线网络  ›",0);
    ui_button(v,"settings-tab-0",(Box){812,12,184,48},"全部设置  ›",0);
    rect(&v->c,(Box){28,84,968,ui_row_y(v,6)-84},16,v->panel);
    ui_options(v,0,"桌面布局","layout",grid_mode(d),2,(const char*[]){"单卡","多卡"});
    if(grid_mode(d))ui_text(v,NULL,(Box){184,ui_row_y(v,0),460,ui_row_y(v,1)-84},"长按调整大小，拖动换位",17,v->muted);
    ui_step(v,1,"屏幕亮度","brightness",brightness(d),"%");
    ui_step(v,2,"播放音量","speakerVolume",(int)dj_num(cfg,"speakerVolume",d->home.volume<0?50:d->home.volume),"%");
    ui_options(v,3,"屏幕外观","theme",!v->dark,2,(const char*[]){"深色","浅色"});
    ui_switch(v,4,"自动轮播","carouselEnabled",dj_bool(cfg,"carouselEnabled",0));
    ui_switch(v,5,"勿扰模式","quietNotifications",dj_bool(cfg,"quietNotifications",0));
    ui_text(v,NULL,(Box){184,ui_row_y(v,5),620,ui_row_y(v,6)-ui_row_y(v,5)},"通知仅保留在中心，闹钟和定时照常提醒",17,v->muted);
}
static void inbox_scene(Desk *d,SettingsUI *u,SettingsCanvas *v){
    int per=v->height>1000?10:5,n=(int)d->history_count,pages=(n+per-1)/per;
    char text[192];u->notices_seen=d->notice_revision;
    u->notice_page=pages?clamp(u->notice_page,0,pages-1):0;
    snprintf(text,sizeof(text),"%u 条未读",d->unread);
    ui_text(v,"inbox-count",(Box){328,14,224,40},text,18,d->unread?v->ok:v->muted);
    if(n){
        ui_button(v,d->unread?"inbox-read":NULL,(Box){652,12,178,48},"全部已读",0);
        ui_button(v,"inbox-clear",(Box){846,12,150,48},"清空",0);
        int begin=u->notice_page*per,rows=n-begin<per?n-begin:per;
        int pitch=(v->height-238)/per;
        rect(&v->c,(Box){28,84,968,pitch*rows},16,v->panel);
        for(int i=0;i<rows;i++){
            int idx=begin+i,y=84+i*pitch;DeskNotice *entry=&d->history[(d->history_next-1-idx)%32];
            if(i)rect(&v->c,(Box){54,y,916,1},0,v->line);
            if(idx<(int)d->unread)rect(&v->c,(Box){51,y+pitch/2-5,10,10},5,v->ok);
            preview_line(entry->title,60,text);
            ui_text(v,NULL,(Box){82,y+10,690,*entry->message?40:pitch-20},text,22,v->fg);
            if(*entry->message){preview_line(entry->message,76,text);ui_text(v,NULL,(Box){82,y+49,744,40},text,18,v->muted);}
            struct tm tm;char stamp[40]="";
            if(desk_local_time(dj_str(d->settings,"timeZone","UTC"),entry->at,&tm,NULL))strftime(stamp,sizeof(stamp),"%m/%d  %H:%M",&tm);
            ui_label(&v->c,NULL,(Box){820,y,150,pitch},stamp,17,v->muted,"right");
        }
        if(pages>1){
            int y=v->height-136;
            ui_button(v,u->notice_page?"inbox-newer":NULL,(Box){595,y,135,48},"上一页",0);
            snprintf(text,sizeof(text),"%d / %d",u->notice_page+1,pages);
            ui_label(&v->c,NULL,(Box){730,y,129,48},text,18,v->muted,"center");
            ui_button(v,u->notice_page+1<pages?"inbox-older":NULL,(Box){859,y,137,48},"下一页",0);
        }
        ui_text(v,NULL,(Box){34,v->height-136,500,48},"本次开机 · 保留最近 32 条",17,v->muted);
    }else{
        int y=v->height/2-90;
        svg_icon(&v->c,"square-check",(Box){488,y,48,48},v->muted);
        ui_label(&v->c,NULL,(Box){32,y+64,960,48},"暂无通知",26,v->fg,"center");
        ui_label(&v->c,NULL,(Box){32,y+113,960,40},"打印进度提醒、定时和便签消息会显示在这里",18,v->muted,"center");
    }
}
static void center_scene(Desk *d,SettingsUI *u,SettingsCanvas *v){
    if(u->page==UI_CONTROL)control_scene(d,v);else inbox_scene(d,u,v);
    ui_rail(v,(const char*[]){"控制中心","通知中心"},2,u->page==UI_NOTICES,"center-tab");
}
