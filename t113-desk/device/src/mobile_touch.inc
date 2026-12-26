/* /v1/cast/touch: bounded, one-way companion stream for an opted-in cast.
 * No input route, no desktop or USB guest grant, no extension of video life. */
#ifndef _WIN32
#include <netinet/tcp.h>
#endif
static void touch_close(Desk *d,Client *c){
    if(cast_owner(d,c))desk_cast_end(d);
    client_close(c);
}
static void touch_start(Desk *d,Client *c){
    if(!cast_owner(d,c)||d->cast_usb_only||!*d->cast_touch.key){error_response(c,401,"No touch grant");return;}
    if(d->cast_touch.connected||!cast_allowed(d)){error_response(c,409,"Touch unavailable");return;}
    if(c->upgrade!=CAST_TOUCH||strcmp(c->method,"POST")||!c->json_body||c->expected-c->header>128){
        error_response(c,400,"Expected touch upgrade");return;
    }
    cJSON *body=dj_parse(c->input+c->header);
    const char *nonce=dj_str(body,"nonce","");
    if(strlen(nonce)==32&&strspn(nonce,"0123456789abcdef")==32)memcpy(c->nonce,nonce,33);
    cJSON_Delete(body);
    if(!*c->nonce){error_response(c,400,"Invalid challenge");return;}
    static const char accepted[]="HTTP/1.1 101 Switching Protocols\r\nConnection: Upgrade\r\nUpgrade: DSC-Touch/1\r\n\r\n";
    c->output=malloc(sizeof(accepted));if(!c->output){client_close(c);return;}
    memcpy(c->output,accepted,sizeof(accepted));c->output_length=sizeof(accepted)-1;
    int one=1;setsockopt(c->fd,IPPROTO_TCP,TCP_NODELAY,(const char *)&one,sizeof one);
    c->touch_stream=d->cast_touch.connected=1;
    c->sequence=0;c->touch_start=desk_millis();c->deadline=c->touch_start+2000;
}
static void touch_u16(unsigned char *p,unsigned v){p[0]=(unsigned char)(v>>8);p[1]=(unsigned char)v;}
static void touch_u32(unsigned char *p,uint32_t v){touch_u16(p,v>>16);touch_u16(p+2,v);}
/* RFC 2104 HMAC-SHA256 with a fixed 64-byte ASCII key from the physical
 * pairing. The nonce is fresh on every socket and never a credential. */
static void touch_sign(const char *key,const char *session,const char *nonce,unsigned char *wire){
    DscSha256 sha;unsigned char pad[64],inner[32];
    for(int i=0;i<64;i++)pad[i]=(unsigned char)(key[i]^0x36);
    dsc_sha_init(&sha);dsc_sha_update(&sha,pad,64);dsc_sha_update(&sha,"DSC-Touch/1",11);
    dsc_sha_update(&sha,session,64);dsc_sha_update(&sha,nonce,32);dsc_sha_update(&sha,wire,32);dsc_sha_final(&sha,inner);
    for(int i=0;i<64;i++)pad[i]=(unsigned char)(key[i]^0x5c);
    dsc_sha_init(&sha);dsc_sha_update(&sha,pad,64);dsc_sha_update(&sha,inner,32);dsc_sha_final(&sha,wire+32);
    memset(pad,0,sizeof(pad));memset(inner,0,sizeof(inner));
}
static int touch_pump(Desk *d,Client *c,uint64_t now){
    DscCastTouch *t=&d->cast_touch;
    if(!t->connected||!desk_touch_connected(d)||!cast_allowed(d)||now>=d->cast_deadline)return 0;
    if(c->output)return 1;
    DscCastReport r={0};r.at=now;r.count=DSC_TOUCH_PING;
    if(t->size){
        r=t->reports[t->head];t->head=(t->head+1)%DSC_TOUCH_RING;t->size--;
        if(now>r.at+250)return 0;
    }else if(now<c->touch_next)return 1;
    if(now-c->touch_start>UINT32_MAX||c->sequence==UINT32_MAX)return 0;
    unsigned char *b=calloc(1,64);if(!b)return 0;
    touch_u32(b,++c->sequence);touch_u32(b+4,(uint32_t)(r.at>=c->touch_start?r.at-c->touch_start:0));
    touch_u32(b+8,r.frame);b[12]=r.count;b[13]=r.quarter;touch_u16(b+14,r.width);touch_u16(b+16,r.height);
    for(int i=0;i<2&&i<r.count;i++){
        unsigned char *p=b+18+6*i;touch_u16(p,r.points[i].id);touch_u16(p+2,r.points[i].x);touch_u16(p+4,r.points[i].y);
    }
    touch_sign(t->key,d->cast_session,c->nonce,b);
    c->output=(char*)b;c->output_length=64;c->touch_next=now+400;c->deadline=now+2000;
    return 1;
}
