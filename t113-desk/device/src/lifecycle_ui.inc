#include "diagnostics.inc"
static void ui_page(Desk *d,int page);
static const char *stage_title(int page){
    switch(page){
        case UI_BATTERY:return "电池管理";
        case UI_TOUCH_TEST:return "多点触控";
        case UI_SLEEP_WINDOW:return "屏保时段";
        case UI_ZONES:return "选择时区";
        case UI_WIFI:return "无线网络"; case UI_JOIN:return "添加网络";
        case UI_GRID:return "桌面布局";case UI_CONTROL:return "控制中心";case UI_NOTICES:return "通知中心";
        case UI_WELCOME:return "欢迎使用 DSC";case UI_GUIDE:return "基础设置";
        case UI_PAIR:return "连接电脑";case UI_CHECK:return "硬件自检";
        case UI_RECOVERY:return "启动恢复";case UI_ERASE:case UI_CONFIRM:return "恢复出厂设置";
        default:return "设置";
    }
}
static void stage_check(Desk *d,SettingsUI *u,SettingsCanvas *v){
    if(!u->report)u->report=desk_diagnostics(d);
    const cJSON *list=dj_get(u->report,"checks");int count=cJSON_GetArraySize(list);
    int pages=(count+5)/6;char title[40];
    snprintf(title,sizeof(title),"%d / %d",u->sheet+1,pages);
    ui_label(&v->c,NULL,(Box){530,12,88,48},title,18,v->muted,"center");
    ui_button(v,"check-colors",(Box){632,12,170,48},"屏幕测试",0);
    ui_button(v,"check-refresh",(Box){816,12,180,48},"重新检测",0);
    rect(&v->c,(Box){28,84,968,ui_row_y(v,6)-84},16,v->panel);
    for(int i=0;i<6;i++){
        const cJSON *item=cJSON_GetArrayItem(list,u->sheet*6+i);if(!item)break;
        int y=ui_row_y(v,i),h=ui_row_y(v,i+1)-y;
        const char *status=dj_str(item,"status","manual");int ok=!strcmp(status,"ok"),fail=!strcmp(status,"failed"),warn=!strcmp(status,"warning");
        ui_row(v,i,dj_str(item,"name",""));
        ui_text(v,NULL,(Box){294,y,502,h},dj_str(item,"detail",""),19,v->muted);
        ui_label(&v->c,NULL,(Box){803,y,163,h},ok?"正常":fail?"异常":warn?"需关注":"待确认",20,
            ok?v->ok:fail?(v->dark?"#F6998D":"#AA3126"):warn?(v->dark?"#ECC183":"#8F550F"):v->muted,"right");
    }
    int y=v->height-68;
    if(stage_enabled("DSC_SUPERVISED"))ui_button(v,"reset-review",(Box){28,y,212,54},"恢复出厂设置",0);
    if(!u->wizard&&!u->safe)ui_button(v,"guide-again",(Box){252,y,174,54},"开机引导",0);
    ui_button(v,"check-touch",(Box){442,y,180,54},"多点触控",0);
    if(u->sheet)ui_button(v,"check-previous",(Box){670,y,156,54},"上一页",0);
    if(u->sheet+1<pages)ui_button(v,"check-next",(Box){840,y,156,54},"下一页",1);
    else ui_button(v,"check-done",(Box){840,y,156,54},"完成",1);
}
/* The title rail and content use the same 28-unit margin as Settings.
 * Only informational pages split; the editable pages keep full-width rows. */
