/* WFD M1-M7 and session control. No URI is ever dereferenced, resolved or
 * followed: the URL is just a request target on the existing connection. */
static int wfd_printf(WfdMedia *w,const char *fmt,...){
    size_t room=sizeof w->tx-w->queued;
    va_list ap;va_start(ap,fmt);
    int n=vsnprintf(w->tx+w->queued,room,fmt,ap);va_end(ap);
    if(n<0||(size_t)n>=room)return WFD_PROTOCOL;
    w->queued+=(size_t)n;return 1;
}
static int wfd_request(WfdMedia *w,int cmd){
    static const char *const methods[]={"","OPTIONS","SETUP","PLAY","PAUSE","TEARDOWN","SET_PARAMETER"};
    if(w->pending&&cmd!=R_TEARDOWN)return 0;
    if(cmd>=R_PLAY&&!w->session[0])return 0;
    w->waiting=++w->cseq;w->pending=cmd;w->requested=w->now;
    if(cmd==R_OPTIONS)return wfd_printf(w,"OPTIONS * RTSP/1.0\r\nCSeq: %u\r\nRequire: org.wfa.wfd1.0\r\n\r\n",w->waiting);
    if(cmd==R_SETUP)return wfd_printf(w,"SETUP %s RTSP/1.0\r\nCSeq: %u\r\nTransport: RTP/AVP/UDP;unicast;client_port=%u\r\n\r\n",w->uri,w->waiting,w->port);
    int rc=wfd_printf(w,"%s %s RTSP/1.0\r\nCSeq: %u\r\nSession: %s\r\n",methods[cmd],cmd==R_IDR?"rtsp://localhost/wfd1.0":w->uri,w->waiting,w->session);
    if(rc<0)return rc;
    if(cmd==R_IDR){
        const char text[]="wfd_idr_request\r\n";
        w->last_idr=w->now;w->state.repairs++;w->repair=0;w->repair_requested=1;
        return wfd_printf(w,"Content-Type: text/parameters\r\nContent-Length: %u\r\n\r\n%s",(unsigned)sizeof text-1,text);
    }
    return wfd_printf(w,"\r\n");
}
int wfd_media_pause(WfdMedia *w,int paused){
    if(!w||w->ended||!w->session[0]||w->pending)return 0;
    if(paused?!w->state.playing:!w->state.paused)return 0;
    return wfd_request(w,paused?R_PAUSE:R_PLAY)==1;
}
static char *wfd_trim(char *p){
    while(*p==' '||*p=='\t')p++;
    size_t n=strlen(p);
    while(n&&strchr(" \t\r",p[n-1]))p[--n]=0;
    return p;
}
static char *wfd_token(char **s,char delim){
    char *p=*s,*end=strchr(p,delim);
    if(end){*end=0;*s=end+1;}else *s=p+strlen(p);
    return wfd_trim(p);
}
static int wfd_dec(const char *s,unsigned *value){
    if(!s||!*s)return 0;
    unsigned n=0;
    for(;*s;s++){
        if(*s<'0'||*s>'9'||n>99999999u)return 0;
        n=n*10+(*s-'0');
    }
    *value=n;return 1;
}
#include "wfd_formats.inc"
#include "wfd_uibc.inc"
static int wfd_reply(WfdMedia *w,unsigned seq,char *body){
    const struct {const char *name,*value;} caps[]={
        {"wfd_video_formats",wfd_formats(w->state.max_height)},
        {"wfd_audio_codecs","LPCM 00000002 00"},
        {"wfd_client_rtp_ports",NULL},{"wfd_content_protection","none"},
        {"wfd_display_edid","none"},{"wfd_coupled_sink","none"},
        {"wfd_uibc_capability",WFD_GENERIC_CAP},{"wfd_uibc_setting",w->input.enabled?"enable":"disable"},{"wfd_standby_resume_capability","none"},
        {"wfd_connector_type","05"},{"wfd_3d_video_formats","none"},
        {"wfd2_video_formats",wfd2_formats(w->state.max_height)},{"wfd2_audio_codecs","LPCM 00000002 00"}
    };
    unsigned wanted=0;
    while(*body){
        char *key=wfd_token(&body,'\n');key=wfd_token(&key,':');
        for(unsigned j=0;j<sizeof caps/sizeof *caps;j++)if(!strcasecmp(key,caps[j].name))wanted|=1u<<j;
    }
    /* R2 descriptors supersede their R1 counterparts when both are asked for. */
    if(wanted&(1u<<11))wanted&=~1u;
    if(wanted&(1u<<12))wanted&=~2u;
    if(wanted&(1u|(1u<<11)))w->offered=1;
    if(!wanted)return wfd_printf(w,"RTSP/1.0 200 OK\r\nCSeq: %u\r\n\r\n",seq);
    char text[1024],ports[80];size_t n=0;
    snprintf(ports,sizeof ports,"RTP/AVP/UDP;unicast %u 0 mode=play",w->port);
    for(unsigned j=0;j<sizeof caps/sizeof *caps;j++)if(wanted&(1u<<j)){
        int k=snprintf(text+n,sizeof text-n,"%s: %s\r\n",caps[j].name,caps[j].value?caps[j].value:ports);
        if(k<0||(size_t)k>=sizeof text-n)return WFD_PROTOCOL;
        n+=k;
    }
    return wfd_printf(w,"RTSP/1.0 200 OK\r\nCSeq: %u\r\nContent-Type: text/parameters\r\nContent-Length: %u\r\n\r\n%s",seq,(unsigned)n,text);
}
static int wfd_set(WfdMedia *w,unsigned seq,char *body){
    int trigger=R_NONE,setting=-1;
    char *cap=NULL;
    while(*body){
        char *v=wfd_token(&body,'\n'),*key=wfd_token(&v,':');v=wfd_trim(v);
        if(!strcasecmp(key,"wfd_trigger_method")){
            if(!strcasecmp(v,"SETUP"))trigger=R_SETUP;
            else if(!strcasecmp(v,"TEARDOWN"))trigger=R_TEARDOWN;
            else if(!strcasecmp(v,"PAUSE"))trigger=R_PAUSE;
            else if(!strcasecmp(v,"PLAY"))trigger=R_PLAY;
            else return WFD_PROTOCOL;
        }else if(!strcasecmp(key,"wfd_presentation_URL")){
            v[strcspn(v," \t")]=0;
            if(strncasecmp(v,"rtsp://",7)||strlen(v)>=sizeof w->uri||strchr(v,'@'))return WFD_PROTOCOL;
            for(const char *p=v;*p;p++)if((unsigned char)*p<33||(unsigned char)*p>126)return WFD_PROTOCOL;
            strcpy(w->uri,v);
        }else if(!strcasecmp(key,"wfd_audio_codecs")||!strcasecmp(key,"wfd2_audio_codecs")){
            w->muted=!strcasecmp(v,"none");
            if(!w->muted){
                char *format=wfd_token(&v,' ');v=wfd_trim(v);
                if(strcasecmp(format,"LPCM")||strcmp(wfd_token(&v,' '),"00000002"))return WFD_FORMAT;
            }else wfd_quiet(w);
        }else if(!strcasecmp(key,"wfd_content_protection")&&strcasecmp(v,"none"))return WFD_PROTECTED;
        else if(!strcasecmp(key,"wfd_video_formats")||!strcasecmp(key,"wfd2_video_formats")){
            if(!strcasecmp(v,"none"))return WFD_FORMAT;
            int fps=0,selected=wfd_selection(v,!strcasecmp(key,"wfd2_video_formats"),w->state.max_height,&fps);
            if(!selected||selected>w->state.max_height)return WFD_FORMAT;
            w->offered=1;w->state.selected_height=selected;w->state.selected_fps=fps;
        }else if(!strcasecmp(key,"wfd_uibc_capability"))cap=cap?"":v;
        else if(!strcasecmp(key,"wfd_uibc_setting"))setting=setting<0&&!strcasecmp(v,"enable");
    }
    /* A phone can cancel while SETUP is still pending, or repeat M5 if our
     * response was lost. Acknowledge once per request; never queue two M8s. */
    if(trigger==R_TEARDOWN){
        if(wfd_printf(w,"RTSP/1.0 200 OK\r\nCSeq: %u\r\n\r\n",seq)<0)return WFD_PROTOCOL;
        wfd_quiet(w);
        if(!w->session[0]){w->ended=1;return 1;}
        if(w->pending==R_TEARDOWN)return 1;
        return wfd_request(w,R_TEARDOWN)==1?1:WFD_PROTOCOL;
    }
    if(trigger==R_SETUP&&(!w->ready||w->session[0]))return WFD_PROTOCOL;
    if(trigger>=R_PLAY&&!w->session[0])return WFD_PROTOCOL;
    if(wfd_input_set(w,seq,cap,setting)<0)return WFD_PROTOCOL;
    if(!trigger)return 1;
    if(w->pending==R_IDR)w->pending=R_NONE;
    return wfd_request(w,trigger)==1?1:WFD_PROTOCOL;
}
static int wfd_response(WfdMedia *w,unsigned seq,int code,char *session,char *transport){
    if(w->input.ack&&seq==w->input.ack){wfd_input_enable(w,code==200);return 1;}
    if(!w->pending||seq!=w->waiting)return 1; /* late IDR acknowledgement */
    int cmd=w->pending;w->pending=R_NONE;
    if(cmd==R_IDR)return 1;
    if(cmd==R_TEARDOWN){w->ended=1;return 1;}
    if(code!=200){
        if(cmd==R_PAUSE||(cmd==R_PLAY&&w->state.paused))return 1;
        return WFD_PROTOCOL;
    }
    if(cmd==R_OPTIONS)w->ready=1;
    if(cmd==R_SETUP){
        if(!session||!transport||strncasecmp(transport,"RTP/AVP",7))return WFD_PROTOCOL;
        session=wfd_token(&session,';');
        size_t n=strlen(session);
        if(!n||n>=sizeof w->session||strspn(session,"0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-_+")!=n)return WFD_PROTOCOL;
        strcpy(w->session,session);
        while(*transport){
            char *field=wfd_token(&transport,';');
            if(!strcasecmp(field,"multicast")||!strcasecmp(field,"RTP/AVP/TCP")||!strncasecmp(field,"interleaved=",12))return WFD_FORMAT;
            if(!strncasecmp(field,"server_port=",12)){
                field+=12;
                if(!wfd_dec(wfd_token(&field,'-'),&w->source_port)||w->source_port>65535)return WFD_PROTOCOL;
            }
        }
        return wfd_request(w,R_PLAY);
    }
    if(cmd==R_PLAY||cmd==R_PAUSE){
        if(w->state.paused||cmd==R_PAUSE)wfd_reset_rtp(w);
        w->state.playing=cmd==R_PLAY;w->state.paused=cmd==R_PAUSE;w->since=w->now;
        if(cmd==R_PAUSE)wfd_quiet(w);
    }
    return 1;
}
/* Handle arbitrary TCP fragmentation and pipelining. Parse into bounded
 * storage, without ever treating the following request as this body. */
