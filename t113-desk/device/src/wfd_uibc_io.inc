/* Best effort UIBC. No listener, DNS, or routing outside the P2P group.
 * A slow/refusing source only loses its input channel, never the video. */
static void wfd_input_retry(WfdMedia *w){
    WfdInput *u=&w->input;
    wfd_input_close(u);
    if(u->tries>=3)u->broken=1;
    u->retry=w->now+400;wfd_input_status(w);
}
static void wfd_input_flush(WfdMedia *w){
    WfdInput *u=&w->input;
    if(!u->enabled||u->fd<0||u->connecting||!u->used)return;
    while(u->used){
        WfdInputPacket *p=&u->packets[u->head];
        ssize_t n=send(u->fd,p->bytes+p->offset,p->length-p->offset,MSG_NOSIGNAL|MSG_DONTWAIT);
        if(n<0&&wfd_again()&&w->now-u->queued_at<300)return;
        if(n<=0){wfd_input_retry(w);return;}
        p->offset+=(uint8_t)n;
        if(p->offset!=p->length)return;
        u->head=(u->head+1)%UI_QUEUE;u->used--;w->state.input_events++;
    }
}
static void wfd_input_tick(WfdMedia *w){
    WfdInput *u=&w->input;
    if(!u->port||u->broken)return;
    /* Some sources defer listen() until M15. Others require the TCP connect
     * first. Give early listeners a head start, then negotiate independently. */
    wfd_input_request(w);
    if(u->asked&&!u->ack&&!u->enabled){wfd_input_close(u);return;}
    if(u->fd<0){
        if(w->now<u->retry)return;
        u->tries++;u->started=w->now;
        u->fd=wfd_socket(w,SOCK_STREAM);
        if(u->fd<0||bind(u->fd,(struct sockaddr *)&w->local,sizeof w->local)){
            wfd_input_retry(w);return;
        }
        int one=1;setsockopt(u->fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof one);
        struct sockaddr_in peer=w->peer;peer.sin_port=htons((uint16_t)u->port);
        if(connect(u->fd,(struct sockaddr *)&peer,sizeof peer)){
            if(errno!=EINPROGRESS){wfd_input_retry(w);return;}
            u->connecting=1;
        }
    }
    if(u->connecting){
        struct pollfd p={.fd=u->fd,.events=POLLOUT};
        int rc=poll(&p,1,0);
        if((rc<0&&errno!=EINTR)||w->now-u->started>=2000){wfd_input_retry(w);return;}
        if(rc<=0)return;
        int error=0;socklen_t len=sizeof error;
        if(getsockopt(u->fd,SOL_SOCKET,SO_ERROR,&error,&len)||error){wfd_input_retry(w);return;}
        u->connecting=0;
    }
    /* Generic input is strictly sink -> source. Don't parse unexpected bytes. */
    char ch;
    ssize_t r=recv(u->fd,&ch,1,MSG_DONTWAIT);
    if(r>=0||!wfd_again()){wfd_input_retry(w);return;}
    wfd_input_status(w);
    if(!w->state.playing||!w->state.visible)wfd_input_release(w);
    wfd_input_flush(w);
}
void wfd_media_contacts(WfdMedia *w,const WfdContact *points,int n){
    if(!w)return;
    DscWfdProjection p;
    wfd_input_report(w,video_wfd_projection(&p)?&p:NULL,points,n);
    wfd_input_flush(w);
}
static void wfd_viewport(WfdMedia *w){
    DscWfdProjection p;
    int valid=video_wfd_projection(&p);
    w->state.active_width=valid?p.width-2*p.trim:0;
    w->state.active_height=valid?p.height-2*p.trim_y:0;
    w->state.portrait=valid&&w->state.active_width<w->state.active_height;
    if(wfd_input_changed(&w->input,valid?&p:NULL)){
        wfd_input_release(w);wfd_input_flush(w);
    }
}
