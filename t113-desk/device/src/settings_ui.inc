/* Full-screen settings and Wi-Fi share the home renderer and action map. */
#include "wifi_control.inc"
#include "key_grid.h"
enum { UI_DISPLAY,UI_DESKTOP,UI_SAVER,UI_STREAM,UI_WIFI,UI_JOIN,UI_WELCOME,UI_GUIDE,UI_PAIR,UI_CHECK,UI_COLORS,UI_RECOVERY,UI_ERASE,UI_CONFIRM,UI_CONTROL,UI_NOTICES,UI_ZONES,UI_SLEEP_WINDOW,UI_TOUCH_TEST,UI_DIRECT,UI_BATTERY,UI_SKIN,UI_GRID };
typedef struct {
    int page,direct_from,network_page,network_from,editing,manual,shift,symbol,confirm;
    int lan_online;
    int wizard,safe,check_from,sheet,color,paired;
    unsigned notices_seen,notice_anchor,expanded;
    /* Preserve the rendered filter set across refreshes while Clear is armed. */
    struct { unsigned id,repeats; uint64_t received; } batch[32];
    unsigned batch_count;
    int direct_stage,direct_hint;
    uint64_t reveal_until;
    int level,level_start,skin_from,inbox_filter;
    int notice_page,zone_from,region,zone_focus;
    int sleep_start,sleep_end;
    int battery_from,battery_focus;
    uint64_t battery_next;
    DeskBatteryView battery;
    DeskTouchPoint touches[10];
    int touch_count,touch_peak,touch_capacity,touch_dirty;
    uint64_t touch_draw_at;
    int64_t zone_minute;
    uint64_t armed;
    struct GridDraft *grid;
    cJSON *report;
    char message[100];
    Wifi wifi;
} SettingsUI;
typedef struct {
    Canvas c;int height,guide_rows;cJSON *scene;
    const char *fg,*muted,*panel,*fill,*line,*bg,*ok;
    int dark;
} SettingsCanvas;
static cJSON *ui_hit(SettingsCanvas *v,const char *id,Box b){
    cJSON *a=cJSON_CreateObject();cJSON_AddStringToObject(a,"id",id);
    cJSON_AddNumberToObject(a,"x",b.x*v->c.sx);cJSON_AddNumberToObject(a,"y",(b.y+v->c.offset)*v->c.sy);
    cJSON_AddNumberToObject(a,"width",b.w*v->c.sx);cJSON_AddNumberToObject(a,"height",b.h*v->c.sy);
    cJSON_AddItemToArray(v->c.actions,a);return a;
}
static void ui_label(Canvas *c,const char *id,Box b,const char *s,int size,const char *color,const char *align){
    /* LVGL text originates at the top; keep the full row as the hit area. */
    int h=(int)lround(size*1.42);
    if(h<b.h){b.y+=(b.h-h)/2;b.h=h;}
    label(c,id,b,s,size,color,align);
}
static void ui_button(SettingsCanvas *v,const char *id,Box b,const char *s,int active){
    rect(&v->c,b,11,active?v->fg:v->fill);
    ui_label(&v->c,id,b,s,20,active?v->bg:v->fg,"center");
    if(id)ui_hit(v,id,b);
}
static void ui_text(SettingsCanvas *v,const char *id,Box b,const char *s,int size,const char *color){
    ui_label(&v->c,id,b,s,size,color,"left");
}
static int ui_row_y(SettingsCanvas *v,int i){
    return v->guide_rows?84+i*(v->height-212)/5:84+i*(v->height-164)/6;
}
static void ui_row(SettingsCanvas *v,int row,const char *name){
    int y=ui_row_y(v,row),h=ui_row_y(v,row+1)-y;
    ui_text(v,NULL,(Box){56,y,305,h},name,22,v->fg);
    if(row)rect(&v->c,(Box){56,y,912,1},0,v->line);
}
static void ui_options(SettingsCanvas *v,int row,const char *name,const char *id,int selected,int n,const char **choices){
    ui_row(v,row,name);
    int y=(ui_row_y(v,row)+ui_row_y(v,row+1))/2-26,w=n>3?128:157;
    for(int i=0;i<n;i++){
        char key[48];snprintf(key,sizeof(key),"%s-%d",id,i);
        ui_button(v,key,(Box){976-(n-i)*w,y,w-8,52},choices[i],i==selected);
    }
}
static void ui_switch(SettingsCanvas *v,int row,const char *name,const char *id,int on){
    ui_row(v,row,name);int y=(ui_row_y(v,row)+ui_row_y(v,row+1))/2;
    rect(&v->c,(Box){888,y-22,80,44},22,on?v->fg:v->fill);
    rect(&v->c,(Box){on?929:893,y-17,34,34},17,on?v->bg:v->muted);
    ui_hit(v,id,(Box){52,y-32,920,64});
}
static void ui_step(SettingsCanvas *v,int row,const char *name,const char *id,int n,const char *unit){
    ui_row(v,row,name);int y=(ui_row_y(v,row)+ui_row_y(v,row+1))/2-26;
    char text[64],key[48];snprintf(text,sizeof(text),"%d%s",n,unit);
    snprintf(key,sizeof(key),"%s-minus",id);ui_button(v,key,(Box){644,y,64,52},"−",0);
    ui_label(&v->c,NULL,(Box){710,y,192,52},text,22,v->fg,"center");
    snprintf(key,sizeof(key),"%s-plus",id);ui_button(v,key,(Box){904,y,64,52},"+",0);
}
static int ui_choice(const char *val,const char *a,const char *b){return !strcmp(val,a)?0:!strcmp(val,b)?1:2;}
static void ui_rail(SettingsCanvas *v,const char **tabs,int count,int selected,const char *prefix){
    int y=v->height-54; /* Keep a 10-unit margin below the rail. */
    node(&v->c,"rect","tabs-rule",(Box){28,y-10,968,1},v->dark?"#38383F":"#D4D5D8");
    cJSON *edge=node(&v->c,"rect","usage-section-rail-edge",(Box){28,y,968,44},v->dark?"#2C2C2F":"#D3D3D7");
    cJSON_AddNumberToObject(edge,"radius",13*v->c.scale);
    cJSON *rail=node(&v->c,"rect","usage-section-rail",(Box){29,y+1,966,42},v->dark?"#141416":"#E8E8EB");
    cJSON_AddNumberToObject(rail,"radius",12*v->c.scale);
    int left=28+(int)lround(selected*(973.0/count)),right=28+(int)lround((selected+1)*(973.0/count))-5;
    cJSON *m=node(&v->c,"rect","dock-selection",(Box){left+4,y+4,right-left-8,36},v->dark?"#323235":"#D1D1D6");
    cJSON_AddNumberToObject(m,"radius",10*v->c.scale);cJSON_AddStringToObject(m,"motion","selection");
    for(int i=0;i<count;i++){
        int x=28+(int)lround(i*(973.0/count)),r=28+(int)lround((i+1)*(973.0/count))-5;
        char id[40];snprintf(id,sizeof(id),"%s-%d-label",prefix,i);
        label(&v->c,id,(Box){x+2,y+11,r-x-4,25},tabs[i],16,i==selected?v->fg:v->muted,"center");
        snprintf(id,sizeof(id),"%s-%d",prefix,i);
        cJSON_AddBoolToObject(ui_hit(v,id,(Box){x,y,r-x,44}),"tabSelected",i==selected);
    }
}
static void ui_page(Desk *d,int page);
#include "direct_ui.inc"
#include "ui_lane.inc"
#include "zone_ui.inc"
#include "sleep_ui.inc"
#include "power_ui.inc"
#include "skin_ui.inc"
static void ui_settings(Desk *d,SettingsUI *u,SettingsCanvas *v){
    cJSON *cfg=d->settings,*idle=dj_get(cfg,"idleClock"),*mirror=dj_get(cfg,"secondaryDisplay");
    const char *tabs[]={"显示","桌面","屏保","副屏"};
    ui_button(v,"power",(Box){468,12,140,48},u->confirm==3?"确认关机":"软关机",u->confirm==3);
    ui_button(v,"hw-check",(Box){624,12,178,48},"硬件自检  ›",0);
    ui_button(v,"network",(Box){816,12,180,48},"无线网络  ›",0);
    rect(&v->c,(Box){28,84,968,ui_row_y(v,6)-84},16,v->panel);
    if(u->page==UI_DISPLAY){
        ui_power_setting(u,v,0,(int)dj_num(cfg,"brightness",50));
        ui_button(v,"skin-open",(Box){418,(ui_row_y(v,1)+ui_row_y(v,2))/2-26,228,52},"主页个性化  ›",0);
        ui_options(v,1,"主题","theme",!strcmp(dj_str(cfg,"theme","dark"),"light"),2,(const char*[]){"深色","浅色"});
        ui_options(v,2,"旋转方式","rotation",d->orientation.enabled?(d->orientation.landscape_only?1:2):0,3,(const char*[]){"锁定","上下翻转","四向自动"});
        ui_options(v,3,"固定方向","angle",d->orientation.enabled?-1:desk_rotation(d)/90,4,(const char*[]){"0°","90°","180°","270°"});
        ui_row(v,4,"重力校准");int y=(ui_row_y(v,4)+ui_row_y(v,5))/2-26;
        ui_button(v,"calibrate",(Box){550,y,206,52},u->confirm==1?"确认设为正向":"设为正横屏",u->confirm==1);
        ui_button(v,"reverse",(Box){764,y,204,52},u->confirm==2?"确认对调":"对调左右竖屏",u->confirm==2);
        int f=(int)dj_num(cfg,"fpsLimit",60);
        ui_options(v,5,"界面帧率上限","fps",f==30?0:f==45?1:f==60?2:-1,3,(const char*[]){"30 FPS","45 FPS","60 FPS"});
    }else if(u->page==UI_DESKTOP){
        ui_switch(v,0,"自动轮播","carouselEnabled",dj_bool(cfg,"carouselEnabled",0));
        ui_step(v,1,"切换间隔","carouselSeconds",(int)dj_num(cfg,"carouselSeconds",20)," 秒");
        ui_switch(v,2,"反转滚轮方向","encoderReversed",dj_bool(cfg,"encoderReversed",0));
        ui_step(v,3,"扬声器音量","speakerVolume",(int)dj_num(cfg,"speakerVolume",d->home.volume<0?50:d->home.volume),"%");
        ui_zone_row(v,4,cfg);
        ui_options(v,5,"时钟格式","format",!strcmp(dj_str(idle,"hourFormat","24h"),"12h"),2,(const char*[]){"24 小时","12 小时"});
    }else if(u->page==UI_SAVER){
        ui_saver(v,idle,dj_get(cfg,"idlePolicy"));
    }else{
        ui_options(v,0,"默认连接","link",!strcmp(dj_str(mirror,"mode","wired"),"wireless"),2,(const char*[]){"有线","无线"});
        const char *quality=dj_str(mirror,"profile","balanced");
        ui_options(v,1,"画质偏好","quality",!strcmp(quality,"original")?3:ui_choice(quality,"fast","balanced"),4,(const char*[]){"流畅","均衡","清晰","原画"});
        int f=(int)dj_num(mirror,"fpsLimit",60);
        ui_options(v,2,"副屏帧率上限","streamFps",f==30?0:f==45?1:2,3,(const char*[]){"30 FPS","45 FPS","60 FPS"});
        ui_switch(v,3,"副屏跟随屏幕旋转","follow",d->orientation.secondary);
        ui_row(v,4,"USB 数据线");ui_row(v,5,"无线地址");
        int y=ui_row_y(v,4),h=ui_row_y(v,5)-y;
        ui_label(&v->c,NULL,(Box){500,y,468,h},dj_bool(dj_get(d->data,"system"),"usbConnected",0)?"已连接":"未连接",22,v->muted,"right");
        ui_label(&v->c,NULL,(Box){342,y+h,406,h},d->direct.phase==DIRECT_READY?DIRECT_HOST:*wifi_address(d)?wifi_address(d):"未连接",22,v->muted,"right");
        ui_button(v,"direct",(Box){774,y+h+(h-52)/2,194,52},ui_direct_busy(d)?"管理直连":"P2P 直连",0);
    }
    ui_rail(v,tabs,4,u->page,"settings-tab");
}
static int wifi_rows(SettingsCanvas *v){return v->height>950?10:5;}
static void ui_network(Desk *d,SettingsUI *u,SettingsCanvas *v){
    Wifi *w=&u->wifi;char s[128];int rows=wifi_rows(v),pitch=(v->height-(u->wizard?374:310))/rows;
    u->network_page=0;
    int scanning=w->scan&&w->waiting_scan!=2;
    if(!u->wizard)ui_button(v,"direct",(Box){623,12,181,48},"P2P 直连",0);
    ui_button(v,scanning?NULL:"scan",(Box){u->wizard?566:820,12,u->wizard?145:176,48},scanning?"扫描中…":"重新扫描",0);
    rect(&v->c,(Box){28,84,968,108},17,v->panel);
    svg_icon(&v->c,"wifi",(Box){55,118,40,40},*w->current?v->ok:v->muted);
    ui_text(v,"wifi-current",(Box){114,92,650,49},*w->current?w->current:"未连接",25,v->fg);
    u->lan_online=!strcmp(d->lan.station,w->current)&&desk_lan_recent(&d->lan,w->address,desk_millis());
    if(*w->address)snprintf(s,sizeof s,"%s   ·   %s",w->address,u->lan_online?"电脑已连接":"等待电脑连接");
    ui_text(v,"wifi-address",(Box){114,139,640,36},*w->address?s:*w->current?"正在获取地址":"选择附近网络或手动添加",19,v->muted);
    if(w->rssi<0)snprintf(s,sizeof(s),"%d dBm",w->rssi);else snprintf(s,sizeof(s),"%s",*w->address?"已连接":"");
    ui_label(&v->c,NULL,(Box){768,105,197,62},s,21,v->muted,"right");
    snprintf(s,sizeof(s),"附近网络    %d",w->count);ui_text(v,"wifi-count",(Box){36,197,360,49},s,21,v->muted);
    if(w->count)rect(&v->c,(Box){28,246,968,clamp(w->count,1,rows)*pitch},w->count>rows?0:17,v->panel);
    else ui_label(&v->c,NULL,(Box){55,246+rows*pitch/2-24,914,48},scanning?"正在扫描附近网络…":w->scan_error?"无线服务暂不可用，正在重试…":"暂未发现网络，将自动重新扫描",24,v->muted,"center");
    UiLane window=ui_begin_lane(v,"nearby",246,rows*pitch,w->count,pitch,ui_last_scroll(d,"nearby"));
    for(int i=window.first;i<window.end;i++){
        Network *a=&w->list[i];int y=window.y+(i-window.first)*pitch;
        char id[24];snprintf(id,sizeof(id),"ap-%d",i);
        if(i)rect(&v->c,(Box){58,y,908,1},0,v->line);
        int active=a->saved>=0&&a->saved==w->current_id&&!strcmp(w->current,a->name);
        ui_text(v,id,(Box){55,y,474,pitch},a->name,22,active?v->ok:v->fg);
        int known=!active&&a->saved>=0&&a->secure!=NET_OTHER&&!strcmp(a->name,d->lan.last_good);
        ui_text(v,NULL,(Box){550,y,220,pitch},active?"已连接":known?"上次连通电脑":a->secure==NET_OTHER?"暂不支持":a->saved>=0?"已保存":a->secure?"WPA / WPA2":"开放",18,known?v->ok:v->muted);
        snprintf(s,sizeof(s),"%d dBm",a->dbm);
        ui_label(&v->c,NULL,(Box){780,y,145,pitch},s,19,v->muted,"right");
        if(!active&&a->secure!=NET_OTHER){ui_text(v,NULL,(Box){946,y,36,pitch},"›",25,v->muted);if(!scanning)ui_hit(v,id,(Box){32,y,960,pitch});}
    }
    ui_end_lane(v,window);
    int y=v->height-(u->wizard?78:56),h=u->wizard?56:48;
    ui_button(v,"manual",(Box){28,y,196,h},"手动添加",!u->wizard);
    if(u->wizard)ui_button(v,"guide-next",(Box){776,y,220,h},"下一步",1);
    (void)d;
}
static const char *ui_keys(SettingsUI *u,int row){
    return desk_key_row(row,u->shift,u->symbol);
}
static void ui_join(SettingsUI *u,SettingsCanvas *v){
    Wifi *w=&u->wifi;char mask[74]={0};int n=(int)strlen(w->password);
    if(n){memset(mask,'*',n>24?24:n);snprintf(mask+strlen(mask),32,"    %d",n);}
    else snprintf(mask,sizeof(mask),"%s",w->target.saved>=0?"使用已保存的密码":"请输入密码");
    int spacing=v->height>950?124:82;
    ui_button(v,w->joining?NULL:"join",(Box){820,12,176,48},w->joining?"连接中…":"连接",!w->joining);
    for(int i=0;i<3;i++){
        int y=89+i*spacing;Box b={28,y,968,spacing-10};
        int field=u->editing==(i==1)&&i<2&&!w->joining&&(i==0?u->manual:w->target.secure);
        surface(&v->c,b,13,v->panel,field?v->fg:v->panel);
        const char *text=i==0?(*w->target.name?w->target.name:"请输入网络名称"):i==1?(w->target.secure?mask:"无需密码"):w->target.secure?"WPA / WPA2 个人":"开放网络";
        const char *id=i==0?"ssid":i==1?"password":"security";
        ui_text(v,NULL,(Box){54,y,161,b.h},i==0?"网络名称":i==1?"密码":"安全类型",20,v->muted);
        ui_text(v,id,(Box){220,y,693,b.h},text,22,v->fg);
        if(!w->joining&&(i==1?w->target.secure:u->manual)){
            ui_hit(v,id,b);
            if(i==2)ui_text(v,NULL,(Box){939,y,40,b.h},"›",27,v->muted);
        }
    }
    if(w->joining){ui_button(v,"cancel",(Box){396,v->height/2+86,232,54},"取消连接",0);return;}
    if(!u->manual&&!w->target.secure)return;
    int pitch=v->height>950?128:76,top=v->height-5*pitch-8;
    for(int i=0;i<4;i++){
        const char *line=ui_keys(u,i);int cnt=(int)strlen(line),left=desk_key_left(96,cnt);
        for(int j=0;j<cnt;j++){
            char id[24],ch[2]={line[j],0};snprintf(id,sizeof(id),"key-%d",i*10+j);
            Box hit={left+j*96,top+pitch*i,96,pitch};
            Box face={hit.x+4,hit.y+4,88,pitch-8};
            rect(&v->c,face,10,v->fill);
            ui_label(&v->c,id,face,ch,24,v->fg,"center");
            ui_hit(v,id,hit);
        }
    }
    int y=top+pitch*4+4,h=pitch-8;
    ui_button(v,"shift",(Box){36,y,150,h},u->symbol?"ABC":u->shift?"小写":"大写",u->shift&&!u->symbol);
    ui_button(v,"symbols",(Box){194,y,126,h},u->symbol?"123":"#+=",u->symbol);
    ui_button(v,"space",(Box){328,y,296,h},"空格",0);
    ui_button(v,"erase",(Box){632,y,154,h},"退格",0);
    int go=u->editing||!w->target.secure;
    ui_button(v,go?"join-key":"next-field",(Box){794,y,194,h},go?"连接":"下一项",1);
}
#include "lifecycle_ui.inc"
#include "grid_edit.inc"
#include "centers.inc"
static int ui_battery_open(Desk *d,char *err){
    SettingsUI *u=d->settings_ui;
    int from=u?u->page:-1;
    if(!u)u=stage_alloc(d);
    if(!u){snprintf(err,DESK_ERR,"内存不足");return 0;}
    u->battery_from=from;u->battery_focus=d->home.option;
    ui_page(d,UI_BATTERY);return desk_render(d,err);
}
static int ui_power_page(int page){return page==UI_DISPLAY||page==UI_CONTROL||page==UI_BATTERY||page==UI_GUIDE;}
cJSON *desk_ui_scene(Desk *d){
    SettingsUI *u=d->settings_ui;double scale=d->width/1024.;int dark=strcmp(dj_str(d->settings,"theme","dark"),"light")!=0;
    cJSON *scene=cJSON_CreateObject();SettingsCanvas v={.scene=scene,.dark=dark,.height=(int)lround(d->height/scale),
        .c={.nodes=cJSON_AddArrayToObject(scene,"nodes"),.sx=scale,.sy=scale,.scale=scale,.actions=cJSON_AddArrayToObject(scene,"actions")},
        .fg=dark?"#F7F5F8":"#1F2022",.muted=dark?"#ACAEAE":"#636669",.line=dark?"#39393B":"#E5E5E6",
        .panel=dark?"#232325":"#FFFFFF",.fill=dark?"#38383B":"#E6E7E9",.bg=dark?"#19191B":"#F6F6F5",.ok=dark?"#90C6A9":"#29734D"};
    HomeSkin skin;const HomePalette *p=home_skin(d,&skin);
    const cJSON *style=dj_get(d->settings,"appearance");
    if(*dj_str(style,"tint","")||*dj_str(style,"accent","")){
        v.bg=p->page;v.fg=p->ink;v.panel=p->paper;v.line=p->edge;v.ok=p->focus;v.fill=p->selected;
    }
    cJSON_AddStringToObject(scene,"background",v.bg);cJSON_AddNumberToObject(scene,"width",d->width);cJSON_AddNumberToObject(scene,"height",d->height);
    /* Match portrait_page: 18 units above the header and 16 below the
     * footer, plus the centered 1024 x 1360 canvas margin. */
    if(v.height>=1360){v.c.offset=18+(int)lround((v.height-1360)/2.);v.height=1326;}
    if(u->page==UI_COLORS){
        dj_set(scene,"background",cJSON_CreateString((const char*[]){"#FFFFFF","#FF0000","#00FF00","#0000FF","#000000"}[u->color]));
        ui_hit(&v,"color-next",(Box){0,0,1024,v.height});return scene;
    }
    if(u->page!=UI_WELCOME&&u->page!=UI_RECOVERY){
    cJSON *back=node(&v.c,"rect","back-fill",(Box){20,14,92,40},dark?"#141416":"#E8E8EB");
    cJSON_AddNumberToObject(back,"radius",11*scale);
    label(&v.c,"back-label",(Box){20,23,92,25},"‹ 返回",16,dark?"#ADADB5":"#56585F","center");
    ui_hit(&v,"back",(Box){18,12,96,44});
    }
    int branded=u->page==UI_WELCOME||u->page==UI_RECOVERY;
    if(branded)stage_brand(&v,u->page==UI_WELCOME?"开机引导":"启动恢复");
    else ui_text(&v,"settings-title",(Box){133,14,188,40},u->page==UI_SKIN?"主页个性化":u->page==UI_DIRECT?"P2P 直连":u->page==UI_JOIN&&!u->manual?"连接网络":stage_title(u->page),27,v.fg);
    const char *msg=(u->page==UI_WIFI||u->page==UI_JOIN)?u->wifi.notice:u->message;
    int msgw=u->page==UI_WIFI&&!u->wizard?287:u->page==UI_JOIN?487:u->page==UI_CHECK?196:u->page==UI_WIFI?232:294;
    if(u->page<=UI_STREAM||u->page==UI_CONTROL)msgw=140;
    if(u->confirm==3)ui_text(&v,"wake-tip",(Box){316,12,146,44},"短按滚轮开机",17,v.muted);
    else if(*msg)ui_text(&v,"settings-message",(Box){branded?203:322,12,msgw,44},msg,18,v.muted);
    if(u->page==UI_GUIDE||u->page==UI_PAIR)stage_progress(&v,u->page==UI_GUIDE?1:3);
    if(u->page==UI_WIFI&&u->wizard){stage_progress(&v,2);stage_footer(&v);}
    if(ui_power_page(u->page)){
        u->battery=desk_battery_view();u->battery_next=desk_millis()+1000;
    }
    if(u->page==UI_BATTERY){
        ui_battery_scene(d,u,&v);
    }else if(u->page==UI_CONTROL||u->page==UI_NOTICES){
        cJSON_AddBoolToObject(scene,"center",1);center_scene(d,u,&v);
        cJSON_AddNumberToObject(scene,"networkPage",u->inbox_filter*2+!!u->expanded);
    }else if(u->page==UI_GRID){
        grid_scene(d,u,&v);
    }else if(u->page==UI_SKIN){
        ui_skin_scene(d,u,&v);
    }else if(u->page==UI_SLEEP_WINDOW){
        ui_sleep_window(d,u,&v);
    }else if(u->page==UI_ZONES){
        ui_zone_scene(d,u,&v);
        cJSON_AddNumberToObject(scene,"networkPage",u->region);
    }else if(u->page==UI_DIRECT){
        cJSON_AddBoolToObject(scene,"directPanel",1);ui_direct_panel(d,&v);
    }else if(u->page>=UI_WELCOME)stage_scene(d,u,&v);
    else if(u->page==UI_WIFI)ui_network(d,u,&v);
    else if(u->page==UI_JOIN)ui_join(u,&v);
    else ui_settings(d,u,&v);
    {
        const cJSON *a=cJSON_GetArrayItem(v.c.actions,wrap(d->home.option,cJSON_GetArraySize(v.c.actions)));
        Box box={(int)(dj_num(a,"x",0)/scale)+2,(int)(dj_num(a,"y",0)/scale)-v.c.offset+2,(int)(dj_num(a,"width",0)/scale)-4,(int)(dj_num(a,"height",0)/scale)-4};
        cJSON *mark=node(&v.c,"rect","settings-focus",box,v.fg);cJSON_AddNumberToObject(mark,"opacity",.19);cJSON_AddNumberToObject(mark,"radius",9*scale);
        cJSON_AddNumberToObject(mark,"focusInset",2*scale);cJSON_AddStringToObject(mark,"motion","action-focus");
    }
    cJSON_AddNumberToObject(scene,"settingsPage",u->page);
    if(u->page==UI_WIFI)cJSON_AddNumberToObject(scene,"networkPage",u->network_page);
    return scene;
}
void desk_ui_close(Desk *d){
    SettingsUI *u=d->settings_ui;if(!u)return;
    if(u->wifi.joining)wifi_restore(&u->wifi);
    center_cancel_level(d,u);grid_free(u->grid);cJSON_Delete(u->report);wifi_detach(&u->wifi);wifi_zero(u,sizeof(*u));free(u);d->settings_ui=NULL;
    d->focused=0;d->home.dock=d->home.panel=d->home.option=0;
    d->next_carousel=desk_millis()+(uint64_t)dj_num(d->settings,"carouselSeconds",20)*1000;
}
static void ui_page(Desk *d,int page){SettingsUI *u=d->settings_ui;
    center_cancel_level(d,u);
    if(u->page==UI_TOUCH_TEST)d->orientation_contact=0;
    u->reveal_until=0;u->direct_hint=0;
    u->page=page;u->confirm=0;d->home.option=0;}
