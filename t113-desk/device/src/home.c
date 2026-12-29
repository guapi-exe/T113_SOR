#include "desk.h"
#include "desk_music.h"
#include "pocket_internal.h"
#include "desk_clock.h"
#include "desk_battery.h"
#include "time_zones.h"
#include "screen_terminal.h"
#include "home_layout.h"
#include "stream_projection.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The same 1024 x 768 layout coordinates drive drawing and hit testing. */
enum { MODE=1, NETWORK, BRIGHTNESS, SOUND, SAVER, SETTINGS, STREAM };
enum { SLIDER_KNOB_RADIUS=10, PAGER_STEP=44, PAGER_LIMIT=9 };
enum { DRAG_BRIGHTNESS=2, DRAG_VOLUME=8, DRAG_MUSIC=10 };
typedef struct { int x,y,w,h; } Box;
typedef struct {
    const char *page,*ink,*muted,*paper,*edge,*selected,*hairline,*track,*pressed,*focus,*outline,*offline,*dot,*dock;
} HomePalette;
static const HomePalette home_dark={
    "#1A1A1D","#F4F4F5","#A4A4A7","#232327","#343438","#323235","#2C2C2F",
    "#48484C","#3E3E42","#85858A","#535357","#77777B","#65656A","#141416"};
static const HomePalette home_light={
    "#F5F5F7","#202124","#60646B","#FFFFFF","#DADCE0","#DCDDDF","#DFE0E4",
    "#D2D4D8","#E9EAED","#858A91","#D3D6DB","#777B82","#B2B5BB","#FFFFFF"};
#include "home_skin.inc"
typedef struct { cJSON *nodes; double sx,sy,scale; unsigned serial; cJSON *actions; double offset; const HomePalette *palette; cJSON *inline_actions; int radius; } Canvas;
static const Box dock={34,HOME_DOCK_TOP,956,78};
static const int panels[]={MODE,STREAM,NETWORK,BRIGHTNESS,SOUND,SAVER,SETTINGS};
static const char *controls[]={"模式","网络","亮度","声音","屏保","设置","副屏"};
static int clamp(int n,int lo,int hi){return n<lo?lo:n>hi?hi:n;}
static int wrap(int n,int size){return ((n%size)+size)%size;}
static int inside(Box b,double x,double y){return x>=b.x&&y>=b.y&&x<b.x+b.w&&y<b.y+b.h;}
static Box cell(int i){
    int x=dock.x+i*dock.w/7;
    Box b={x,dock.y,dock.x+(i+1)*dock.w/7-x,dock.h};return b;
}
static int dock_index(int panel){for(int i=0;i<7;i++)if(panels[i]==panel)return i;return 0;}
static Box page_target(int count,int index){
    Box b={(HOME_W-count*PAGER_STEP)/2+index*PAGER_STEP,HOME_PAGER_Y-PAGER_STEP/2,PAGER_STEP,PAGER_STEP};
    return b;
}
/* One ordered list drives the sheet bounds, labels, wheel and touch. */
typedef struct {
    const char *id,*title,*setting;
    int (*open)(Desk *,char *);
} HomeMode;
static const HomeMode home_modes[]={
    {"home-mode-cards",   "卡片桌面",           "cards",   NULL},
    {"home-mode-wired",   "USB 有线副屏",       "wired",   NULL},
    {"home-mode-wireless","Wi-Fi 无线副屏",     "wireless",NULL},
    {"home-mode-cast",    "无线投屏",NULL,      desk_tv_open},
    {"home-mode-terminal","系统终端",           NULL,      desk_screen_terminal_open}
};
enum { HOME_MODE_COUNT=sizeof(home_modes)/sizeof(home_modes[0]) };
static int mode_items(const HomeMode **items){
    int n=0;
    for(int i=0;i<HOME_MODE_COUNT;i++){
        if(home_modes[i].open==desk_tv_open&&!desk_tv_supported())continue;
        if(items)items[n]=&home_modes[i];
        n++;
    }
    return n;
}
static int rows(int panel){
    static const int count[]={0,0,0,0,1,2,0,11};
    return panel==MODE?mode_items(NULL):count[panel];
}
static Box popup(int panel){
    if(panel==STREAM)return (Box){35,492,954,140};
    Box anchor=cell(dock_index(panel));
    int h=(panel==BRIGHTNESS||panel==SOUND)?112:56+rows(panel)*52+(panel==MODE?34:0);
    Box b={clamp(anchor.x+anchor.w/2-202,32,HOME_W-436),640-h,404,h};return b;
}
/* Shared rectangles for painting, touch and encoder selection. */
static Box stream_target(int row){
    if(row<2)return (Box){61+row*133,544,133,40};
    if(row<6){int n=4,k=row-2;return (Box){384+k*267/n,539,(k+1)*267/n-k*267/n,34};}
    if(row<9)return (Box){470+(row-6)*61,583,61,30};
    if(row==9)return (Box){718,574,244,40};
    return (Box){945,493,44,40};
}
static Box row_box(Box b,int row){Box r={b.x+12,b.y+52+52*row,b.w-24,50};return r;}
/* Both sheets have the same screen-space track. The microphone is a
 * separate header button, never underneath the moving thumb. */
static Box slider(Box b){return (Box){b.x+30,b.y+77,b.w-60,7};}
static Box sound_mic(Box b){return (Box){b.x+(b.w-144)/2,b.y+9,144,42};}
static Box slider_hit_area(int panel){
    Box b=popup(panel),s=slider(b);
    int top=b.y+51,bottom=b.y+b.h;
    return (Box){s.x-22,top,s.w+44,bottom-top};
}
static cJSON *node(Canvas *c,const char *type,const char *id,Box b,const char *color){
    cJSON *n=cJSON_CreateObject();char local[32];
    if(!id){snprintf(local,sizeof(local),"home-%u",c->serial++);id=local;}
    cJSON_AddStringToObject(n,"id",id);cJSON_AddStringToObject(n,"type",type);
    cJSON_AddNumberToObject(n,"x",lround(b.x*c->sx));cJSON_AddNumberToObject(n,"y",floor((b.y+c->offset)*c->sy+.5));
    cJSON_AddNumberToObject(n,"width",lround(b.w*c->sx));cJSON_AddNumberToObject(n,"height",lround(b.h*c->sy));
    cJSON_AddStringToObject(n,"color",color);cJSON_AddItemToArray(c->nodes,n);return n;
}
static void rect(Canvas *c,Box b,int radius,const char *color){
    cJSON *n=node(c,"rect",NULL,b,color);cJSON_AddNumberToObject(n,"radius",radius*c->scale);
}
static void surface(Canvas *c,Box b,int radius,const char *fill,const char *border){
    rect(c,b,radius,border);b.x++;b.y++;b.w-=2;b.h-=2;rect(c,b,radius-1,fill);
}
static void label(Canvas *c,const char *id,Box b,const char *text,int size,const char *color,const char *align){
    cJSON *n=node(c,"text",id,b,color);
    cJSON_AddStringToObject(n,"text",text);cJSON_AddStringToObject(n,"align",align);
    cJSON_AddNumberToObject(n,"fontSize",fmax(8,lround(size*c->scale)));
}
static void segment(Canvas *c,double x1,double y1,double x2,double y2,double weight,const char *color){
    Box b={(int)lround(x1),(int)lround(y1),(int)lround(x2-x1),(int)lround(y2-y1)};
    cJSON *n=node(c,"line",NULL,b,color);cJSON_AddNumberToObject(n,"strokeWidth",fmax(1,lround(weight*c->scale)));
}
static void svg_icon(Canvas *c,const char *name,Box box,const char *color){
    cJSON *n=node(c,"icon",NULL,box,color);cJSON_AddStringToObject(n,"icon",name);
}
static void icon(Canvas *c,int id,int x,int y,const char *color){
    static const char *names[]={"monitor","wifi","sun","volume-2","moon","settings","copy"};
    svg_icon(c,names[id-1],(Box){x-16,y-16,32,32},color);
}
static Box home_box(DeskLayerRect r){return (Box){r.x,r.y,r.width,r.height};}
static Box front_box(Desk *d){return home_box(home_center_rect(!strcmp(dj_str(d->settings,"activeCardId",""),"system")));}
static const char *wifi_address(Desk *d){return d->direct.phase==DIRECT_READY?DIRECT_HOST:dj_str(dj_get(d->data,"system"),"ipAddress","");}
/* Top row uses the same logical hit areas in both orientations.  The source
 * and charge state are independent: DATA can feed the panel without charging. */
