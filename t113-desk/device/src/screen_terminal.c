#include "screen_terminal.h"
#include "desk_printer_editor.h"
#include "management.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
int desk_screen_terminal_open(Desk *d,char *error){
    (void)d;snprintf(error,DESK_ERR,"系统终端需要设备上的 Linux PTY");return 0;
}
void desk_screen_terminal_close(Desk *d){(void)d;}
void desk_screen_terminal_feed(Desk *d,const char *bytes,size_t length){(void)d;(void)bytes;(void)length;}
int desk_screen_terminal_tick(Desk *d,uint64_t now){(void)d;(void)now;return 0;}
int desk_screen_terminal_offset(const Desk *d){(void)d;return DSC_DRAWER_TRAVEL;}
int desk_screen_terminal_touch(Desk *d,const char *phase,double x,double y,char *error){(void)d;(void)phase;(void)x;(void)y;(void)error;return 0;}
void desk_screen_terminal_row(Desk *d,int row,DeskTerminalCell *cells){(void)d;(void)row;(void)cells;}
cJSON *desk_screen_terminal_scene(Desk *d){(void)d;return NULL;}
int desk_screen_terminal_action(Desk *d,const char *id,char *error){(void)d;(void)id;(void)error;return 0;}
#else
#include "vterm.h"
#include "key_grid.h"

enum { ROW_HEIGHT=22, HANDLE_TOP=372, HANDLE_HEIGHT=66 };
typedef struct {
    char attachment[33],notice[96];
    VTerm *vt;
    VTermScreen *screen;
    VTermPos cursor;
    unsigned revision[DSC_TERMINAL_ROWS];
    uint64_t next_frame,next_blink;
    int rows,keyboard,symbols,upper,closed,dirty,modifiers;
    int repeat_key,repeated;
    uint64_t repeat_at;
    double offset,release_offset,press_offset,press_x,press_y,scroll_y;
    uint64_t slide_start;
    int sliding,pressed,grip,dragged,body,scrolling;
    int cursor_visible,cursor_shape,cursor_blink,blink_on;
} ScreenTerminal;

