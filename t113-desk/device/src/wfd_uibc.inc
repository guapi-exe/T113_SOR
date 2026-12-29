/* Miracast generic input uses a second, source-owned TCP port. Only
 * SET_PARAMETER on the approved RTSP session can provide that port. */
#define WFD_GENERIC "input_category_list=GENERIC;generic_cap_list=SingleTouch, MultiTouch, Mouse;hidc_cap_list=none;port="
#define WFD_GENERIC_CAP WFD_GENERIC "none"
static void wfd_input_close(WfdInput *u){
#ifdef WFD_LIVE
    if(u->fd>=0)close(u->fd);
#endif
    u->fd=-1;u->connecting=0;u->count=u->head=u->used=0;
    u->blocked=u->held;
}
static void wfd_input_status(WfdMedia *w){
    WfdInput *u=&w->input;
    w->state.input_state=!u->port?WFD_NO_INPUT:u->broken?WFD_FAILED:
        !u->enabled?(u->asked&&!u->ack?WFD_DISABLED:WFD_NEGOTIATING):
        u->fd<0||u->connecting?WFD_CONNECTING:WFD_READY;
}
static void wfd_input_enable(WfdMedia *w,int yes){
    WfdInput *u=&w->input;
    u->ack=0;u->asked=1;
    if(!yes||!u->port){
        if(u->count||u->used)wfd_input_close(u);
        u->enabled=0;u->blocked=u->held;
    }else if(!u->enabled){
        u->enabled=1;u->blocked=u->held;
    }
    wfd_input_status(w);
}
static unsigned wfd_input_cap(char *p,int *multi){
    unsigned port=0,seen=0;
    int generic=0,single=0,mouse=0;
    *multi=0;
    while(*p){
        char *v=wfd_token(&p,';'),*k=wfd_token(&v,'=');v=wfd_trim(v);
        if(!strcasecmp(k,"port")){
            if((seen&1)||!wfd_dec(v,&port)||(port<1024&&port!=1000)||port>65535)return 0;
            seen|=1;
        }else if(!strcasecmp(k,"input_category_list")){
            if(seen&2)return 0;
            seen|=2;
            while(*v)if(!strcasecmp(wfd_token(&v,','),"GENERIC"))generic=1;
        }else if(!strcasecmp(k,"generic_cap_list")){
            if(seen&4)return 0;
            seen|=4;
            while(*v){
                char *type=wfd_token(&v,',');
                if(!strcasecmp(type,"MultiTouch"))*multi=1;
                if(!strcasecmp(type,"SingleTouch"))single=1;
                if(!strcasecmp(type,"Mouse"))mouse=1;
            }
        }
    }
    return generic&&(single||mouse||*multi)?port:0;
}
static int wfd_input_set(WfdMedia *w,unsigned seq,char *cap,int setting){
    WfdInput *u=&w->input;
    char echo[320]={0};
    if(cap){
        int multi=0;size_t n=strlen(cap);
        if(n<sizeof echo&&!strpbrk(cap,"\r\n"))memcpy(echo,cap,n+1);
        unsigned port=echo[0]?wfd_input_cap(cap,&multi):0;
#ifdef WFD_LIVE
        if(port==ntohs(w->peer.sin_port))port=0;
#endif
        if(!port)strcpy(echo,"none");
        if(u->port!=port||u->multi!=multi||u->broken){
            int held=u->held,denied=u->asked&&!u->ack&&!u->enabled;
            wfd_input_close(u);
            *u=(WfdInput){.fd=-1,.multi=multi,.port=port,.held=held,.blocked=held,.asked=denied};
        }
    }
    if(setting>=0)wfd_input_enable(w,setting);
    wfd_input_status(w);
    if(!cap)return wfd_printf(w,"RTSP/1.0 200 OK\r\nCSeq: %u\r\n\r\n",seq);
    return wfd_printf(w,"RTSP/1.0 200 OK\r\nCSeq: %u\r\nContent-Type: text/parameters\r\nContent-Length: %u\r\n\r\nwfd_uibc_capability: %s\r\n",seq,(unsigned)(sizeof "wfd_uibc_capability: \r\n"-1+strlen(echo)),echo);
}
/* M15 has an independent CSeq so it can never delay PLAY, an IDR repair,
 * or a user's PAUSE. A refusal or timeout has no effect on A/V. */