enum { BATTERY_CENTER_SHIFT=40 };
static const Box header_data_wifi={850,0,55,82},header_battery={905,0,103,82};
static int power_limited(const DeskBatteryView *b){
    return b->state!=DESK_BATTERY_NONE&&b->brightness_cap>0&&b->brightness_cap<100;
}
static int power_percent(const DeskBatteryView *b,char out[16]){
    int known=b->cell_state!=DESK_CELL_ABSENT&&b->percent>=0&&b->percent<=100&&b->state!=DESK_BATTERY_UNKNOWN&&b->state!=DESK_BATTERY_NONE;
    if(known)snprintf(out,16,"%d%%",b->percent);else strcpy(out,"--");
    return known;
}
static void power_icon(Canvas *c,const DeskBatteryView *b,int known,Box box,const char *color){
    int charging=b->state==DESK_BATTERY_CHARGING,fault=b->state==DESK_BATTERY_FAULT;
    cJSON *glyph=node(c,"icon","home-battery-icon",box,color);
    if(b->cell_state==DESK_CELL_ABSENT){cJSON_AddStringToObject(glyph,"icon","plug");return;}
    cJSON_AddStringToObject(glyph,"icon",fault?"battery-warning":charging?"battery-charging":"battery");
    /* Inset the level within the 24-unit SVG body. Leave the bolt and fault mark clear. */
    if(known&&!charging&&!fault&&b->percent>0){
        int half=box.w/2,fill_h=2*(box.h/9);
        Box level={box.x+(box.w+3)/6,box.y+(box.h-fill_h)/2,(half*b->percent+99)/100,fill_h};
        cJSON *fill=node(c,"rect","home-battery-level",level,color);
        cJSON_AddNumberToObject(fill,"radius",c->scale);
    }
}
static void power_header(Canvas *c,const DeskBatteryView *b,int dark){
    char text[16];int known=power_percent(b,text);
    if(b->cell_state==DESK_CELL_ABSENT)strcpy(text,"外接");
    int charging=b->state==DESK_BATTERY_CHARGING,fault=b->state==DESK_BATTERY_FAULT;
    const char *color=fault?(dark?"#F0A4A0":"#A23C37"):
        charging||b->state==DESK_BATTERY_FULL?(dark?"#90C6A9":"#29734D"):
        !known?c->palette->muted:b->percent<=15?(dark?"#EAC180":"#87530D"):c->palette->ink;
    int x=header_battery.x+4;
    power_icon(c,b,known,(Box){x,25,36,36},color);
    label(c,"home-header-battery",(Box){x+41,30,57,34},text,19,color,"left");
}
static int active_index(const cJSON *ids,const char *active){
    int index=0;const cJSON *it;
    for(it=ids->child;it;it=it->next,index++)if(!strcmp(it->valuestring,active))return index;
    return 0;
}
static void chart(Canvas *c,Box b,const double *samples,int count,int symmetric){
    cJSON *n=node(c,"bars",NULL,b,c->palette->muted),*values=cJSON_AddArrayToObject(n,"values");int i;
    for(i=0;i<count;i++)cJSON_AddItemToArray(values,cJSON_CreateNumber(samples[i]));
    cJSON_AddBoolToObject(n,"centered",symmetric);cJSON_AddNumberToObject(n,"radius",c->scale*2);
}
static void preview_line(const char *source,int columns,char result[192]){
    size_t used=0;int width=0;
    const unsigned char *s=(const unsigned char *)source;
    while(*s&&*s!='\n'&&*s!='\r'){
        int n=*s<128?1:*s<224?2:*s<240?3:4;
        int cells=n==1?1:2;
        if(width+cells>columns-2||used+n>185){memcpy(result+used,"…",3);used+=3;break;}
        for(int j=0;j<n&&*s;j++)result[used++]=(char)*s++;
        width+=cells;
    }
    result[used]=0;
}
static const cJSON *usage_node(const cJSON *scene,const char *id){
    const cJSON *nodes=dj_get(scene,"nodes");
    for(const cJSON *n=nodes?nodes->child:NULL;n;n=n->next)
        if(!strcmp(dj_str(n,"id",""),id))return n;
    return NULL;
}
static int tile_period(const char *id){
    return !strcmp(id,"period-7")||!strcmp(id,"period-30")||!strcmp(id,"period-1")||
           !strcmp(id,"period-90")||!strcmp(id,"period-365");
}
static void usage_preview(Desk *d,Canvas *c,DeskCard *card,Box box,int front){
    int width=d->width,height=d->height;
    d->width=(int)lround(box.w*c->sx);int compact_ai=c->inline_actions&&card->builtin&&!strcmp(card->id,"ai-usage");
    d->height=(int)lround((box.h-(compact_ai?8:0))*c->sy);
    cJSON *scene=desk_card_scene(d,card);
    d->width=width;d->height=height;
    if(front){
        rect(c,(Box){box.x+1,box.y+1,box.w-2,box.h-2},21,dj_str(scene,"background",c->palette->paper));
        if(c->nodes->child)desk_card_decorate(card,c->nodes->child->prev);
        cJSON *nodes=dj_get(scene,"nodes");
        if(!c->actions && cJSON_GetArraySize(nodes)>48){
            label(c,NULL,(Box){box.x+18,box.y+box.h/2-22,box.w-36,44},dj_str(card->manifest,"name",card->id),24,c->palette->ink,"center");
            cJSON_Delete(scene);return;
        }
        /* desk_card_scene returns a private copy. Move its children into
         * the composition instead of duplicating every value a second time. */
        while(nodes&&nodes->child){
            cJSON *n=cJSON_DetachItemViaPointer(nodes,nodes->child);
            int pocket=card->builtin&&!strcmp(card->id,"pocket");
            int art=pocket&&!*dj_str(card->settings,"dscBackground","")?(int)dj_num(card->state,"art",3):-1;
            if(art>=0&&art<PK_DEMOS&&!strcmp(dj_str(n,"id",""),"pocket-pad")){cJSON_Delete(n);continue;}
            cJSON *copy=n;char id[128];
            if(art>=0&&art<PK_DEMOS&&!strcmp(dj_str(n,"id",""),"pocket-banner")){
                cJSON_AddBoolToObject(copy,"pocketArt",1);cJSON_AddBoolToObject(copy,"feature",1);
                cJSON_AddNumberToObject(copy,"revision",art);
            }
            snprintf(id,sizeof(id),"home-%.48s-%.70s",!strcmp(card->id,"ai-usage")?"ai":card->id,dj_str(n,"id","node"));
            dj_set(copy,"id",cJSON_CreateString(id));
            dj_set(copy,"x",cJSON_CreateNumber(box.x*c->sx+dj_num(n,"x",0)));
            dj_set(copy,"y",cJSON_CreateNumber(box.y*c->sy+dj_num(n,"y",0)));
            if(!c->actions&&!strcmp(dj_str(n,"type",""),"icon")&&strcmp(dj_str(n,"icon",""),"wx-coast")){
                double w=dj_num(n,"width",0),h=dj_num(n,"height",0),a=fmin(w,h);
                dj_set(copy,"x",cJSON_CreateNumber(dj_num(copy,"x",0)+(w-a)/2));
                dj_set(copy,"y",cJSON_CreateNumber(dj_num(copy,"y",0)+(h-a)/2));
                dj_set(copy,"width",cJSON_CreateNumber(a));dj_set(copy,"height",cJSON_CreateNumber(a));
            }
            cJSON_AddItemToArray(c->nodes,copy);
        }
        cJSON *actions=dj_get(scene,"actions");
        cJSON *targets=compact_ai?c->inline_actions:c->actions;
        while(actions&&actions->child&&targets){
            cJSON *a=cJSON_DetachItemViaPointer(actions,actions->child);
            if(compact_ai&&!tile_period(dj_str(a,"id",""))){cJSON_Delete(a);continue;}
            cJSON *copy=a;
            dj_set(copy,"x",cJSON_CreateNumber(box.x*c->sx+dj_num(a,"x",0)));
            dj_set(copy,"y",cJSON_CreateNumber(box.y*c->sy+dj_num(a,"y",0)));
            if(compact_ai){
                double h=dj_num(copy,"height",0),extra=fmax(0,44*c->sy-h);
                dj_set(copy,"y",cJSON_CreateNumber(dj_num(copy,"y",0)-extra/2));
                dj_set(copy,"height",cJSON_CreateNumber(h+extra));
            }
            cJSON_AddItemToArray(targets,copy);
        }
    }else{
        const cJSON *total=usage_node(scene,"usage-total"),*period=usage_node(scene,"usage-period");
        label(c,NULL,(Box){box.x+20,box.y+98,box.w-40,62},dj_str(total,"text","待同步"),36,c->palette->ink,"left");
        label(c,NULL,(Box){box.x+20,box.y+163,box.w-40,34},dj_str(period,"text","AI 用量"),13,c->palette->muted,"left");
        const cJSON *values=dj_get(usage_node(scene,"usage-series"),"values");
        double samples[30];int count=cJSON_GetArraySize(values);
        if(count>30)count=30;
        for(int i=0;i<count;i++)samples[i]=cJSON_GetArrayItem(values,i)->valuedouble;
        if(count)chart(c,(Box){box.x+20,box.y+205,box.w-40,30},samples,count,0);
    }
    cJSON_Delete(scene);
}
static void preview(Desk *d,Canvas *c,DeskCard *card,Box b,int front){
    int middle=b.y+b.h/2;char value[96]="",detail[128]="";
    const char *name=card?dj_str(card->manifest,"name",card->id):"暂无卡片";
    const char *id=card?card->id:"";
    if(!strcmp(id,"clock"))name="时钟";
    if(!strcmp(id,"audio"))name="声波";
    if(!strcmp(id,"ai-usage"))name="AI 用量";
    const cJSON *surfaces=card?dj_get(card->manifest,"surfaces"):NULL;int has_preview=0;
    for(const cJSON *s=surfaces?surfaces->child:NULL;s;s=s->next)if(cJSON_IsString(s)&&!strcmp(s->valuestring,"preview"))has_preview=1;
    if(front&&(has_preview||!strcmp(id,"ai-usage")||!strcmp(id,"system"))){usage_preview(d,c,card,b,1);return;}
    label(c,NULL,(Box){b.x+20,b.y+20,b.w-40,45},name,front?23:20,c->palette->ink,"left");
    if(!card){label(c,NULL,(Box){b.x+12,middle-12,b.w-24,50},"在上位机启用卡片",20,c->palette->muted,"center");return;}
    if(!strcmp(id,"clock")){
        struct tm t;static const char *day[]={"日","一","二","三","四","五","六"};
        if(desk_local_time(dj_str(d->settings,"timeZone","UTC"),d->display.wall,&t,NULL)){
            snprintf(value,sizeof(value),"%02d:%02d",t.tm_hour,t.tm_min);
            snprintf(detail,sizeof(detail),"%d年%d月%d日  星期%s",t.tm_year+1900,t.tm_mon+1,t.tm_mday,day[t.tm_wday]);
        }else{strcpy(value,"--:--");strcpy(detail,"等待时间同步");}
        label(c,front?"home-clock":NULL,(Box){b.x+5,middle-(front?81:38),b.w-10,front?147:84},value,front?105:43,c->palette->ink,"center");
        label(c,NULL,(Box){b.x+4,middle+(front?67:40),b.w-8,48},detail,front?24:15,c->palette->muted,"center");
    }else if(!strcmp(id,"ai-usage")){
        usage_preview(d,c,card,b,0);
    }else if(!strcmp(id,"audio")){
        cJSON *audio=dj_get(d->data,"audio");d->home.audio_visible=1;
        if(dj_bool(audio,"available",0)){
            double v[40];unsigned i;
            for(i=0;i<40;i++)v[i]=d->home.levels[(d->home.level_index+i)%40];
            chart(c,(Box){b.x+20,middle-b.h/6,b.w-40,b.h/3},v,40,1);
            if(front){snprintf(detail,sizeof(detail),"%.0f dBFS",20*log10(fmax(1e-6,dj_num(audio,"rms",0))));
                label(c,NULL,(Box){b.x+b.w-171,b.y+23,150,44},detail,20,c->palette->muted,"right");}
        }else label(c,NULL,(Box){b.x+8,middle-18,b.w-16,55},d->audio_enabled?"等待采样":"麦克风已关闭",front?25:16,c->palette->muted,"center");
    }else{
        /* Run the installed card through its normal permission-filtered Lua context.
         * The preview intentionally uses text only; full layouts stay in the card. */
        cJSON *part=desk_card_scene(d,card),*it,*nodes=dj_get(part,"nodes");int shown=0;
        for(it=nodes?nodes->child:NULL;it&&shown<(front?2:1);it=it->next){
            const char *s=dj_str(it,"text",""),*key=dj_str(it,"id","");
            if(strcmp(dj_str(it,"type",""),"text")||!*s||!strcmp(s,name)||!strcmp(key,"subtitle")||!strcmp(key,"demo")||!strcmp(key,"heading"))continue;
            char line[192];int size=front?(shown?17:25):17;
            preview_line(s,(b.w-40)*2/size,line);if(!*line)continue;
            label(c,NULL,(Box){b.x+20,middle-35+shown*62,b.w-40,58},line,size,shown?c->palette->muted:c->palette->ink,"left");shown++;
        }
        if(!shown)label(c,NULL,(Box){b.x+20,middle-20,b.w-40,65},dj_str(card->manifest,"description","打开卡片"),17,c->palette->muted,"left");
        cJSON_Delete(part);
    }
}
static int brightness_cap_for(DeskBatteryView b){
    int cap=b.brightness_cap;
    if(cap<5||cap>100)cap=desk_battery_cap();
    return cap>=5&&cap<=100?cap:100;
}
static int brightness_cap(void){return brightness_cap_for(desk_battery_view());}
static int brightness_at(Desk *d,int cap){
    int value=d->home.brightness>0?d->home.brightness:(int)dj_num(d->settings,"brightness",35);
    return clamp(value,5,cap);
}
static int brightness(Desk *d){return brightness_at(d,brightness_cap());}
static int slider_power_changed(DeskHome *h,DeskBatteryView b){
    return h->slider_cap!=brightness_cap_for(b)||h->slider_source!=(int)b.source;
}
static void restore_brightness(Desk *d){
    DeskHome *h=&d->home;
    h->brightness=(int)dj_num(d->settings,"brightness",35);
    desk_display_poll(d);h->brightness=0;
}
/* The physical scale always spans 5..100. Leave room around the knob at
 * the limit so this stationary overlay never clips it during partial redraws. */