static void mark_row(ScreenTerminal *s,int row){
    if(row>=0&&row<s->rows){s->revision[row]++;s->dirty=1;}
}
static int damage(VTermRect rect,void *user){
    for(int row=rect.start_row;row<rect.end_row;row++)mark_row(user,row);
    return 1;
}
static int move_cursor(VTermPos pos,VTermPos old,int visible,void *user){
    ScreenTerminal *s=user;
    mark_row(s,old.row);mark_row(s,pos.row);
    s->cursor=pos;s->cursor_visible=visible;s->blink_on=1;
    s->next_blink=desk_millis()+600;
    return 1;
}
static int set_property(VTermProp prop,VTermValue *value,void *user){
    ScreenTerminal *s=user;
    switch(prop){
    case VTERM_PROP_CURSORVISIBLE:s->cursor_visible=value->boolean;break;
    case VTERM_PROP_CURSORSHAPE:s->cursor_shape=value->number;break;
    case VTERM_PROP_CURSORBLINK:s->cursor_blink=value->boolean;break;
    default:return 1;
    }
    s->blink_on=1;mark_row(s,s->cursor.row);return 1;
}
static const VTermScreenCallbacks callbacks={
    .damage=damage,.movecursor=move_cursor,.settermprop=set_property
};
static void send_output(const char *bytes,size_t length,void *user){
    ScreenTerminal *s=user;
    if(!desk_terminal_screen_write(s->attachment,bytes,length)){
        snprintf(s->notice,sizeof(s->notice),"输入未送达，请重试");s->dirty=1;
    }else if(*s->notice){s->notice[0]=0;s->dirty=1;}
}
int desk_screen_terminal_open(Desk *d,char *error){
    if(d->screen_terminal)return 1;
    ScreenTerminal *s=calloc(1,sizeof(*s));
    if(!s){snprintf(error,DESK_ERR,"终端内存不足");return 0;}
    s->offset=DSC_DRAWER_TRAVEL;s->rows=DSC_TERMINAL_ROWS;s->cursor_visible=s->blink_on=1;
    s->cursor_shape=VTERM_PROP_CURSORSHAPE_BLOCK;
    if(!desk_terminal_attach_screen(s->attachment,DSC_TERMINAL_COLS,s->rows,error)){free(s);return 0;}
    s->vt=vterm_new(s->rows,DSC_TERMINAL_COLS);
    vterm_set_utf8(s->vt,1);
    s->screen=vterm_obtain_screen(s->vt);
    vterm_screen_enable_altscreen(s->screen,1);
    vterm_screen_set_callbacks(s->screen,&callbacks,s);
    vterm_screen_set_damage_merge(s->screen,VTERM_DAMAGE_ROW);
    vterm_output_set_callback(s->vt,send_output,s);
    vterm_screen_reset(s->screen,1);
    VTermColor fg,bg;
    vterm_color_rgb(&fg,0xe5,0xe7,0xeb);vterm_color_rgb(&bg,0x10,0x12,0x15);
    vterm_screen_set_default_colors(s->screen,&fg,&bg);
    vterm_state_set_bold_highbright(vterm_obtain_state(s->vt),1);
    d->screen_terminal=s;d->focused=1;d->home.option=d->home.dock=d->home.panel=0;
    if(desk_render(d,error))return 1;
    desk_screen_terminal_close(d);return 0;
}
void desk_screen_terminal_close(Desk *d){
    ScreenTerminal *s=d->screen_terminal;
    if(!s)return;
    desk_terminal_detach_screen(s->attachment);
    d->screen_terminal=NULL;vterm_free(s->vt);free(s);
    d->focused=0;d->home.option=0;
    d->next_carousel=desk_millis()+(uint64_t)dj_num(d->settings,"carouselSeconds",20)*1000;
}
void desk_screen_terminal_feed(Desk *d,const char *bytes,size_t length){
    ScreenTerminal *s=d->screen_terminal;
    if(s&&!s->closed){
        vterm_input_write(s->vt,bytes,length);
        vterm_screen_flush_damage(s->screen);
    }
}
int desk_screen_terminal_tick(Desk *d,uint64_t now){
    ScreenTerminal *s=d->screen_terminal;
    if(!s||s->closed)return 0;
    if(s->pressed&&s->repeat_key&&now>=s->repeat_at){
        /* Repeat editing/navigation only. Never repeat Enter or a chord. */
        vterm_keyboard_key(s->vt,(VTermKey)s->repeat_key,VTERM_MOD_NONE);
        s->repeated=1;s->repeat_at=now+68;
    }
    if(s->sliding){
        double target=s->keyboard?0:DSC_DRAWER_TRAVEL;
        double t=fmin(1,(now>=s->slide_start?now-s->slide_start:0)/185.);
        s->offset=target+(s->release_offset-target)*(1-t)*(1-t)*(1-t);
        desk_renderer_terminal_drawer(d,(int)lround(s->offset));
        if(t>=1)s->sliding=0;
    }
    if(!desk_terminal_screen_attached(s->attachment)){
        s->closed=1;s->offset=0;s->sliding=s->pressed=0;mark_row(s,s->cursor.row);return 1;
    }
    if(s->cursor_visible&&s->cursor_blink&&now>=s->next_blink){
        s->blink_on=!s->blink_on;s->next_blink=now+600;mark_row(s,s->cursor.row);
    }
    if(!s->dirty||now<s->next_frame)return 0;
    s->next_frame=now+32;s->dirty=0;return 1;
}
static uint32_t rgb(ScreenTerminal *s,VTermColor color){
    vterm_screen_convert_color_to_rgb(s->screen,&color);
    return ((uint32_t)color.rgb.red<<16)|((uint32_t)color.rgb.green<<8)|color.rgb.blue;
}
void desk_screen_terminal_row(Desk *d,int row,DeskTerminalCell cells[DSC_TERMINAL_COLS]){
    ScreenTerminal *s=d->screen_terminal;
    memset(cells,0,sizeof(*cells)*DSC_TERMINAL_COLS);
    if(!s||row<0||row>=s->rows)return;
    for(int col=0;col<DSC_TERMINAL_COLS;){
        VTermScreenCell cell={0};
        if(!vterm_screen_get_cell(s->screen,(VTermPos){row,col},&cell))break;
        DeskTerminalCell *out=&cells[col];
        out->width=cell.width==2&&col+1<DSC_TERMINAL_COLS?2:1;
        if(cell.chars[0]!=UINT32_MAX&&!cell.attrs.conceal)
            memcpy(out->chars,cell.chars,sizeof(out->chars));
        uint32_t fg=rgb(s,cell.fg),bg=rgb(s,cell.bg);
        out->cursor=!s->closed&&s->cursor_visible&&s->blink_on&&s->cursor.row==row&&
            s->cursor.col>=col&&s->cursor.col<col+out->width?s->cursor_shape:0;
        int invert=cell.attrs.reverse^(out->cursor==VTERM_PROP_CURSORSHAPE_BLOCK);
        out->foreground=invert?bg:fg;out->background=invert?fg:bg;
        out->bold=cell.attrs.bold;out->underline=cell.attrs.underline;out->strike=cell.attrs.strike;
        col+=out->width;
    }
}

