#include "desk.h"
#include "desk_battery.h"
#include "pocket.h"
#include "time_zones.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static cJSON *idle_defaults(void){return dj_parse("{\"enabled\":false,\"idleSeconds\":300,\"style\":\"digital\",\"hourFormat\":\"24h\",\"showSeconds\":false,\"showDate\":true,\"brightness\":8,\"positionDrift\":true,\"fadeSeconds\":2}");}
/* Retire the launcher only. Game content, saves and custom card IDs are independent. */
static int remove_pocket_tile(cJSON *settings){
    cJSON *order=dj_get(settings,"cardOrder"),*grid=dj_get(settings,"gridLayout");
    cJSON *maps[]={dj_get(settings,"cardSpans"),dj_get(grid,"landscape"),dj_get(grid,"portrait")};
    int changed=0;
    if(cJSON_IsArray(order))for(int i=cJSON_GetArraySize(order)-1;i>=0;i--){
        cJSON *id=cJSON_GetArrayItem(order,i);
        if(cJSON_IsString(id)&&!strcmp(id->valuestring,"pocket")){
            cJSON_DeleteItemFromArray(order,i);changed=1;
        }
    }
    for(size_t i=0;i<sizeof(maps)/sizeof(maps[0]);i++)if(cJSON_IsObject(maps[i])&&dj_get(maps[i],"pocket")){
        cJSON_DeleteItemFromObjectCaseSensitive(maps[i],"pocket");changed=1;
    }
    if(!strcmp(dj_str(settings,"activeCardId",""),"pocket")){
        cJSON *first=cJSON_IsArray(order)?cJSON_GetArrayItem(order,0):NULL;
        dj_set(settings,"activeCardId",cJSON_CreateString(cJSON_IsString(first)?first->valuestring:"clock"));changed=1;
    }
    return changed;
}
int desk_settings_migrate(cJSON *settings){
    cJSON *idle,*defaults,*item;int changed=0;
    if(!dj_type(settings,cJSON_Object))return 0;
    changed=remove_pocket_tile(settings);
    defaults=dj_parse("{\"mode\":\"wired\",\"profile\":\"balanced\",\"fpsLimit\":60}");
    cJSON *stream=dj_get(settings,"secondaryDisplay");
    if(!stream){dj_set(settings,"secondaryDisplay",dj_clone(defaults));changed=1;}
    else if(dj_type(stream,cJSON_Object))for(item=defaults->child;item;item=item->next)if(!dj_get(stream,item->string)){dj_set(stream,item->string,dj_clone(item));changed=1;}
    cJSON_Delete(defaults);
    /* Keep this sibling separate: older clients strictly parse idleClock. */
    defaults=dj_parse("{\"scheduled\":false,\"startMinute\":1380,\"endMinute\":420,\"action\":\"clock\"}");
    cJSON *policy=dj_get(settings,"idlePolicy");
    if(!policy){dj_set(settings,"idlePolicy",dj_clone(defaults));changed=1;}
    else if(dj_type(policy,cJSON_Object))for(item=defaults->child;item;item=item->next)if(!dj_get(policy,item->string)){dj_set(policy,item->string,dj_clone(item));changed=1;}
    cJSON_Delete(defaults);
    defaults=idle_defaults();idle=dj_get(settings,"idleClock");
    if(!idle){dj_set(settings,"idleClock",defaults);return 1;}
    if(dj_type(idle,cJSON_Object))for(item=defaults->child;item;item=item->next)if(!dj_get(idle,item->string)){dj_set(idle,item->string,dj_clone(item));changed=1;}
    cJSON_Delete(defaults);return changed;
}
static int bad(char *error,const char *message){snprintf(error,DESK_ERR,"%s",message);return 0;}
static int number(const cJSON *v,const char *key,double min,double max,int integer){cJSON *n=dj_get(v,key);return dj_type(n,cJSON_Number)&&isfinite(n->valuedouble)&&n->valuedouble>=min&&n->valuedouble<=max&&(!integer||floor(n->valuedouble)==n->valuedouble);}
static int flag(const cJSON *v,const char *key){cJSON *value=dj_get(v,key);return dj_type(value,cJSON_True)||dj_type(value,cJSON_False);}
int desk_display_settings_valid(const cJSON *settings,char *error){
    const cJSON *idle=dj_get(settings,"idleClock");const char *style,*format;
    if(!dj_type(idle,cJSON_Object))return bad(error,"Missing idle clock settings");
    if(!flag(idle,"enabled")||!flag(idle,"showSeconds")||!flag(idle,"showDate")||!flag(idle,"positionDrift"))return bad(error,"Invalid idle clock flags");
    if(!number(idle,"idleSeconds",15,86400,1)||!number(idle,"brightness",1,30,1)||!number(idle,"fadeSeconds",0,10,1))return bad(error,"Invalid idle timeout, brightness or fade duration");
    const cJSON *policy=dj_get(settings,"idlePolicy");
    if(policy){
        const char *action=dj_str(policy,"action","");
        if(!dj_type(policy,cJSON_Object)||!flag(policy,"scheduled")||
           !number(policy,"startMinute",0,1439,1)||!number(policy,"endMinute",0,1439,1)||
           dj_num(policy,"startMinute",0)==dj_num(policy,"endMinute",0)||
           (strcmp(action,"clock")&&strcmp(action,"off")))return bad(error,"Invalid idle schedule or action");
    }
    style=dj_str(idle,"style","");format=dj_str(idle,"hourFormat","");
    if((strcmp(style,"digital")&&strcmp(style,"minimal"))||(strcmp(format,"24h")&&strcmp(format,"12h")))return bad(error,"Invalid idle clock style or hour format");
    return 1;
}
int desk_local_time(const char *zone,time_t epoch,struct tm *local,int *offset){
    const DeskZone *rule=desk_zone_find(zone);
    int64_t raw=(int64_t)epoch;
    if(!rule||!local||raw<1577836800LL||raw>=4102444800LL)return 0;
    int delta=desk_zone_offset(rule,raw);
    int64_t seconds=raw+delta;
    if(seconds>=4102444800LL||(sizeof(time_t)<=4&&seconds>INT32_MAX))return 0;
    time_t shifted=(time_t)seconds;
    struct tm *value=gmtime(&shifted);if(!value)return 0;
    if(offset)*offset=delta;
    *local=*value;return 1;
}
static uint64_t elapsed(uint64_t now,uint64_t since){return now>=since?now-since:0;}
/* The calendar selects a window. Only the monotonic clock measures how
 * long the user has been idle. Midnight belongs to the previous evening
 * in a wrapping interval; neither midnight nor a DST fold resets its timer. */
