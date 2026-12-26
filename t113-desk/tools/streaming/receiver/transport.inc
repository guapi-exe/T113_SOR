struct patch { unsigned x,y,w,h;size_t off; };
static unsigned char host_pin[32];
/* /13 carries HEVC access units and the same RGB888 desktop as /11.
 * /12 remains exclusive to exact RGB565, including with new senders. */
#define HEVC_ALPN "t113-screen/13"
static const unsigned char alpn_list[]="\x0e" HEVC_ALPN "\x0e" "t113-screen/12" "\x0e" "t113-screen/11" "\x0e" "t113-screen/10" "\x0d" "t113-screen/9" "\x0d" "t113-screen/8" "\x0d" "t113-screen/7" "\x0d" "t113-screen/6" "\x0d" "t113-screen/5" "\x0d" "t113-screen/4" "\x0d" "t113-screen/3" "\x0d" "t113-screen/2";
static unsigned refine_rows,refine_chunks,refine_commits,refine_cancels;
/* One native VE session needs ~30 MiB plus room for a menu and an RGB
 * refinement. Never start it alongside the full cards renderer. */
static unsigned native_kb,native_rechecks;
static const char *native_fallback="none";
static unsigned available_kb(void){
    FILE *fp=fopen("/proc/meminfo","r");if(!fp)return 0;
    char line[128];unsigned kb=0;
    while(fgets(line,sizeof(line),fp))if(sscanf(line,"MemAvailable: %u kB",&kb)==1)break;
    fclose(fp);return kb;
}
static int64_t native_retry_after;
static int select_protocol(SSL *s,const unsigned char **out,unsigned char *length,
                           const unsigned char *in,unsigned int size,void *unused){
    (void)s;(void)unused;
    unsigned char *chosen=NULL;
    size_t skip=access("/usr/lib/libawh265.so",R_OK)==0?0:sizeof(HEVC_ALPN);
    if(SSL_select_next_proto(&chosen,length,alpn_list+skip,sizeof(alpn_list)-1-skip,in,size)!=OPENSSL_NPN_NEGOTIATED)
        return SSL_TLSEXT_ERR_NOACK;
    *out=chosen;return SSL_TLSEXT_ERR_OK;
}
static uint16_t be16(const uint8_t *p){return (uint16_t)p[0]<<8|p[1];}
static uint32_t be32(const uint8_t *p){return (uint32_t)p[0]<<24|(uint32_t)p[1]<<16|(uint32_t)p[2]<<8|p[3];}
static int ssl_read_all(SSL *s,void *out,size_t size){
    char *p=out;while(size&&!stopping){int n=SSL_read(s,p,size);if(n<=0)return 0;p+=n;size-=n;}return size==0;
}
static int ssl_write_all(SSL *s,const void *out,size_t size){
    const char *p=out;while(size&&!stopping){int n=SSL_write(s,p,size);if(n<=0)return 0;p+=n;size-=n;}return size==0;
}
static int make_listener(int wifi,int port){
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);if(fd<0)return -1;
    int one=1;setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one));
    if(wifi>0){
        const char *iface=stream_wifi_iface();
        if(!iface||setsockopt(fd,SOL_SOCKET,SO_BINDTODEVICE,iface,strlen(iface)+1)<0)goto fail;
    }
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(port),
        .sin_addr.s_addr=htonl(wifi?INADDR_ANY:INADDR_LOOPBACK)};
    if(wifi>0&&getenv("DSC_DIRECT_IFACE"))addr.sin_addr.s_addr=inet_addr(DIRECT_HOST);
    if(bind(fd,(struct sockaddr*)&addr,sizeof(addr))||listen(fd,4))goto fail;
    return fd;