typedef struct {
    Desk *desk;
    cJSON *nodes,*actions,*focus;
    double sx,sy,scale;
    const char *bg,*fg,*muted,*key,*active;
    int actions_enabled;
} ConsoleView;
static cJSON *item(ConsoleView *ui,cJSON *list,const char *id,int x,int y,int w,int h){
    cJSON *n=cJSON_CreateObject();cJSON_AddItemToArray(list,n);
    cJSON_AddStringToObject(n,"id",id);cJSON_AddNumberToObject(n,"x",round(x*ui->sx));
    cJSON_AddNumberToObject(n,"y",round(y*ui->sy));cJSON_AddNumberToObject(n,"width",round(w*ui->sx));
    cJSON_AddNumberToObject(n,"height",round(h*ui->sy));return n;
}
static cJSON *box(ConsoleView *ui,const char *id,int x,int y,int w,int h,const char *color,int radius){
    cJSON *n=item(ui,ui->nodes,id,x,y,w,h);
    cJSON_AddStringToObject(n,"type","rect");cJSON_AddStringToObject(n,"color",color);
    cJSON_AddNumberToObject(n,"radius",radius*ui->scale);return n;
}
static cJSON *label(ConsoleView *ui,const char *id,int x,int y,int w,int h,const char *value,int size,const char *color,const char *align){
    cJSON *n=item(ui,ui->nodes,id,x,y,w,h);
    cJSON_AddStringToObject(n,"type","text");cJSON_AddStringToObject(n,"text",value);
    cJSON_AddStringToObject(n,"color",color);cJSON_AddStringToObject(n,"align",align);
    cJSON_AddNumberToObject(n,"fontSize",round(size*ui->scale));return n;
}
static void target(ConsoleView *ui,const char *id,const char *value,int x,int y,int w,int h){
    if(!ui->actions_enabled)return;
    cJSON *action=item(ui,ui->actions,id,x,y,w,h);cJSON_AddStringToObject(action,"label",value);
    if(ui->desk->home.option==cJSON_GetArraySize(ui->actions)-1)ui->focus=action;
}
static void key(ConsoleView *ui,const char *id,const char *value,int x,int y,int w,int h,int primary){
    char part[56];
    snprintf(part,sizeof(part),"%s-key",id);
    cJSON *cap=box(ui,part,x+2,y+2,w-4,h-4,primary?"#BFC7D1":ui->key,8);
    cJSON_AddNumberToObject(cap,"opacity",primary?.82:.60);
    snprintf(part,sizeof(part),"%s-label",id);
    label(ui,part,x+2,y+(h-27)/2,w-4,32,value,18,primary?ui->bg:ui->fg,"center");
    target(ui,id,value,x,y,w,h);
}
static void keyboard(ConsoleView *ui,const ScreenTerminal *s){
    cJSON *body=box(ui,"keyboard-body",DSC_DRAWER_LEFT+30,DSC_DRAWER_TOP,640,DSC_DRAWER_HEIGHT,"#292A2D",17);
    cJSON_AddNumberToObject(body,"opacity",.73);
    /* The visible tab meets the bezel when closed. Its inward-facing hit
     * target is wider than the tab so it can be pulled with a fingertip. */
    cJSON *handle=box(ui,"keyboard-handle",DSC_DRAWER_LEFT,HANDLE_TOP,30,HANDLE_HEIGHT,"#535A62",12);
    cJSON_AddNumberToObject(handle,"opacity",.76);
    if(s->keyboard){
        box(ui,"keyboard-grip",DSC_DRAWER_LEFT+13,HANDLE_TOP+20,3,26,"#CFD3D8",2);
    }else{
        cJSON *icon=item(ui,ui->nodes,"keyboard-chevron",DSC_DRAWER_LEFT+5,HANDLE_TOP+21,21,24);
        cJSON_AddStringToObject(icon,"type","icon");cJSON_AddStringToObject(icon,"icon","chevron-left");
        cJSON_AddStringToObject(icon,"color","#E7EBEF");
    }
    target(ui,"keyboard",s->keyboard?"收起键盘":"展开键盘",DSC_DRAWER_LEFT-14,HANDLE_TOP,44,HANDLE_HEIGHT);
    ui->actions_enabled=s->keyboard;
    key(ui,"esc","Esc",390,174,67,50,0);
    key(ui,"tab","Tab",457,174,68,50,0);
    key(ui,"ctrl","Ctrl",525,174,84,50,s->modifiers&VTERM_MOD_CTRL);
    key(ui,"alt","Alt",609,174,68,50,s->modifiers&VTERM_MOD_ALT);
    key(ui,"interrupt","Ctrl+C",677,174,90,50,0);
    key(ui,"older","上翻",767,174,74,50,0);
    key(ui,"newer","下翻",841,174,74,50,0);
    key(ui,"back","退出",915,174,95,50,0);
    for(int row=0;row<4;row++){
        const char *letters=desk_key_row(row,s->upper,s->symbols);
        int count=(int)strlen(letters),start=390+(10-count)*31;
        for(int i=0;i<count;i++){
            unsigned char ch=letters[i];char id[16],value[2]={(char)ch,0};
            snprintf(id,sizeof(id),"char-%02x",ch);
            key(ui,id,value,start+i*62,230+row*60,62,58,0);
        }
    }
    key(ui,"shift",s->upper?"小写":"大写",390,472,88,58,s->upper&&!s->symbols);
    key(ui,"symbols",s->symbols?"ABC":"#+=",478,472,80,58,s->symbols);
    key(ui,"space","空格",558,472,224,58,0);
    key(ui,"delete","退格",782,472,104,58,0);
    key(ui,"enter","回车",886,472,124,58,1);
    const char *ids[]={"home","left","up","down","right","end"};
    const char *labels[]={"Home","←","↑","↓","→","End"};
    for(int i=0;i<6;i++)key(ui,ids[i],labels[i],391+i*103,536,103,56,0);
}
int desk_screen_terminal_offset(const Desk *d){
    const ScreenTerminal *s=d->screen_terminal;
    return s?(int)lround(s->offset):DSC_DRAWER_TRAVEL;
}
static int settle_drawer(Desk *d,int open,char *error){
    ScreenTerminal *s=d->screen_terminal;
    if(!open)s->modifiers=0;
    s->keyboard=open;s->release_offset=s->offset;s->slide_start=desk_millis();
    s->sliding=s->offset!=(open?0:DSC_DRAWER_TRAVEL);
    d->home.option=0;return desk_render(d,error);
}
static int repeatable(Desk *d,double x,double y){
    x*=dj_num(d->frame,"width",1024)/1024.;y*=dj_num(d->frame,"height",768)/768.;
    cJSON *hits=dj_get(d->frame,"actions");
    for(cJSON *a=hits?hits->child:NULL;a;a=a->next){
        double dx=x-dj_num(a,"x",0),dy=y-dj_num(a,"y",0);
        if(dx<0||dy<0||dx>=dj_num(a,"width",0)||dy>=dj_num(a,"height",0))continue;
        const char *id=dj_str(a,"id","");
        if(!strcmp(id,"delete"))return VTERM_KEY_BACKSPACE;
        if(!strcmp(id,"left"))return VTERM_KEY_LEFT;
        if(!strcmp(id,"right"))return VTERM_KEY_RIGHT;
        if(!strcmp(id,"up"))return VTERM_KEY_UP;
        if(!strcmp(id,"down"))return VTERM_KEY_DOWN;
    }
    return 0;
}
int desk_screen_terminal_touch(Desk *d,const char *phase,double x,double y,char *error){
    ScreenTerminal *s=d->screen_terminal;
    if(!strcmp(phase,"cancel")){
        int interrupted=s->pressed&&s->grip;
        s->pressed=s->grip=s->dragged=0;
        return interrupted?settle_drawer(d,s->keyboard,error):1;
    }
    if(!strcmp(phase,"down")){
        d->touch_navigation=1;
        if(desk_display_input_at(d,desk_millis(),time(NULL)))return desk_render(d,error);
        s->repeated=0;s->repeat_at=desk_millis()+410;
        s->repeat_key=s->keyboard&&!s->sliding&&!s->modifiers?repeatable(d,x,y):0;
        s->pressed=1;s->dragged=s->scrolling=0;s->press_x=x;s->press_y=s->scroll_y=y;s->press_offset=s->offset;
        double edge=DSC_DRAWER_LEFT+s->offset;
        s->grip=!s->closed&&x>=edge-14&&x<=edge+30&&y>=HANDLE_TOP&&y<=HANDLE_TOP+HANDLE_HEIGHT;
        s->body=!s->closed&&!s->grip&&y<8+(s->rows-1)*ROW_HEIGHT&&
            (x<edge+30||y<DSC_DRAWER_TOP||y>=DSC_DRAWER_TOP+DSC_DRAWER_HEIGHT);
        if(s->grip)s->sliding=0;
        return 1;
    }
    if(!s->pressed)return 1;
    double dx=x-s->press_x,dy=y-s->press_y;
    if(fabs(dx)>13||fabs(dy)>15)s->dragged=1;
    if(s->repeat_key&&(s->dragged||repeatable(d,x,y)!=s->repeat_key))s->repeat_key=0;
    if(s->grip&&s->dragged){
        s->offset=fmax(0,fmin(DSC_DRAWER_TRAVEL,s->press_offset+dx));
        desk_renderer_terminal_drawer(d,(int)lround(s->offset));
    }else if(s->body){
        if(!s->scrolling&&s->dragged){
            if(fabs(dy)>fabs(dx))s->scrolling=1;
            else s->body=0;
        }
        if(s->scrolling){
            /* A finger moving upward should reveal older terminal output.
             * tmux uses positive rows for scroll-up, so invert the pointer delta. */
            int rows=(int)((s->scroll_y-y)/ROW_HEIGHT);
            if(rows&&desk_terminal_screen_scroll(s->attachment,rows))
                s->scroll_y-=rows*ROW_HEIGHT;
        }
    }
    if(strcmp(phase,"up"))return 1;
    s->pressed=0;
    if(s->grip){
        s->grip=0;
        int open=!s->keyboard;
        if(s->dragged)open=fabs(dx)>36?dx<0:s->offset<DSC_DRAWER_TRAVEL*.5;
        return settle_drawer(d,open,error);
    }
    if(s->dragged||s->sliding||s->repeated)return 1;
    x-=s->offset;
    if(!s->closed&&(x<DSC_DRAWER_LEFT+30||y<DSC_DRAWER_TOP||y>=DSC_DRAWER_TOP+DSC_DRAWER_HEIGHT))
        return s->keyboard?settle_drawer(d,0,error):1;
    int hit=desk_card_touch(d,x/1024.,y/768.,error);
    return hit>=0;
}
cJSON *desk_screen_terminal_scene(Desk *d){
    ScreenTerminal *s=d->screen_terminal;
    cJSON *scene=cJSON_CreateObject();
    ConsoleView ui={.desk=d,.sx=d->width/1024.,.sy=d->height/768.,
        .bg="#101215",.fg="#F0F1F3",.muted="#ADB2B8",.key="#535459",.active="#E4E4E8",.actions_enabled=1};
    ui.scale=fmin(ui.sx,ui.sy);ui.nodes=cJSON_AddArrayToObject(scene,"nodes");
    ui.actions=cJSON_AddArrayToObject(scene,"actions");cJSON_AddNumberToObject(scene,"width",d->width);
    cJSON_AddNumberToObject(scene,"height",d->height);cJSON_AddStringToObject(scene,"background",ui.bg);
    for(int row=0;row<s->rows;row++){
        char id[32],text[DSC_TERMINAL_COLS*VTERM_MAX_CHARS_PER_CELL*4+1];
        VTermRect area={row,row+1,0,DSC_TERMINAL_COLS};
        size_t len=vterm_screen_get_text(s->screen,text,sizeof(text)-1,area);
        text[len]=0;snprintf(id,sizeof(id),"terminal-line-%d",row);
        cJSON *n=label(&ui,id,12,8+row*ROW_HEIGHT,1000,ROW_HEIGHT,text,18,ui.fg,"left");
        cJSON_AddNumberToObject(n,"terminalRow",row);
        cJSON_AddNumberToObject(n,"revision",s->revision[row]);
    }
    if(s->closed){
        box(&ui,"terminal-ended-panel",248,306,528,140,ui.bg,14);
        label(&ui,"terminal-ended",296,318,432,40,"会话已结束",22,ui.fg,"center");
        key(&ui,"reopen","重新打开",348,373,152,48,1);key(&ui,"back","返回主页",524,373,152,48,0);
    }else{
        if(*s->notice)label(&ui,"terminal-notice",16,12,432,36,s->notice,18,ui.muted,"left");
        cJSON_AddNumberToObject(scene,"terminalDrawerStart",cJSON_GetArraySize(ui.nodes));
        keyboard(&ui,s);
    }
    if(ui.focus){
        cJSON *n=dj_clone(ui.focus);cJSON_DeleteItemFromObjectCaseSensitive(n,"label");
        dj_set(n,"id",cJSON_CreateString("terminal-focus"));
        dj_set(n,"type",cJSON_CreateString("rect"));dj_set(n,"color",cJSON_CreateString(ui.active));
        dj_set(n,"opacity",cJSON_CreateNumber(d->touch_navigation?0:.19));
        dj_set(n,"radius",cJSON_CreateNumber(9*ui.scale));dj_set(n,"motion",cJSON_CreateString("action-focus"));
        cJSON_AddItemToArray(ui.nodes,n);
    }
    return scene;
}
int desk_screen_terminal_action(Desk *d,const char *id,char *error){
    ScreenTerminal *s=d->screen_terminal;
    if(!strcmp(id,"back")||!strcmp(id,"reopen")){
        int reopen=!strcmp(id,"reopen");
        desk_screen_terminal_close(d);
        return reopen?desk_screen_terminal_open(d,error):desk_render(d,error);
    }
    if(s->closed)return 1;
    if(!strcmp(id,"keyboard"))return settle_drawer(d,!s->keyboard,error);
    if(!strcmp(id,"ctrl"))s->modifiers^=VTERM_MOD_CTRL;
    else if(!strcmp(id,"alt"))s->modifiers^=VTERM_MOD_ALT;
    else if(!strcmp(id,"shift")){s->symbols=0;s->upper=!s->upper;}
    else if(!strcmp(id,"symbols"))s->symbols=!s->symbols;
    else if(!strcmp(id,"older")||!strcmp(id,"newer")){
        int rows=s->rows-2;
        if(!desk_terminal_screen_scroll(s->attachment,!strcmp(id,"older")?rows:-rows))
            snprintf(s->notice,sizeof(s->notice),"翻页未完成，请重试");
    }else{
        VTermModifier mods=(VTermModifier)s->modifiers;s->modifiers=0;
        static const struct {const char *id;VTermKey key;} keys[]={
            {"home",VTERM_KEY_HOME},{"end",VTERM_KEY_END},
            {"enter",VTERM_KEY_ENTER},{"delete",VTERM_KEY_BACKSPACE},{"tab",VTERM_KEY_TAB},
            {"esc",VTERM_KEY_ESCAPE},{"up",VTERM_KEY_UP},{"down",VTERM_KEY_DOWN},
            {"right",VTERM_KEY_RIGHT},{"left",VTERM_KEY_LEFT}
        };
        if(!strcmp(id,"space"))vterm_keyboard_unichar(s->vt,' ',mods);
        else if(!strcmp(id,"interrupt"))vterm_keyboard_unichar(s->vt,'c',VTERM_MOD_CTRL);
        else if(!strncmp(id,"char-",5)&&strlen(id)==7){
            char *end;long ch=strtol(id+5,&end,16);
            if(!*end&&ch>=33&&ch<=126)vterm_keyboard_unichar(s->vt,(uint32_t)ch,mods);
        }else for(size_t i=0;i<sizeof(keys)/sizeof(*keys);i++){
            if(!strcmp(id,keys[i].id)){vterm_keyboard_key(s->vt,keys[i].key,mods);break;}
        }
        return mods?desk_render(d,error):1;
    }
    return desk_render(d,error);
}
#endif