static void stage_brand(SettingsCanvas *v,const char *section){
    svg_icon(&v->c,"monitor",(Box){34,24,31,31},v->fg);
    ui_text(v,"stage-brand",(Box){78,14,132,52},"DSC",28,v->fg);
    ui_label(&v->c,"settings-title",(Box){684,14,306,52},section,20,v->muted,"right");
    rect(&v->c,(Box){28,81,968,1},0,v->line);
}
static void stage_progress(SettingsCanvas *v,int step){
    char s[20];snprintf(s,sizeof(s),"%d / 3",step);
    ui_label(&v->c,"guide-progress",(Box){734,12,84,48},s,19,v->muted,"right");
    for(int i=0;i<3;i++)rect(&v->c,(Box){844+52*i,33,46,6},3,i<step?v->fg:v->fill);
}
static void stage_footer(SettingsCanvas *v){
    rect(&v->c,(Box){28,v->height-102,968,1},0,v->line);
}
static void stage_actions(SettingsCanvas *v,int y,const char *key,const char *caption,int destructive){
    Box b={776,y,220,56};
    if(!destructive){ui_button(v,key,b,caption,1);return;}
    rect(&v->c,b,11,v->dark?"#F0A4A0":"#A23C37");
    ui_label(&v->c,key,b,caption,20,v->dark?"#271718":"#FFFFFF","center");ui_hit(v,key,b);
}
typedef struct {const char *icon,*title,*subtitle;} StageRow;
static void stage_list(SettingsCanvas *v,Box b,const StageRow *rows,int count){
    rect(&v->c,b,20,v->panel);
    for(int i=0;i<count;i++){
        int top=b.y+i*b.h/count,mid=(top+b.y+(i+1)*b.h/count)/2;
        if(i)rect(&v->c,(Box){b.x+30,top,b.w-60,1},0,v->line);
        svg_icon(&v->c,rows[i].icon,(Box){b.x+31,mid-17,34,34},v->fg);
        ui_text(v,NULL,(Box){b.x+90,mid-37,b.w-110,37},rows[i].title,23,v->fg);
        ui_text(v,NULL,(Box){b.x+90,mid+5,b.w-110,32},rows[i].subtitle,18,v->muted);
    }
}
/* Raw touch diagnostic: only a solitary contact starting in the back
 * button goes through the normal tap recognizer. Show all others in place. */