static int idle_window(const cJSON *settings,DeskDisplay *s,const struct tm *local,int offset,uint64_t mono){
    const cJSON *policy=dj_get(settings,"idlePolicy");
    int key=0;
    int64_t day=-1;
    if(dj_bool(policy,"scheduled",0)&&dj_bool(dj_get(settings,"idleClock"),"enabled",0)){
        int start=(int)dj_num(policy,"startMinute",1380),end=(int)dj_num(policy,"endMinute",420);
        key=1+start*1440+end;
        if(s->clock_valid){
            int minute=60*local->tm_hour+local->tm_min;
            int inside=start<end?(minute>=start&&minute<end):(minute>=start||minute<end);
            if(inside)day=((int64_t)s->wall+offset)/86400-(minute<start);
        }
    }
    if(s->window_key!=key||s->window_day!=day){
        s->last_activity=mono;
        s->window_day=day;s->window_key=key;
        return 1;
    }
    return 0;
}
void desk_display_init(Desk *d,uint64_t mono,time_t wall){
    DeskDisplay *s=&d->display;memset(s,0,sizeof(*s));s->initialized=1;s->state=DESK_DISPLAY_ACTIVE;s->reason=DESK_REASON_ACTIVITY;s->last_activity=s->now=s->last_update=s->transition_start=mono;s->wall=wall;s->target=s->effective=(int)dj_num(d->settings,"brightness",35);s->transition_from=s->effective;s->next_frame=mono;
    struct tm local;int offset=0;
    s->clock_valid=desk_local_time(dj_str(d->settings,"timeZone","UTC"),wall,&local,&offset);
    idle_window(d->settings,s,&local,offset,mono);
}
int desk_display_update_at(Desk *d,uint64_t mono,time_t wall){
    DeskDisplay *s=&d->display;cJSON *idle=dj_get(d->settings,"idleClock");struct tm local;int old_state,old_valid,target,dirty=0,offset=0;double duration,age;
    if(!s->initialized)desk_display_init(d,mono,wall);
    old_state=s->state;old_valid=s->clock_valid;s->now=mono;s->wall=wall;s->warning[0]=0;s->clock_valid=desk_local_time(dj_str(d->settings,"timeZone","UTC"),wall,&local,&offset);
    int changed_window=idle_window(d->settings,s,&local,offset,mono);
    int cards=!strcmp(dj_str(d->settings,"mode","cards"),"cards");
    /* Report the user's intent independently of sleep fades and hard clamps.
     * The side-screen process owns the PWM when the desktop is extended. */
    int requested=cards && d->home.brightness>0?d->home.brightness:(int)dj_num(d->settings,"brightness",35);
    if(s->brightness_request!=requested){
        s->brightness_request=requested;
        desk_battery_brightness(requested,-1);
    }
    if(mono<s->last_update){s->last_activity=mono;s->transition_start=mono;s->next_frame=mono;}
    if(!cards){
        s->state=DESK_DISPLAY_ACTIVE;s->reason=DESK_REASON_ACTIVITY;s->last_activity=mono;s->last_update=mono;s->idle_phase="busy";return old_state!=s->state;
    }
    int busy=desk_pocket_playing(d)||d->tv!=NULL||d->cast_sequence||d->clock_notice_visible;
    int enabled=dj_bool(idle,"enabled",0);
    int outside=s->window_key&&s->window_day<0;
    if(busy)s->last_activity=mono;
    if(s->reason==DESK_REASON_IDLE&&(!enabled||outside||busy||changed_window)){
        s->state=DESK_DISPLAY_ACTIVE;s->reason=DESK_REASON_ACTIVITY;s->last_activity=mono;
        d->next_carousel=mono+(uint64_t)dj_num(d->settings,"carouselSeconds",20)*1000;
    }
    if(!busy&&enabled&&!outside&&s->reason!=DESK_REASON_MANUAL&&
       (s->reason==DESK_REASON_IDLE||elapsed(mono,s->last_activity)>=(uint64_t)dj_num(idle,"idleSeconds",300)*1000)){
        const char *action=dj_str(dj_get(d->settings,"idlePolicy"),"action","clock");
        s->state=!strcmp(action,"off")?DESK_DISPLAY_OFF:DESK_DISPLAY_CLOCK;
        s->reason=DESK_REASON_IDLE;
    }
    s->idle_phase=s->standby?"standby":s->reason==DESK_REASON_MANUAL?"manual":busy?"busy":!enabled?"disabled":
        outside?(s->clock_valid?"awake":"waiting"):s->reason==DESK_REASON_IDLE?"idle":"counting";
    target=requested;
    if(s->state==DESK_DISPLAY_OFF)target=0;
    else if(s->state==DESK_DISPLAY_CLOCK){int low=(int)dj_num(idle,"brightness",8);if(target>low)target=low;}
    if(target!=s->target){s->target=target;s->transition_from=s->effective;s->transition_start=mono;}
    if(d->home.brightness>0&&s->state==DESK_DISPLAY_ACTIVE){
        /* A slider preview has already reached its target. On release there is
         * no old brightness to fade back from. */
        s->transition_from=target;
    }
    duration=dj_num(idle,"fadeSeconds",2)*1000;age=(double)elapsed(mono,s->transition_start);
    if(!target||duration<=0||age>=duration)s->effective=target;
    else s->effective=(int)lround(s->transition_from+(target-s->transition_from)*age/duration);
    if(s->effective<0)s->effective=0;if(s->effective>100)s->effective=100;
    /* Clamp AFTER fading so a cap drop does not spend two seconds above
     * the new limit. Reapply when the ceiling changes with no UI input. */
    int cap=desk_battery_cap();
    int actual=s->effective>cap?cap:s->effective;
    if(d->backlight_last!=actual){char error[DESK_ERR];if(!desk_backlight_level(d,(unsigned)s->effective,error))snprintf(s->warning,sizeof(s->warning),"%s",error);}
    if(d->backlight_last>=0) s->effective=d->backlight_last;
    if(!s->clock_valid)snprintf(s->warning,sizeof(s->warning),"Device clock is not initialized");
    if(s->state!=old_state){s->next_frame=mono;dirty=1;}
    if(s->state==DESK_DISPLAY_CLOCK){
        int seconds=dj_bool(idle,"showSeconds",0),clock_changed=s->clock_valid!=old_valid;
        if(s->clock_valid&&(seconds?wall!=s->last_frame_wall:wall/60!=s->last_frame_wall/60))clock_changed=1;
        if(mono>=s->next_frame||clock_changed){uint64_t period=seconds?1000:(s->clock_valid?(uint64_t)(60-((int64_t)wall%60))*1000:60000);s->next_frame=mono+period;s->last_frame_wall=wall;dirty=1;}
    }
    s->last_update=mono;return dirty;
}
int desk_display_poll(Desk *d){return desk_display_update_at(d,desk_millis(),time(NULL));}
int desk_display_input_at(Desk *d,uint64_t mono,time_t wall){
    d->hub_resume_owner[0]=0;  /* Local use takes precedence over a PC waking later. */
    DeskDisplay *s=&d->display;if(s->standby)return 1;
    int consumed;if(!s->initialized)desk_display_init(d,mono,wall);consumed=s->state!=DESK_DISPLAY_ACTIVE;s->state=DESK_DISPLAY_ACTIVE;s->reason=DESK_REASON_ACTIVITY;s->last_activity=mono;s->next_frame=mono;d->next_carousel=mono+(uint64_t)dj_num(d->settings,"carouselSeconds",20)*1000;
    desk_display_update_at(d,mono,wall);return consumed;
}
int desk_display_action_at(Desk *d,const char *action,uint64_t mono,time_t wall,char *error){
    DeskDisplay *s=&d->display;
    int standby=!strcmp(action,"standby");
    if(!standby&&strcmp(action,"sleep")&&strcmp(action,"wake")&&strcmp(action,"off"))return bad(error,"Invalid display action");
    if(strcmp(dj_str(d->settings,"mode","cards"),"cards")&&strcmp(action,"wake"))return bad(error,"unsupported: sleep/off require cards mode");
    if(!s->initialized)desk_display_init(d,mono,wall);
    if(s->standby&&strcmp(action,"wake"))return standby?1:bad(error,"请先唤醒屏幕");
    d->hub_resume_owner[0]=0;
    if(standby){
        if(!d->headless&&d->gpio_fd<0)return bad(error,"滚轮未就绪，暂不能软关机");
        if(d->clock_notice_visible)return bad(error,"请先关闭闹钟");
        if(!desk_backlight_level(d,0,error))return 0;
        s->standby=1;desk_input_standby(d,1);
    }
    if(!strcmp(action,"wake")){
        if(s->standby){
            int level=(int)dj_num(d->settings,"brightness",35);
            if(!desk_backlight_level(d,level,error))return 0;
            s->standby=0;s->effective=s->transition_from=level;
            desk_input_standby(d,0);d->touch_retry=0;
        }
        desk_display_input_at(d,mono,wall);
    }
    else{s->state=standby||!strcmp(action,"off")?DESK_DISPLAY_OFF:DESK_DISPLAY_CLOCK;s->reason=DESK_REASON_MANUAL;s->next_frame=mono;desk_display_update_at(d,mono,wall);}
    return 1;
}
int desk_display_action(Desk *d,const char *action,char *error){
    if(!desk_display_action_at(d,action,desk_millis(),time(NULL),error))return 0;
    if(d->display.standby){
        if(d->renderer)desk_renderer_interrupt(d);
        if(*d->cast_session)desk_cast_end(d);
        if(d->pocket)desk_pocket_suspend(d);
        if(d->tv)desk_tv_close(d);
        desk_providers_pause(d);
        d->home.pressed=d->home.gesture=d->home.brightness=0;
        /* The touch driver may still be inside its callback. Quiesce it on
         * the next tick, after it has finished dispatching the current frame. */
    }
    return desk_render(d,error);
}
cJSON *desk_display_status(Desk *d){
    DeskDisplay *s=&d->display;cJSON *v=cJSON_CreateObject();static const char *states[]={"active","clock","off"},*reasons[]={"activity","idle","manual"};
    int level=s->effective,target=s->target;
    if(desk_battery_v2()){
        DeskBatteryView battery=desk_battery_view();
        int requested=s->brightness_request>0?s->brightness_request:(int)dj_num(d->settings,"brightness",8);
        int cap=desk_battery_cap();
        if(strcmp(dj_str(d->settings,"mode","cards"),"cards")) {
            target=requested;
            level=battery.brightness_effective;
            cJSON_AddBoolToObject(v,"brightnessMeasured",level>=0);
            if(level<0) level=target<cap?target:cap;
        }
        cJSON_AddNumberToObject(v,"requestedBrightness",requested);
        cJSON_AddNumberToObject(v,"brightnessCap",cap);
        cJSON_AddStringToObject(v,"limitReason",battery.limit_reason?battery.limit_reason:"startup");
    }
    if(s->idle_phase)cJSON_AddStringToObject(v,"idlePhase",s->idle_phase);
    cJSON_AddBoolToObject(v,"canStandby",(d->gpio_fd>=0||d->headless)&&!strcmp(dj_str(d->settings,"mode","cards"),"cards"));
    cJSON_AddStringToObject(v,"state",states[s->state]);cJSON_AddStringToObject(v,"reason",reasons[s->reason]);if(level>=0)cJSON_AddNumberToObject(v,"effectiveBrightness",level);else cJSON_AddNullToObject(v,"effectiveBrightness");cJSON_AddNumberToObject(v,"targetBrightness",target);cJSON_AddNumberToObject(v,"idleSeconds",(double)(elapsed(s->now,s->last_activity)/1000));if(*s->warning)cJSON_AddStringToObject(v,"warning",s->warning);else cJSON_AddNullToObject(v,"warning");return v;
}
static void text_node(cJSON *nodes,const char *id,const char *text,int x,int y,int w,int h,int size,const char *color){cJSON *n=cJSON_CreateObject();cJSON_AddStringToObject(n,"id",id);cJSON_AddStringToObject(n,"type","text");cJSON_AddStringToObject(n,"text",text);cJSON_AddStringToObject(n,"color",color);cJSON_AddStringToObject(n,"align","center");cJSON_AddNumberToObject(n,"x",x);cJSON_AddNumberToObject(n,"y",y);cJSON_AddNumberToObject(n,"width",w);cJSON_AddNumberToObject(n,"height",h);cJSON_AddNumberToObject(n,"fontSize",size);cJSON_AddItemToArray(nodes,n);}
cJSON *desk_display_scene(Desk *d,int width,int height){
    DeskDisplay *s=&d->display;cJSON *idle=dj_get(d->settings,"idleClock"),*scene=cJSON_CreateObject(),*nodes=cJSON_CreateArray();struct tm local;int valid,dx=0,dy=0,size,hour,top,minimal=!strcmp(dj_str(idle,"style","digital"),"minimal");char clock[32],date[64];double scale=fmin(width/1024.0,height/768.0);
    cJSON_AddNumberToObject(scene,"width",width);cJSON_AddNumberToObject(scene,"height",height);cJSON_AddStringToObject(scene,"background","#000000");cJSON_AddItemToObject(scene,"nodes",nodes);if(s->state==DESK_DISPLAY_OFF)return scene;
    valid=desk_local_time(dj_str(d->settings,"timeZone","UTC"),s->wall,&local,NULL);size=(int)lround((minimal?104:128)*scale);if(size>256)size=256;if(size<24)size=24;
    if(dj_bool(idle,"positionDrift",1)){static const int offsets[8][2]={{-1,-1},{0,-1},{1,-1},{1,0},{1,1},{0,1},{-1,1},{-1,0}};unsigned phase=(unsigned)(s->now/60000)%8;dx=(int)lround(6*scale)*offsets[phase][0];dy=(int)lround(6*scale)*offsets[phase][1];}
    top=height/2-(int)(size*.85)+dy;
    if(valid){hour=local.tm_hour;if(!strcmp(dj_str(idle,"hourFormat","24h"),"12h"))hour=hour%12?hour%12:12;if(dj_bool(idle,"showSeconds",0))snprintf(clock,sizeof(clock),"%02d:%02d:%02d",hour,local.tm_min,local.tm_sec);else snprintf(clock,sizeof(clock),"%02d:%02d",hour,local.tm_min);}
    else snprintf(clock,sizeof(clock),"--:--");
    text_node(nodes,"idle-time",clock,width/10+dx,top,width*8/10,size*2,size,minimal?"#B6B6B6":"#E8E8E8");
    if(valid&&!strcmp(dj_str(idle,"hourFormat","24h"),"12h"))text_node(nodes,"idle-period",local.tm_hour<12?"AM":"PM",width/10+dx,top+size*7/5,width*8/10,(int)(44*scale),(int)(18*scale),"#858585");
    if(dj_bool(idle,"showDate",1)){
        if(valid)snprintf(date,sizeof(date),"%04d.%02d.%02d",local.tm_year+1900,local.tm_mon+1,local.tm_mday);else snprintf(date,sizeof(date),"时间待同步");
        text_node(nodes,"idle-date",date,width/10+dx,top+size*9/5,width*8/10,(int)(56*scale),(int)(24*scale),"#787878");
    }
    return scene;
}