fail:close(fd);return -1;
}
static SSL_CTX *transport_init(void){
    SSL_CTX *ctx=SSL_CTX_new(TLS_server_method());char p[512];
    if(!ctx)return NULL;
    SSL_CTX_set_min_proto_version(ctx,TLS1_2_VERSION);
    SSL_CTX_set_alpn_select_cb(ctx,select_protocol,NULL);
    SSL_CTX_set_verify(ctx,SSL_VERIFY_PEER|SSL_VERIFY_FAIL_IF_NO_PEER_CERT,NULL);
    SSL_CTX_set_options(ctx,SSL_OP_NO_COMPRESSION|SSL_OP_CIPHER_SERVER_PREFERENCE);
    /* Cortex-A7 has NEON but no ARMv8 AES instructions. Keep TLS 1.3 and
       mutual certificate authentication; prefer its software-friendly AEAD. */
    if(!SSL_CTX_set_ciphersuites(ctx,"TLS_CHACHA20_POLY1305_SHA256:TLS_AES_128_GCM_SHA256:TLS_AES_256_GCM_SHA384"))goto fail;
    snprintf(p,sizeof(p),"%s/ca.pem",state_dir);if(SSL_CTX_load_verify_locations(ctx,p,NULL)!=1)goto fail;
    snprintf(p,sizeof(p),"%s/board.crt",state_dir);if(SSL_CTX_use_certificate_file(ctx,p,SSL_FILETYPE_PEM)!=1)goto fail;
    snprintf(p,sizeof(p),"%s/board.key",state_dir);if(SSL_CTX_use_PrivateKey_file(ctx,p,SSL_FILETYPE_PEM)!=1||!SSL_CTX_check_private_key(ctx))goto fail;
    snprintf(p,sizeof(p),"%s/peer.sha256",state_dir);FILE *f=fopen(p,"r");if(!f)goto fail;
    int ok=1;for(int i=0;i<32;i++){unsigned v;if(fscanf(f,"%2x",&v)!=1){ok=0;break;}host_pin[i]=v;}fclose(f);if(!ok)goto fail;
    return ctx;
fail:SSL_CTX_free(ctx);return NULL;
}
static SSL *paired_accept(SSL_CTX *ctx,int fd){
    SSL *ssl=SSL_new(ctx);if(!ssl)return NULL;
    if(SSL_set_fd(ssl,fd)==1 && SSL_accept(ssl)==1 && SSL_get_verify_result(ssl)==X509_V_OK){
        uint8_t digest[EVP_MAX_MD_SIZE];unsigned length=0;X509 *peer=SSL_get1_peer_certificate(ssl);
        int good=peer&&X509_digest(peer,EVP_sha256(),digest,&length)&&length==32&&!CRYPTO_memcmp(digest,host_pin,32);
        X509_free(peer);if(good)return ssl;
    }
    SSL_free(ssl);ERR_clear_error();return NULL;
}
/* Protocol 6 sends the estimated interval in microseconds in the unused
 * video rectangle count. Zero bypasses pacing (drag, resume or fast source).
 * One bounded wait on the current compressed frame, before taking mx; no
 * extra DMA picture and no blocking of touch, orientation or menu control. */
/* Discard only pages wholly inside these anonymous heap allocations. The
 * caller must have finished using the data; headers and boundary pages stay. */
static void recycle_cache(void *buffer,size_t bytes){
    size_t page_size=(size_t)sysconf(_SC_PAGESIZE);
    if(!page_size||page_size>bytes)return;
    uintptr_t begin=(uintptr_t)buffer,end=begin+bytes;
    begin+=(page_size-begin%page_size)%page_size;
    end-=end%page_size;
    if(end>begin)(void)madvise((void*)begin,end-begin,MADV_DONTNEED);
}
static void recycle_desktop(uint8_t *body,uint16_t *scratch){
    recycle_cache(shadow,NPIX*2);
    recycle_cache(scratch,NPIX*2);
    recycle_cache(body,MAX_BODY);
}
#include "avc_framing.h"
enum avc_input { AVC_UNKNOWN, AVC_PASSTHROUGH, AVC_SIZED };
struct playout { int64_t due; enum avc_input input; };
static int64_t playout_us(void){
    struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);
    return (int64_t)t.tv_sec*1000000+t.tv_nsec/1000;
}
static unsigned pace_video(struct playout *p,unsigned interval){
    const int64_t now=playout_us();
    if(!interval){p->due=0;return 0;}
    if(!p->due||now-p->due>85000){p->due=now;return 0;}
    p->due+=interval;
    if(p->due<now){p->due=now;return 0;}
    if(p->due>now+28000)p->due=now+28000;
    usleep((useconds_t)(p->due-now));
    int64_t elapsed=playout_us()-now;
    return elapsed>28000?28000:(unsigned)elapsed;
}
#include "decode_lane.inc"
/* Logical wire order is the same on both landscape orientations. Reverse
 * pixels, never bytes within a pixel. Keep the DMA surface in panel order. */