static void slider_cap_tail(Canvas *c,Box s,int cap,const char *id,const char *color){
    if(cap>=100)return;
    int start=(int)lround(s.w*(cap-5)/95.)+14;
    if(start>=s.w)return;
    s.x+=start;s.w-=start;
    /* Narrow the inactive end to a fine line in the existing track color. */
    int trim=(s.h-2)/2;
    node(c,"rect",id,(Box){s.x,s.y,s.w,trim},color);
    rect(c,(Box){s.x,s.y+s.h-trim,s.w,trim},0,color);
}
static void draw_glance(Desk *d,Canvas *c){
    char title[192]="",value[192]="",tag[64]="";
    const char *kind="",*symbol="clock";
    cJSON *clock=desk_clock_glance(d->clock);
    const cJSON *timer=dj_get(clock,"timer");
    const char *timer_state=dj_str(timer,"state","");
    if((!strcmp(timer_state,"running")||!strcmp(timer_state,"paused"))&&dj_num(timer,"remainingMs",0)>0){
        unsigned seconds=(unsigned)ceil(dj_num(timer,"remainingMs",0)/1000.);
        kind=!strcmp(timer_state,"paused")?"计时已暂停":"正在计时";
        symbol="timer";
        preview_line(dj_str(timer,"label","倒计时"),48,title);
        if(seconds>=3600)snprintf(value,sizeof(value),"剩余 %u:%02u:%02u",seconds/3600,seconds/60%60,seconds%60);
        else snprintf(value,sizeof(value),"剩余 %02u:%02u",seconds/60,seconds%60);
    }else{
        const cJSON *alarms=dj_get(clock,"alarms"),*next=NULL;
        for(const cJSON *a=alarms?alarms->child:NULL;a;a=a->next){
            const char *at=dj_str(a,"nextAt","");
            if(*at&&(!next||strcmp(at,dj_str(next,"nextAt",""))<0))next=a;
        }
        if(next){
            const char *at=dj_str(next,"nextAt","");kind="下次闹钟";symbol="alarm-clock";
            preview_line(dj_str(next,"label","闹钟"),48,title);
            if(strlen(at)>=16)snprintf(value,sizeof(value),"%.5s  %.5s",at+5,at+11);
        }
    }
    cJSON_Delete(clock);
    if(!*kind){
        const cJSON *notes=dj_get(desk_notes_readonly(d),"notes"),*chosen=NULL;
        int best=0,unfinished=0,total=0;
        for(const cJSON *n=notes?notes->child:NULL;n;n=n->next){
            if(dj_bool(n,"archived",0))continue;
            const cJSON *tasks=dj_get(n,"tasks");int left=0,count=cJSON_GetArraySize(tasks);
            for(const cJSON *t=tasks?tasks->child:NULL;t;t=t->next)if(!dj_bool(t,"done",0))left++;
            int priority=dj_bool(n,"pinned",0)?(left?3:2):(left?1:0);
            if(priority>best){chosen=n;best=priority;unfinished=left;total=count;}
        }
        if(chosen){
            kind=unfinished?"待办清单":"置顶便签";symbol=unfinished?"square-check":"file-text";
            preview_line(dj_str(chosen,"title","便签"),48,title);
            if(unfinished)snprintf(value,sizeof(value),"%d 项待办  ·  已完成 %d / %d",unfinished,total-unfinished,total);
            else preview_line(dj_str(chosen,"body",""),36,value);
        }
    }
    if(!*kind)return;
    /* Stable chrome outside deckStart/deckEnd: overlays cover it without moving
     * the carousel; reads use only in-memory service state. */
    surface(c,(Box){34,529,956,74},c->radius,c->palette->dock,c->palette->hairline);
    /* Pin the activity icon to a square in physical pixels even in a scaled preview. */
    cJSON *glyph=node(c,"icon","home-glance-icon",(Box){0,0,0,0},c->palette->focus);
    double side=lround(32*c->scale);
    cJSON_SetNumberValue(dj_get(glyph,"x"),lround(61*c->sx-side/2));
    cJSON_SetNumberValue(dj_get(glyph,"y"),lround((568+c->offset)*c->sy-side/2));
    cJSON_SetNumberValue(dj_get(glyph,"width"),side);
    cJSON_SetNumberValue(dj_get(glyph,"height"),side);
    cJSON_AddStringToObject(glyph,"icon",symbol);
    snprintf(tag,sizeof(tag),"当前活动 · %s",kind);
    label(c,"home-glance-kind",(Box){88,539,590,27},tag,15,c->palette->muted,"left");
    label(c,"home-glance-title",(Box){88,565,540,34},title,19,c->palette->ink,"left");
    label(c,"home-glance-value",(Box){650,559,325,34},value,16,c->palette->muted,"right");
}
static int panel_sleep_off(const Desk *d){
    return dj_bool(dj_get(d->settings,"idleClock"),"enabled",0)&&
           !strcmp(dj_str(dj_get(d->settings,"idlePolicy"),"action","clock"),"off");
}
static void panel_text(Desk *d,int panel,int row,char out[96]){
    if(panel==SAVER){
        if(row==0){
            const cJSON *policy=dj_get(d->settings,"idlePolicy");
            const char *mode=!dj_bool(dj_get(d->settings,"idleClock"),"enabled",0)?"关":dj_bool(policy,"scheduled",0)?"按时段":"全天";
            snprintf(out,96,"自动屏保     %s",mode);
        }
        else strcpy(out,panel_sleep_off(d)?"立即关屏":"立即进入屏保");
    }else out[0]=0;
}
static void ui_label(Canvas *c,const char *id,Box b,const char *s,int size,const char *color,const char *align);
static void draw_panel(Desk *d,Canvas *c,DeskBatteryView battery){
    int panel=d->home.panel,i;Box box=popup(panel);char value[96];
    surface(c,box,15,c->palette->paper,c->palette->edge);
    if(panel==STREAM){
        const cJSON *config=dj_get(d->settings,"secondaryDisplay"),*sys=dj_get(d->data,"system");
        int wired=!strcmp(dj_str(config,"mode","wired"),"wired");
        const char *profile=dj_str(config,"profile","balanced");int fps=(int)dj_num(config,"fpsLimit",60);
        static const char *titles[]={"USB 有线","Wi-Fi 无线","原画","清晰","均衡","流畅","30","45","60","启动副屏"};
        static const char *profiles[]={"original","quality","balanced","fast"};
        label(c,"home-panel-title",(Box){60,501,265,35},"副屏设置",21,c->palette->ink,"left");
        label(c,NULL,(Box){384,501,267,35},"性能档位",21,c->palette->ink,"left");
        label(c,NULL,(Box){718,501,224,35},"连接状态",21,c->palette->ink,"left");
        segment(c,350,507,350,616,1,c->palette->track);segment(c,684,507,684,616,1,c->palette->track);
        for(i=0;i<10;i++){
            Box b=stream_target(i);char id[40];
            int active=i<2?(wired?i==0:i==1):i<6?!strcmp(profile,profiles[i-2]):i<9?fps==(i==6?30:i==7?45:60):1;
            surface(c,b,7,active?c->palette->pressed:c->palette->paper,d->home.option==i?c->palette->focus:c->palette->outline);
            snprintf(id,sizeof(id),"home-stream-option-%d",i);
            label(c,id,(Box){b.x,b.y+3,b.w,b.h-3},titles[i],i<6||i==9?18:16,c->palette->ink,"center");
        }
        label(c,NULL,(Box){384,584,84,30},"帧率上限",15,c->palette->muted,"left");
        int direct=d->direct.phase==DIRECT_READY;
        const char *ip=wifi_address(d);
        int online=!direct&&desk_lan_recent(&d->lan,ip,desk_millis());
        const char *network=!strcmp(ip,d->lan.address)?d->lan.station:"";
        const char *hint=wired?"USB 数据连接 · DSC 自动发送":direct?"P2P 直连 · " DIRECT_HOST:
            *network?network:*ip?ip:"请先连接 Wi-Fi";
        const char *status=wired?(dj_bool(sys,"usbConnected",0)?"USB 数据已连接":"等待 USB 数据连接"):
            direct?(d->direct.desktop_verified?"电脑已连接":"等待电脑直连"):!*ip?"未连接网络":
            online?"电脑已连接":"请确认电脑与屏幕同网";
        ui_label(c,"home-stream-hint",(Box){61,592,267,30},hint,15,c->palette->muted,"left");
        ui_label(c,"home-stream-status",(Box){718,537,244,32},status,16,c->palette->muted,"left");
        if(d->home.option==10)rect(c,stream_target(10),8,c->palette->selected);
        svg_icon(c,"x",(Box){957,504,17,17},c->palette->ink);
        return;
    }
    int level_panel=panel==BRIGHTNESS||panel==SOUND;
    ui_label(c,"home-panel-title",(Box){box.x+20,box.y+10,level_panel?74:box.w-40,42},controls[panel-1],21,c->palette->ink,"left");
    if(level_panel){
        int sound=panel==SOUND,cap=sound?100:brightness_cap_for(battery),low=sound?0:5;
        int level=sound?d->home.volume:brightness_at(d,cap);
        if(!sound&&d->home.gesture!=DRAG_BRIGHTNESS){
            d->home.slider_cap=cap;d->home.slider_source=(int)battery.source;
        }
        Box s=slider(box);
        if(cap<100){
            DeskPowerSource src=battery.source;
            const char *name=src==DESK_POWER_DATA?"DATA · ":src==DESK_POWER_BATTERY?"电池 · ":"当前";
            snprintf(value,sizeof value,"%s上限 %d%%",name,cap);
            ui_label(c,"home-brightness-limit",(Box){box.x+94,box.y+10,216,42},value,16,c->palette->muted,"center");
        }
        if(level<0)strcpy(value,"不可用");else snprintf(value,sizeof value,"%d%%",level);
        ui_label(c,sound?"home-volume-value":"home-brightness-value",(Box){box.x+box.w-94,box.y+10,74,42},value,20,c->palette->ink,"right");
        cJSON *n=node(c,"progress",sound?"home-volume-slider":"home-brightness-slider",s,level<0?c->palette->muted:c->palette->ink);
        cJSON_AddNumberToObject(n,"value",level<0?0:(level-low)/(100.-low));
        cJSON_AddStringToObject(n,"background",c->palette->track);
        cJSON_AddNumberToObject(n,"radius",4*c->scale);cJSON_AddNumberToObject(n,"knobRadius",SLIDER_KNOB_RADIUS*c->scale);
        if(!sound)slider_cap_tail(c,s,cap,"home-brightness-disabled",c->palette->paper);
        else{
            Box mic=sound_mic(box);
            rect(c,mic,15,c->palette->selected);
            ui_label(c,"home-sound-microphone",(Box){mic.x+9,mic.y,64,mic.h},"麦克风",16,c->palette->ink,"center");
            ui_label(c,"home-sound-mic-state",(Box){mic.x+72,mic.y,63,mic.h},d->audio_enabled?"已开启":"已关闭",16,c->palette->muted,"center");
        }
    }else if(panel==MODE){
        const HomeMode *items[HOME_MODE_COUNT];int n=mode_items(items);
        cJSON *focus=node(c,"rect","home-mode-focus",row_box(box,clamp(d->home.option,0,n-1)),c->palette->selected);
        cJSON_AddNumberToObject(focus,"radius",7*c->scale);
        cJSON_AddStringToObject(focus,"motion","selection");
        for(i=0;i<n;i++){
            Box r=row_box(box,i);r.x+=12;r.w-=24;
            if(!strcmp(items[i]->id,"home-mode-wireless")){
                const char *ip=wifi_address(d);
                const char *note=d->direct.phase==DIRECT_READY?"P2P 直连":!*ip?"未连接网络":
                    desk_lan_recent(&d->lan,ip,desk_millis())?"电脑已连接":"等待电脑";
                ui_label(c,"home-mode-lan",(Box){r.x+r.w-155,r.y,155,r.h},note,16,c->palette->muted,"right");
                r.w-=159;
            }
            ui_label(c,items[i]->id,r,items[i]->title,18,c->palette->ink,"left");
        }
        label(c,"home-mode-hint",(Box){box.x+22,box.y+box.h-33,box.w-44,28},"返回桌面：长按左上角，或连续长按滚轮两次",14,c->palette->muted,"left");
    }else{
        for(i=0;i<rows(panel);i++){
            Box r=row_box(box,i);rect(c,r,7,i==d->home.option?c->palette->selected:c->palette->paper);
            panel_text(d,panel,i,value);r.x+=12;r.w-=24;r.y+=7;label(c,NULL,r,value,18,c->palette->ink,"left");
        }
    }
}
static void portrait_neighbor(Desk *d,Canvas *c,const cJSON *ids,int index,int count,int right,HomeUpright p){
    const char *id=cJSON_GetArrayItem(ids,wrap(index+(right?1:-1),count))->valuestring;
    const DeskCard *card=desk_find(d,id);Box b=home_box(home_upright_link(p,right,count));
    surface(c,b,14,c->palette->paper,c->palette->edge);
    label(c,right?"home-next-hint":"home-prev-hint",(Box){b.x+22,b.y+13,b.w-44,33},right?"下一张":"上一张",17,c->palette->muted,"left");
    label(c,right?"home-next-name":"home-prev-name",(Box){b.x+22,b.y+49,b.w-44,50},card?dj_str(card->manifest,"name",id):id,26,c->palette->ink,"left");
}
#include "tiles.inc"
#include "pocket_ui.inc"
/* A local receiver surface, separate from the PC's wired/wireless profile. */
cJSON *desk_tv_scene(Desk *d){
    cJSON *scene=cJSON_CreateObject(),*status=desk_tv_snapshot(d);
    const HomePalette *p=!strcmp(dj_str(d->settings,"theme","dark"),"light")?&home_light:&home_dark;
    int portrait=d->height>d->width,extent=portrait?(int)lround(1024.*d->height/d->width):768;
    Canvas c={cJSON_AddArrayToObject(scene,"nodes"),d->width/1024.,d->height/(double)extent,0,0,NULL};
    c.palette=p;c.scale=fmin(c.sx,c.sy);
    cJSON_AddNumberToObject(scene,"width",d->width);cJSON_AddNumberToObject(scene,"height",d->height);
    cJSON_AddStringToObject(scene,"background",p->page);cJSON_AddStringToObject(scene,"id","wireless-tv");
    int ready=*dj_str(status,"address",""),playing=dj_bool(status,"playing",0),pending=dj_bool(status,"pending",0);
    int failed=(int)dj_num(status,"error",0),paused=dj_bool(status,"paused",0);
    const char *address=dj_str(status,"address",""),*matrix=desk_tv_code(d);
    const char *accent=p==&home_dark?"#85D7B7":"#096C51";
    const char *wstate=dj_str(status,"miracastState","off"),*whint=dj_str(status,"miracastHint","");
    int wireless=dj_bool(status,"miracast",0),discover=!strcmp(wstate,"listening");
    int waiting=wireless&&!discover;
    int busy=playing||pending;
    int header=portrait?111:90;
    label(&c,"tv-heading",(Box){43,28,520,46},d->direct.phase==DIRECT_READY?"无线投屏 · P2P 直连":"无线投屏",27,p->ink,"left");
    svg_icon(&c,"wifi",(Box){771,35,24,24},ready?accent:p->muted);
    label(&c,"tv-network",(Box){797,33,188,34},ready?address:"未连接 Wi-Fi",19,p->muted,"right");
    segment(&c,32,header,992,header,1,p->edge);
    if(!strcmp(wstate,"confirm")){
        int top=portrait?728:446,focus=dj_bool(status,"allowFocus",0);char text[96];
        snprintf(text,sizeof text,"设备 %s 请求投屏",dj_str(status,"miracastPeer",""));
        svg_icon(&c,"monitor",(Box){472,top-264,80,80},accent);
        label(&c,"mirror-ask",(Box){60,top-140,904,70},text,40,p->ink,"center");
        label(&c,"mirror-note",(Box){50,top-76,924,52},"仅允许本次连接，15 秒内未确认将自动取消",24,p->muted,"center");
        for(int i=0;i<2;i++){
            int x=222+304*i;
            cJSON *button=node(&c,"rect",i?"mirror-yes-box":"mirror-no-box",(Box){x,top,276,80},i==focus?p->ink:p->selected);
            cJSON_AddNumberToObject(button,"radius",22*c.scale);
            label(&c,i?"mirror-yes":"mirror-no",(Box){x,top+21,276,54},i?"允许":"取消",28,i==focus?p->page:p->ink,"center");
        }
        label(&c,"mirror-wheel",(Box){40,top+119,944,50},"轻触按钮，或转动滚轮选择后按下确认",22,p->muted,"center");
        cJSON_AddNumberToObject(scene,"mirrorPromptAngle",desk_rotation(d));
        cJSON_AddNumberToObject(scene,"mirrorPromptAt",(double)desk_millis());
        cJSON_Delete(status);return scene;
    }
    int left=portrait?122:76,top=portrait?184:213,unit=portrait?32:23;
    const char *title=waiting?"正在连接手机":discover&&!playing&&!pending&&(!ready||!failed)?"可在手机上搜索":playing?(paused?"已暂停":"正在播放"):pending?"正在缓冲":failed==2?"接收服务暂不可用":!ready?"等待连接 Wi-Fi":
        failed==4?"请降低清晰度":failed==5?"播放超时":failed==7?"视频解码停滞":failed?"无法播放此媒体":"等待投屏";
    const char *state=!wireless&&(!ready||failed)?(p==&home_dark?"#F3BA74":"#985406"):accent;
    rect(&c,(Box){left,top+unit/3,14,14},7,state);
    label(&c,"tv-state",(Box){left+28,top-3,600,52},title,unit,state,"left");
    label(&c,"tv-name",(Box){left-4,top+(portrait?51:40),portrait?780:530,128},dj_str(status,"name","DSC"),portrait?92:68,p->ink,"left");
    int step=top+(portrait?208:157);
    if(busy){
        int pos=dj_num(status,"positionMs",0)/1000,len=dj_num(status,"durationMs",0)/1000;char info[96];
        snprintf(info,sizeof info,"%02d:%02d  /  %02d:%02d      音量 %.0f%%",pos/60,pos%60,len/60,len%60,dj_num(status,"volume",0));
        int w=portrait?774:438;
        rect(&c,(Box){left,step+10,w,6},3,p->track);
        if(len&&pos)rect(&c,(Box){left,step+10,clamp((int)(w*(double)pos/len),1,w),6},3,accent);
        label(&c,"tv-progress",(Box){left,step+41,w,45},pending?"正在打开媒体…":info,unit,p->muted,"left");
    }else{
        const char *steps[2]={d->direct.phase==DIRECT_READY?"加入本屏的 DIRECT 网络":"手机与屏幕连接同一 Wi-Fi","打开播放器，点「投屏」选择此设备"};
        if(waiting){steps[0]="正在建立直连";steps[1]="请保持手机投屏页面打开";}
        else if(discover&&(!ready||!failed)){steps[0]="打开手机系统的「无线投屏」";steps[1]="选择上方设备，在本屏确认";}
        else if(failed==2){steps[0]="检查屏幕的无线网络";steps[1]="退出投屏，再重新进入";}
        else if(!ready){steps[0]="返回桌面，点「网络」连接 Wi-Fi";steps[1]="手机连接同一网络后再投屏";}
        else if(failed==4){steps[0]="在手机上选择 720p 或更低清晰度";steps[1]="重新投屏，无需退出此页";}
        else if(failed==6){steps[0]="播放器配置不可用";steps[1]="请重启屏幕后重试";}
        else if(failed==7){steps[0]="请切换到 H.264 或降低清晰度";steps[1]="重新投屏，无需退出此页";}
        else if(failed==5){steps[0]="检查手机和屏幕的网络连接";steps[1]="在播放器里重新投屏";}
        else if(failed){steps[0]="请换用 MP4、MP3 或 JPEG";steps[1]="在播放器里重新选择此设备";}
        for(int i=0;i<2;i++){
            int y=step+i*(portrait?79:59),side=portrait?47:35;
            rect(&c,(Box){left,y,side,side},side/2,p->selected);
            label(&c,NULL,(Box){left,y+(portrait?5:4),side,side},i?"2":"1",portrait?26:19,p->ink,"center");
            label(&c,NULL,(Box){left+side+15,y+2,portrait?718:492,51},steps[i],unit,p->ink,"left");
        }
    }
    int size=portrait?366:252,mid=portrait?512:791,y=portrait?646:188;
    if(!portrait)segment(&c,588,186,588,544,1,p->edge);
    if(ready&&matrix[0]){
        cJSON *code=node(&c,"rect","tv-code",(Box){mid-size/2,y,size,size},"#FFFFFF");
        cJSON_AddNumberToObject(code,"radius",17*c.scale);cJSON_AddStringToObject(code,"modules",matrix);
    }else{
        rect(&c,(Box){mid-size/2,y,size,size},17,p->paper);
        svg_icon(&c,ready?"monitor":"wifi",(Box){mid-48,y+size/2-48,96,96},p->muted);
    }
    const char *caption=matrix[0]?(d->direct.phase==DIRECT_READY?"扫码发送媒体":"扫码投屏"):wireless?"手机无线镜像":ready?"使用播放器投屏":"尚未连接";
    const char *note=matrix[0]?(busy?"在手机上控制播放":d->direct.phase==DIRECT_READY?"请先加入直连网络":"照片、视频、音乐或媒体链接"):wireless?"无需扫码或安装应用":ready?"在投屏列表中选择本屏":"联网后显示二维码";
    label(&c,"tv-scan",(Box){mid-202,y+size+21,404,54},caption,portrait?36:26,p->ink,"center");
    label(&c,"tv-hint",(Box){mid-202,y+size+(portrait?82:65),404,46},note,portrait?28:19,p->muted,"center");
    c.offset=extent-768;
    segment(&c,32,651,992,651,1,p->edge);
    svg_icon(&c,busy?"volume-2":"monitor",(Box){49,694,28,28},p->muted);
    label(&c,"tv-protocol",(Box){91,695,672,42},busy?"转动滚轮调音量，按下打开选项":*whint?whint:wireless?"Miracast 镜像   ·   按滚轮打开选项":"DLNA 播放器   ·   DSC 手机镜像   ·   按滚轮打开选项",20,p->muted,"left");
    cJSON *options=node(&c,"rect","tv-options-box",(Box){792,679,192,58},p->selected);
    cJSON_AddNumberToObject(options,"radius",16*c.scale);
    cJSON_AddNumberToObject(scene,"tvOptionsAngle",desk_rotation(d));
    label(&c,"tv-options",(Box){792,693,192,42},"投屏选项",22,p->ink,"center");
    cJSON_Delete(status);return scene;
}
cJSON *desk_home_scene(Desk *d){
    cJSON *scene=cJSON_CreateObject(),*ids=desk_card_order(d);
    Canvas c={cJSON_AddArrayToObject(scene,"nodes"),d->width/1024.,d->height/768.,0,0,NULL};
    HomeSkin skin;c.palette=home_skin(d,&skin);c.radius=skin.radius;
    c.actions=cJSON_AddArrayToObject(scene,"actions");
    int count=cJSON_GetArraySize(ids),index=active_index(ids,dj_str(d->settings,"activeCardId","")),i;
    int upright=d->height>d->width;HomeUpright p=home_upright(d->width,d->height);
    if(upright)c.sy=c.sx;
    c.scale=fmin(c.sx,c.sy);d->home.audio_visible=0;
    cJSON_AddNumberToObject(scene,"width",d->width);cJSON_AddNumberToObject(scene,"height",d->height);cJSON_AddStringToObject(scene,"background",c.palette->page);
    rect(&c,(Box){34,60,19,3},1,c.palette->focus);
    label(&c,"home-brand",(Box){34,22,68,48},"DSC",27,c.palette->ink,"left");
    DeskBatteryView battery=desk_battery_view();
    int fitted=battery.state!=DESK_BATTERY_NONE;
    int shift=fitted?BATTERY_CENTER_SHIFT:0;
    {
        struct tm local;char date[80]="等待时间同步",time_text[16]="--:--";
        static const char *week[]={"日","一","二","三","四","五","六"};
        if(desk_local_time(dj_str(d->settings,"timeZone","UTC"),d->display.wall,&local,NULL)){
            snprintf(date,sizeof(date),"%d 年 %d 月 %d 日  ·  星期%s",local.tm_year+1900,local.tm_mon+1,local.tm_mday,week[local.tm_wday]);
            snprintf(time_text,sizeof(time_text),"%02d:%02d",local.tm_hour,local.tm_min);
        }
        label(&c,"home-header-date",(Box){112,32,430-shift,34},date,18,c.palette->muted,"left");
        if(fitted)cJSON_AddBoolToObject(scene,"batteryHeader",1);
        label(&c,"home-header-time",fitted?(Box){773,26,77,43}:(Box){752,22,172,48},time_text,fitted?24:27,c.palette->ink,"right");
    }
    int grid=grid_mode(d)&&count>0;
    d->home.notice_revision=d->notice_revision;
    char inbox[24]="通知";
    if(d->unread)snprintf(inbox,sizeof(inbox),"通知 %u",(unsigned)d->unread);
    svg_icon(&c,"bell",(Box){568-shift,33,23,23},d->unread?c.palette->focus:c.palette->muted);
    label(&c,"home-notifications",(Box){599-shift,31,70,36},inbox,18,c.palette->ink,"left");
    rect(&c,(Box){670-shift,34,1,23},0,c.palette->outline);
    svg_icon(&c,"layout-grid",(Box){688-shift,34,21,21},c.palette->muted);
    label(&c,"home-controls",(Box){718-shift,31,92,36},"控制中心",18,c.palette->ink,"left");
    icon(&c,NETWORK,fitted?header_data_wifi.x+header_data_wifi.w/2:973,43,*wifi_address(d)?c.palette->ink:c.palette->offline);
    if(fitted)power_header(&c,&battery,strcmp(dj_str(d->settings,"theme","dark"),"light")!=0);
    if(*d->home.notice)label(&c,"home-notice",(Box){100,86,824,56},d->home.notice,17,c.palette->muted,"center");
    c.serial=300;
    cJSON_AddNumberToObject(scene,"deckStart",cJSON_GetArraySize(c.nodes));
    if(grid){
        TilePlan plan=tile_plan(d,ids,upright?p.footer:0);
        cJSON_AddBoolToObject(scene,"grid",1);
        /* A finger hides the ring, but the next wheel step still has an
         * origin. Only visible focus participates in the page raster key. */
        if(!d->home.dock&&index>=0&&index<plan.count){
            int cursor=plan.t[index].slot+1;
            cJSON_AddNumberToObject(scene,"gridCursor",cursor);
            if(!d->touch_navigation)cJSON_AddNumberToObject(scene,"gridFocus",cursor);
        }
        tile_draw(d,&c,ids,&plan,index);
        index=plan.page;count=plan.pages;c.offset=upright?p.footer:0;
    }else{
    if(!upright&&count>2){surface(&c,home_box(home_side_rect(0,1)),18,c.palette->paper,c.palette->hairline);
        preview(d,&c,desk_find(d,cJSON_GetArrayItem(ids,wrap(index-1,count))->valuestring),home_box(home_side_rect(0,0)),0);}
    if(!upright&&count>1){surface(&c,home_box(home_side_rect(1,1)),18,c.palette->paper,c.palette->hairline);
        preview(d,&c,desk_find(d,cJSON_GetArrayItem(ids,wrap(index+1,count))->valuestring),home_box(home_side_rect(1,0)),0);}
    Box front=upright?home_box(home_upright_face(p)):front_box(d);surface(&c,front,c.radius,c.palette->paper,c.palette->edge);
    preview(d,&c,count?desk_find(d,cJSON_GetArrayItem(ids,index)->valuestring):NULL,front,1);
    if(upright){
        if(count>2)portrait_neighbor(d,&c,ids,index,count,0,p);
        if(count>1)portrait_neighbor(d,&c,ids,index,count,1,p);
        c.offset=p.footer;
    }
    }
    cJSON_AddNumberToObject(scene,"deckEnd",cJSON_GetArraySize(c.nodes));
    cJSON_AddNumberToObject(scene,"pagerIndex",index);
    cJSON_AddNumberToObject(scene,"pagerCount",count);
    c.serial=600;
    if(d->home.panel!=STREAM&&count>1&&count<=PAGER_LIMIT)for(i=0;i<count;i++){
        Box hit=page_target(count,i);int width=i==index?22:6;
        rect(&c,(Box){hit.x+(hit.w-width)/2,HOME_PAGER_Y-3,width,6},3,i==index?c.palette->focus:c.palette->dot);
    }
    if(d->home.panel!=STREAM&&count>PAGER_LIMIT){char pos[32];snprintf(pos,sizeof(pos),"%d / %d",index+1,count);label(&c,NULL,(Box){387,HOME_PAGER_Y-19,250,38},pos,16,c.palette->muted,"center");}
    if(!grid)draw_glance(d,&c);
    cJSON_AddNumberToObject(scene,"dockStart",cJSON_GetArraySize(c.nodes));c.serial=900;
    cJSON_AddNumberToObject(scene,"dockSelection",d->home.dock);
    surface(&c,dock,c.radius,c.palette->dock,c.palette->hairline);
    {
        Box b=cell(dock_index(d->home.dock));
        cJSON *focus=node(&c,"rect","home-dock-focus",(Box){b.x+5,b.y+5,b.w-10,b.h-10},c.palette->selected);
        cJSON_AddNumberToObject(focus,"radius",(c.radius-5)*c.scale);cJSON_AddNumberToObject(focus,"opacity",d->home.dock?1:0);
    }
    for(i=0;i<7;i++){
        Box b=cell(i);int cx=b.x+b.w/2;
        icon(&c,panels[i],cx,b.y+24,c.palette->ink);
        label(&c,NULL,(Box){b.x,b.y+44,b.w,30},controls[panels[i]-1],18,c.palette->ink,"center");
    }
    cJSON_AddNumberToObject(scene,"sheetStart",cJSON_GetArraySize(c.nodes));c.serial=1200;
    if(d->home.panel)draw_panel(d,&c,battery);
    cJSON_Delete(ids);return scene;
}