static int ui_open(Desk *d,int network,char *err){
    SettingsUI *u=stage_alloc(d);if(!u){snprintf(err,DESK_ERR,"内存不足");return 0;}
    if(network&&ui_direct_busy(d)){u->direct_from=UI_WIFI;ui_page(d,UI_DIRECT);}
    else{ui_page(d,network?UI_WIFI:UI_DISPLAY);if(network)wifi_scan(&u->wifi);}
    return desk_render(d,err);
}
int desk_ui_refresh(Desk *d,uint64_t now){
    SettingsUI *u=d->settings_ui;
    if(u->confirm>=4&&now-u->armed>=4800){u->confirm=0;return 1;}
    if(u->confirm==3&&now-u->armed>=6000){u->confirm=0;return 1;}
    if(u->page==UI_CONFIRM&&now-u->armed>=20000){ui_page(d,UI_CHECK);return 1;}
    if(u->page==UI_PAIR&&u->paired!=desk_has_clients()){u->paired=desk_has_clients();return 1;}
    if((u->wizard||u->page==UI_RECOVERY)&&d->display.state==DESK_DISPLAY_ACTIVE)d->display.last_activity=now;
    if(d->display.state!=DESK_DISPLAY_ACTIVE||!d->focused){desk_ui_close(d);return 1;}
    if(u->page==UI_DIRECT){
        int update=u->direct_stage!=ui_direct_stage(&d->direct,now);
        if(u->reveal_until&&now>=u->reveal_until){u->reveal_until=0;update=1;}
        return update;
    }
    if(ui_power_page(u->page)&&now>=u->battery_next){
        u->battery_next=now+1000;
        DeskBatteryView next=desk_battery_view();
        if(ui_battery_changed(&u->battery,&next,u->page==UI_BATTERY))return 1;
    }
    if(u->page==UI_TOUCH_TEST)return u->touch_dirty&&now>=u->touch_draw_at;
    if(u->page==UI_ZONES)return u->zone_minute!=(int64_t)time(NULL)/60;
    if(u->page==UI_NOTICES&&u->notices_seen!=d->notice_revision&&!d->home.pressed&&!d->scroll.coasting)return 1;
    if(u->page!=UI_WIFI&&!u->wifi.joining)return 0;
    int update=wifi_tick(&u->wifi,now);
    if(update==2){
        desk_lan_observe(&d->lan,u->wifi.current,u->wifi.address);
        ui_page(d,UI_WIFI);
    }
    if(u->page==UI_WIFI&&u->lan_online!=(!strcmp(u->wifi.current,d->lan.station)&&desk_lan_recent(&d->lan,u->wifi.address,now)))return 1;
    return update;
}
static void ui_network_action(Desk *d,SettingsUI *u,const char *id){
    Wifi *w=&u->wifi;
    if(w->joining){if(!strcmp(id,"cancel")){wifi_restore(w);wifi_note(w,"已取消连接");}return;}
    wifi_note(w,"");
    if(!strcmp(id,"manual")||!strncmp(id,"ap-",3)){
        u->manual=!strcmp(id,"manual");int index=u->manual?-1:atoi(id+3);
        if(index>=w->count)return;
        wifi_detach(w);wifi_clear(w);w->target=index>=0?w->list[index]:(Network){.secure=NET_PSK,.saved=-1};
        u->editing=!u->manual;u->symbol=u->shift=0;ui_page(d,UI_JOIN);
        if(w->target.saved>=0){desk_lan_reset(&d->lan);wifi_join(w);}
    }else if(!strcmp(id,"scan")){ui_reset_scroll(d,"nearby");wifi_scan(w);}
    else if(!strcmp(id,"join")||!strcmp(id,"join-key")){desk_lan_reset(&d->lan);wifi_join(w);d->home.option=0;}
    else if(!strcmp(id,"ssid"))u->editing=0;
    else if(!strcmp(id,"password"))u->editing=1;
    else if(!strcmp(id,"security")){w->target.secure=!w->target.secure;wifi_clear(w);u->editing=w->target.secure;}
    else if(!strcmp(id,"symbols"))u->symbol=!u->symbol;
    else if(!strcmp(id,"shift")){u->shift=u->symbol?0:!u->shift;u->symbol=0;}
    else if(!strcmp(id,"next-field")){if(!u->editing&&w->target.secure){u->editing=1;u->shift=u->symbol=0;}}
    else{
        char *s=u->editing?w->password:w->target.name;int len=(int)strlen(s),cap=u->editing?64:32;
        if(!strcmp(id,"erase")){while(len){unsigned char ch=s[--len];s[len]=0;if((ch&0xc0)!=0x80)break;}return;}
        char ch=0;if(!strcmp(id,"space"))ch=' ';
        else if(!strncmp(id,"key-",4)){
            int i=atoi(id+4);if(i<0||i>=40)return;
            const char *line=ui_keys(u,i/10);if((size_t)(i%10)<strlen(line))ch=line[i%10];
        }
        if(ch&&len<cap){s[len]=ch;s[len+1]=0;}
        else if(ch)wifi_note(w,"已达到长度上限");
    }
}
static void ui_change(cJSON *cfg,const char *key,int fallback,int step,int min,int max){
    int n=(int)dj_num(cfg,key,fallback);dj_set(cfg,key,cJSON_CreateNumber(clamp(n+step,min,max)));
}
static void ui_toggle(cJSON *o,const char *key){dj_set(o,key,cJSON_CreateBool(!dj_bool(o,key,0)));}
int desk_ui_action(Desk *d,const char *id,char *err){
    SettingsUI *u=d->settings_ui;Wifi *w=&u->wifi;u->message[0]=0;
    int prev=u->confirm;u->confirm=0;
    if((u->page==UI_CONTROL||u->page==UI_DISPLAY)&&!strcmp(id,"battery")&&u->battery.state!=DESK_BATTERY_NONE)
        return ui_battery_open(d,err);
    if(u->page==UI_BATTERY&&!strcmp(id,"back")){
        if(u->battery_from<0)desk_ui_close(d);
        else{ui_page(d,u->battery_from);d->home.option=u->battery_focus;}
        return desk_render(d,err);
    }
    if(u->page==UI_NOTICES&&!strcmp(id,"inbox-open"))return inbox_jump(d,u,err);
    if(u->page==UI_GRID)return grid_action(d,u,id,err);
    if(!strcmp(id,"edit-grid")&&u->page==UI_CONTROL)return grid_open(d,-1,err);
    if(!strcmp(id,"power")&&(u->page<=UI_STREAM||u->page==UI_CONTROL)){
        uint64_t now=desk_millis();
        if(prev==3&&now-u->armed>=250&&now-u->armed<6000){
            if(desk_display_action(d,"standby",err))return 1;
            snprintf(u->message,sizeof u->message,"%.95s",err);
        }else{u->confirm=3;u->armed=now;}
        return desk_render(d,err);
    }
    if((u->page==UI_CONTROL||u->page==UI_NOTICES)&&center_action(d,u,id,prev))return desk_render(d,err);
    if((u->page==UI_DISPLAY||u->page==UI_CONTROL)&&!strcmp(id,"skin-open")){u->skin_from=u->page;ui_page(d,UI_SKIN);return desk_render(d,err);}
    if(u->page==UI_SKIN){
        if(!strcmp(id,"back")){ui_page(d,u->skin_from);return desk_render(d,err);}
        int confirmation=!strcmp(id,"skin-reset")?5:!strcmp(id,"skin-remove")?6:0;
        if(confirmation&&(prev!=confirmation||desk_millis()-u->armed>=4800)){
            u->confirm=confirmation;u->armed=desk_millis();return desk_render(d,err);
        }
    }
    if(u->page==UI_SLEEP_WINDOW)return ui_sleep_action(d,u,id,err);
    if(u->page==UI_SAVER&&(!strcmp(id,"sleep-window")||!strcmp(id,"sleep-mode-2"))){
        const cJSON *policy=dj_get(d->settings,"idlePolicy");
        u->sleep_start=(int)dj_num(policy,"startMinute",1380);
        u->sleep_end=(int)dj_num(policy,"endMinute",420);
        ui_page(d,UI_SLEEP_WINDOW);return desk_render(d,err);
    }
    if(u->page==UI_ZONES){ui_zone_action(d,u,id,err);return desk_render(d,err);}
    if(!strcmp(id,"zone-open")&&(u->page==UI_DESKTOP||u->page==UI_GUIDE)){
        u->zone_from=u->page;u->region=0;u->zone_focus=0;
        const DeskZone *active=desk_zone_find(dj_str(d->settings,"timeZone","UTC"));
        for(int g=0;g<desk_zone_group_count();g++){
            int index=0;while(index<desk_zone_count(g)&&desk_zone_item(g,index)!=active)index++;
            if(index<desk_zone_count(g)){u->region=g;u->zone_focus=index;break;}
        }
        ui_page(d,UI_ZONES);return desk_render(d,err);
    }
    if(u->page==UI_DIRECT)return ui_direct_action(d,u,id,err);
    if(!u->wizard&&((!strcmp(id,"direct")&&(u->page==UI_STREAM||u->page==UI_WIFI))||
       (!strcmp(id,"network")&&ui_direct_busy(d)))){
        wifi_detach(w);wifi_clear(w);u->direct_from=u->page;ui_page(d,UI_DIRECT);return desk_render(d,err);
    }
    if(stage_action(d,u,id))return desk_render(d,err);
    if(!strcmp(id,"back")){
        if(u->page==UI_JOIN){if(w->joining)wifi_restore(w);wifi_clear(w);wifi_note(w,"");ui_page(d,UI_WIFI);wifi_scan(w);}
        else if(u->page==UI_WIFI&&u->network_from>=0){wifi_detach(w);ui_page(d,u->network_from);}
        else desk_ui_close(d);
    }else if(u->page==UI_WIFI||u->page==UI_JOIN)ui_network_action(d,u,id);
    else if(!strcmp(id,"network")){u->network_from=u->page;ui_page(d,UI_WIFI);wifi_scan(w);}
    else if(!strncmp(id,"settings-tab-",13))ui_page(d,atoi(id+13));
    else if(!strncmp(id,"rotation-",9)||!strncmp(id,"angle-",6)||!strcmp(id,"follow")||!strcmp(id,"calibrate")||!strcmp(id,"reverse")){
        cJSON *o=cJSON_CreateObject();int ok=1;
        if(!strncmp(id,"rotation-",9)){
            int n=atoi(id+9);cJSON_AddBoolToObject(o,"automatic",n>0);if(n)cJSON_AddBoolToObject(o,"landscapeOnly",n==1);
        }else if(!strncmp(id,"angle-",6)){cJSON_AddBoolToObject(o,"automatic",0);cJSON_AddNumberToObject(o,"locked",90*atoi(id+6));}
        else if(!strcmp(id,"follow"))cJSON_AddBoolToObject(o,"secondary",!d->orientation.secondary);
        else{int target=!strcmp(id,"calibrate")?1:2;
            if(prev==target)cJSON_AddStringToObject(o,"calibrate",target==1?"upright":"reverse");else u->confirm=target;
        }
        if(!u->confirm)ok=desk_orientation_action(d,o,err);cJSON_Delete(o);
        if(!u->confirm&&ok)return 1;
        if(!ok)snprintf(u->message,sizeof(u->message),"%.95s",*err?err:"未能保存方向");
    }else{
        cJSON *next=dj_clone(d->settings),*idle=dj_get(next,"idleClock"),*mirror=dj_get(next,"secondaryDisplay");
        int n=clamp(id[strlen(id)-1]-'0',0,2),step=strstr(id,"-minus")?-1:1;
        if(u->page==UI_SKIN&&!strncmp(id,"skin-",5))ui_skin_change(next,id,n,step);
        else if(!strncmp(id,"brightness-",11)){
            int current=brightness(d),value=clamp(current+5*step,5,brightness_cap());
            if(value!=current)dj_set(next,"brightness",cJSON_CreateNumber(value));
        }
        else if(!strncmp(id,"speakerVolume-",14))ui_change(next,"speakerVolume",d->home.volume<0?50:d->home.volume,5*step,0,100);
        else if(!strncmp(id,"idleLevel-",10))ui_change(idle,"brightness",8,step,1,30);
        else if(!strncmp(id,"idleSeconds-",12))ui_change(idle,"idleSeconds",300,30*step,15,86400);
        else if(!strncmp(id,"carouselSeconds-",16))ui_change(next,"carouselSeconds",20,5*step,2,86400);
        else if(!strncmp(id,"sleep-mode-",11)){
            dj_set(idle,"enabled",cJSON_CreateBool(n!=0));
            if(n)dj_set(dj_get(next,"idlePolicy"),"scheduled",cJSON_CreateBool(n==2));
        }else if(!strncmp(id,"sleep-action-",13))dj_set(dj_get(next,"idlePolicy"),"action",cJSON_CreateString(n?"off":"clock"));
        else if(!strncmp(id,"idle-",5))ui_toggle(idle,id+5);
        else if(!strncmp(id,"layout-",7))dj_set(next,"layout",cJSON_CreateString(n?"grid":"single"));
        else if(!strcmp(id,"quietNotifications"))ui_toggle(next,id);
        else if(!strcmp(id,"carouselEnabled")||!strcmp(id,"encoderReversed"))ui_toggle(next,id);
        else if(!strncmp(id,"theme-",6))dj_set(next,"theme",cJSON_CreateString(n?"light":"dark"));
        else if(!strncmp(id,"format-",7))dj_set(idle,"hourFormat",cJSON_CreateString(n?"12h":"24h"));
        else if(!strncmp(id,"link-",5))dj_set(mirror,"mode",cJSON_CreateString(n?"wireless":"wired"));
        else if(!strncmp(id,"quality-",8))dj_set(mirror,"profile",cJSON_CreateString(!strcmp(id,"quality-3")?"original":(const char*[]){"fast","balanced","quality"}[n]));
        else if(!strncmp(id,"fps-",4)||!strncmp(id,"streamFps-",10))dj_set(id[0]=='f'?next:mirror,"fpsLimit",cJSON_CreateNumber(30+n*15));
        if(cJSON_Compare(next,d->settings,1)){cJSON_Delete(next);return desk_render(d,err);}
        int ok=desk_save_settings(d,next,err);cJSON_Delete(next);if(ok)return 1;
        snprintf(u->message,sizeof(u->message),"未能保存，请重试");
    }
    return desk_render(d,err);
}