static void write888(unsigned x,unsigned y,unsigned w,unsigned h,const uint8_t *src){
    if(orientation==180){x=W-x-w;y=H-y-h;}
    size_t offset=((size_t)y*W+x)*3;
    uint8_t *dst=rgb888+offset;
    for(unsigned row=0;row<h;row++,dst+=W*3){
        if(orientation!=180){memcpy(dst,src+(size_t)row*w*3,w*3);continue;}
        const uint8_t *end=src+(size_t)(h-row)*w*3;
        unsigned i=0;
#ifdef __ARM_NEON
        for(;i+8<=w;i+=8){
            end-=24;
            uint8x8x3_t v=vld3_u8(end);
            for(int c=0;c<3;c++)v.val[c]=vrev64_u8(v.val[c]);
            vst3_u8(dst+i*3,v);
        }
#endif
        for(;i<w;i++){end-=3;memcpy(dst+3*i,end,3);}
    }
    desktop_rgb_flush(offset,((size_t)(h-1)*W+w)*3);
}
/* Full colour strips may target only the hidden DMA surface. No direct
 * decoding into the currently scanned-out frame, even for a malformed strip.
 * A flipped surface still goes through the bounded NEON row conversion. */
static int stage888(unsigned y,unsigned h,const uint8_t *data,int len,uint16_t *scratch){
    if(!rgb888||showing888||orientation%180||!h||h>96||y>H-h)return 0;
    size_t off=(size_t)y*W*3;
    int bytes=W*h*3;
    char *dst=orientation==180?(char*)scratch:(char*)rgb888+off;
    if(LZ4_decompress_safe((const char*)data,dst,len,bytes)!=bytes)return 0;
    if(orientation==180)write888(0,y,W,h,(const uint8_t*)scratch);
    else desktop_rgb_flush(off,bytes);
    return 1;
}
static int recv_frame(SSL *s,unsigned lane,uint32_t expected,uint8_t *body,uint16_t *scratch,int version,struct playout *play,struct decode_lane *q){
    uint8_t head[16];struct patch rect[MAX_RECTS];
    unsigned prefix=q->header_used;
    memcpy(head,q->header,prefix);q->header_used=0;
    if(!ssl_read_all(s,head+prefix,sizeof(head)-prefix)||memcmp(head,"TDS1",4)||be32(head+4)!=expected)return 0;
    uint32_t len=be32(head+8);unsigned count=be16(head+12),format=be16(head+14),flags=format&3;
    /* /12 is only advertised by the exact 565 sender. It accepts the same
     * LZ4 key/patch/scroll and control packets as /5, plus one reversible
     * 16-bit difference plane. No video/24-bit staging in this session. */
    const int delta565=version==12&&format==0x104;
    if(delta565){
        if(expected==1||count!=1)return 0;
        format=4;
    }else if(version==12&&format!=2&&format!=3&&format!=4&&format!=5&&format!=12)return 0;
    /* v6 was LAN-only even on receivers advertising it on both listeners. */
    const int paced=version>=7||(version>=6&&lane);
    /* USB /10: keep presenting H.264 while a lossless base is staged.
     * 80/82 append one strip to a video frame. 68 applies the final
     * LZ4 dirty rectangles before making the completed base visible. */
    /* Protocol /11 reserves bit 7 on BGR24 strips and their exact LZ4 patches.
     * A legacy full-frame key or plain video never acquires that flag. */
    int full=(format&128)!=0;
    if(full){
        if(version<11||!rgb888)return 0;
        format&=~128u;
        if(format!=32&&format!=4&&format!=68&&format!=80&&format!=82)return 0;
    }
    int interleave=version>=(lane?11:10);
    int live=interleave&&(format==80||format==82);
    int commit=interleave&&format==68;
    if(live||commit)format&=~64u;
    const int preflipped=paced&&format==18;
    if(format!=16&&!preflipped)play->due=0;
    if(version>=5&&(format==32||format==33)){
        unsigned y=0,h=0;
        if(format==32){
            if(count!=1||len<13||len>(full?100000:66000)||!ssl_read_all(s,body,len))return 0;
            y=be16(body+2);h=be16(body+6);
            if(be16(body)||be16(body+4)!=W||!h||h>(full?96:16)||y+h>H||be32(body+8)!=len-12)return 0;
            int raw=W*h*(full?3:2);
            if(!full&&LZ4_decompress_safe((char*)body+12,(char*)scratch,len-12,raw)!=raw)return 0;
        }else if(len||count)return 0;
        pthread_mutex_lock(&mx);
        if(mode!=lane||stopping||!video_content||!have_frame){pthread_mutex_unlock(&mx);return 0;}
        if(format==32){
            if(!y){refine_rows=0;shadow_top=0;staging888=full;}
            if(y!=refine_rows||staging888!=full||(full&&(orientation%180||showing888))){pthread_mutex_unlock(&mx);return 0;}
            if(full){
                if(!stage888(y,h,body+12,len-12,scratch)){pthread_mutex_unlock(&mx);return 0;}
            }else memcpy(shadow+(size_t)y*W,scratch,(size_t)h*W*2);
            refine_rows+=h;refine_chunks++;
        }else{
            if(refine_rows!=H){pthread_mutex_unlock(&mx);return 0;}
            if(!page&&present_desktop(staging888)<0){pthread_mutex_unlock(&mx);return 0;}
            video_hide();
            if(video_visible()){ui_error=2;pthread_mutex_unlock(&mx);return 0;}
            content888=staging888;video_content=0;refine_rows=0;refine_commits++;frames++;keyframes++;
            if(!page)monitor_frame(16);
        }
        int reclaim=format==33&&staging888;
        pthread_mutex_unlock(&mx);
        /* The network owner has finished the decode job. Neither the next
         * header nor the live 24-bit DMA surface resides in this memory. */
        if(reclaim)recycle_desktop(body,scratch);
        uint8_t ack[8]={'O','K','0','1'};memcpy(ack+4,head+4,4);
        return ssl_write_all(s,ack,sizeof(ack));
    }
    if(version>=3&&(format==16||preflipped)){
        if(count&&(!paced||count<16666||count>33334))return 0;
        unsigned used=q->payload_used;q->payload_used=0;
        if(!len||len>VIDEO_SLOT||used>len||!ssl_read_all(s,body+used,len-used))return 0;
        /* Keep /6 timing on Wi-Fi for all existing profiles. Native frames
         * are already paced by buffer release on both links. */
        int pace_after_decode=!lane&&version>=7;
        unsigned waited=pace_after_decode||video_width()==W?0:pace_video(play,count);
        uint8_t reply[20];uint32_t picture_seq=0;
        pthread_mutex_lock(&mx);
        if(mode!=lane||stopping){pthread_mutex_unlock(&mx);return 0;}
        /* Native frames arrive pre-oriented. Do not allocate three extra
         * 4.5 MiB rotation surfaces while a sensor change is in flight. */
        if(video_width()==W&&orientation!=(preflipped?180u:0u)){
            pthread_mutex_unlock(&mx);return 0;
        }
        int discard_rgb=!video_content||(!live&&refine_rows);
        if(live){
            if(!video_content||!have_frame||video_width()!=W||len<10){pthread_mutex_unlock(&mx);return 0;}
            /* Trailer: compressed RGB565 or BGR24 rows, y, h, compressed length.
             * Leave the AVC unit at body[0] for decode_lane prefetch. */
            const uint8_t *end=body+len;
            unsigned y=be16(end-8),h=be16(end-6),size=be32(end-4);
            if(!size||size>66000||size>=len-8||!h||h>(full?96:16)||y!=refine_rows||y+h>H||
               (y&&staging888!=full)||(full&&showing888)){
                pthread_mutex_unlock(&mx);return 0;
            }
            len-=size+8;
            if(!y){shadow_top=0;staging888=full;}
            int raw=W*h*(full?3:2);
            if(full?!stage888(y,h,body+len,size,scratch):
               LZ4_decompress_safe((const char*)body+len,(char*)(shadow+(size_t)y*W),size,raw)!=raw){
                pthread_mutex_unlock(&mx);return 0;
            }
            refine_rows+=h;refine_chunks++;
        }else if(refine_rows){refine_cancels++;refine_rows=0;}
        /* Video does not use the 6 MiB menu canvas. Release it before decoder
         * startup allocates its DMA buffers; recreate it only on opening UI. */
        if(!page)ui_canvas_release();
        if(discard_rgb&&video_width()==W){
            recycle_cache(shadow,NPIX*2);
            recycle_cache(scratch,NPIX*2);
            recycle_cache(body+len,MAX_BODY-len);
            have_frame=0;
        }
        /* This connection has a single decoder. The first frame fixes its
         * input format. Reuse the idle RGB scratch for native video. */
        const uint8_t *unit=body;
        size_t bytes=len;
        /* The HEVC plugin otherwise waits for the next access unit to find
         * the end of this picture. Size every NAL, even on smaller profiles. */
        if((video_width()==W||version==13)&&play->input!=AVC_PASSTHROUGH){
            uint8_t *slot=(uint8_t*)scratch+(expected&1u)*VIDEO_SLOT;
            size_t n=0;
            if(q->prepared&&used==len&&!live&&!discard_rgb){
                n=q->prepared;converted_ahead++;
            }else n=avc_lengths(body,len,slot,VIDEO_SLOT);
            q->prepared=0;
            if(n){
                unit=slot;bytes=n;play->input=AVC_SIZED;
            }else if(version==13||play->input==AVC_SIZED){
                /* Never pass a partial conversion or an Annex B packet to
                 * a decoder which already selected length-prefixed input. */
                pthread_mutex_unlock(&mx);return 0;
            }else play->input=AVC_PASSTHROUGH;
        }
        if(q->enabled){
            ahead_frames++;ahead_full+=used==len;
            ahead_bytes+=used;video_bytes+=len;
        }
        int ready;
        if(!receive_and_decode(s,q,unit,bytes,body,(uint8_t*)scratch+((expected^1u)&1u)*VIDEO_SLOT,expected,&ready)){
            pthread_mutex_unlock(&mx);return 0;
        }
        if(ready>0)video_source_orientation(preflipped?180:0);
        /* USB: budget from decoded frames. Decode time and driver jitter
         * are not presentation delays. Only this thread replaces current;
         * keep wheel, touch and mode changes responsive during the hold. */
        if(pace_after_decode){
            /* On USB native, the buffer release fence already controls cadence.
             * A second wait based on ACK-limited capture intervals compounds it. */
            if(ready>0&&!page&&count&&video_width()!=W){
                pthread_mutex_unlock(&mx);
                waited=pace_video(play,count);
                pthread_mutex_lock(&mx);
                if(mode!=lane||stopping){pthread_mutex_unlock(&mx);return 0;}
            }else play->due=0;
        }
        if(ready>0&&!page&&video_show()<0)ready=-1;
        if(ready>0){
            /* Only complete RGB keyframes or a full set of rows may
             * replace video; the next scanout cannot depend on these pages. */
            /* Native already discarded RGB before decode. Preserve any
             * staged bytes of the next packet, including partial reads. */
            if(discard_rgb&&video_width()!=W)recycle_desktop(body,scratch);
            if(!page&&(!have_frame||!video_content))cursor_gate(CURSOR_VIDEO,orientation);
            if(!page)showing888=0;
            content888=0;
            picture_seq=video_sequence();video_content=have_frame=1;frames++;video_frames++;
            if(!page)monitor_frame(len+16);
        }else if(ready<0){
            if(video_width()==W)native_retry_after=playout_us()+30000000;
            cursor_gate(CURSOR_OFF,orientation);video_close();video_content=have_frame=0;video_faults++;
        }
        touch_route_locked();
        memcpy(reply,ready>0?"VH01":ready==0?"VW01":"VERR",4);
        uint32_t val=htonl(picture_seq),stamp=htonl((uint32_t)millis());
        memcpy(reply+4,head+4,4);memcpy(reply+8,&val,4);memcpy(reply+12,&stamp,4);
        uint32_t delay=htonl((orientation<<16)|waited);memcpy(reply+16,&delay,4);
        pthread_mutex_unlock(&mx);return ssl_write_all(s,reply,version>=6?20:16);
    }
    if(version>=3&&format==17){
        if(len||count)return 0;
        uint8_t reply[12+3*VIDEO_PROOF_W*VIDEO_PROOF_H];uint32_t seq=0;
        pthread_mutex_lock(&mx);
        int ok=!page&&video_content&&video_visible()&&mode==lane&&native_scanout_validate()==0&&!native_scanout_visible()&&video_proof(reply+12,sizeof(reply)-12,&seq)==0;
        pthread_mutex_unlock(&mx);if(!ok)return 0;
        memcpy(reply,"VP01",4);memcpy(reply+4,head+4,4);seq=htonl(seq);memcpy(reply+8,&seq,4);
        return ssl_write_all(s,reply,sizeof(reply));
    }
    int lz4=(format&4)!=0,has_scroll=(format&8)!=0,dy=0;
    if(len>MAX_BODY||count>MAX_RECTS||format>(version>=2?15:3))return 0;
    if((flags>=2&&(lz4||has_scroll))||(flags==1&&has_scroll))return 0;
    if(flags==3){
        if(len||count||expected==1)return 0;
        uint32_t crc=0;pthread_mutex_lock(&mx);
        if(page||!have_frame||video_content||mode!=lane||native_scanout_validate()<0||!native_scanout_visible()){pthread_mutex_unlock(&mx);return 0;}
        crc=desktop_crc();
        pthread_mutex_unlock(&mx);
        uint8_t proof[12]={'C','R','0','1'};memcpy(proof+4,head+4,4);
        uint32_t network_crc=htonl(crc);memcpy(proof+8,&network_crc,4);
        return ssl_write_all(s,proof,sizeof(proof));
    }
    if(flags==2){if(len||count||expected==1)return 0;}
    else{
        if((!count&&!has_scroll)||len<12*count+2*has_scroll||(expected==1&&flags!=1)||(flags==1&&count!=1))return 0;
        if(!ssl_read_all(s,body,len))return 0;
        size_t cursor=0,used=0;
        if(has_scroll){
            dy=(int16_t)be16(body);cursor=2;
            if(!dy||dy<=-H||dy>=H)return 0;
        }
        for(unsigned i=0;i<count;i++){
            if(len-cursor<12)return 0;
            const uint8_t *p=body+cursor;struct patch r={be16(p),be16(p+2),be16(p+4),be16(p+6),used};
            size_t zsize=be32(p+8);cursor+=12;
            if(!r.w||!r.h||r.x+r.w>W||r.y+r.h>H||zsize>len-cursor)return 0;
            if((flags==1||delta565)&&(r.x||r.y||r.w!=W||r.h!=H))return 0;
            size_t pixels=(size_t)r.w*r.h;if(pixels>NPIX-used)return 0;
            if(full&&used+pixels>128u*1024u)return 0;
            unsigned bpp=full?3:2;
            uLongf bytes=pixels*bpp;
            if(lz4){
                if(LZ4_decompress_safe((const char*)body+cursor,(char*)scratch+used*bpp,(int)zsize,(int)bytes)!=(int)bytes)return 0;
            }else if(uncompress((Bytef*)(scratch+used),&bytes,body+cursor,zsize)!=Z_OK||bytes!=pixels*2)return 0;
            cursor+=zsize;used+=pixels;rect[i]=r;
        }
        if(cursor!=len)return 0;
        pthread_mutex_lock(&mx);
        if(mode!=lane||stopping){pthread_mutex_unlock(&mx);return 0;}
        if(commit){
            if(!video_content||!have_frame||refine_rows!=H||shadow_top||full!=staging888){pthread_mutex_unlock(&mx);return 0;}
            refine_commits++;keyframes++;
        }else if((video_content||!have_frame||content888!=full)&&flags!=1){pthread_mutex_unlock(&mx);return 0;}
        refine_rows=0;
        if(dy){
            /* The exposed strip retains its previous pixels until patches land. */
            if(dy>0){
                for(int y=dy-1;y>=0;y--)memcpy(desktop_row(H-dy+y),desktop_row(y),W*2);
            }else{
                for(int y=0;y<-dy;y++)memcpy(desktop_row(y),desktop_row(H+dy+y),W*2);
            }
            shadow_top=(shadow_top+H-dy)%H;
            scroll_frames++;
        }
        /* Large patches, page changes and scrolls still use a full back buffer.
         * Small 0/180-degree desktop deltas already land in the active scanout. */
        int whole=commit||(orientation!=0&&orientation!=180)||dy||used>NPIX/8||!native_scanout_visible();
        if(!dy&&!delta565&&count==1&&rect[0].w==W&&rect[0].h==H)shadow_top=0;
        for(unsigned i=0;i<count;i++){
            struct patch r=rect[i];
            if(delta565){
                /* Preserve the circular row offset of any earlier scroll. The
                 * modulo sum is exact, including carries between 565 fields. */
                for(int y=0;y<H;y++){
                    uint16_t *row=desktop_row(y);
                    const uint16_t *diff=scratch+(size_t)y*W;
                    for(int x=0;x<W;x+=8){
                        uint16x8_t pixels=vld1q_u16(row+x);
                        vst1q_u16(row+x,vaddq_u16(pixels,vld1q_u16(diff+x)));
                    }
                }
                continue;
            }
            if(full){write888(r.x,r.y,r.w,r.h,(uint8_t*)scratch+3*r.off);continue;}
            if(r.w==W&&(orientation!=180||whole||page)){
                unsigned sy=(shadow_top+r.y)%H;
                unsigned rows=r.h<H-sy?r.h:H-sy;
                memcpy(shadow+(size_t)sy*W,scratch+r.off,(size_t)rows*W*2);
                if(rows<r.h)memcpy(shadow,scratch+r.off+(size_t)rows*W,(size_t)(r.h-rows)*W*2);
                if(!page&&!whole)copy_rows(offset,shadow,r.y,r.h);
                continue;
            }
            for(unsigned y=0;y<r.h;y++){
                uint16_t *row=scratch+r.off+(size_t)y*r.w;
                memcpy(desktop_row(r.y+y)+r.x,row,r.w*2);
                if(!page&&!whole){
                    if(orientation==180)copy_reversed(display_row(H-1-r.y-y)+W-r.x-r.w,row,r.w);
                    else memcpy(display_row(r.y+y)+r.x,row,r.w*2);
                }
            }
        }
        if(!page){
            int rc=whole||showing888!=full?present_desktop(full):native_scanout_validate();
            if(rc<0){have_frame=0;touch_route_locked();pthread_mutex_unlock(&mx);return 0;}
        }
        if(video_content){video_hide();if(video_visible()){ui_error=2;have_frame=0;touch_route_locked();pthread_mutex_unlock(&mx);return 0;}video_content=0;}
        content888=full;have_frame=1;touch_route_locked();frames++;if(flags==1)keyframes++;if(!page)monitor_frame(len+16);
        pthread_mutex_unlock(&mx);
        if(commit&&full)recycle_desktop(body,scratch);
    }
    uint8_t ack[8]={'O','K','0','1'};memcpy(ack+4,head+4,4);
    return ssl_write_all(s,ack,sizeof(ack));
}
#include "usb_bundle.inc"
static unsigned usb_lanes,usb_bulk;
/* Abstract Unix socket, not a TCP port. Same paired_accept and prefetch
 * as the fallback, no adbd or IP stack on the native USB video path. */
