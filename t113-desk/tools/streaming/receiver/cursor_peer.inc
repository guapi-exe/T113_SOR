/* Optional, authenticated CUR1 subscription on the existing control port.
 * One thread and at most one unacknowledged position. No video queue or
 * decoder lock in the move/ACK path. A video disconnect revokes the grant. */
struct cursor_peer { SSL *ssl; int fd; pthread_t thread; };
static void *cursor_worker(void *arg){
    struct cursor_peer *peer=arg;
    uint8_t header[16],bitmap[CURSOR_MAX*CURSOR_MAX*4];
    uint32_t next=1;
    if(ssl_write_all(peer->ssl,"CACK",4))while(!stopping){
        /* One pending sample, no timer thread. Flush the final position even
         * if video delivery stops or the host has stopped moving the mouse. */
        int timeout=cursor_flush_timeout();
        if(timeout<0)break;
        if(timeout&&!SSL_pending(peer->ssl)){
            struct pollfd p={peer->fd,POLLIN,0};
            int rc=poll(&p,1,timeout);
            if(rc==0||(rc<0&&errno==EINTR))continue;
            if(rc<0||!(p.revents&POLLIN))break;
        }
        if(!ssl_read_all(peer->ssl,header,sizeof(header)))break;
        if(memcmp(header,"CUR1",4)||be32(header+4)!=next++)break;
        unsigned x=be16(header+8),y=be16(header+10),w=header[12],h=header[13],hx=header[14],hy=header[15];
        if((x>=W||y>=H)&&!(x==65535&&y==65535&&!w))break;
        if(w){
            if(w>CURSOR_MAX||!h||h>CURSOR_MAX||hx>=w||hy>=h)break;
            if(!ssl_read_all(peer->ssl,bitmap,w*h*4))break;
        }else if(h||hx||hy)break;
        if(!cursor_update(x,y,w,h,hx,hy,bitmap)||!ssl_write_all(peer->ssl,header+4,4))break;
    }
    cursor_end();shutdown(peer->fd,SHUT_RDWR);return NULL;
}
static void cursor_stop(struct cursor_peer *peer){
    if(!peer->ssl)return;
    shutdown(peer->fd,SHUT_RDWR);pthread_join(peer->thread,NULL);
    SSL_free(peer->ssl);close(peer->fd);peer->ssl=NULL;
}
static int cursor_accept(struct cursor_peer *peer,SSL *ssl,int fd){
    /* Only a paired peer can reach this point. The USB port is forwarded to
     * loopback. Do not present a pointer for a different transport. */
    struct sockaddr_in addr;socklen_t len=sizeof(addr);
    if(getpeername(fd,(struct sockaddr *)&addr,&len)<0||addr.sin_family!=AF_INET)return 0;
    unsigned lane=ntohl(addr.sin_addr.s_addr)!=INADDR_LOOPBACK;
    pthread_mutex_lock(&mx);
    int eligible=connected&&mode==lane;
    unsigned session=connections;
    pthread_mutex_unlock(&mx);
    if(!eligible)return 0;
    cursor_stop(peer);
    /* Startup may overlap the fb0 -> video handoff. Retry the entire probe,
     * without holding mx across the wait and never cross a video session. */
    int ok=0;
    for(int attempt=0;!ok&&attempt<3;attempt++){
        if(attempt)usleep(20000);
        pthread_mutex_lock(&mx);
        eligible=!stopping&&connected&&mode==lane&&session==connections;
        if(eligible){
            enum cursor_surface surface=page||!have_frame?CURSOR_OFF:
                video_visible()?CURSOR_VIDEO:CURSOR_RGB;
            ok=cursor_begin(surface,orientation);
        }
        pthread_mutex_unlock(&mx);
        if(!eligible)break;
    }
    if(!ok)return 0;
    int one=1;setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof(one));
    peer->fd=fd;peer->ssl=ssl;
    if(pthread_create(&peer->thread,NULL,cursor_worker,peer)){
        peer->ssl=NULL;cursor_end();return 0;
    }
    return 1;
}