int desk_ui_touch_frame(Desk *d,const DeskTouchPoint *points,int count,int capacity){
    SettingsUI *u=d->settings_ui;
    if(!u||u->page!=UI_TOUCH_TEST)return 0;
    int rotation=desk_rotation(d),previous=u->touch_count;
    int limit=(int)(sizeof u->touches/sizeof u->touches[0]);
    if(count>limit)count=limit;
    for(int i=0;i<count;i++){
        DeskTouchPoint pt=points[i];desk_rotation_inverse(rotation,&pt.x,&pt.y);
        if(count==1&&!previous&&pt.x*1024>=18&&pt.x*1024<114){
            double y=pt.y*(rotation%180?1365:768)-(rotation%180?20:0);
            if(y>=12&&y<56)return 0;
        }
        u->touches[i]=pt;
    }
    if(!count&&!previous)return 0;
    if(capacity)u->touch_capacity=capacity;
    u->touch_count=count;if(count>u->touch_peak)u->touch_peak=count;
    u->touch_dirty=1;d->orientation_contact=count>0;
    d->home.pressed=d->home.gesture=0;d->display.last_activity=desk_millis();
    return 1;
}
static void stage_touch_test(Desk *d,SettingsUI *u,SettingsCanvas *v){
    char stats[96];
    int capacity=desk_touch_capacity(d),hz=desk_touch_rate(d);
    if(capacity)u->touch_capacity=capacity;
    if(hz&&u->touch_count==1)snprintf(stats,sizeof stats,"%d Hz     当前 %d 指     最高 %d 指",hz,u->touch_count,u->touch_peak);
    else snprintf(stats,sizeof stats,"当前 %d 指     最高 %d 指",u->touch_count,u->touch_peak);
    ui_label(&v->c,"touch-stats",(Box){494,12,498,48},stats,21,v->fg,"right");
    rect(&v->c,(Box){28,84,968,v->height-112},20,v->panel);
    if(!u->touch_count){
        int mid=v->height/2;
        ui_label(&v->c,NULL,(Box){60,mid-20,904,50},u->touch_peak?"已松开":"用多根手指同时触碰屏幕",27,v->fg,"center");
        if(u->touch_capacity)snprintf(stats,sizeof stats,"控制器上报上限  %d 点",u->touch_capacity);
        ui_label(&v->c,NULL,(Box){60,mid+42,904,42},u->touch_capacity?stats:"移动手指，检查每个触点是否独立跟随",19,v->muted,"center");
    }
    for(int i=0;i<u->touch_count&&i<10;i++){
        const DeskTouchPoint *pt=&u->touches[i];int x=(int)lround(1024*pt->x);
        int y=(int)lround(pt->y*d->height/v->c.scale)-v->c.offset;
        x=clamp(x,32,992);y=clamp(y,32,v->height-32);
        const char *ink=(pt->id&1)?v->ok:v->dark?"#91BCFA":"#34629C";
        rect(&v->c,(Box){x-31,y-31,62,62},31,ink);
        rect(&v->c,(Box){x-26,y-26,52,52},26,v->panel);
        snprintf(stats,sizeof stats,"%d",pt->id%1000);
        ui_label(&v->c,NULL,(Box){x-25,y-24,50,48},stats,20,ink,"center");
    }
    u->touch_dirty=0;u->touch_draw_at=desk_millis()+16;
}
static void stage_scene(Desk *d,SettingsUI *u,SettingsCanvas *v){
    if(u->page==UI_TOUCH_TEST){stage_touch_test(d,u,v);return;}
    int y=v->height-78;
    if(u->page==UI_CHECK){stage_check(d,u,v);return;}
    stage_footer(v);
    if(u->page==UI_GUIDE){
        cJSON *cfg=d->settings;
        v->guide_rows=1;
        rect(&v->c,(Box){28,84,968,ui_row_y(v,5)-84},16,v->panel);
        ui_zone_row(v,0,cfg);
        ui_options(v,1,"时间格式","format",!strcmp(dj_str(dj_get(cfg,"idleClock"),"hourFormat","24h"),"12h"),2,(const char*[]){"24 小时","12 小时"});
        ui_options(v,2,"屏幕外观","theme",!strcmp(dj_str(cfg,"theme","dark"),"light"),2,(const char*[]){"深色","浅色"});
        ui_options(v,3,"旋转方式","rotation",d->orientation.enabled?(d->orientation.landscape_only?1:2):0,3,(const char*[]){"锁定","上下翻转","四向自动"});
        ui_step(v,4,"屏幕亮度","brightness",brightness(d),"%");
        ui_button(v,"guide-offline",(Box){580,y,180,56},"跳过联网",0);
        ui_button(v,"network",(Box){776,y,220,56},"连接无线网络",1);return;
    }
    int tall=v->height>1000, welcome=u->page==UI_WELCOME, pair=u->page==UI_PAIR;
    int recovery=u->page==UI_RECOVERY, confirm=u->page==UI_CONFIRM;
    const char *headline,*line,*hint,*key,*action;
    const StageRow *rows;
    int count=3;
    static const StageRow setup[]={
        {"sun","基础设置","时区、外观、旋转和亮度"},
        {"wifi","无线网络","连接 Wi-Fi，自动校准时间"},
        {"monitor","连接电脑","同步卡片，或用作电脑副屏"}
    };
    static const StageRow connect[]={
        {"wifi","连接同一网络","让电脑和屏幕连上同一个局域网"},
        {"monitor","打开 DSC","在电脑上选择「连接设备」"},
        {"square-check","输入配对码","在电脑上输入屏幕弹出的六位数字"}
    };
    static const StageRow connected[]={
        {"copy","同步卡片","在电脑上选择要显示的卡片"},
        {"monitor","使用副屏","选择有线或无线连接"}
    };
    static const StageRow recover[]={
        {"activity","硬件自检","检查屏幕、触控和存储状态"},
        {"timer-reset","重新启动","再次加载原有设置和卡片"},
        {"monitor","临时桌面","使用内置卡片，设置与原桌面独立"}
    };
    static const StageRow clear[]={
        {"wifi","连接与账号","清除无线网络、电脑配对和打印机登录"},
        {"file-text","个人内容","清除便签、闹钟、设置和自定义卡片"},
        {"monitor","保留项目","保留设备标识和固件，不影响电脑与存储卡"}
    };
    if(welcome){
        headline="设置你的桌面屏";line="先选时区和外观，再连接网络。";hint="也可以进入桌面，稍后在设置中调整。";
        rows=setup;key="guide-start";action="开始设置";
    }else if(pair){
        int paired=desk_has_clients();
        headline=paired?"已连接电脑":"配对这台屏幕";
        line=paired?"现在可以从电脑管理桌面屏。":"配对后，电脑可以管理卡片和副屏。";
        hint=paired?"设备设置和卡片可以随时同步。":"也可以跳过配对，直接进入桌面。";
        rows=paired?connected:connect;count=paired?2:3;
        key="guide-finish";action=paired?"完成设置":"进入桌面";
    }else if(recovery){
        headline="启动未完成";line="已进入恢复模式，原有数据已保留。";
        hint="可以先检查硬件，再尝试重新启动。";key="retry-normal";action="重新启动";rows=recover;
    }else{
        headline=confirm?"确认清除数据？":"清除本机数据";
        line=confirm?"此操作不可撤销。":"清除后将重启并返回首次设置。";
        hint=confirm?"请在本机确认，超时将自动取消。":"请先保存需要保留的内容。";
        key=confirm?"reset-confirm":"reset-arm";action=confirm?"清除并重启":"继续";rows=clear;
    }
    const int x=tall?54:42;
    const int top=tall?146:160;
    const int width=tall?900:404;
    ui_text(v,"stage-heading",(Box){x,top,width,82},headline,tall?52:44,v->fg);
    ui_text(v,"stage-info",(Box){x+2,top+105,width,42},line,tall?25:21,v->fg);
    ui_text(v,"stage-note",(Box){x+2,top+153,width,42},hint,tall?23:19,v->muted);
    Box list=tall?(Box){38,424,948,v->height-650}:(Box){458,127,538,v->height-300};
    stage_list(v,list,rows,count);
    if(welcome||recovery){
        int foot=tall?v->height-188:list.y+list.h-80;
        ui_text(v,NULL,(Box){x+2,foot,58,32},"触摸",18,v->fg);
        ui_text(v,"stage-help",(Box){x+73,foot,330,32},"轻点屏幕选择",18,v->muted);
        ui_text(v,NULL,(Box){x+2,foot+44,58,32},"滚轮",18,v->fg);
        ui_text(v,"stage-help-press",(Box){x+73,foot+44,362,32},"转动选择，短按确认，长按返回",18,v->muted);
    }
    /* Start is the first wheel target. A destructive step always starts on Back. */
    if(!welcome&&!pair&&!recovery)ui_button(v,"reset-cancel",(Box){28,y,176,56},"取消",0);
    stage_actions(v,y,key,action,confirm);
    if(welcome||recovery){
        ui_button(v,"hw-check",(Box){580,y,180,56},"硬件自检",0);
        ui_button(v,welcome?"guide-skip":"safe-home",(Box){28,y,176,56},welcome?"直接使用":"临时桌面",0);
    }else if(pair&&!desk_has_clients())ui_button(v,"network",(Box){28,y,194,56},"无线网络",0);
}

