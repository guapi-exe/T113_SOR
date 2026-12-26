/* Shared hit targets for touch and the rotary selector. Keep time changes
 * local to the editor until both ends can be applied in one settings write. */
static void ui_saver(SettingsCanvas *v,const cJSON *idle,const cJSON *policy){
    int mode=!dj_bool(idle,"enabled",0)?0:dj_bool(policy,"scheduled",0)?2:1;
    int start=(int)dj_num(policy,"startMinute",1380),end=(int)dj_num(policy,"endMinute",420);
    int off=!strcmp(dj_str(policy,"action","clock"),"off");
    ui_options(v,0,"自动屏保","sleep-mode",mode,3,(const char*[]){"关闭","全天","指定时段"});
    ui_row(v,1,"每日时段");
    int y=(ui_row_y(v,1)+ui_row_y(v,2))/2;
    char text[96];
    snprintf(text,sizeof(text),"%02d:%02d  至  %s%02d:%02d    ›",start/60,start%60,end<start?"次日 ":"",end/60,end%60);
    ui_button(v,"sleep-window",(Box){620,y-26,348,52},mode==2?text:"设置时段  ›",0);
    if(mode==2)ui_text(v,NULL,(Box){290,y-20,315,40},"其余时间保持亮屏",18,v->muted);
    ui_step(v,2,"闲置等待","idleSeconds",(int)dj_num(idle,"idleSeconds",300)," 秒");
    ui_options(v,3,"闲置后","sleep-action",off,2,(const char*[]){"低亮时钟","关闭背光"});
    ui_step(v,4,"时钟亮度","idleLevel",(int)dj_num(idle,"brightness",8),"%");
    ui_row(v,5,"时钟显示");
    y=(ui_row_y(v,5)+ui_row_y(v,6))/2-26;
    ui_button(v,"idle-showDate",(Box){505,y,149,52},"日期",dj_bool(idle,"showDate",1));
    ui_button(v,"idle-showSeconds",(Box){662,y,149,52},"秒数",dj_bool(idle,"showSeconds",0));
    ui_button(v,"idle-positionDrift",(Box){819,y,149,52},"位置微移",dj_bool(idle,"positionDrift",1));
}
static void ui_sleep_time(SettingsCanvas *v,int y,const char *name,const char *id,int minute){
    char key[48],value[16];
    ui_text(v,NULL,(Box){56,y-26,254,52},name,22,v->fg);
    for(int i=0;i<2;i++){
        int x=420+290*i;
        snprintf(key,sizeof(key),"%s-%s-minus",id,i?"m":"h");
        ui_button(v,key,(Box){x,y-29,68,58},"−",0);
        snprintf(value,sizeof(value),"%02d %s",i?minute%60:minute/60,i?"分":"时");
        ui_label(&v->c,NULL,(Box){x+68,y-29,122,58},value,24,v->fg,"center");
        snprintf(key,sizeof(key),"%s-%s-plus",id,i?"m":"h");
        ui_button(v,key,(Box){x+190,y-29,68,58},"+",0);
    }
}
static void ui_sleep_window(Desk *d,SettingsUI *u,SettingsCanvas *v){
    int start=u->sleep_start,end=u->sleep_end;
    int y=ui_row_y(v,2),h=ui_row_y(v,4)-y;
    int wait=(int)dj_num(dj_get(d->settings,"idleClock"),"idleSeconds",300);
    char text[128];
    ui_button(v,"sleep-apply",(Box){800,12,196,48},"应用时段",start!=end);
    rect(&v->c,(Box){28,84,968,y-100},16,v->panel);
    snprintf(text,sizeof(text),"%02d:%02d    至    %s%02d:%02d",start/60,start%60,end<start?"次日 ":"",end/60,end%60);
    ui_text(v,"sleep-range",(Box){56,84+(y-100)/2-65,902,80},text,40,v->fg);
    ui_text(v,NULL,(Box){56,84+(y-100)/2+10,902,50},"到点开始计算闲置时间，结束时自动唤醒。其余时间保持亮屏。",19,v->muted);
    rect(&v->c,(Box){28,y,968,h},16,v->panel);
    ui_sleep_time(v,y+h/4,"开始计时","start",start);
    rect(&v->c,(Box){56,y+h/2,912,1},0,v->line);
    ui_sleep_time(v,y+3*h/4,end<start?"次日唤醒":"自动唤醒","end",end);
    y=(ui_row_y(v,4)+ui_row_y(v,5))/2;
    ui_text(v,NULL,(Box){56,y-27,310,54},"常用时段",20,v->muted);
    for(int i=0;i<3;i++){
        const char *key=(const char*[]){"night-0","night-1","night-2"}[i];
        ui_button(v,key,(Box){350+209*i,y-27,200,54},(const char*[]){"22:00 – 06:00","23:00 – 07:00","00:00 – 08:00"}[i],start==(22+i)%24*60&&end==(6+i)*60);
    }
    const DeskZone *zone=desk_zone_find(dj_str(d->settings,"timeZone","UTC"));
    snprintf(text,sizeof(text),"设备时区：%s   ·   闲置等待 %d 秒",zone?zone->city:"UTC",wait);
    if(start==end)strcpy(text,"开始和唤醒时间不能相同");
    else if(wait>=((end-start+1440)%1440)*60)strcpy(text,"闲置等待过长，请先缩短等待时间或延长时段");
    ui_text(v,"sleep-hint",(Box){56,ui_row_y(v,5),914,60},text,19,v->muted);
}
static int ui_sleep_action(Desk *d,SettingsUI *u,const char *id,char *err){
    if(!strcmp(id,"back"))ui_page(d,UI_SAVER);
    else if(!strcmp(id,"sleep-apply")){
        if(u->sleep_start==u->sleep_end)return desk_render(d,err);
        cJSON *next=dj_clone(d->settings),*policy=dj_get(next,"idlePolicy");
        dj_set(dj_get(next,"idleClock"),"enabled",cJSON_CreateTrue());
        dj_set(policy,"scheduled",cJSON_CreateTrue());
        dj_set(policy,"startMinute",cJSON_CreateNumber(u->sleep_start));
        dj_set(policy,"endMinute",cJSON_CreateNumber(u->sleep_end));
        ui_page(d,UI_SAVER);
        int saved=desk_save_settings(d,next,err);cJSON_Delete(next);
        if(saved)return 1;
        ui_page(d,UI_SLEEP_WINDOW);snprintf(u->message,sizeof(u->message),"未能保存，请重试");
    }else if(!strncmp(id,"night-",6)){
        int n=clamp(atoi(id+6),0,2);u->sleep_start=(22+n)%24*60;u->sleep_end=(6+n)*60;
    }else if(!strncmp(id,"start-",6)||!strncmp(id,"end-",4)){
        int *n=*id=='s'?&u->sleep_start:&u->sleep_end;
        int step=strstr(id,"-minus")?-1:1;
        if(strstr(id,"-h-"))*n=(*n+1440+60*step)%1440;
        else *n=*n/60*60+(*n%60+60+step)%60;
    }
    return desk_render(d,err);
}
