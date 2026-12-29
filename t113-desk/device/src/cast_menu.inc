/* The decoder owns the video plane. Paint a separate panel only on change. */
static int cast_menu_show(Desk *d,DeskCastMenu next){
    DeskCastMenu old=d->cast_menu;
    next.has_view=next.rows==CAST_MIRROR_ROWS||(next.rows==CAST_PHONE_ROWS&&d->cast_avc);
#ifdef DSC_PHONE_VIDEO
    next.view=next.has_view?video_phone_view():0;
#endif
    d->cast_menu=next;
#ifdef DSC_PHONE_VIDEO
    if(!d->headless&&!desk_renderer_cast_menu(d)){d->cast_menu=old;return 0;}
#else
    (void)old;
#endif
    return 1;
}
void desk_cast_menu_close(Desk *d){
    if(!d->cast_menu.rows)return;
    if(!cast_menu_show(d,(DeskCastMenu){0}))d->cast_menu=(DeskCastMenu){0};
    if(d->cast_touch.connected)d->cast_touch.blocked=!!d->orientation_contact;
}
void desk_cast_menu_refresh(Desk *d,int rows,int paused,uint64_t now){
    DeskCastMenu m=d->cast_menu;
    if(!m.rows)return;
    if(now>=m.until&&!d->orientation_contact){desk_cast_menu_close(d);return;}
    int angle=desk_cast_rotation(d);
    if(m.rows==rows&&m.angle==angle&&m.paused==paused)return;
    /* Changing transport state must not move Exit under an existing press. */
    m.focus=m.down=0;m.rows=rows;m.angle=angle;m.paused=paused;
    if(!cast_menu_show(d,m))desk_cast_menu_close(d);
}
static int cast_menu_hit(Desk *d,const cJSON *event){
    DeskCastMenu *m=&d->cast_menu;
    double x=dj_num(event,"x",-1),y=dj_num(event,"y",-1);
    if(!(x>=0&&x<=1&&y>=0&&y<=1))return -1;
    desk_rotation_inverse(m->angle,&x,&y);
    int turn=m->angle==90||m->angle==270;
    x=(x-.5)*(turn?d->height:d->width)+CAST_PANEL_W*.5;
    y=(y-.5)*(turn?d->width:d->height)+cast_panel_height(m->rows)*.5-CAST_PANEL_TOP;
    return x>=CAST_INSET&&x<CAST_PANEL_W-CAST_INSET&&y>=0&&y<m->rows*CAST_ROW?(int)y/CAST_ROW:-1;
}
void desk_cast_menu_open(Desk *d,int rows,int paused){
    uint64_t now=desk_millis();
    if(d->cast_menu.rows||!cast_menu_show(d,(DeskCastMenu){.rows=rows,.paused=paused,.angle=desk_cast_rotation(d),.until=now+12000}))return;
    if(d->cast_touch.connected){
        DscCastTouch *t=&d->cast_touch;
        t->size=t->head=0;
        cast_queue(t,(DscCastReport){.at=now,.frame=d->cast_sequence,.count=DSC_TOUCH_CANCEL});
        t->blocked=!!d->orientation_contact;
    }
}
int desk_cast_menu_input(Desk *d,const cJSON *event,int rows,int paused){
    const char *type=dj_str(event,"type","");
    int click=!strcmp(type,"click"),back=!strcmp(type,"back");
    DeskCastMenu m=d->cast_menu;
    uint64_t now=desk_millis();
    if(!m.rows){
        if(click||back)desk_cast_menu_open(d,rows,paused);
        return CAST_RETURN;
    }
    if(back){desk_cast_menu_close(d);return CAST_RETURN;}
    if(m.rows!=rows||m.paused!=paused||m.angle!=desk_cast_rotation(d)||now>=m.until){
        desk_cast_menu_refresh(d,rows,paused,now);return CAST_RETURN;
    }
    d->cast_menu.until=m.until=now+12000;
    if(!strcmp(type,"rotate")){
        double delta=dj_num(event,"delta",0);
        if(delta>=-100&&delta<=100){
            int step=(int)delta*(dj_bool(d->settings,"encoderReversed",0)?-1:1);
            m.focus=((m.focus+step)%rows+rows)%rows;m.down=d->cast_menu.down=0;
            if(m.focus!=d->cast_menu.focus)cast_menu_show(d,m);
        }
        return CAST_RETURN;
    }
    if(!strcmp(type,"touch")){
        const char *phase=dj_str(event,"phase","");
        int row=cast_menu_hit(d,event);
        if(!strcmp(phase,"down")){d->cast_menu.down=row+2;return CAST_RETURN;}
        if(!strcmp(phase,"cancel")||row+2!=m.down){d->cast_menu.down=0;return CAST_RETURN;}
        if(strcmp(phase,"up"))return CAST_RETURN;
        m.focus=row<0?0:row;
    }else if(!click)return CAST_RETURN;
    int action=cast_menu_action(&m,m.focus);
    if(action==CAST_TURN){
        int old=d->cast_turn;
        d->cast_turn=(old+1)%5;
        m.down=0;m.angle=desk_cast_rotation(d);
        if(!cast_menu_show(d,m)){
            d->cast_turn=old;
            desk_cast_menu_close(d);
        }else d->cast_retry_at=0;
        return CAST_RETURN;
    }
    if(action==CAST_VIEW){
#ifdef DSC_PHONE_VIDEO
        if(!video_cycle_view()&&d->cast_avc)video_wfd_projection(&d->cast_touch.viewport.shown);
        m.down=0;
        if(!cast_menu_show(d,m))desk_cast_menu_close(d);
#endif
        return CAST_RETURN;
    }
    desk_cast_menu_close(d);
    return action;
}
