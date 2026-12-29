/* One in-flight browser block per player. No filename, local file path,
 * playlist or callback URL crosses this interface. */
static int web_file_id(TVPeer *p,char id[33]){
    return tv_header(p->in,"X-DSC-File",id,33)==1&&strlen(id)==32&&strspn(id,"0123456789abcdef")==32;
}
static int web_file_owner(TV *v,TVPeer *p){
    char id[33];
    return v->file_size&&v->owner==p->ip&&web_file_id(p,id)&&!strcmp(v->file_id,id);
}
static void web_file_poll(TV *v){
    if(v->file_fd<0||v->request.length)return;
    TVFileRead part;
    int n=recv(v->file_fd,&part,sizeof part,MSG_DONTWAIT|MSG_TRUNC);
    if(n<0&&(errno==EAGAIN||errno==EINTR))return;
    if(n!=sizeof part||!tv_file_valid(part,v->file_size)){drop(&v->file_fd);return;}
    v->part=v->part<INT_MAX-1?v->part+1:1;v->request=part;
}
static void web_file_next(TV *v,TVPeer *p,uint64_t now){
    if(!web_file_owner(v,p)||!running(v)){
        p->wait_file=0;web_reply(p,200,"{\"done\":true}",0,0);return;
    }
    if(!v->request.length){
        if(!p->wait_file){p->wait_file=now+750;p->expires=now+3000;}
        if(now<p->wait_file)return;
    }
    p->wait_file=0;
    char json[128];
    snprintf(json,sizeof json,"{\"part\":%d,\"offset\":%lld,\"length\":%d}",v->part,(long long)v->request.start,v->request.length);
    web_reply(p,200,json,0,0);
}
static void web_file_begin(Desk *d,TVPeer *p,const char *body){
    TV *v=d->tv;char id[33];
    /* 'kind:bytes' uses the same photo/audio hints as the URL player. */
    if(!web_file_id(p,id)||!body[0]||body[1]!=':'||!strchr("0234",*body))goto bad;
    int64_t size=tv_file_number(body+2,strlen(body+2));if(size<16)goto bad;
    reset_item(d);v->file_size=size;memcpy(v->file_id,id,33);
    v->owner=p->ip;strcpy(v->url,"dsc:phone");v->photo=*body-'0';
    if(play_item(d,0)){web_status(v,p);return;}
    reset_item(d);
bad:web_reply(p,400,"{}",0,0);
}
static void web_file_block(TV *v,TVPeer *p,const char *data,int n,int total){
    if(!p->photo){
        char part[16];
        if(!web_auth(v,p,1)){web_reply(p,403,"{}",0,0);return;}
        if(!web_file_owner(v,p)||tv_header(p->in,"X-DSC-Part",part,sizeof part)!=1||
           integer(part,INT_MAX-1)!=v->part||total!=v->request.length||n>total||total<=0)goto stale;
        for(int i=0;i<TV_PEERS;i++)if(v->peers[i].photo)goto stale;
        p->photo=malloc(total);if(!p->photo)goto stale;
        p->file_part=v->part;p->total=total;p->bytes=0;p->expires=desk_millis()+6500;
    }
    memcpy(p->photo+p->bytes,data,n);p->bytes+=n;
    if(p->bytes<p->total)return;
    if(!web_file_owner(v,p)||p->file_part!=v->part||v->request.length!=total||v->file_fd<0||
       send(v->file_fd,p->photo,total,MSG_NOSIGNAL|MSG_DONTWAIT)!=total)goto stale;
    v->request.length=0;free(p->photo);p->photo=NULL;p->file_part=0;
    web_file_next(v,p,desk_millis());return;
stale:web_reply(p,409,"{}",0,0);
}
