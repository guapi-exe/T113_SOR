static void adaptive(void){
    const char *format="wfd_video_formats\r\nwfd_uibc_capability\r\n";
    WfdMedia *w=fixture();
    wfd_media_budget(w,72000,13000,1200);
    assert(params(w,"GET",format)==1&&strstr(w->tx,"e1 00 01 10 00019ce1 10000000"));
    assert(params(w,"SET","wfd_video_formats: 00 00 02 10 00000000 10000000 00000000 00 0000 0000 00 none none\r\n")==1);
    assert(w->state.selected_height==1200);free(w);
    w=fixture();wfd_media_budget(w,72000,13000,1200);
    assert(params(w,"GET","wfd_video_formats\r\nwfd2_video_formats\r\nwfd_audio_codecs\r\nwfd2_audio_codecs\r\n")==1);
    assert(strstr(w->tx,"wfd2_video_formats: 71 01 01 0010 000000019ce3 000010000000")&&
           strstr(w->tx,"wfd2_audio_codecs: LPCM")&&!strstr(w->tx,"wfd_video_formats:")&&!strstr(w->tx,"enabled"));
    assert(params(w,"SET","wfd2_video_formats: 00 01 02 0010 000000000000 000010000000 000000000000 00 0000 0000 00 00 enabled\r\n")==1);
    assert(w->state.selected_height==1200);
    assert(params(w,"SET","wfd2_video_formats: 00 01 02 0001 000000008000 000000000000 000000000000 00 0000 0000 00 00\r\n")==1&&w->state.selected_height==720);
    assert(params(w,"SET","wfd2_video_formats: 00 01 02 0001 000000000002 000000000000 000000000000 00 0000 0000 00 00\r\n")==1&&w->state.selected_height==480);
    assert(params(w,"SET","wfd2_video_formats: 00 01 02 0010 000000000000 000040000000 000000000000 00 0000 0000 00 00\r\n")==WFD_FORMAT);free(w);
    w=fixture();wfd_media_budget(w,72000,13000,1080);
    assert(params(w,"GET",format)==1&&strstr(w->tx,"38 00 01 04 00019ce1")&&strstr(w->tx,"02 04 00019ce1"));
    assert(strstr(w->tx,WFD_GENERIC_CAP));
    wfd_media_budget(w,25000,10000,720);
    assert(w->state.max_height==1080&&w->available_kb==25000&&params(w,"GET",format)==1&&strstr(w->tx,"00019ce1"));
    assert(params(w,"SET","wfd_video_formats: 38 00 02 04 00000080 00000000 00000000 00 0000 0000 00 none none\r\n")==1);
    assert(w->state.selected_height==1080);free(w);
    w=fixture();wfd_media_budget(w,55000,15000,1080);
    assert(w->state.max_height==720);wfd_media_budget(w,78000,11000,720);
    assert(params(w,"GET",format)==1&&strstr(w->tx,"28 00 01 01 00008421"));
    assert(params(w,"SET","wfd_video_formats: 38 00 02 04 00000080\r\n")==WFD_FORMAT);free(w);
    w=fixture();wfd_media_budget(w,29000,9000,1080);
    assert(params(w,"GET",format)==1&&strstr(w->tx,"00 00 01 01 00000001"));free(w);
}
static void input_packets(void){
    WfdMedia *w=fixture();negotiate(w);assert(w->state.selected_height==720);
    assert(params(w,"SET","wfd_uibc_capability: " WFD_GENERIC "65536\r\n")==1&&!w->input.port);
    assert(params(w,"SET","wfd_uibc_capability: " WFD_GENERIC "1000;port=2345\r\n")==1&&!w->input.port);
    assert(params(w,"SET","wfd_uibc_capability: input_category_list=HIDC;generic_cap_list=SingleTouch;port=5432\r\n")==1&&!w->input.port);
    assert(params(w,"SET","wfd_uibc_capability: " WFD_GENERIC "4321\r\n")==1);
    WfdInput *u=&w->input;
    assert(w->state.input_state==WFD_NEGOTIATING&&u->port==4321&&u->multi);
    u->fd=5;w->queued=0;w->now+=200;wfd_input_request(w);
    assert(u->ack==4&&strstr(w->tx,"wfd_uibc_setting: enable")&&!w->pending);
    assert(sendtext(w,"RTSP/1.0 403 Forbidden\r\nCSeq: 4\r\n\r\n")==1);
    assert(w->state.input_state==WFD_DISABLED&&w->state.playing&&!u->ack);
    w->now+=5000;wfd_input_request(w);assert(!u->ack);
    assert(params(w,"SET","wfd_uibc_setting: enable\r\n")==1&&w->state.input_state==WFD_READY);
    w->state.visible=1;w->state.width=1280;w->state.height=720;
    DscWfdProjection v=dsc_wfd_layout(1280,720,90,438);
    WfdContact p[]={{192,.5,.5},{17,.54,.53}};
    wfd_input_report(w,&v,p,1);
    const uint8_t press[]={0,0,0,13,0,0,6,1,0,2,128,1,104};
    assert(u->used==1&&!memcmp(press,u->packets[0].bytes,sizeof press));
    p[0].x+=.02;wfd_input_report(w,&v,p,1);p[0].x+=.01;wfd_input_report(w,&v,p,1);
    assert(u->used==2&&u->packets[1].bytes[4]==UI_MOVE);
    wfd_input_report(w,&v,p,2);assert(u->count==2&&u->packets[2].bytes[8]==1);
    wfd_input_report(w,&v,p+1,1);assert(u->count==1&&u->active[0].id==1&&u->packets[3].bytes[4]==UI_UP);
    v.angle=270;wfd_input_report(w,&v,p+1,1);assert(u->blocked&&!u->count&&u->used==5);
    wfd_input_report(w,&v,p,1);assert(!u->count);
    wfd_input_report(w,&v,NULL,0);wfd_input_report(w,&v,p,1);assert(u->count==1);
    /* A rotated tall phone fills the physical width; bars are top/bottom. */
    assert(v.x==0&&v.y>0);p[0].y=0;wfd_input_report(w,&v,p,1);assert(!u->count&&u->blocked);
    assert(params(w,"SET","wfd_uibc_setting: disable\r\n")==1&&w->state.input_state==WFD_DISABLED&&!u->used);
    free(w);
    w=fixture();negotiate(w);assert(params(w,"SET","wfd_uibc_capability: " WFD_GENERIC "1000\r\n")==1);
    w->input.fd=5;w->queued=0;w->now+=200;wfd_input_request(w);assert(w->input.ack);
    w->now+=3000;wfd_input_request(w);assert(w->state.playing&&!w->input.ack&&w->state.input_state==WFD_DISABLED);
    assert(sendtext(w,"RTSP/1.0 200 OK\r\nCSeq: 4\r\n\r\n")==1&&!w->input.enabled);
    free(w);
}

