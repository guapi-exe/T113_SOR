/* USB only: preserve one ordered mutual-TLS session across parallel ADB
 * forwards. No plaintext video, pairing material or commands in this layer.
 * Each round-robin fragment is uint16_be length plus up to 16 KiB ciphertext.
 * The desktop receives the small TLS replies on the first socket. */
enum { BUNDLE_PORT=49363, BUNDLE_MAX=4, BUNDLE_CHUNK=16384 };
struct usb_bundle { int count, lanes[BUNDLE_MAX], pipe; pthread_t thread; };
static int bundle_out(int fd,const void *p,size_t len){
    while(len&&!stopping){
        ssize_t n=send(fd,p,len,MSG_NOSIGNAL);
        if(n<0&&errno==EINTR)continue;
        if(n<=0)return 0;
        p=(const char*)p+n;len-=(size_t)n;
    }
    return !len;
}
static void *bundle_relay(void *arg){
    struct usb_bundle *b=arg;
    uint8_t buf[BUNDLE_CHUNK],head[2];int pos=0,index=0,left=0;
    while(!stopping){
        struct pollfd p[2]={{b->pipe,POLLIN,0},{b->lanes[index],POLLIN,0}};
        int rc=poll(p,2,500);
        if(rc<0&&errno==EINTR)continue;
        if(rc<0)break;
        if(p[0].revents){
            ssize_t n=recv(p[0].fd,buf,sizeof buf,0);
            if(n<=0||!bundle_out(b->lanes[0],buf,n))break;
        }
        if(!p[1].revents)continue;
        if(!left){
            ssize_t n=recv(p[1].fd,head+pos,2-pos,0);
            if(n<=0)break;
            pos+=(int)n;if(pos<2)continue;
            left=(head[0]<<8)|head[1];pos=0;
            if(!left||left>BUNDLE_CHUNK)break;
        }
        ssize_t n=recv(p[1].fd,buf,left,MSG_DONTWAIT);
        if(n<0&&(errno==EAGAIN||errno==EINTR))continue;
        if(n<=0||!bundle_out(b->pipe,buf,n))break;
        left-=(int)n;
        if(!left)index=(index+1)%b->count;
    }
    shutdown(b->pipe,SHUT_RDWR);return NULL;
}
static void bundle_close(struct usb_bundle *b){
    if(!b->count)return;
    shutdown(b->pipe,SHUT_RDWR);
    for(int i=0;i<b->count;i++)shutdown(b->lanes[i],SHUT_RDWR);
    pthread_join(b->thread,NULL);close(b->pipe);
    for(int i=0;i<b->count;i++)close(b->lanes[i]);
    b->count=0;
}
static int bundle_accept(int server,struct usb_bundle *b){
    uint8_t key[16]={0};int pair[2]={-1,-1};
    struct timeval to={1,0};int total=0,one=1;
    for(int i=0;i<BUNDLE_MAX;i++)b->lanes[i]=-1;
    do{
        struct pollfd listener={server,POLLIN,0};
        if(poll(&listener,1,900)<=0)goto fail;
        int fd=accept4(server,NULL,NULL,SOCK_CLOEXEC);if(fd<0)goto fail;
        setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof(one));
        setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&to,sizeof(to));
        setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&to,sizeof(to));
        uint8_t msg[22];
        if(recv(fd,msg,sizeof msg,MSG_WAITALL)!=sizeof msg||memcmp(msg,"DUB1",4)||
           msg[4]<2||msg[4]>BUNDLE_MAX||msg[5]>=msg[4]||b->lanes[msg[5]]>=0||
           (total&&(msg[4]!=b->count||memcmp(key,msg+6,sizeof key)))){close(fd);goto fail;}
        memcpy(key,msg+6,sizeof key);b->count=msg[4];b->lanes[msg[5]]=fd;
    }while(++total<b->count);
    if(socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,pair))goto fail;
    b->pipe=pair[1];setsockopt(b->pipe,SOL_SOCKET,SO_SNDTIMEO,&to,sizeof(to));
    if(!bundle_out(b->lanes[0],"DOK1",4)||pthread_create(&b->thread,NULL,bundle_relay,b))goto fail;
    return pair[0];
fail:
    for(int i=0;i<BUNDLE_MAX;i++)if(b->lanes[i]>=0)close(b->lanes[i]);
    if(pair[0]>=0){close(pair[0]);close(pair[1]);}
    b->count=0;return -1;
}