/* Translate the drawer's local layout into visible screen coordinates for
 * paired previews and touch automation. The native renderer moves one group. */
cJSON *desk_frame_snapshot(Desk *d){
    cJSON *frame=dj_clone(d->frame);
    /* Both the text and the join code contain the ephemeral group password. */
    if(dj_bool(frame,"directPanel",0)||dj_bool(frame,"pairPanel",0)){
        cJSON *node;
        cJSON_ArrayForEach(node,dj_get(frame,"nodes")){
            const char *id=dj_str(node,"id","");
            if(!strcmp(id,"pair-code"))dj_set(node,"text",cJSON_CreateString("•••  •••"));
            if(!strcmp(id,"direct-password")||!strcmp(id,"direct-password-tail"))dj_set(node,"text",cJSON_CreateString("••••••••"));
            if(!strcmp(id,"direct-qr"))cJSON_DeleteItemFromObjectCaseSensitive(node,"modules");
        }
    }
    if(desk_printer_editor_cloud(d)){
        cJSON *n;
        cJSON *nodes=dj_get(frame,"nodes");
        for(int i=cJSON_GetArraySize(nodes)-1;i>=0;i--){
            n=cJSON_GetArrayItem(nodes,i);
            const char *id=dj_str(n,"id","");
            if(!strcmp(id,"editor-focus")){cJSON_DeleteItemFromArray(nodes,i);continue;}
            if(!strcmp(id,"cloud-value")||!strcmp(id,"cloud-recipient"))dj_set(n,"text",cJSON_CreateString("••••••"));
        }
    }
    int first=(int)dj_num(frame,"terminalDrawerStart",-1);
    if(!d->screen_terminal||first<0)return frame;
    int offset=desk_screen_terminal_offset(d);
    double width=dj_num(frame,"width",1024),dx=round(offset*width/1024.);
    for(int list=0;list<2;list++){
        cJSON *items=dj_get(frame,list?"actions":"nodes");
        cJSON *it=cJSON_GetArrayItem(items,list?0:first);
        while(it){
            cJSON *next=it->next,*px=dj_get(it,"x");
            double x=px->valuedouble+dx;
            if(x>=width||x+dj_num(it,"width",0)<=0){
                cJSON_Delete(cJSON_DetachItemViaPointer(items,it));
            }else cJSON_SetNumberValue(px,x);
            it=next;
        }
    }
    cJSON_AddNumberToObject(frame,"terminalDrawerOffset",offset);
    return frame;
}
