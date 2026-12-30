#include "../include/wfd_budget.h"
/* DLNA and Miracast share the idle page, but never a hardware decoder. */
static void mirror_end(Desk *d,int code,uint64_t now){
    TV *v=d->tv;
    if(v->mirror){
        const WfdMediaInfo *i=&v->mirror_info;
        int height=i->height?dsc_wfd_resolution(i->width,i->height):i->selected_height;
        /* A new capability exchange requires a fresh phone connection. Keep
         * the lower tier local to this TV page and expire it automatically. */
        if(height>480&&(code==WFD_MEMORY||code==WFD_DECODER||
                ((code==WFD_FORMAT||code==WFD_TIMEOUT)&&!i->visible))){
            v->mirror_cap=height>1080?1080:height>720?720:480;v->mirror_retry_at=now+120000;
        }
        wfd_media_stop(v->mirror);v->mirror=NULL;
        sound_end(d);
        if(!v->visual)desk_renderer_phone(d,DESK_PHONE_RESTORE);
        reveal(d);
    }
    if(v->closing)wfd_link_stop(&v->wfd);
    else if(v->wfd.phase!=WFD_RETRY)wfd_link_resume(&v->wfd,now);
    v->probe_at=0;v->dirty=1;
    v->playing=v->paused=v->audio=v->frames=v->decoded=v->width=v->height=0;
    v->codec=v->photo=v->position=v->duration=0;
    v->failed=v->error_wfd=0;
    if(code<0){v->error_wfd=code;v->error_until=now+6500;}
    memset(&v->mirror_info,0,sizeof v->mirror_info);
    desk_cast_menu_close(d);d->cast_turn=0;
}
static int mirror_poll(Desk *d,uint64_t now){
    TV *v=d->tv;WfdLink *w=&v->wfd;
    if(v->mirror_retry_at&&now>=v->mirror_retry_at){v->mirror_cap=0;v->mirror_retry_at=0;}
    if(v->error_wfd&&now>=v->error_until){v->error_wfd=0;v->dirty=1;}
    if((d->direct.phase!=DIRECT_OFF&&d->direct.phase!=DIRECT_FAILED)||*d->cast_session||v->owner||
       v->child||v->stopping||v->next_play||(d->tv_backend&&!v->mirror)||(!wfd_busy(w)&&(v->playing||v->down||d->cast_menu.rows))){
        if(w->phase!=WFD_OFF){
            if(wfd_busy(w)||v->mirror)mirror_end(d,0,now);
            else{wfd_link_stop(w);v->dirty=1;}
        }
        return 0;
    }
    WfdPhase old=w->phase;const char *old_problem=w->problem;
    wfd_link_poll(w,v->name,now);
    if(old!=w->phase||old_problem!=w->problem){
        v->dirty=1;
        if(w->phase==WFD_ASK){
            v->confirm=(WfdPrompt){0};v->down=v->error_wfd=0;
            offline(v);
        }
        if(!wfd_busy(w))v->probe_at=0;
    }
    if(!wfd_busy(w)){
        if(v->mirror)mirror_end(d,0,now);
        return 0;
    }
    if(w->phase!=WFD_STREAM)return 1;
    if(!v->mirror){
        v->min_kb=v->start_kb=v->low_samples=v->mapped_kb=v->map_limit_kb=0;
        v->required_kb=v->denied_kb=v->buffering=v->alloc_seen=v->guarded=0;
        v->source_width=v->source_height=v->http_status=v->fetch_code=0;
        v->sample_at=0;
        desk_printers_video(d,1);desk_renderer_interrupt(d);
        if(!desk_renderer_phone(d,DESK_PHONE_PREPARE)||
           !(v->mirror=wfd_media_start(w->group.iface,DIRECT_HOST,w->ip,w->port,now))){
            desk_renderer_phone(d,DESK_PHONE_RESTORE);desk_printers_video(d,0);
            mirror_end(d,WFD_IO,now);return 1;
        }
        /* M3 is answered only once. Free the idle widget tree before the
         * first offer if the panel-sized RGB layer would crowd out HD and
         * two reference pictures. Keep the confirmation UI until approved;
         * if parking fails the regular budget picks a safe lower tier. */
        if(!v->mirror_cap||v->mirror_cap>=1080){
            int cma=0,kb=tv_available(&cma);
            if(kb>0&&!dsc_wfd_fits(kb,cma,1920,v->mirror_cap==1080?1080:1200,2))
                desk_renderer_tv_park(d,1);
        }
        v->started=now;v->first_ms=0;v->codec=264;
    }
    // Retain enough ordinary RAM to restore the UI. DMA pages are not general
    // purpose headroom. Use the same hard floor as the reduced video player.
    if(now>=v->sample_at){
        int cma=0,kb=tv_available(&cma);
        v->sample_at=now+(v->decoded>12?250:75);
        v->current_kb=kb;v->cma_kb=cma;
        wfd_media_budget(v->mirror,kb,cma,v->mirror_cap?v->mirror_cap:1200);
        if(kb>0){
            if(!v->start_kb)v->start_kb=kb;
            if(!v->min_kb||kb<v->min_kb)v->min_kb=kb;
            int guard=cma>0&&cma<=kb&&cma+7168>13312?cma+7168:13312;
            v->low_samples=kb<guard?v->low_samples+1:0;
            if(kb<guard-3072||v->low_samples>=(v->decoded>12?5:2)){
                v->guarded=1;mirror_end(d,WFD_MEMORY,now);return 1;
            }
        }
    }
    WfdMediaInfo *i=&v->mirror_info;
    if(d->cast_menu.rows||d->clock_notice_visible||d->display.state!=DESK_DISPLAY_ACTIVE||desk_management_pairing_active())
        wfd_media_contacts(v->mirror,NULL,-1);
    int angle=desk_cast_rotation(d),rc=wfd_media_poll(v->mirror,angle,now,i);
    if(rc<=0){mirror_end(d,rc,now);return 1;}
    if(i->visible&&!v->visual){
        desk_renderer_interrupt(d);
        if(!desk_renderer_phone(d,DESK_PHONE_VISIBLE)){mirror_end(d,WFD_DECODER,now);return 1;}
        v->first_ms=(int)(now-v->started);v->visual=1;
    }
    v->display_angle=angle;v->audio=i->audio;v->playing=i->playing||i->paused;v->paused=i->paused;
    v->frames=v->decoded=i->frames;v->width=i->width;v->height=i->height;
    return 1;
}
void desk_tv_contacts(Desk *d,const DeskTouchPoint *points,int n){
    if(!desk_tv_mirroring(d))return;
    TV *v=d->tv;
    WfdContact sample[10];
    if(n>10||!points||!v->visual||d->cast_menu.rows||d->clock_notice_visible||
        d->display.state!=DESK_DISPLAY_ACTIVE||desk_management_pairing_active()){
        wfd_media_contacts(v->mirror,NULL,n? -1:0);return;
    }
    for(int i=0;i<n;i++)sample[i]=(WfdContact){points[i].id,points[i].x,points[i].y};
    wfd_media_contacts(v->mirror,sample,n);
}
static void mirror_snapshot(const TV *v,cJSON *r){
    static const char *const phases[]={"off","listening","confirm","connecting","address","stream","retry"};
    const WfdLink *w=&v->wfd;
    cJSON_AddBoolToObject(r,"miracast",w->phase==WFD_LISTEN||wfd_busy(w));
    cJSON_AddStringToObject(r,"miracastState",phases[w->phase]);
    cJSON_AddStringToObject(r,"miracastRetryStage",w->retry_stage?w->retry_stage:"");
    cJSON_AddBoolToObject(r,"miracastRecovering",w->resume_step!=0);
    cJSON_AddStringToObject(r,"miracastHint",v->error_wfd==WFD_PROTECTED?"此内容要求受保护的显示链路":
        v->error_wfd&&v->mirror_cap==1080?"请重新投屏，将自动尝试 1080p":
        v->error_wfd&&v->mirror_cap==720?"请重新投屏，将自动尝试 720p":
        v->error_wfd&&v->mirror_cap==480?"请重新投屏，将自动尝试兼容画质":
        v->error_wfd==WFD_FORMAT?"请使用兼容的 H.264 镜像":v->error_wfd==WFD_TIMEOUT?"未收到画面，请重新投屏":
        v->error_wfd==WFD_MEMORY?"可用内存不足，镜像已停止":v->error_wfd?"镜像连接中断，请重新投屏":w->problem?w->problem:"");
    cJSON_AddNumberToObject(r,"miracastError",v->error_wfd);
    static const char *const input[]={"unsupported","negotiating","disabled","connecting","ready","failed"};
    cJSON_AddStringToObject(r,"miracastInput",input[v->mirror_info.input_state]);
    cJSON_AddNumberToObject(r,"miracastInputEvents",v->mirror_info.input_events);
    cJSON_AddNumberToObject(r,"miracastMaxHeight",v->mirror?v->mirror_info.max_height:v->mirror_cap);
    cJSON_AddNumberToObject(r,"miracastSelectedHeight",v->mirror_info.selected_height);
    cJSON_AddNumberToObject(r,"miracastSelectedFps",v->mirror_info.selected_fps);
    if(v->mirror_info.playing&&v->mirror_info.visible&&v->mirror_info.display_fps>=0)
        cJSON_AddNumberToObject(r,"miracastDisplayFps",v->mirror_info.display_fps);
    cJSON_AddNumberToObject(r,"miracastRepairs",v->mirror_info.repairs);
    cJSON_AddNumberToObject(r,"miracastReordered",v->mirror_info.reordered);
    cJSON_AddNumberToObject(r,"miracastActiveWidth",v->mirror_info.active_width);
    cJSON_AddNumberToObject(r,"miracastActiveHeight",v->mirror_info.active_height);
    cJSON_AddNumberToObject(r,"miracastResizes",v->mirror_info.resizes);
    cJSON_AddBoolToObject(r,"miracastPortrait",v->mirror_info.portrait);
    cJSON_AddNumberToObject(r,"miracastPackets",v->mirror_info.packets);
    cJSON_AddNumberToObject(r,"miracastLost",v->mirror_info.lost);
    if(w->phase==WFD_ASK){
        char suffix[5]={w->peer[12],w->peer[13],w->peer[15],w->peer[16],0};
        cJSON_AddStringToObject(r,"miracastPeer",suffix);cJSON_AddBoolToObject(r,"allowFocus",v->confirm.focus);
    }
}
static int mirror_prompt(Desk *d,const cJSON *event,const char *key,char *error){
    TV *v=d->tv;
    int answer=wfd_prompt_input(&v->confirm,d,event,key,v->wfd.expires,desk_millis());
    if(answer==WFD_PROMPT_IGNORE)return 1;
    if(answer>=0){
        v->confirm=(WfdPrompt){0};wfd_link_answer(&v->wfd,answer,desk_millis());
        if(!wfd_busy(&v->wfd))v->probe_at=0;
    }
    return desk_render(d,error);
}
