/* Touch feedback only dirties the pressed button, never a second card buffer.
 * A navigation or scroll owns the display lock exclusively. */
static void forget_cue(Renderer *r){
    if(!r->cue.layer)return;
    lv_obj_del(r->cue.layer);
    if(r->cue.level)r->ui_pending|=UI_CUE;
    memset(&r->cue,0,sizeof r->cue);
}
static void step_cue(Renderer *r,uint64_t now){
    if(!r->cue.layer||now<r->cue.next)return;
    if(!r->active||r->queued||r->motion.kind!=STILL||r->motion.dragging){forget_cue(r);return;}
    int ms=motion_adjust_ms(r->cue.leaving?DSC_TOUCH_OUT_MS:DSC_TOUCH_IN_MS,r->motion_style,0);
    double t=r->motion_style==2?1:fmin(1.,(now-r->cue.started)/(double)ms);
    if(t>=1&&r->cue.leaving){forget_cue(r);return;}
    int level=coordinate(r->cue.leaving?r->cue.from*(1.-t)*(1.-t):28.*t*(2.-t));
    if(level!=r->cue.level){
        lv_obj_set_style_bg_opa(r->cue.layer,(lv_opa_t)level,0);
        r->cue.level=level;r->ui_pending|=UI_CUE;
    }
    r->cue.next=t>=1?UINT64_MAX:motion_next(r->cue.started,now);
}
void desk_renderer_touch_cue(Desk *d,const char *phase,double x,double y){
    Renderer *r=d->renderer;if(!r)return;
    uint64_t now=desk_millis();
    if(strcmp(phase,"down")){
        if(!r->cue.layer)return;
        if(!strcmp(phase,"cancel")||d->home.gesture||fabs(x-r->cue.x)*1024>12||fabs(y-r->cue.y)*768>12){forget_cue(r);return;}
        if(!strcmp(phase,"up")){
            if(!r->cue.level||r->motion_style==2){forget_cue(r);return;}
            r->cue.leaving=1;r->cue.from=r->cue.level;r->cue.started=r->cue.next=now;
        }
        return;
    }
    forget_cue(r);
    if(!d->focused||!r->display||!r->active||r->queued||r->staging||r->pending_native||r->motion.kind!=STILL||
       d->display.state!=DESK_DISPLAY_ACTIVE||d->clock_notice_visible||d->home.panel||d->settings_ui||d->screen_terminal||
       d->pocket||d->scroll.coasting||strcmp(dj_str(d->settings,"mode","cards"),"cards"))return;
    int index=0;double top=0;
    const cJSON *a=desk_card_target(d,x,y,&index,&top);if(!a)return;
    double w=dj_num(a,"width",0),h=dj_num(a,"height",0),left=dj_num(a,"x",0);
    double area=dj_num(d->frame,"width",0)*dj_num(d->frame,"height",0);
    if(w<8||h<8||w*h>area*.045)return;
    const DeskScroll *s=&d->scroll;
    if(s->live&&index>=s->action_start&&index<s->action_end){
        double end=fmin(top+h,s->top+s->height);top=fmax(top,s->top);h=end-top;
        if(h<8)return;
    }
    int light=!strcmp(dj_str(d->settings,"theme","dark"),"light");
    r->cue.layer=rectangle(lv_disp_get_layer_top(r->display),coordinate(left),coordinate(top),coordinate(w),coordinate(h),
                           color(light?"#111216":"#F8F9FC"),coordinate(fmin(18,h*.22)),0);
    r->cue.x=x;r->cue.y=y;r->cue.started=r->cue.next=now;
    step_cue(r,now);
}
