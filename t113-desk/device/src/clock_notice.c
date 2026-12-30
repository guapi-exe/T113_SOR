#include "desk.h"
#include "desk_clock.h"
#include <stdio.h>
#include <string.h>
#include <math.h>

/* Only the UI thread owns this queue. Printer workers hand off on their
 * existing publication lock, so a notice never blocks input or takes focus. */
static void copy_notice(char *dst,size_t cap,const char *s){
    if(!s)s="";
    size_t n=strlen(s);if(n>=cap){n=cap-1;while(n&&((unsigned char)s[n]&0xc0)==0x80)n--;}
    memcpy(dst,s,n);dst[n]=0;
}
void desk_toasts_clear(Desk *d){
    d->notice_head=d->notice_count=0;d->notice_start=0;
    memset(d->notices,0,sizeof(d->notices));
}
/* A read or dismissed entry must not play several seconds later. */
static void cancel_notice(Desk *d,unsigned id){
    unsigned kept=0;
    for(unsigned i=0;i<d->notice_count;i++){
        DeskNotice *entry=&d->notices[(d->notice_head+i)%16];
        if(entry->id==id){if(!i)d->notice_start=0;continue;}
        if(i!=kept)d->notices[(d->notice_head+kept)%16]=*entry;
        kept++;
    }
    d->notice_count=kept;
}
void desk_inbox_read(Desk *d,unsigned id,int remove_entry){
    for(unsigned i=0;i<d->history_count;i++){
        DeskNotice *entry=&d->history[(d->history_next-1-i)%32];
        if(id&&entry->id!=id)continue;
        if(!entry->seen&&d->unread)d->unread--;
        entry->seen=1;
        if(!id)continue;
        cancel_notice(d,id);
        if(remove_entry){
            for(unsigned j=i;j+1<d->history_count;j++)d->history[(d->history_next-1-j)%32]=d->history[(d->history_next-2-j)%32];
            memset(&d->history[(d->history_next-d->history_count)%32],0,sizeof(DeskNotice));d->history_count--;
        }
        break;
    }
    if(!id){
        desk_toasts_clear(d);d->unread=0;
        if(remove_entry){memset(d->history,0,sizeof(d->history));d->history_count=d->history_next=0;}
    }
    d->notice_revision++;
}
static void record_notice(Desk *d,unsigned source,const char *title,const char *message,int audible,int popup){
    if(!title||!*title)return;
    DeskNotice n={0};n.source=source;n.at=time(NULL);n.received=desk_millis();n.audible=audible;n.repeats=1;
    copy_notice(n.title,sizeof(n.title),title);copy_notice(n.message,sizeof(n.message),message);
    if(d->history_count){
        DeskNotice *last=&d->history[(d->history_next-1)%32];
        if(audible<=DSC_TONE_NOTICE&&last->source==source&&!last->seen&&n.received-last->received<30000&&!strcmp(last->title,n.title)&&!strcmp(last->message,n.message)){
            if(last->repeats<999)last->repeats++;
            last->at=n.at;last->received=n.received;d->notice_revision++;return;
        }
    }
    DeskNotice *entry=&d->history[d->history_next++%32];
    if(d->history_count<32)d->history_count++;
    else if(!entry->seen&&d->unread)d->unread--;
    if(!++d->notice_serial)d->notice_serial++;
    n.id=d->notice_serial;*entry=n;d->unread++;d->notice_revision++;
    if(!popup||dj_bool(d->settings,"quietNotifications",0)||dj_bool(d->frame,"center",0))return;
    /* Preserve the currently visible toast; evict the oldest wait, never the newest alert. */
    if(d->notice_count>=16)cancel_notice(d,d->notices[(d->notice_head+(d->notice_start?1:0))%16].id);
    d->notices[(d->notice_head+d->notice_count++)%16]=n;
}

void desk_notify(Desk *d,const char *title,const char *message,int audible){
    desk_notify_from(d,DSC_MSG_SYSTEM,title,message,audible);
}
void desk_notify_from(Desk *d,unsigned source,const char *title,const char *message,int audible){
    record_notice(d,source,title,message,audible,1);
}

/* A device-owned reminder, independent of the active Lua card. It never takes
 * display ownership from the video receiver. Coordinates match its touch map. */
int desk_clock_notice_poll(Desk *d){
    int visible=desk_clock_has_ring(d->clock)&&!strcmp(dj_str(d->settings,"mode","cards"),"cards");
    int changed=visible!=d->clock_notice_visible;
    d->clock_notice_visible=visible;
    if(visible){
        if(changed){
            cJSON *ring=desk_clock_first_ring(d->clock);
            record_notice(d,DSC_MSG_CLOCK,!strcmp(dj_str(ring,"source",""),"alarm")?"闹钟":"定时结束",dj_str(ring,"label",""),0,0);cJSON_Delete(ring);
            d->clock_notice_started=desk_millis();
            char ignored[DESK_ERR];desk_renderer_interrupt(d);desk_home_touch(d,"cancel",0,0,ignored);
            d->clock_notice_focus=0;d->clock_notice_down=0;d->home.pressed=d->home.gesture=0;
        }
        if(d->display.state!=DESK_DISPLAY_ACTIVE){desk_display_input_at(d,desk_millis(),time(NULL));changed=1;}
        d->display.last_activity=desk_millis();
    }
    if(!visible)d->clock_notice_down=0;if(changed)d->clock_notice_dirty=1;return changed;
}

