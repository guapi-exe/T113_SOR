/* RFC 2250 MP2T, one WFD program. Bound codec input before allocating a
 * Cedar surface; only the negotiated progressive 8-bit 4:2:0 sizes fit. */
static unsigned wfd_u16(const uint8_t *p){return ((unsigned)p[0]<<8)|p[1];}
typedef struct {uint8_t bytes[96];int pos,bits;} WfdBits;
static int wfd_bit(WfdBits *b){
    if(b->pos>=b->bits)return -1;
    int i=b->pos++;return (b->bytes[i>>3]>>(7-(i&7)))&1;
}
static int wfd_ue(WfdBits *b){
    int x=1,k=0,v;
    while((v=wfd_bit(b))==0)if(++k>16)return -1;
    if(v<0)return -1;
    while(k--){v=wfd_bit(b);if(v<0)return -1;x=2*x+v;}
    return x-1;
}
static int wfd_sps(WfdMedia *w,const uint8_t *p,size_t n){
    WfdBits b={{0},24,0};unsigned used=0,zeros=0;
    for(size_t i=1;i<n&&used<sizeof b.bytes;i++){
        if(zeros==2&&p[i]==3){zeros=0;continue;}
        zeros=!p[i]?zeros+1:0;b.bytes[used++]=p[i];
    }
    b.bits=(int)(used*8);
    if((unsigned)wfd_ue(&b)>31)return 0;
    if(b.bytes[0]==100){
        if(wfd_ue(&b)!=1||wfd_ue(&b)!=0||wfd_ue(&b)!=0||wfd_bit(&b)!=0||wfd_bit(&b)!=0)return 0;
    }else if(b.bytes[0]!=66&&b.bytes[0]!=77)return 0;
    if((unsigned)wfd_ue(&b)>12)return 0;
    int poc=wfd_ue(&b);
    if(poc==0){if((unsigned)wfd_ue(&b)>12)return 0;}
    else if(poc==1){
        if(wfd_bit(&b)<0||wfd_ue(&b)<0||wfd_ue(&b)<0)return 0;
        int count=wfd_ue(&b);if((unsigned)count>32)return 0;
        while(count--)if(wfd_ue(&b)<0)return 0;
    }else if(poc!=2)return 0;
    int refs=wfd_ue(&b);
    if((unsigned)refs>4||wfd_bit(&b)<0)return 0;
    int x=(wfd_ue(&b)+1)*16,y=(wfd_ue(&b)+1)*16;
    if(wfd_bit(&b)!=1||wfd_bit(&b)<0)return 0; /* progressive 4:2:0 */
    int crop=wfd_bit(&b);
    /* A 1080 edge occupies 1088 samples; only the trailing 8 may be
     * padding, even when the source rotates the actual encoded surface. */
    if((x==1920&&y==1088)||(x==1088&&y==1920)){
        if(crop!=1||wfd_ue(&b)!=0||wfd_ue(&b)!=(x==1088?4:0)||
           wfd_ue(&b)!=0||wfd_ue(&b)!=(y==1088?4:0))return 0;
        if(x==1088)x=1080;else y=1080;
    }else if(crop!=0)return 0;
    int tier=dsc_wfd_resolution(x,y);
    if(!tier||tier>w->state.max_height)return 0;
    if(w->sx!=x||w->sy!=y||refs>w->refs){
        w->npps=0;w->need_idr=w->repair=1;
    }
    w->sx=x;w->sy=y;w->refs=refs;return 1;
}
static size_t wfd_prefix(const uint8_t *p,size_t i,size_t n){
    for(;i+3<n;i++)if(!p[i]&&!p[i+1]&&p[i+2]==1)return i;
    return n;
}
static uint8_t *wfd_prepend(uint8_t *p,const uint8_t *nal,size_t n){
    p-=n+4;memcpy(p,"\0\0\0\1",4);memcpy(p+4,nal,n);return p;
}
static int wfd_avc(WfdMedia *w,uint8_t *p,size_t n){
    int idr=0,vcl=0,sps=0,pps=0;
    size_t i=wfd_prefix(p,0,n);
    if(i>1){w->need_idr=w->repair=1;return 1;}
    while(i<n){
        size_t begin=i+3;uint8_t *nal=p+begin;
        i=wfd_prefix(p,begin+1,n);
        size_t len=i-begin;
        while(len>1&&nal[len-1]==0)len--;
        if(*nal&128)return WFD_FORMAT;
        switch(*nal&31){
        case 7:
            if(vcl||pps||sps||len>sizeof w->sps||!wfd_sps(w,nal,len))return WFD_FORMAT;
            memcpy(w->sps,nal,len);w->nsps=len;sps=1;break;
        case 8:
            if(vcl||len<2||len>sizeof w->pps)return WFD_FORMAT;
            memcpy(w->pps,nal,len);w->npps=len;pps=1;break;
        case 5:idr=vcl=1;break;
        case 1:vcl=1;break;
        case 6:case 9:case 10:case 11:case 12:break;
        default:return WFD_FORMAT;
        }
    }
    if(!vcl)return 1;
    if((w->need_idr&&!idr)||!w->nsps||!w->npps){w->repair=1;return 1;}
    if(idr&&(!sps||!pps)){
        uint8_t *end=p+n;
        /* Fixed prefix reserve in vbuf also covers separate codec-data PES. */
        p=wfd_prepend(p,w->pps,w->npps);p=wfd_prepend(p,w->sps,w->nsps);
        n=(size_t)(end-p);
    }
    if(w->state.width&&(w->state.width!=w->sx||w->state.height!=w->sy||w->refs>w->active_refs)){
        if(!idr||(w->resized&&w->now-w->resized<400)){
            w->need_idr=w->repair=1;return 1;
        }
#ifdef WFD_LIVE
        wfd_input_release(w);wfd_input_flush(w);
        video_close();
        if(video_visible())return WFD_DECODER;
        w->decoder=w->failures=0;
#endif
        w->state.visible=w->state.portrait=0;
        w->state.active_width=w->state.active_height=0;
        w->rate_at=0;w->resized=w->since=w->now;w->state.resizes++;
    }
    if(!w->state.visible)w->active_refs=w->refs;
    w->state.width=w->sx;w->state.height=w->sy;
    int rc=wfd_picture(w,p,n);
    if(rc<0)return rc;
    if(rc){w->state.visible=1;w->state.frames++;w->need_idr=w->repair=w->repair_requested=0;}
    else w->need_idr=w->repair=1;
    return 1;
}
static int wfd_finish(WfdMedia *w,WfdPes *pes){
    uint8_t *p=pes->bytes;size_t n=pes->used;
    pes->used=pes->expected=0;
    if(n<9||p[0]||p[1]||p[2]!=1||(p[6]&0xc0)!=0x80)return WFD_PROTOCOL;
    if(p[6]&0x30)return WFD_PROTECTED;
    size_t offset=9u+p[8];if(offset>n)return WFD_PROTOCOL;
    if(p[7]&1){ /* PES extension: WFD encryption metadata uses private data. */
        size_t ext=9+((p[7]&128)?5:0)+((p[7]&64)?5:0)+((p[7]&32)?6:0)+
                   ((p[7]&16)?3:0)+((p[7]&8)?1:0)+((p[7]&4)?1:0)+((p[7]&2)?2:0);
        if(ext>=offset)return WFD_PROTOCOL;
        if(p[ext]&128)return WFD_PROTECTED;
    }
    if(pes==&w->picture){
        if((p[3]&0xf0)!=0xe0)return WFD_FORMAT;
        return wfd_avc(w,p+offset,n-offset);
    }
    if(w->muted)return 1;
    if(p[3]!=0xbd)return WFD_FORMAT;
    p+=offset;n-=offset;
    while(n){
        /* WFD LPCM: 80 frames per AU, two signed big-endian 16-bit samples. */
        if(n<4||p[0]!=0xa0||!p[1]||p[3]!=0x11)return WFD_FORMAT;
        size_t frames=80u*p[1],used=4+frames*4;
        if(n<used)return WFD_PROTOCOL;
        wfd_pcm(w,p+4,frames);p+=used;n-=used;
    }
    return 1;
}
static int wfd_payload(WfdMedia *w,WfdPes *pes,int start,int cc,const uint8_t *p,size_t n){
    if(pes->cc==cc)return 1;
    if(pes->cc>=0&&((pes->cc+1)&15)!=cc){
        w->state.lost++;pes->used=0;
        if(pes==&w->picture)w->need_idr=w->repair=1;
    }
    pes->cc=cc;
    if(start){
        if(pes->used){
            if(!pes->expected&&pes==&w->picture){
                int rc=wfd_finish(w,pes);if(rc<0)return rc;
            }else if(pes==&w->picture)w->need_idr=w->repair=1;
        }
        pes->expected=pes->used=0;
    }else if(!pes->used)return 1;
    if(n>pes->capacity-pes->used)return WFD_FORMAT;
    memcpy(pes->bytes+pes->used,p,n);pes->used+=n;
    if(pes->used>=6&&!pes->expected){
        unsigned length=wfd_u16(pes->bytes+4);
        if(length)pes->expected=6u+length;
    }
    if(pes->expected&&pes->used>=pes->expected){
        pes->used=pes->expected;
        return wfd_finish(w,pes);
    }
    return 1;
}
static int wfd_descriptors(const uint8_t *p,size_t n){
    while(n){
        if(n<2||2u+p[1]>n)return WFD_PROTOCOL;
        if(p[0]==9||(p[0]==5&&p[1]>=4&&!memcmp(p+2,"HDCP",4)))return WFD_PROTECTED;
        n-=2u+p[1];p+=2u+p[1];
    }
    return 1;
}
static int wfd_table(WfdMedia *w,const uint8_t *p,size_t n,int pat){
    if(n<12||p[0]!=(pat?0:2)||!(p[5]&1))return 1;
    uint32_t crc=0xffffffffu;
    for(size_t i=0;i<n;i++){
        crc^=(uint32_t)p[i]<<24;
        for(int j=0;j<8;j++)crc=(crc<<1)^((crc>>31)?0x04c11db7u:0);
    }
    if(crc)return 1;
    n-=4;
    if(pat){
        for(size_t i=8;i+4<=n;i+=4)if(wfd_u16(p+i)){
            int pid=wfd_u16(p+i+2)&8191;
            if(pid!=w->pmt){
                w->pmt=pid;w->program.used=0;w->program.cc=-1;w->got_pmt=0;
                w->sound.pid=w->picture.pid=-1;
            }
            break;
        }
        return 1;
    }
    if(n<12)return WFD_PROTOCOL;
    size_t desc=wfd_u16(p+10)&4095u;
    if(desc>n-12)return WFD_PROTOCOL;
    int rc=wfd_descriptors(p+12,desc);
    if(rc<0)return rc;
    int video=-1,audio=-1;
    for(size_t i=12+desc;i+5<=n;i+=5+desc){
        int pid=wfd_u16(p+i+1)&8191;
        desc=wfd_u16(p+i+3)&4095u;
        if(desc>n-i-5)return WFD_PROTOCOL;
        rc=wfd_descriptors(p+i+5,desc);if(rc<0)return rc;
        if(p[i]==0x1b)video=pid;
        if(p[i]==0x83)audio=pid;
    }
    if(video<1||video==8191||video==audio)return WFD_FORMAT;
    if(video!=w->picture.pid||audio!=w->sound.pid){
        if(w->got_pmt)wfd_discontinuity(w);
        w->picture.pid=video;w->sound.pid=audio;w->got_pmt=1;
        w->picture.cc=w->sound.cc=-1;w->picture.used=w->sound.used=0;
    }
    return 1;
}
static int wfd_section(WfdMedia *w,WfdPsi *s,int start,int cc,const uint8_t *p,size_t n){
    if(start){
        if(!n||1u+p[0]>=n)return 1;
        size_t skip=1u+p[0];p+=skip;n-=skip;s->used=0;
    }else if(!s->used||((s->cc+1)&15)!=cc){s->used=0;return 1;}
    s->cc=cc;
    if(n>sizeof s->bytes-s->used)n=sizeof s->bytes-s->used;
    memcpy(s->bytes+s->used,p,n);s->used+=n;
    if(s->used<3)return 1;
    size_t need=3u+(wfd_u16(s->bytes+1)&4095u);
    if(need>sizeof s->bytes)return WFD_PROTOCOL;
    if(s->used<need)return 1;
    s->used=0;
    return wfd_table(w,s->bytes,need,s==&w->pat);
}
static int wfd_ts(WfdMedia *w,const uint8_t *p){
    if(p[0]!=0x47||(p[1]&128)){
        w->state.lost++;wfd_discontinuity(w);return 1;
    }
    if(p[3]&0xc0)return WFD_PROTECTED;
    if(!(p[3]&16))return 1;
    int pid=wfd_u16(p+1)&8191,start=p[1]&64,cc=p[3]&15;
    size_t offset=(p[3]&32)?5u+p[4]:4u;
    if(offset>=WFD_TS)return WFD_PROTOCOL;
    if(!pid||pid==w->pmt)return wfd_section(w,pid?&w->program:&w->pat,start,cc,p+offset,WFD_TS-offset);
    if(pid==w->picture.pid||pid==w->sound.pid)
        return wfd_payload(w,pid==w->picture.pid?&w->picture:&w->sound,start,cc,p+offset,WFD_TS-offset);
    return 1;
}
static int wfd_deliver(WfdMedia *w,unsigned seq,const uint8_t *p,size_t n){
    unsigned gap=(seq-w->seq-1)&65535;
    if(gap){w->state.lost+=gap;wfd_discontinuity(w);}
    w->seq=seq;w->state.packets++;
    for(size_t off=0;off<n;off+=WFD_TS){
        int rc=wfd_ts(w,p+off);if(rc<0)return rc;
    }
    return 1;
}
static int wfd_release(WfdMedia *w,int force){
    while(w->buffered){
        WfdRtp *best=NULL;unsigned delta=65536;
        uint64_t oldest=w->now;
        for(unsigned i=0;i<WFD_WINDOW;i++){
            WfdRtp *slot=w->held+i;if(!slot->n)continue;
            unsigned d=(slot->seq-w->seq)&65535;
            if(d<delta){delta=d;best=slot;}
            if(slot->at<oldest)oldest=slot->at;
        }
        if(!best)return WFD_PROTOCOL;
        if(!force&&delta>1&&w->now-oldest<8)break;
        if(delta==1)w->state.reordered++;
        int rc=wfd_deliver(w,best->seq,best->data,best->n);
        best->n=0;w->buffered--;
        if(rc<0)return rc;
    }
    return 1;
}
static int wfd_rtp(WfdMedia *w,const uint8_t *p,size_t n,unsigned port){
    if(!w->state.playing||n<12||(p[0]>>6)!=2||(p[1]&127)!=33)return 1;
    if(w->source_port&&port!=w->source_port)return 1;
    size_t off=12+4u*(p[0]&15);
    if(p[0]&32){
        if(!p[n-1]||p[n-1]>n)return 1;
        n-=p[n-1];
    }
    if(p[0]&16){
        if(off+4>n)return 1;
        off+=4+4u*wfd_u16(p+off+2);
    }
    if(off>=n||(n-off)%WFD_TS||n-off>sizeof w->held[0].data||p[off]!=0x47)return 1;
    unsigned ssrc=(wfd_u16(p+8)<<16)|wfd_u16(p+10),seq=wfd_u16(p+2);
    if(w->locked){
        if(w->ssrc!=ssrc)return 1;
        unsigned advance=(seq-w->seq)&65535;
        if(!advance||advance>32767)return 1;
        /* Normal packets go straight to the demuxer. Only copy outliers;
         * on a real gap wait up to WFD_WINDOW packets or an 8 ms poll window. */
        if(advance>1&&advance<=WFD_WINDOW){
            WfdRtp *slot=w->held+seq%WFD_WINDOW;
            if(slot->n)return 1;
            slot->at=w->now;slot->seq=(uint16_t)seq;slot->n=(uint16_t)(n-off);
            memcpy(slot->data,p+off,slot->n);w->buffered++;w->active=w->now;
            return wfd_release(w,0);
        }
        if(advance>WFD_WINDOW&&w->buffered){
            int rc=wfd_release(w,1);if(rc<0)return rc;
        }
    }else{
        w->locked=1;w->source_port=port;w->ssrc=ssrc;w->seq=(seq-1)&65535;
    }
    w->active=w->now;
    int rc=wfd_deliver(w,seq,p+off,n-off);
    return rc<0?rc:wfd_release(w,0);
}