static int save_field(Desk *d,const char *key,cJSON *value,char *error){
    cJSON *settings=dj_clone(d->settings);int ok;
    dj_set(settings,key,value);ok=desk_save_settings(d,settings,error);cJSON_Delete(settings);return ok;
}
static int select_card(Desk *d,const cJSON *ids,int index,char *error){
    const cJSON *id=cJSON_GetArrayItem(ids,index);
    if(!id)return 1;
    d->home.dock=0;d->home.panel=0;
    if(!strcmp(id->valuestring,dj_str(d->settings,"activeCardId","")))return desk_render(d,error);
    /* Selection is not a mode or backlight change. Publish the target now,
     * checkpoint only after the last gesture, never during the transition. */
    if(strcmp(dj_str(d->settings,"mode","cards"),"cards"))return save_field(d,"activeCardId",cJSON_CreateString(id->valuestring),error);
    uint64_t now=desk_millis();d->selection_events++;
    snprintf(d->selection_id,sizeof(d->selection_id),"%s",id->valuestring);
    dj_set(d->settings,"activeCardId",cJSON_CreateString(d->selection_id));
    d->selection_due=now+650;
    d->next_carousel=now+(uint64_t)dj_num(d->settings,"carouselSeconds",20)*1000;
    return desk_render(d,error);
}
/* The temporary output gain of a player is not the master slider value. */
static int speaker_start(Desk *d,char *error){
    int master=(int)dj_num(d->settings,"speakerVolume",-1);
    if(master<0&&!desk_speaker_level(-1,&master,error))return 0;
    d->home.volume=clamp(master,0,100);return 1;
}
static int set_speaker_volume(Desk *d,int requested,char *error){
    int level=clamp(requested,0,100),actual;
    if(!desk_tv_owns_volume(d)&&!desk_speaker_level(level,&actual,error))return 0;
    d->home.volume=level;return 1;
}
/* Publish one logical percentage to both widgets before applying the DAC
 * preview. Only release persists it. A failed preview never leaves a fake
 * percentage on screen or changes the saved preference. */