static void telemetry(void){
    WfdMedia *w=fixture();wfd_media_budget(w,74000,12000,1200);
    assert(params(w,"GET","wfd_video_formats\r\n")==1);
    assert(params(w,"SET","wfd_video_formats: 30 00 02 02 00000040 00000000 00000000 00 0000 0000 00 none none\r\n")==1);
    assert(w->state.selected_fps==60&&w->state.selected_height==720);
    w->state.visible=w->state.playing=1;w->need_idr=0;wfd_sample_rate(w);
    assert(w->state.display_fps==-1);
    w->state.frames=46;w->now+=1100;wfd_sample_rate(w);assert(w->state.display_fps==42);
    w->now+=1000;wfd_sample_rate(w);assert(w->state.display_fps==0);
    w->state.playing=0;w->now+=3000;wfd_sample_rate(w);assert(w->state.display_fps==-1);
    w->state.playing=1;w->now+=2000;wfd_sample_rate(w);assert(w->state.display_fps==-1);
    w->now+=1000;w->state.frames+=30;wfd_sample_rate(w);assert(w->state.display_fps==30);
    wfd_discontinuity(w);w->last_idr=w->now-249;assert(!wfd_repair_due(w));
    ++w->now;assert(wfd_repair_due(w));w->pending=R_IDR;assert(!wfd_repair_due(w));
    w->pending=0;w->last_idr=w->now;w->repair_requested=1;
    wfd_discontinuity(w);w->now+=699;assert(!wfd_repair_due(w));
    ++w->now;assert(wfd_repair_due(w));free(w);
    w=fixture();wfd_media_budget(w,74000,12000,720);
    assert(params(w,"SET","wfd_video_formats: 30 00 02 02 00000040 00000000 00000000\r\n")==WFD_FORMAT);free(w);
    w=fixture();wfd_media_budget(w,74000,12000,1080);
    assert(params(w,"SET","wfd2_video_formats: 00 01 02 0004 000000010000 000000000000 000000000000\r\n")==1);
    assert(w->state.selected_fps==24&&w->state.selected_height==1080);
    assert(params(w,"SET","wfd_video_formats: 00 00 01 04 00000060 00000000 00000000\r\n")==WFD_FORMAT);free(w);
}