static cJSON *node(cJSON *nodes,const char *id,const char *kind,double x,double y,double w,double h,const char *color){
    cJSON *n=cJSON_CreateObject();cJSON_AddStringToObject(n,"id",id);cJSON_AddStringToObject(n,"type",kind);
    cJSON_AddNumberToObject(n,"x",x);cJSON_AddNumberToObject(n,"y",y);cJSON_AddNumberToObject(n,"width",w);cJSON_AddNumberToObject(n,"height",h);
    cJSON_AddStringToObject(n,"color",color);cJSON_AddItemToArray(nodes,n);return n;
}
static void label(cJSON *nodes,const char *id,const char *text,double x,double y,double w,double h,int size,const char *color){
    cJSON *n=node(nodes,id,"text",x,y,w,h,color);cJSON_AddStringToObject(n,"text",text);cJSON_AddNumberToObject(n,"fontSize",size);cJSON_AddStringToObject(n,"align","center");
}
cJSON *desk_clock_notice_scene(Desk *d){
    cJSON *ring=desk_clock_first_ring(d->clock);if(!ring)return NULL;
    double sx=d->width/1024.,sy=d->height/768.,scale=sx<sy?sx:sy;
    cJSON *scene=cJSON_CreateObject(),*nodes=cJSON_CreateArray();
    cJSON_AddNumberToObject(scene,"width",d->width);cJSON_AddNumberToObject(scene,"height",d->height);
    cJSON_AddStringToObject(scene,"background","#101012");cJSON_AddItemToObject(scene,"nodes",nodes);
    struct tm local;int offset;char clock_text[12]="--:--",date[48]="等待校时";
    if(desk_local_time(dj_str(d->settings,"timeZone","UTC"),time(NULL),&local,&offset)){
        snprintf(clock_text,sizeof(clock_text),"%02d:%02d",local.tm_hour,local.tm_min);
        snprintf(date,sizeof(date),"%d 月 %d 日",local.tm_mon+1,local.tm_mday);
    }
    label(nodes,"clock-notice-kind",!strcmp(dj_str(ring,"source",""),"alarm")?"闹钟":"定时结束",112*sx,216*sy,800*sx,34*sy,(int)(20*scale),"#B7B7BA");
    label(nodes,"clock-notice-time",clock_text,64*sx,296*sy,896*sx,150*sy,(int)(112*scale),"#F5F5F4");
    label(nodes,"clock-notice-date",date,112*sx,454*sy,800*sx,34*sy,(int)(20*scale),"#929296");
    label(nodes,"clock-notice-label",dj_str(ring,"label",""),112*sx,516*sy,800*sx,48*sy,(int)(24*scale),"#D4D4D6");
    label(nodes,"clock-notice-close","轻点屏幕或按键关闭",112*sx,680*sy,800*sx,34*sy,(int)(19*scale),"#8B8B90");
    cJSON_Delete(ring);return scene;
}
int desk_clock_notice_event(Desk *d,const cJSON *event,char *error){
    if(strcmp(dj_str(d->settings,"mode","cards"),"cards")||!desk_clock_has_ring(d->clock))return 0;
    const char *type=dj_str(event,"type","");int activate=0;
    if(!strcmp(type,"click")||!strcmp(type,"back")){activate=1;d->clock_notice_down=0;}
    else if(!strcmp(type,"rotate")){
        double delta=dj_num(event,"delta",0);if(!isfinite(delta)||fabs(delta)>100||floor(delta)!=delta){snprintf(error,DESK_ERR,"Invalid rotation");return -1;}
        d->clock_notice_down=0;return 1;
    }else if(!strcmp(type,"touch")){
        double x=dj_num(event,"x",-1),y=dj_num(event,"y",-1);const char *phase=dj_str(event,"phase","");
        if(!isfinite(x)||!isfinite(y)||x<0||x>1||y<0||y>1||(strcmp(phase,"down")&&strcmp(phase,"move")&&strcmp(phase,"up")&&strcmp(phase,"cancel"))){snprintf(error,DESK_ERR,"Invalid reminder touch");return -1;}
        if(!strcmp(phase,"down")){d->clock_notice_down=1;d->clock_notice_x=x;d->clock_notice_y=y;}
        else if(!strcmp(phase,"cancel"))d->clock_notice_down=0;
        else if(!strcmp(phase,"move")){if(fabs(x-d->clock_notice_x)>.025||fabs(y-d->clock_notice_y)>.025)d->clock_notice_down=0;}
        else if(!strcmp(phase,"up")){activate=d->clock_notice_down&&fabs(x-d->clock_notice_x)<=.025&&fabs(y-d->clock_notice_y)<=.025;d->clock_notice_down=0;}
    }else return 0;
    if(!activate)return 1;
    cJSON *action=dj_parse("{\"type\":\"ring.dismiss-all\"}"),*reply=NULL;
    int status=desk_clock_action(d->clock,action,desk_millis(),(int64_t)time(NULL),dj_str(d->settings,"timeZone","UTC"),&reply,error);
    cJSON_Delete(action);cJSON_Delete(reply);if(status!=200)return -1;
    desk_clock_notice_poll(d);return desk_render(d,error)?1:-1;
}