static int bulk_listener(void){
    struct sockaddr_un addr={.sun_family=AF_UNIX,.sun_path="\0dsc.video.v1"};
    int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    if(fd<0)return -1;
    if(!bind(fd,(struct sockaddr*)&addr,offsetof(struct sockaddr_un,sun_path)+sizeof("dsc.video.v1"))&&!listen(fd,1))return fd;
    close(fd);return -1;
}
static void *network_thread(void *arg){
    int extra=make_listener(0,BUNDLE_PORT),bulk=bulk_listener();
    SSL_CTX *ctx=arg;uint8_t *body=malloc(MAX_BODY);uint16_t *scratch=malloc(NPIX*2);
    if(!body||!scratch){fprintf(stderr,"network buffers unavailable\n");stopping=1;goto end;}
    while(!stopping){
        if(listener[1]<0)listener[1]=make_listener(1,WIFI_PORT);
        struct pollfd p[4]={{listener[0],POLLIN,0},{listener[1],POLLIN,0},{extra,POLLIN,0},{bulk,POLLIN,0}};
        if(poll(p,4,250)<=0)continue;
        for(unsigned i=0;i<4&&!stopping;i++){
            if(!(p[i].revents&POLLIN))continue;
            unsigned lane=i==1;struct usb_bundle group={0};
            int fd=i==2?bundle_accept(extra,&group):accept4(p[i].fd,NULL,NULL,SOCK_CLOEXEC);
            if(fd<0)continue;
            pthread_mutex_lock(&mx);if(mode!=lane){pthread_mutex_unlock(&mx);close(fd);bundle_close(&group);continue;}
            usb_lanes=lane?0:(group.count?group.count:1);usb_bulk=i==3;converted_ahead=0;
            client_fd=fd;pthread_mutex_unlock(&mx);
            struct timeval to={6,0};int one=1;
            setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&to,sizeof(to));setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&to,sizeof(to));
            if(i<2)setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof(one));
            SSL *ssl=paired_accept(ctx,fd);int authenticated=ssl!=NULL;
            if(authenticated){
                pthread_mutex_lock(&mx);connected=(mode==lane);have_frame=0;touch_route_locked();refine_rows=0;if(connected)connections++;pthread_mutex_unlock(&mx);
                const unsigned char *name=NULL;unsigned int name_len=0;SSL_get0_alpn_selected(ssl,&name,&name_len);
                int version=name_len==14&&!memcmp(name,HEVC_ALPN,14)?13:
                            name_len==14&&!memcmp(name,"t113-screen/12",14)?12:
                            name_len==14&&!memcmp(name,"t113-screen/11",14)?11:
                            name_len==14&&!memcmp(name,"t113-screen/10",14)?10:
                            name_len==13?name[12]-'0':1;
                pthread_mutex_lock(&mx);
                /* The menu has been copied to fb0. Drop its drawing canvas, then
                 * give the previous session up to 320 ms to retire DMA buffers.
                 * Don't block input or lower the native memory threshold. */
                native_kb=native_rechecks=0;
                native_fallback="none";
                while(profile==PROFILE_ORIGINAL&&version!=12){
                    if(version<(lane?9:8)){native_fallback="legacy";break;}
                    if(orientation%180){native_fallback="portrait";break;}
                    if(playout_us()<native_retry_after){native_fallback="cooldown";break;}
                    ui_canvas_release();
                    native_kb=available_kb();
                    if(native_kb>=(version>=11?58u:48u)*1024)break;
                    /* A warm reconnect can cross 48 MiB before the last 9 MiB
                     * RGB surface is retired. Take a few more samples for v11;
                     * never give up native 16-bit just because RGB is tight. */
                    if(native_rechecks>=(version>=11?8u:4u)||stopping||mode!=lane){
                        if(native_kb<48*1024)native_fallback="memory";
                        break;
                    }
                    native_rechecks++;
                    pthread_mutex_unlock(&mx);
                    usleep(40000);
                    pthread_mutex_lock(&mx);
                }
                unsigned prof=profile,cap=rate_caps[cap_index],degrees=orientation;
                if(prof==PROFILE_ORIGINAL&&strcmp(native_fallback,"none"))prof=0;
                usb_version=version;
                /* Leave the same 48 MiB safety budget after reserving 9 MiB.
                 * The menu and the 16-bit desktop are independent of this pool. */
                if((version==11||version==13)&&prof==PROFILE_ORIGINAL&&native_kb>=58*1024)
                    rgb888=desktop_rgb_open();
                staging888=content888=0;
                video_set_hevc(version==13);
                video_set_mode(version>=4?prof:0,fb_fd,version>=7||(version>=6&&lane));
                int native60_session=version!=12&&prof==PROFILE_ORIGINAL&&cap==60&&version>=(lane?9:8);
                video_native_60(native60_session);
                pthread_mutex_unlock(&mx);
                char greeting[80];
                const char *pattern=version>=11?"T113SCREEN/%d %d %d %s %u %u %u %u\n":
                    version>=6?"T113SCREEN/%d %d %d %s %u %u %u\n":
                    version>=4?"T113SCREEN/%d %d %d %s %u %u\n":"T113SCREEN/%d %d %d %s\n";
                int n=snprintf(greeting,sizeof(greeting),pattern,version,W,H,lane?"wifi":"usb",prof,cap,degrees,rgb888?24u:16u);
                struct playout play={0};struct decode_lane q={0};
                /* Both native links can overlap one AVCC decode with receiving the next
                 * packet. The negotiated profile already includes the memory fallback. */
                if(native60_session)start_lane(&q,fd,lane);
                if(ssl_write_all(ssl,greeting,n))for(uint32_t seq=1;seq&&!stopping;seq++)if(!recv_frame(ssl,lane,seq,body,scratch,version,&play,&q))break;
                stop_lane(&q);
            }
            if(ssl)SSL_free(ssl);
            pthread_mutex_lock(&mx);client_fd=-1;
            if(authenticated){
                connected=0;have_frame=0;touch_route_locked();cursor_end();video_content=0;
                recycle_desktop(body,scratch);
                video_close();
                if(!page&&!stopping)draw_ui();
                if(rgb888){
                    /* Never retire a surface a live display might still be fetching. */
                    if(showing888&&native_scanout_hide()<0){stopping=1;}
                    else {showing888=0;desktop_rgb_release();rgb888=NULL;}
                }
                staging888=content888=0;
            }
            pthread_mutex_unlock(&mx);close(fd);bundle_close(&group);ERR_clear_error();
        }
    }
end:if(bulk>=0)close(bulk);if(extra>=0)close(extra);free(body);free(scratch);return NULL;
}