static int wfd_messages(WfdMedia *w){
    while(w->received&&!w->ended){
        char head[4096];
        if(memchr(w->rx,0,w->received))return WFD_PROTOCOL;
        w->rx[w->received]=0;
        char *end=strstr(w->rx,"\r\n\r\n");
        if(!end)return w->received>=sizeof head?WFD_PROTOCOL:1;
        size_t n=(size_t)(end-w->rx);
        if(n>=sizeof head)return WFD_PROTOCOL;
        memcpy(head,w->rx,n);head[n]=0;n+=4;
        char *headers=head,*first=wfd_token(&headers,'\n'),*session=NULL,*transport=NULL;
        unsigned seq=0,length=0;int cseq=0,size=0;
        while(*headers){
            char *v=wfd_token(&headers,'\n'),*key=wfd_token(&v,':');v=wfd_trim(v);
            if(!strcasecmp(key,"CSeq")){
                if(cseq++||!wfd_dec(v,&seq))return WFD_PROTOCOL;
            }else if(!strcasecmp(key,"Content-Length")){
                if(size++||!wfd_dec(v,&length)||length>sizeof w->rx-1-n)return WFD_PROTOCOL;
            }else if(!strcasecmp(key,"Session"))session=v;
            else if(!strcasecmp(key,"Transport"))transport=v;
        }
        if(!cseq)return WFD_PROTOCOL;
        if(w->received<n+length)return 1;
        char *body=w->rx+n,save=body[length];body[length]=0;
        int rc=1;
        if(!strncmp(first,"RTSP/1.0 ",9)){
            char *status=first+9;unsigned code=0;
            if(!wfd_dec(wfd_token(&status,' '),&code))return WFD_PROTOCOL;
            rc=wfd_response(w,seq,(int)code,session,transport);
        }else if(!strstr(first," RTSP/1.0"))return WFD_PROTOCOL;
        else if(!strncmp(first,"OPTIONS ",8)){
            rc=wfd_printf(w,"RTSP/1.0 200 OK\r\nCSeq: %u\r\nPublic: org.wfa.wfd1.0, GET_PARAMETER, SET_PARAMETER\r\n\r\n",seq);
            if(rc==1&&!w->options){w->options=1;rc=wfd_request(w,R_OPTIONS);}
        }else if(!strncmp(first,"GET_PARAMETER ",14))rc=wfd_reply(w,seq,body);
        else if(!strncmp(first,"SET_PARAMETER ",14))rc=wfd_set(w,seq,body);
        else if(!strncmp(first,"TEARDOWN ",9)){
            rc=wfd_printf(w,"RTSP/1.0 200 OK\r\nCSeq: %u\r\n\r\n",seq);w->ended=1;
        }else rc=wfd_printf(w,"RTSP/1.0 405 Method Not Allowed\r\nCSeq: %u\r\n\r\n",seq);
        if(rc!=1)return rc;
        body[length]=save;
        w->received-=n+length;memmove(w->rx,body+length,w->received);
        w->active=w->now;
    }
    return 1;
}