static int speaker_preview(Desk *d,int center,int level,char *error){
    int old=d->home.volume;
    if(level==old)return 1;
    d->home.volume=level;
    if(desk_renderer_slider(d,center?"center-volume-slider":"home-volume-slider",
            center?"center-volume-value":"home-volume-value",level/100.,level,error)&&
       set_speaker_volume(d,level,error))return 1;
    char ignored[DESK_ERR];d->home.volume=old;desk_render(d,ignored);return 0;
}
static int page_step(Desk *d,int delta,char *error){
    cJSON *ids=desk_card_order(d);int n=cJSON_GetArraySize(ids),ok=1;
    d->home.direction=delta<0?-1:1;
    if(n){int i=active_index(ids,dj_str(d->settings,"activeCardId",""));
        ok=select_card(d,ids,grid_mode(d)?desk_grid_step(d,ids,i,delta):wrap(i+delta,n),error);}
    cJSON_Delete(ids);return ok;
}
#include "settings_ui.inc"
static int open_panel(Desk *d,int panel,char *error){
    if(panel==SETTINGS||panel==NETWORK)return ui_open(d,panel==NETWORK,error);
    if(d->home.panel&&d->home.panel!=panel){
        /* Retire the previous floating panel before growing the next one. The
         * renderer coalesces a rapid second tap while this close is in flight. */
        d->home.panel=0;d->home.brightness=0;
        if(!desk_render(d,error))return 0;
    }
    d->home.brightness=0;d->home.dock=panel;d->home.option=panel==STREAM?9:0;
    d->home.panel=d->home.panel==panel?0:panel;
    if(d->home.panel==SOUND){
        char ignored[DESK_ERR];if(!speaker_start(d,ignored))d->home.volume=-1;
    }
    return desk_render(d,error);
}
static int activate_row(Desk *d,int row,char *error){
    int panel=d->home.panel,ok;
    if(row<0||(panel!=MODE&&row>=rows(panel)))return 1;
    if(panel==STREAM){
        static const char *mode[]={"wired","wireless"},*profile[]={"original","quality","balanced","fast"};
        if(row==10){d->home.panel=0;return desk_render(d,error);}
        if(row==9){
            char mode_name[16];snprintf(mode_name,sizeof(mode_name),"%s",dj_str(dj_get(d->settings,"secondaryDisplay"),"mode","wired"));
            d->home.panel=d->home.dock=0;
            ok=save_field(d,"mode",cJSON_CreateString(mode_name),error);
            if(!ok)d->home.panel=d->home.dock=STREAM;
        }else{
            cJSON *config=dj_clone(dj_get(d->settings,"secondaryDisplay"));
            if(row<2)dj_set(config,"mode",cJSON_CreateString(mode[row]));
            else if(row<6)dj_set(config,"profile",cJSON_CreateString(profile[row-2]));
            else dj_set(config,"fpsLimit",cJSON_CreateNumber(row==6?30:row==7?45:60));
            ok=save_field(d,"secondaryDisplay",config,error);
        }
    }else if(panel==MODE){
        const HomeMode *items[HOME_MODE_COUNT];
        if(row>=mode_items(items))return 1;
        const HomeMode *item=items[row];
        d->home.panel=d->home.dock=0;
        ok=item->open?item->open(d,error):save_field(d,"mode",cJSON_CreateString(item->setting),error);
        if(ok&&item->open)return 1;
        if(!ok)d->home.panel=d->home.dock=MODE;
    }else if(panel==SOUND){
        cJSON *v=cJSON_CreateObject();
        cJSON_AddBoolToObject(v,"enabled",!d->audio_enabled);cJSON_AddStringToObject(v,"device",d->audio_device);
        cJSON_AddNumberToObject(v,"channel",d->audio_channel);cJSON_AddNumberToObject(v,"gain",d->audio_gain);
        ok=desk_audio_save(d,v,error);cJSON_Delete(v);
    }else if(panel==SAVER){
        if(row){
            d->home.panel=0;d->home.dock=0;
            return desk_display_action(d,panel_sleep_off(d)?"off":"sleep",error);
        }
        cJSON *next=dj_clone(d->settings),*idle=dj_get(next,"idleClock");
        dj_set(idle,"enabled",cJSON_CreateBool(!dj_bool(idle,"enabled",0)));ok=desk_save_settings(d,next,error);cJSON_Delete(next);
    }else return 1;
    if(!ok){char ignored[DESK_ERR];snprintf(d->home.notice,sizeof(d->home.notice),"%s",error);desk_render(d,ignored);return 0;}
    return desk_render(d,error);
}
/* Use the actual rendered pill bounds: a portrait tile can be letterboxed. */
static int pocket_card_hit(Desk *d,double x,double y,int height){
    const cJSON *pill=usage_node(d->frame,"home-pocket-pill");if(!pill)return 0;
    double dx=x*dj_num(d->frame,"width",0)/HOME_W-dj_num(pill,"x",0);
    double dy=y*dj_num(d->frame,"height",0)/height-dj_num(pill,"y",0);
    return dx>=0&&dy>=0&&dx<dj_num(pill,"width",0)&&dy<dj_num(pill,"height",0);
}
static int pocket_card_active(Desk *d){
    DeskCard *c=desk_find(d,"pocket");return c&&c->builtin&&c->enabled&&!strcmp(dj_str(d->settings,"activeCardId",""),"pocket");
}
int desk_home_key(Desk *d,const char *key,int delta,char *error){
    DeskHome *h=&d->home;int n,index,ok=1;
    /* An encoder gesture takes ownership before changing the visible page.
     * A late finger release must not activate a control on the new page. */
    if(h->pressed&&!desk_home_touch(d,"cancel",0,0,error))return 0;
    h->notice[0]=0;
    if(!strcmp(key,"back")){
        if(h->panel)h->panel=0;
        else h->dock=h->dock?0:MODE;
        h->brightness=0;h->pressed=0;return desk_render(d,error);
    }
    if(!strcmp(key,"click")){
        if(h->panel){
            if(h->panel==BRIGHTNESS||h->panel==SOUND){h->panel=0;return desk_render(d,error);}
            return activate_row(d,h->option,error);
        }
        if(h->dock)return open_panel(d,h->dock,error);
        cJSON *ids=desk_card_order(d);int any=cJSON_GetArraySize(ids)>0;cJSON_Delete(ids);
        if(any&&pocket_card_active(d))return pocket_from_card(d,0,error);
        if(any){desk_card_open(d,desk_find(d,dj_str(d->settings,"activeCardId","")));d->focused=1;h->option=0;}
        else h->dock=MODE;
        return desk_render(d,error);
    }
    if(strcmp(key,"rotate")||!delta)return 1;
    if(h->panel){
        if(h->panel==BRIGHTNESS||h->panel==SOUND){
            int sound=h->panel==SOUND;
            if(sound&&h->volume<0&&!desk_speaker_level(-1,&h->volume,error))return 0;
            DeskBatteryView battery=desk_battery_view();
            int cap=sound?100:brightness_cap_for(battery),current=sound?h->volume:brightness_at(d,cap);
            int next=clamp(current+clamp(delta,-20,20)*5,sound?0:5,cap);
            /* A detent at the ceiling must not overwrite a higher POWER preference. */
            if(next==current)return sound||!slider_power_changed(h,battery)||desk_render(d,error);
            return save_field(d,sound?"speakerVolume":"brightness",cJSON_CreateNumber(next),error);
        }
        n=rows(h->panel);
        if(n)h->option=wrap(h->option+delta,n);
    }else{
        cJSON *ids=desk_card_order(d);n=cJSON_GetArraySize(ids);
        index=h->dock?n+dock_index(h->dock):active_index(ids,dj_str(d->settings,"activeCardId",""));
        index=grid_mode(d)?tile_wheel(d,ids,index,delta):wrap(index+delta,n+7);
        if(index<n){h->direction=delta<0?-1:1;ok=select_card(d,ids,index,error);cJSON_Delete(ids);return ok;}
        h->dock=panels[index-n];cJSON_Delete(ids);
    }
    return desk_render(d,error);
}
static int tap(Desk *d,double x,double y,const HomeUpright *portrait,char *error){
    DeskHome *h=&d->home;int i;
    if(d->focused){
        if(cJSON_GetArraySize(dj_get(d->frame,"actions"))){
            int handled=desk_card_touch(d,x/HOME_W,y/HOME_H,error);
            /* Action-aware pages own their touch map. Empty space must never
             * activate the wheel's focused save/delete button. */
            return handled>=0;
        }
        /* Same physical area as the return button painted by the renderer. */
        double w=d->width,hgt=d->height,rot=desk_rotation(d);
        if(rot==90||rot==270){w=d->height;hgt=d->width;}
        double scale=fmax(.75,w/1024.);
        if(x*w/HOME_W<154*scale&&y*hgt/HOME_H>=hgt-56*scale){
            d->focused=0;d->home.dock=0;return desk_render(d,error);
        }
        int handled=desk_card_touch(d,x/HOME_W,y/HOME_H,error);if(handled)return handled>0;
        cJSON *ev=dj_parse("{\"type\":\"click\"}");int ok=desk_event(d,ev,error);cJSON_Delete(ev);return ok;
    }
    double absolute_y=y;
    int fitted=dj_bool(d->frame,"batteryHeader",0);
    int shift=fitted?BATTERY_CENTER_SHIFT:0;
    if(y<82&&x>=558-shift&&x<806-shift)return center_open(d,x<670-shift,error);
    if(fitted&&inside(header_battery,x,y))return ui_battery_open(d,error);
    if(fitted?inside(header_data_wifi,x,y):(x>=935&&x<=1016&&y<82))return ui_open(d,1,error);
    if(portrait)y-=portrait->footer;
    if(inside(dock,x,y))for(i=0;i<7;i++)if(inside(cell(i),x,y))return open_panel(d,panels[i],error);
    if(h->panel){
        Box b=popup(h->panel);
        if(inside(b,x,y)){
            if(h->panel==STREAM){
                for(i=0;i<11;i++){
                    Box hit=stream_target(i);if(hit.h<44){hit.y-=(44-hit.h)/2;hit.h=44;}
                    if(inside(hit,x,y)){h->option=i;return activate_row(d,i,error);}
                }
                return 1;
            }
            if(h->panel==SOUND){
                Box mic=sound_mic(b);
                if(inside(mic,x,y)&&inside(mic,h->down_x,h->down_y-(portrait?portrait->footer:0))){
                    h->option=0;return activate_row(d,0,error);
                }
                return 1;
            }
            for(i=0;i<rows(h->panel);i++)if(inside(row_box(b,i),x,y)){h->option=i;return activate_row(d,i,error);}
            return 1;
        }
        h->panel=0;h->dock=0;return desk_render(d,error);
    }
    if(grid_mode(d)){
        cJSON *ids=desk_card_order(d);TilePlan plan=tile_plan(d,ids,portrait?portrait->footer:0);
        int hit=tile_at(&plan,x,absolute_y),ok=1;
        if(hit>=0&&!strcmp(cJSON_GetArrayItem(ids,hit)->valuestring,"pocket")){
            DeskCard *game=desk_find(d,"pocket");
            if(game&&game->builtin){
                int resume=pocket_card_hit(d,x,absolute_y,portrait?portrait->height:HOME_H);
                ok=select_card(d,ids,hit,error);cJSON_Delete(ids);
                return ok&&pocket_from_card(d,resume,error);
            }
        }
        if(hit>=0&&!strcmp(cJSON_GetArrayItem(ids,hit)->valuestring,"ai-usage")){
            int result=tile_period_touch(d,x,absolute_y,error);
            if(result){cJSON_Delete(ids);return result>0;}
        }
        if(hit>=0){desk_card_open(d,desk_find(d,cJSON_GetArrayItem(ids,hit)->valuestring));d->focused=1;h->option=0;ok=select_card(d,ids,hit,error);if(!ok)d->focused=0;}
        else if(plan.pages<=PAGER_LIMIT)for(i=0;i<plan.pages;i++)if(i!=plan.page&&inside(page_target(plan.pages,i),x,y)){
            h->direction=i<plan.page?-1:1;ok=select_card(d,ids,tile_page(&plan,i),error);break;
        }
        cJSON_Delete(ids);return ok;
    }
    if(pocket_card_active(d)&&pocket_card_hit(d,x,absolute_y,portrait?portrait->height:HOME_H))return pocket_from_card(d,1,error);
    int handled=desk_card_touch(d,x/HOME_W,absolute_y/(portrait?portrait->height:HOME_H),error);if(handled)return handled>0;
    if(portrait){
        if(inside(home_box(home_upright_face(*portrait)),x,absolute_y)){h->dock=0;return desk_home_key(d,"click",0,error);}
        cJSON *ids=desk_card_order(d);int count=cJSON_GetArraySize(ids);cJSON_Delete(ids);
        if(count>2&&inside(home_box(home_upright_link(*portrait,0,count)),x,absolute_y))return page_step(d,-1,error);
        if(count>1&&inside(home_box(home_upright_link(*portrait,1,count)),x,absolute_y))return page_step(d,1,error);
    }
    if(!portrait&&inside(front_box(d),x,y)){h->dock=0;return desk_home_key(d,"click",0,error);}
    Box left=home_box(home_side_rect(0,0)),right=home_box(home_side_rect(1,0));
    if(!portrait&&(inside(left,x,y)||inside(right,x,y))){
        cJSON *ids=desk_card_order(d);int count=cJSON_GetArraySize(ids);cJSON_Delete(ids);
        if((inside(left,x,y)&&count>2)||(inside(right,x,y)&&count>1))return page_step(d,inside(left,x,y)?-1:1,error);
    }
    if(y>=HOME_PAGER_Y-PAGER_STEP/2&&y<HOME_PAGER_Y+PAGER_STEP/2){
        cJSON *ids=desk_card_order(d);int count=cJSON_GetArraySize(ids),ok=1;
        if(count>1&&count<=PAGER_LIMIT)for(i=0;i<count;i++)if(inside(page_target(count,i),x,y)){
            int index=active_index(ids,dj_str(d->settings,"activeCardId",""));
            if(i!=index){h->direction=i<index?-1:1;ok=select_card(d,ids,i,error);}
            break;
        }
        cJSON_Delete(ids);return ok;
    }
    return 1;
}
static int slider_value(const DeskHome *h,double x){
    Box s=slider(popup(h->panel));int sound=h->panel==SOUND,low=sound?0:5;
    return clamp(low+(int)lround((x-s.x)*(100.-low)/s.w),low,sound?100:h->slider_cap);
}
int desk_home_dragging_slider(const Desk *d){
    const DeskHome *h=&d->home;
    if(d->settings_ui&&((SettingsUI*)d->settings_ui)->level)return h->pressed;
    return !d->focused && h->pressed &&
        ((h->panel==BRIGHTNESS && h->gesture==DRAG_BRIGHTNESS) ||
         (h->panel==SOUND && h->gesture==DRAG_VOLUME));
}
/* Cancel only gestures whose underlying setting actually changed. A network
 * update must not turn a stale release into a second settings transaction. */
