/* Standalone: cc -std=c99 wfd_media_tests.c -o wfd-check. No networking,
 * hardware decoder, ALSA, user media or live phone required. Optionally pass
 * an unencrypted synthetic H.264 TS, output .h264, width, height, frame count. */
#define DSC_WFD_TEST 1
#include "../src/wfd_media.c"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
static FILE *capture;
static int wfd_picture(WfdMedia *w,const uint8_t *p,size_t n){
    assert(w->sx&&w->sy&&n>4&&wfd_prefix(p,0,n)<=1);
    if(capture)assert(fwrite(p,1,n,capture)==n);
    return 1;
}
static void wfd_quiet(WfdMedia *w){w->state.audio=0;}
static void wfd_pcm(WfdMedia *w,const uint8_t *p,size_t n){
    assert(n==80);
    for(size_t i=0;i<n*4;i++)assert(!p[i]);
    w->state.audio=1;w->state.pcm_frames+=(unsigned)n;
}
static WfdMedia *fixture(void){
    WfdMedia *w=calloc(1,sizeof *w);assert(w);wfd_init(w,1000);
    w->state.connected=1;w->port=19000;return w;
}
static int feed(WfdMedia *w,const char *p,size_t n){
    assert(n<sizeof w->rx-w->received);
    memcpy(w->rx+w->received,p,n);w->received+=n;
    return wfd_messages(w);
}
static int sendtext(WfdMedia *w,const char *p){
    w->queued=0;w->tx[0]=0;return feed(w,p,strlen(p));
}
static int params(WfdMedia *w,const char *verb,const char *body){
    char buffer[2048];
    int n=snprintf(buffer,sizeof buffer,"%s_PARAMETER rtsp://localhost/wfd1.0 RTSP/1.0\r\nCSeq: 7\r\nContent-Type: text/parameters\r\nContent-length: %u\r\n\r\n%s",verb,(unsigned)strlen(body),body);
    assert(n>0&&(size_t)n<sizeof buffer);
    w->queued=0;w->tx[0]=0;
    for(int i=0;i<n;i++){
        int rc=feed(w,buffer+i,1);
        if(rc!=1)return rc;
        if(i<n-1)assert(w->queued==0);
    }
    return 1;
}
static void negotiate(WfdMedia *w){
    assert(sendtext(w,"OPTIONS * RTSP/1.0\r\nCSeq: 5\r\nRequire: org.wfa.wfd1.0\r\n\r\n")==1);
    assert(strstr(w->tx,"200 OK\r\nCSeq: 5")&&strstr(w->tx,"OPTIONS * RTSP/1.0\r\nCSeq: 1"));
    assert(sendtext(w,"RTSP/1.0 200 OK\r\nCSeq: 1\r\nPublic: org.wfa.wfd1.0, SETUP, PLAY\r\n\r\nGET_PARAMETER rtsp://localhost/wfd1.0 RTSP/1.0\r\nCSeq: 6\r\n\r\n")==1);
    assert(w->ready&&strstr(w->tx,"CSeq: 6\r\n\r\n"));
    assert(params(w,"GET","wfd_audio_codecs\r\nwfd_video_formats\r\nwfd_client_rtp_ports\r\nwfd_content_protection\r\n")==1);
    assert(strstr(w->tx,"LPCM 00000002")&&strstr(w->tx,w->state.max_height>=1080?"00019ce1":"00008421")&&strstr(w->tx,"19000 0 mode=play"));
    assert(strstr(w->tx,"wfd_content_protection: none")&&!strstr(w->tx,"AAC"));
    const char *cl=strstr(w->tx,"Content-Length: ");
    assert(cl&&atoi(cl+16)==(int)strlen(strstr(w->tx,"\r\n\r\n")+4));
    assert(params(w,"SET","wfd_presentation_URL: rtsp://192.0.2.1:7236/wfd1.0/streamid=0 none\r\nwfd_video_formats: 00 00 01 01 00000020 00000000 00000000 00 0000 0000 00 none none\r\nwfd_audio_codecs: LPCM 00000002 00\r\n")==1);
    assert(params(w,"SET","wfd_trigger_method: SETUP\r\n")==1);
    assert(strstr(w->tx,"SETUP rtsp://192.0.2.1:7236/wfd1.0/streamid=0 RTSP/1.0")&&strstr(w->tx,"client_port=19000"));
    assert(sendtext(w,"RTSP/1.0 200 OK\r\nCSeq: 2\r\nSession: 91AB;timeout=30\r\nTransport: RTP/AVP/UDP;unicast;client_port=19000;server_port=20000-20001\r\n\r\n")==1);
    assert(w->source_port==20000&&strstr(w->tx,"PLAY rtsp://")&&strstr(w->tx,"Session: 91AB\r\n\r\n"));
    assert(sendtext(w,"RTSP/1.0 200 OK\r\nCSeq: 3\r\n\r\n")==1);
    assert(w->state.playing&&!w->state.paused&&!w->received);
}
static void controls(WfdMedia *w){
    assert(wfd_media_pause(w,1)&&!wfd_media_pause(w,1));
    assert(strstr(w->tx,"PAUSE rtsp://"));
    assert(sendtext(w,"RTSP/1.0 200 OK\r\nCSeq: 4\r\n\r\n")==1);
    assert(w->state.paused&&!w->state.playing&&!w->state.audio&&!w->buffered&&!w->locked);
    assert(params(w,"SET","wfd_trigger_method: PLAY\r\n")==1);
    assert(sendtext(w,"RTSP/1.0 200 OK\r\nCSeq: 5\r\n\r\n")==1);
    assert(w->state.playing&&!w->state.paused&&w->need_idr);
    assert(params(w,"SET","wfd_trigger_method: TEARDOWN\r\n")==1);
    assert(strstr(w->tx,"TEARDOWN rtsp://"));
    assert(sendtext(w,"RTSP/1.0 200 OK\r\nCSeq: 6\r\n\r\n")==1&&w->ended);
}
static void remote_stop(void){
    WfdMedia *w=fixture();
    assert(wfd_stop_result(w,WFD_IO)==WFD_IO&&!w->ended);
    assert(wfd_stop_result(w,WFD_TIMEOUT)==WFD_TIMEOUT&&!w->ended);
    assert(sendtext(w,"OPTIONS * RTSP/1.0\r\nCSeq: 5\r\n\r\n")==1);
    assert(params(w,"SET","wfd_trigger_method: TEARDOWN\r\n")==1);
    assert(w->ended&&strstr(w->tx,"200 OK")&&!strstr(w->tx,"TEARDOWN rtsp"));free(w);
    for(int i=0;i<3;i++){
        w=fixture();negotiate(w);w->state.audio=1;
        if(!i){
            assert(sendtext(w,"TEARDOWN * RTSP/1.0\r\nCSeq: 8\r\n\r\n")==1);
            assert(w->ended&&strstr(w->tx,"200 OK\r\nCSeq: 8")&&wfd_stop_result(w,WFD_IO)==0);
        }else{
            assert(wfd_media_pause(w,1));
            assert(params(w,"SET","wfd_trigger_method: TEARDOWN\r\n")==1);
            assert(w->pending==R_TEARDOWN&&!w->state.audio&&strstr(w->tx,"TEARDOWN rtsp://"));
            unsigned first=w->waiting;w->now+=799;
            assert(params(w,"SET","wfd_trigger_method: TEARDOWN\r\n")==1);
            assert(w->waiting==first&&!strstr(w->tx,"TEARDOWN rtsp://")&&strstr(w->tx,"200 OK"));
            assert(wfd_stop_result(w,1)==1&&!w->ended);
            if(i==1)assert(wfd_stop_result(w,WFD_IO)==0&&w->ended);
            else{w->now++;assert(wfd_stop_result(w,1)==0&&w->ended);}
        }
        free(w);
    }
}
static void audio_packet(WfdMedia *w){
    /* Two TS packets, one CSRC, extension and RTP padding. Synthetic silence. */
    uint8_t raw[24+376+4]={0xb1,33,255,255,0,0,0,0,0,0,0,1};
    raw[19]=1;raw[sizeof raw-1]=4;
    uint8_t *p=raw+24;
    memcpy(p,"\x47\x51\0\x10\0\0\1\xbd\x01\x47\x80\0\0\xa0\x01\0\x11",17);
    memcpy(p+188,"\x47\x11\0\x31\x22",5);
    w->sound.pid=0x1100;
    assert(wfd_rtp(w,raw,sizeof raw,20001)==1&&!w->state.packets);
    assert(wfd_rtp(w,raw,sizeof raw,20000)==1&&w->state.pcm_frames==80);
    assert(wfd_rtp(w,raw,sizeof raw,20000)==1&&w->state.packets==1);
    raw[2]=raw[3]=0;raw[11]=2;
    assert(wfd_rtp(w,raw,sizeof raw,20000)==1&&w->state.packets==1);
    raw[11]=1;p[3]=0x12;p[191]=0x33;
    assert(wfd_rtp(w,raw,sizeof raw,20000)==1&&w->state.pcm_frames==160&&!w->state.lost);
    raw[3]=2;p[3]=0x16;p[191]=0x37;
    assert(wfd_rtp(w,raw,sizeof raw,20000)==1&&w->buffered==1);
    assert(wfd_rtp(w,raw,sizeof raw,20000)==1&&w->buffered==1);
    raw[3]=1;p[3]=0x14;p[191]=0x35;
    assert(wfd_rtp(w,raw,sizeof raw,20000)==1&&!w->buffered&&!w->state.lost&&w->state.reordered==1&&w->state.pcm_frames==320);
    raw[3]=4;
    assert(wfd_rtp(w,raw,sizeof raw,20000)==1&&w->buffered==1);
    w->now+=7;assert(wfd_release(w,0)==1&&w->buffered==1);
    ++w->now;assert(wfd_release(w,0)==1&&!w->buffered&&w->state.lost==1&&w->repair);
    raw[3]=6;assert(wfd_rtp(w,raw,sizeof raw,20000)==1&&w->buffered==1);
}
static void invalid(void){
    WfdMedia *w=fixture();
    assert(params(w,"SET","wfd_content_protection: HDCP2.1 port=9999\r\n")==WFD_PROTECTED);free(w);
    w=fixture();assert(params(w,"SET","wfd_audio_codecs: AAC 00000001 00\r\n")==WFD_FORMAT);free(w);
    w=fixture();assert(sendtext(w,"GET_PARAMETER * RTSP/1.0\r\nCSeq: 1\r\nContent-Length: 16384\r\n\r\n")==WFD_PROTOCOL);free(w);
    w=fixture();assert(sendtext(w,"OPTIONS * RTSP/1.0\r\nCSeq: 1\r\nCSeq: 2\r\n\r\n")==WFD_PROTOCOL);free(w);
    w=fixture();uint8_t packet[188]={0x47,0x41,0x10,0x90};
    assert(wfd_ts(w,packet)==WFD_PROTECTED);
    packet[3]=0x30;packet[4]=255;assert(wfd_ts(w,packet)==WFD_PROTOCOL);free(w);
}
static void simulated(char **args){
    FILE *ts=fopen(args[1],"rb");assert(ts);capture=fopen(args[2],"wb");assert(capture);
    int width=atoi(args[3]),height=atoi(args[4]),frames=atoi(args[5]);
    WfdMedia *w=fixture();wfd_media_budget(w,78000,10000,1200);negotiate(w);
    unsigned seq=65524;int rc=1,skipped=0;
    uint8_t data[12+7*188]={128,33,0,0,0,0,0,0,12,34,56,78};
    for(;;){
        size_t n=fread(data+12,1,7*188,ts);if(!n)break;
        assert(n%188==0);data[2]=(uint8_t)(seq>>8);data[3]=(uint8_t)seq;
        if(frames<0&&w->state.frames>=2&&!skipped){skipped=1;seq++;continue;}
        w->now=1000+34*w->state.frames;
        rc=wfd_rtp(w,data,12+n,20000);if(rc<0)break;
        seq++;
    }
    if(rc>0&&w->picture.used&&!w->picture.expected)rc=wfd_finish(w,&w->picture);
    fclose(ts);fclose(capture);capture=NULL;
    printf("synthetic %dx%d: %u frames, %u RTP packets, %u gaps, status %d\n",width,height,w->state.frames,w->state.packets,w->state.lost,rc);
    fflush(stdout);
    if(!frames)assert(rc==WFD_FORMAT&&!w->state.frames);
    else{
        assert(rc==1&&w->state.width==width&&w->state.height==height);
        if(frames>0)assert(w->state.frames==(unsigned)frames&&!w->state.lost);
        else assert(w->state.frames>4&&w->state.frames<(unsigned)-frames&&w->state.lost==1&&!w->need_idr);
    }
    free(w);
}
#include "wfd_adaptive.inc"
int main(int argc,char **argv){
    assert(argc==1||argc==6);
    if(argc==6){simulated(argv);return 0;}
    WfdMedia *w=fixture();negotiate(w);audio_packet(w);controls(w);free(w);
    remote_stop();adaptive();telemetry();input_packets();invalid();puts("WFD handshake, control, RTP, LPCM and input bounds passed");return 0;
}