static SettingsUI *stage_alloc(Desk *d){
    SettingsUI *u=calloc(1,sizeof(*u));if(!u)return NULL;
    d->settings_ui=u;d->focused=1;d->home.dock=d->home.panel=d->home.brightness=0;
    u->network_from=u->wifi.temporary=u->wifi.current_id=-1;u->safe=stage_enabled("DSC_SAFE_MODE");return u;
}
int desk_ui_begin(Desk *d){
    int safe=stage_enabled("DSC_SAFE_MODE");
    if(!safe){
        if(!stage_enabled("DSC_FIRST_RUN"))return 0;
        if(!d->headless)wifi_prefer(NULL);
        char path[DESK_PATH];snprintf(path,sizeof(path),"%s/setup.json",d->state_dir);
        char *buf=desk_read(path,256);cJSON *v=buf?dj_parse(buf):NULL;free(buf);
        int completed=dj_num(v,"schema",0)==1&&dj_bool(v,"complete",0);cJSON_Delete(v);
        if(completed)return 0;
    }
    SettingsUI *u=stage_alloc(d);if(!u)return 0;u->wizard=!safe;
    ui_page(d,safe?UI_RECOVERY:UI_WELCOME);return 1;
}
static int stage_queue(Desk *d,SettingsUI *u,const char *operation){
    const char *marker=getenv("DSC_MAINTENANCE_FILE");char err[DESK_ERR];
    if(!d->physical_input||!stage_enabled("DSC_SUPERVISED")||!marker||!*marker||d->headless){
        snprintf(u->message,sizeof(u->message),"请在实体屏上操作");return 0;
    }
    if(!desk_write_atomic(marker,operation,err)){
        snprintf(u->message,sizeof(u->message),"写入失败，请检查存储");return 0;
    }
    d->maintenance_requested=1;return 1;
}
static int stage_action(Desk *d,SettingsUI *u,const char *id){
    int back=!strcmp(id,"back");
    if(!strcmp(id,"hw-check")){
        u->check_from=u->page;u->sheet=0;cJSON_Delete(u->report);u->report=NULL;ui_page(d,UI_CHECK);
    }else if(u->page==UI_CHECK){
        if(back||!strcmp(id,"check-done"))ui_page(d,u->safe?UI_RECOVERY:u->check_from);
        else if(!strcmp(id,"check-touch")){
            u->touch_count=u->touch_peak=u->touch_capacity=u->touch_dirty=0;
            ui_page(d,UI_TOUCH_TEST);
        }
        else if(!strcmp(id,"check-colors")){u->color=0;ui_page(d,UI_COLORS);}
        else if(!strcmp(id,"check-refresh")){cJSON_Delete(u->report);u->report=NULL;}
        else if(!strcmp(id,"check-next")){u->sheet=1;d->home.option=0;}
        else if(!strcmp(id,"check-previous")){u->sheet=0;d->home.option=0;}
        else if(!strcmp(id,"guide-again")){u->wizard=1;ui_page(d,UI_WELCOME);}
        else if(!strcmp(id,"reset-review"))ui_page(d,UI_ERASE);
    }else if(u->page==UI_TOUCH_TEST){
        if(back)ui_page(d,UI_CHECK);
    }else if(u->page==UI_COLORS){
        if(back||++u->color>=5)ui_page(d,UI_CHECK);
    }else if(u->page==UI_ERASE||u->page==UI_CONFIRM){
        if(back||!strcmp(id,"reset-cancel"))ui_page(d,UI_CHECK);
        else if(!d->physical_input||d->headless){snprintf(u->message,sizeof(u->message),"请在实体屏上操作");}
        else if(u->page==UI_ERASE&&!strcmp(id,"reset-arm")){
            ui_page(d,UI_CONFIRM);u->armed=desk_millis();
        }else if(u->page==UI_CONFIRM&&!strcmp(id,"reset-confirm")){
            uint64_t age=desk_millis()-u->armed;
            if(age>=900&&age<20000)stage_queue(d,u,"reset");
            else if(age>=20000)ui_page(d,UI_CHECK);
            else snprintf(u->message,sizeof(u->message),"稍等一秒再确认");
        }
    }else if(u->page==UI_RECOVERY){
        if(!strcmp(id,"retry-normal"))stage_queue(d,u,"retry");
        else if(back||!strcmp(id,"safe-home"))desk_ui_close(d);
    }else if(u->page==UI_WELCOME&&back){
        snprintf(u->message,sizeof(u->message),"可选择直接使用");
    }else if(!strcmp(id,"guide-start"))ui_page(d,UI_GUIDE);
    else if(!strcmp(id,"guide-skip")||!strcmp(id,"guide-finish")){
        char path[DESK_PATH],why[DESK_ERR];snprintf(path,sizeof(path),"%s/setup.json",d->state_dir);
        if(desk_write_atomic(path,"{\"schema\":1,\"complete\":true}",why))desk_ui_close(d);
        else snprintf(u->message,sizeof(u->message),"保存失败，请检查存储");
    }else if(!strcmp(id,"guide-offline")||!strcmp(id,"guide-next")){
        if(u->page==UI_WIFI){if(u->wifi.joining)wifi_restore(&u->wifi);wifi_detach(&u->wifi);}
        ui_page(d,UI_PAIR);u->paired=desk_has_clients();
    }else if(back&&u->page==UI_PAIR)ui_page(d,UI_GUIDE);
    else if(back&&u->page==UI_GUIDE)ui_page(d,UI_WELCOME);
    else return 0;
    return 1;
}