void desk_home_slider_sync(Desk *d,const cJSON *next){
    if(!desk_home_dragging_slider(d))return;
    DeskHome *h=&d->home;SettingsUI *u=d->settings_ui;
    int volume=u?u->level==2:h->gesture==DRAG_VOLUME;
    const char *key=volume?"speakerVolume":"brightness";
    int old=(int)dj_num(d->settings,key,-1),value=(int)dj_num(next,key,-1);
    int leaving=strcmp(dj_str(next,"mode","cards"),"cards")!=0;
    if(old==value&&!leaving)return;
    if(volume){
        if(old==value){
            char ignored[DESK_ERR];int start=u?u->level_start:h->volume_start;
            if(start>=0)set_speaker_volume(d,start,ignored);
        }
        /* The committing transaction already applied a new DAC value. */
    }else{
        h->brightness=value;desk_display_poll(d);h->brightness=0;
    }
    if(u)u->level=0;
    h->pressed=h->gesture=0;
}
static int move_slider(Desk *d,double x,uint64_t now,char *error){
    DeskHome *h=&d->home;
    if(h->panel==BRIGHTNESS){
        int level=slider_value(h,x),previous=brightness_at(d,h->slider_cap);
        h->brightness=level;
        desk_display_input_at(d,now,time(NULL));
        if(level==previous)return 1;
        return desk_renderer_slider(d,"home-brightness-slider","home-brightness-value",(level-5)/95.,level,error);
    }
    int level=slider_value(h,x);
    desk_display_input_at(d,now,time(NULL));
    return speaker_preview(d,0,level,error);
}
static int begin_deck_drag(Desk *d,char *error){
    DeskHome *h=&d->home;
    h->gesture=4;
    if(!h->panel&&!h->dock)return 1;
    h->dock=h->panel=h->option=0;
    return desk_render(d,error);
}
int desk_home_control(Desk *d,char *error){
    if(!d->home.enabled||d->settings_ui||d->pocket||d->screen_terminal||d->tv||d->cast_sequence||d->clock_notice_visible||d->focused||
       d->display.state!=DESK_DISPLAY_ACTIVE||strcmp(dj_str(d->settings,"mode","cards"),"cards"))return 0;
    d->home.last_tap=0;d->home.panel=d->home.dock=0;
    desk_display_input_at(d,desk_millis(),time(NULL));
    return center_open(d,0,error);
}
int desk_home_touch(Desk *d,const char *phase,double px,double py,char *error){
    DeskHome *h=&d->home;double x=px,y=py,dx,dy;uint64_t now=desk_millis();int rotation,kind;
    if(!isfinite(px)||!isfinite(py)||px<0||px>1||py<0||py>1||
       (strcmp(phase,"down")&&strcmp(phase,"move")&&strcmp(phase,"up")&&strcmp(phase,"cancel"))){
        snprintf(error,DESK_ERR,"Invalid touch phase or normalized coordinates");return 0;
    }
    rotation=!strcmp(dj_str(d->settings,"mode","cards"),"cards")?desk_rotation(d):0;
    desk_rotation_inverse(rotation,&x,&y);
    desk_renderer_touch_cue(d,phase,x,y);
    if(d->settings_ui&&!d->clock_notice_visible){
        int slider_result=center_touch(d,phase,x,y,now,error);
        if(slider_result>=0)return slider_result;
    }
    int over_stream=1;if(strcmp(dj_str(d->settings,"mode","cards"),"cards"))over_stream=dsc_stream_unproject(d->legacy_rotation,&x,&y);
    int fw=(int)dj_num(d->frame,"width",HOME_W),fh=(int)dj_num(d->frame,"height",HOME_H);
    int upright=fw>0&&fh>fw&&!d->focused&&!d->screen_terminal&&!strcmp(dj_str(d->settings,"mode","cards"),"cards");
    HomeUpright p=home_upright(fw>0?fw:HOME_W,fh);
    int deck_top=upright?p.top:HOME_DECK_TOP,deck_bottom=upright?p.links+p.link_h:HOME_DECK_BOTTOM;
    int grid=dj_bool(d->frame,"grid",0)&&!d->focused;
    if(grid){deck_top=88;deck_bottom=600+(upright?p.footer:0);}
    x*=HOME_W;y*=upright?p.height:HOME_H;
    if(d->screen_terminal)return desk_screen_terminal_touch(d,phase,x,y,error);
    if(!strcmp(phase,"cancel")){
        desk_scroll_input(d,phase,0,0,now);
        if(h->gesture==DRAG_MUSIC){
            h->pressed=h->gesture=0;desk_music_scrub(d,phase,0,0);return desk_render(d,error);
        }
        if(h->pressed&&h->gesture==3)desk_legacy_touch(d,4,px,py);
        if(h->pressed&&h->gesture==DRAG_VOLUME){
            h->pressed=h->gesture=0;
            if(h->volume_start>=0&&!set_speaker_volume(d,h->volume_start,error))return 0;
            return desk_render(d,error);
        }
        int dirty=h->brightness>0,editing=h->gesture==9;h->pressed=0;h->gesture=0;
        if(editing)return desk_render(d,error);
        desk_renderer_home_drag(d,0);
        if(dirty){restore_brightness(d);return desk_render(d,error);}
        return 1;
    }
    /* A new pointer can take over after a missed UP. Restore the unfinished
     * preview before taking a fresh starting value for the next drag. */
    if(!strcmp(phase,"down")){
        if(desk_home_dragging_slider(d)&&!desk_home_touch(d,"cancel",px,py,error))return 0;
        if(h->gesture==4){h->pressed=0;desk_renderer_home_drag(d,0);}
        h->pressed=1;h->drop_moved=0;h->down_x=x;h->down_y=y;h->down_ms=now;h->notice[0]=0;h->brightness=0;h->gesture=0;
        if(strcmp(dj_str(d->settings,"mode","cards"),"cards")){
            h->gesture=over_stream?(x<48&&y<48?7:3):5;
            if(h->gesture==3)desk_legacy_touch(d,1,px,py);
            return 1;
        }
        d->touch_navigation=1;
        if(desk_display_input_at(d,now,time(NULL))){h->gesture=1;return desk_render(d,error);}
        if(d->focused&&desk_scroll_input(d,phase,0,0,now))return 1;
        if(d->focused&&!h->panel&&!d->settings_ui&&d->music&&desk_music_scrub(d,phase,x/HOME_W,y/HOME_H)){
            h->gesture=DRAG_MUSIC;return desk_render(d,error);
        }
        if(!d->focused&&!h->panel&&y>=deck_top&&y<deck_bottom)desk_renderer_deck_press(d);
        if(!d->focused&&(h->panel==BRIGHTNESS||h->panel==SOUND)&&inside(slider_hit_area(h->panel),x,y-(upright?p.footer:0))){
            if(h->panel==SOUND){
                if(h->volume<0&&!desk_speaker_level(-1,&h->volume,error)){h->pressed=0;return 1;}
                h->volume_start=h->volume;
            }else if(slider_power_changed(h,desk_battery_view())){
                /* Refresh a stale track before accepting a new gesture. */
                if(!desk_render(d,error)){h->pressed=0;return 0;}
            }
            h->gesture=h->panel==BRIGHTNESS?DRAG_BRIGHTNESS:DRAG_VOLUME;
            return move_slider(d,x,now,error);
        }
        return 1;
    }
    if(!h->pressed)return 1;
    if(h->gesture==DRAG_BRIGHTNESS&&slider_power_changed(h,desk_battery_view())){
        h->pressed=h->gesture=0;restore_brightness(d);return desk_render(d,error);
    }
    if(h->gesture==DRAG_MUSIC){
        int draw=desk_music_scrub(d,phase,x/HOME_W,y/HOME_H);
        if(!strcmp(phase,"up"))h->pressed=h->gesture=0;
        return !draw||desk_render(d,error);
    }
    dx=x-h->down_x;dy=y-h->down_y;
    if(d->focused&&desk_scroll_input(d,phase,dx,dy,d->touch_sample_at?d->touch_sample_at:now))return 1;
    /* A panel can overlap the bottom of the deck. Only the contact origin
     * decides who owns it; crossing the panel edge never changes capture. */
    int from_deck=!d->focused&&h->down_y>=deck_top&&h->down_y<deck_bottom&&
        (!h->panel||!inside(popup(h->panel),h->down_x,h->down_y-(upright?p.footer:0)));
    if(grid&&from_deck&&!h->panel&&(h->gesture==9||(!h->gesture&&now-h->down_ms>=500))){
        int footer=upright?p.footer:0;
        int target=tile_target((int)dj_num(d->frame,"pagerIndex",0),footer,x,y);
        if(fabs(dx)>22||fabs(dy)>22)h->drop_moved=1;
        /* Pointer samples only need a hit test. Rebuild the plan at commit. */
        if(strcmp(phase,"up")){
            if(h->gesture==9&&h->drop_target==target)return 1;
            h->gesture=9;h->drop_target=target;return desk_render(d,error);
        }
        h->pressed=h->gesture=0;
        cJSON *ids=desk_card_order(d);TilePlan plan=tile_plan(d,ids,footer);
        int src=tile_at(&plan,h->down_x,h->down_y),ok;
        if(!h->drop_moved)ok=grid_open(d,src,error);
        else if(src>=0&&target>=0&&tile_anchor(target,plan.t[src].shape)!=tile_number(&plan.t[src])){
            tile_move(&plan,src,target,plan.t[src].shape,footer);
            ok=tile_save(d,ids,&plan,upright,src,error);
        }else ok=desk_render(d,error);
        cJSON_Delete(ids);return ok;
    }
    if(!strcmp(phase,"move")){
        if(h->gesture==3){desk_legacy_touch(d,2,px,py);return 1;}
        if(desk_home_dragging_slider(d))return move_slider(d,x,now,error);
        if((h->gesture==0||h->gesture==4)&&from_deck){
            /* Start following before committing a swipe. Leave the wider tap
             * tolerance in place on controls and when a sheet is open. */
            if(h->gesture==4||(fabs(dx)>=(h->panel?12:6)&&fabs(dx)>fabs(dy)*1.35)){
                double distance=fabs(dx);
                /* The grid pans adjacent pages; the single-card deck has narrower
                 * margins. Ease into the edges without a hard stop on reversal. */
                if(grid&&dj_num(d->frame,"pagerCount",1)>1){
                    if(distance>880)distance=880+(distance-880)*.6;
                }else if(distance>172)distance=172+76*(distance-172)/(76+distance-172);
                if(!begin_deck_drag(d,error))return 0;
                desk_renderer_home_drag(d,copysign(distance,dx));
            }else if(h->gesture==0&&(fabs(dx)>18||fabs(dy)>18))h->gesture=5;
        }
        /* A drag that returns to its starting point must not click a control. */
        if((h->gesture==0||h->gesture==6)&&d->focused){
            if(fabs(dy)>30&&fabs(dy)>=fabs(dx))h->gesture=5;
            else if(fabs(dx)>18||fabs(dy)>18)h->gesture=6;
        }
        return 1;
    }
    int swipe=fabs(dx)>=45&&fabs(dx)>fabs(dy)*1.35;
    /* A single page can rubber-band, but has no incoming plane to reveal. */
    if(from_deck&&dj_num(d->frame,"pagerCount",0)<=1&&swipe){
        swipe=0;
        if(!h->gesture)h->gesture=5;
    }
    /* Quick flicks may only emit DOWN/UP. Close the sheet first so a cached
     * card cannot leave a selected dock widget behind the new pixels. */
    if(swipe&&from_deck&&!h->gesture&&(h->panel||h->dock)&&!begin_deck_drag(d,error)){
        h->pressed=h->gesture=0;return 0;
    }
    kind=h->gesture;h->pressed=0;h->gesture=0;
    /* Hit testing uses the same logical coordinates in all four rotations. */
    if(d->physical_input&&!strcmp(dj_str(d->settings,"mode","cards"),"cards")){
        uint64_t previous=h->last_tap;h->last_tap=0;
        if(d->focused&&h->down_x<=24&&swipe&&dx>=78&&(kind==0||kind==6)&&!d->printer_editor){
            cJSON *back=dj_parse("{\"type\":\"back\"}");int ok=desk_event(d,back,error);cJSON_Delete(back);return ok;
        }
        int date_end=548-(dj_bool(d->frame,"batteryHeader",0)?BATTERY_CENTER_SHIFT:0);
        if(!kind&&!d->focused&&!h->panel&&!h->dock&&x<date_end&&y<80&&h->down_y<80&&h->down_x<date_end&&
           fabs(dx)<=18&&fabs(dy)<=18&&now-h->down_ms<=240){
            if(previous&&now-previous<=360&&fabs(h->tap_x-x)<=36&&fabs(h->tap_y-y)<=36)return desk_display_action(d,"off",error);
            h->last_tap=now;h->tap_x=x;h->tap_y=y;return 1;
        }
    }
    if(!kind&&!d->focused&&!h->panel&&h->down_y<82&&dy>50&&dy>fabs(dx)*1.3)return center_open(d,h->down_x<512,error);
    if(kind==4)desk_renderer_drop(d,swipe?(dx<0?-1:1):0);
    /* A release over the keyboard must not turn a scroll into a keystroke.
     * Resolve gestures from the same action rectangles used by taps. */
    if(d->focused&&!h->panel&&!d->settings_ui&&!d->printer_editor &&
       !strcmp(dj_str(d->settings,"activeCardId",""),"notes") &&
       !strcmp(dj_str(d->settings,"mode","cards"),"cards") &&
       (!kind||kind==5||kind==6) && (swipe||fabs(dy)>=28)){
        double origin=h->down_y*fh/HOME_H;
        cJSON *actions=dj_get(d->frame,"actions");
        for(cJSON *a=actions?actions->child:NULL;a;a=a->next){
            const char *id=dj_str(a,"id","");
            double ay=dj_num(a,"y",0),height=dj_num(a,"height",0);
            if(origin<ay||origin>=ay+height)continue;
            const char *command=NULL;int steps=1;
            if(swipe&&!strncmp(id,"cand-",5))command=dx<0?"cand-next":"cand-prev";
            else if(fabs(dy)>=28&&fabs(dy)>fabs(dx)*1.2&&
                    (!strncmp(id,"field-body",10)||!strncmp(id,"field-task",10))){
                command=dy<0?"kbd-down":"kbd-up";
                steps=clamp((int)lround(fabs(dy)*fh/(HOME_H*height)),1,16);
            }
            if(!command)continue;
            DeskCard *c=desk_find(d,"notes");
            if(!c||!c->builtin)return 1;
            cJSON *ev=cJSON_CreateObject();cJSON_AddStringToObject(ev,"type","action");
            cJSON_AddStringToObject(ev,"id",command);cJSON_AddNumberToObject(ev,"lines",steps);
            int ok=desk_card_event(d,c,ev,error);cJSON_Delete(ev);
            return ok&&desk_render(d,error);
        }
    }
    if(kind==1||kind==5)return 1;
    if(kind==3){desk_legacy_touch(d,3,px,py);return 1;}
    if(kind==7){
        if(fabs(dx)<22&&fabs(dy)<22&&now-h->down_ms>=700){
            h->dock=h->panel=d->focused=0;return save_field(d,"mode",cJSON_CreateString("cards"),error);
        }
        if(fabs(dx)<22&&fabs(dy)<22)desk_legacy_touch(d,5,px,py);
        return 1;
    }
    if(strcmp(dj_str(d->settings,"mode","cards"),"cards"))return 1;
    if(kind==DRAG_BRIGHTNESS&&h->panel==BRIGHTNESS){
        int saved=(int)dj_num(d->settings,"brightness",35),value=slider_value(h,x);
        int ok=move_slider(d,x,now,error);h->brightness=0;
        if(ok&&value!=clamp(saved,5,h->slider_cap))ok=save_field(d,"brightness",cJSON_CreateNumber(value),error);
        else if(saved!=value)restore_brightness(d);
        if(!ok){char ignored[DESK_ERR];restore_brightness(d);desk_render(d,ignored);}
        return ok;
    }
    if(kind==DRAG_VOLUME&&h->panel==SOUND){
        int ok=move_slider(d,x,now,error);
        if(ok&&h->volume!=(int)dj_num(d->settings,"speakerVolume",-1))
            ok=save_field(d,"speakerVolume",cJSON_CreateNumber(h->volume),error);
        if(!ok){
            char ignored[DESK_ERR];int saved=(int)dj_num(d->settings,"speakerVolume",h->volume_start);
            if(saved>=0)set_speaker_volume(d,saved,ignored);
            desk_render(d,ignored);
        }
        return ok;
    }
    if(desk_display_input_at(d,now,time(NULL)))return desk_render(d,error);
    if(swipe&&(from_deck||(d->focused&&!h->panel))){
        int dir=dx<0?1:-1;
        if(!d->focused){
            int ok=page_step(d,dir,error);
            if(!ok&&kind==4)desk_renderer_interrupt(d);
            return ok;
        }
        return desk_card_swipe_tab(d,dir,error);
    }
    if(kind==0&&fabs(dx)<=18&&fabs(dy)<=18)return tap(d,x,y,upright?&p:NULL,error);
    return 1;
}
int desk_home_sample(Desk *d,uint64_t now){
    DeskHome *h=&d->home;int dirty=now>=h->next_preview;
    if(dirty)h->next_preview=now+1000;
    /* Keep an open track current even if the finger has stopped moving. A
     * pending UP from the old power source cannot commit the new ceiling. */
    if(h->panel==BRIGHTNESS&&slider_power_changed(h,desk_battery_view())){
        if(h->gesture==DRAG_BRIGHTNESS){h->pressed=h->gesture=0;restore_brightness(d);}
        dirty=1;
    }
    if(h->pressed&&!h->gesture&&!h->panel&&now-h->down_ms>=500&&dj_bool(d->frame,"grid",0)){
        int w=(int)dj_num(d->frame,"width",1024),ht=(int)dj_num(d->frame,"height",768);
        cJSON *ids=desk_card_order(d);TilePlan plan=tile_plan(d,ids,ht>w?home_upright(w,ht).footer:0);
        int src=tile_at(&plan,h->down_x,h->down_y);cJSON_Delete(ids);
        if(src>=0){h->gesture=9;h->drop_target=tile_number(&plan.t[src]);dirty=1;}
    }
    if(h->audio_visible&&now>=h->next_sample&&dj_bool(dj_get(d->data,"audio"),"available",0)){
        double rms=dj_num(dj_get(d->data,"audio"),"rms",0);
        h->next_sample=now+125;
        h->levels[h->level_index]=fmax(0,fmin(1,(20*log10(fmax(1e-6,rms))+70.)/70.));
        h->level_index=(h->level_index+1)%40;dirty=1;
    }
    return dirty;
}