static void wfd_input_request(WfdMedia *w){
    WfdInput *u=&w->input;
    if(u->ack&&w->now-u->requested>=3000)wfd_input_enable(w,0);
    if(u->asked||u->broken||!u->port||!w->state.playing||
       !w->session[0]||w->queued||w->pending||w->now-w->since<150)return;
    u->requested=w->now;u->asked=1;u->ack=++w->cseq;
    const char text[]="wfd_uibc_setting: enable\r\n";
    if(wfd_printf(w,"SET_PARAMETER rtsp://localhost/wfd1.0 RTSP/1.0\r\nCSeq: %u\r\nSession: %s\r\nContent-Type: text/parameters\r\nContent-Length: %u\r\n\r\n%s",u->ack,w->session,(unsigned)sizeof text-1,text)<0)wfd_input_enable(w,0);
}
static int wfd_input_queue(WfdMedia *w,int type,const WfdFinger *points,unsigned n){
    WfdInput *u=&w->input;
    if(!n||n>UI_MAX)return 0;
    unsigned next=(u->head+u->used)%UI_QUEUE;
    WfdInputPacket *pkt=&u->packets[next];
    if(type==UI_MOVE&&u->used){
        WfdInputPacket *last=&u->packets[(next+UI_QUEUE-1)%UI_QUEUE];
        if(!last->offset&&last->bytes[4]==UI_MOVE)pkt=last;
    }
    if(pkt==&u->packets[next]){
        if(u->used==UI_QUEUE){wfd_input_close(u);u->broken=1;wfd_input_status(w);return 0;}
        if(!u->used)u->queued_at=w->now;
        u->used++;
    }
    uint8_t *p=pkt->bytes;
    pkt->offset=0;pkt->length=(uint8_t)(8+5*n);
    p[0]=p[1]=p[2]=p[5]=0;p[3]=pkt->length;p[4]=(uint8_t)type;
    p[6]=(uint8_t)(1+5*n);p[7]=(uint8_t)n;
    for(unsigned i=0;i<n;i++){
        const WfdFinger *a=&points[i];
        p[8+5*i]=a->id;p[9+5*i]=a->x>>8;p[10+5*i]=(uint8_t)a->x;
        p[11+5*i]=a->y>>8;p[12+5*i]=(uint8_t)a->y;
    }
    return 1;
}
static void wfd_input_release(WfdMedia *w){
    WfdInput *u=&w->input;
    if(u->count)wfd_input_queue(w,UI_UP,u->active,u->count);
    u->count=0;u->blocked=u->held;
}
static int wfd_input_changed(const WfdInput *u,const DscWfdProjection *v){
    return u->count&&!dsc_wfd_same_view(&u->viewport,v);
}
static void wfd_input_report(WfdMedia *w,const DscWfdProjection *v,const WfdContact *points,int n){
    WfdInput *u=&w->input;
    if(n>=0)u->held=n!=0;
    if(n<=0||!points||n>UI_MAX||(!u->multi&&n>1)||u->blocked||
       w->state.input_state!=WFD_READY||!w->state.visible||!w->state.playing||
       !v||v->width!=w->state.width||v->height!=w->state.height||wfd_input_changed(u,v)){
        wfd_input_release(w);return;
    }
    WfdFinger frame[UI_MAX],up[UI_MAX],down[UI_MAX];
    unsigned keep=0,inuse=0,nu=0,nd=0;
    int moved=0;
    for(int i=0;i<n;i++){
        double x=points[i].x,y=points[i].y;
        if(points[i].id<0||!dsc_wfd_unproject(v,&x,&y)){wfd_input_release(w);return;}
        for(int j=0;j<i;j++)if(points[j].id==points[i].id){wfd_input_release(w);return;}
        WfdFinger *p=&frame[i];
        *p=(WfdFinger){points[i].id,(uint16_t)(x*(v->width-1)+.5),(uint16_t)(y*(v->height-1)+.5),255};
        for(unsigned j=0;j<u->count;j++)if(u->active[j].tracking==p->tracking){
            p->id=u->active[j].id;keep|=1u<<j;inuse|=1u<<p->id;
            moved|=(p->x!=u->active[j].x||p->y!=u->active[j].y);break;
        }
    }
    for(unsigned j=0;j<u->count;j++)if(!(keep&(1u<<j)))up[nu++]=u->active[j];
    for(int i=0;i<n;i++)if(frame[i].id==255){
        unsigned id=0;while(inuse&(1u<<id))id++;
        frame[i].id=(uint8_t)id;inuse|=1u<<id;down[nd++]=frame[i];
    }
    if(nu&&!wfd_input_queue(w,UI_UP,up,nu))return;
    if(nd&&!wfd_input_queue(w,UI_DOWN,down,nd))return;
    if(moved&&!wfd_input_queue(w,UI_MOVE,frame,(unsigned)n))return;
    u->count=(unsigned)n;u->viewport=*v;
    memcpy(u->active,frame,u->count*sizeof *frame);
}
