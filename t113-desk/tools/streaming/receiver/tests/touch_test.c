/* Linux: cc -std=gnu99 -pthread touch_test.c -o touch_test && ./touch_test
 * Exercise the receiver with a private test sink, never a desktop injector. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <assert.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "../../../../device/include/stream_projection.h"
static volatile sig_atomic_t stopping;
static pthread_mutex_t mx=PTHREAD_MUTEX_INITIALIZER;
static unsigned page,orientation,connected=1,have_frame=1,edit,focus;
enum { W=2048,H=1536,BRIGHT_MIN=5,BRIGHT_MAX=100,BRIGHT_STEP=5,
       MENU_ITEMS=10,ROW_Y=384,ROW_HEIGHT=80,ROW_STEP=90 };
enum action {CLICK,BACK};
static void action_do(enum action a,int p){abort();}
static void draw_ui(void){}
static void pwm_level(unsigned v){}
static unsigned choice_count(unsigned p){return 2;}
static unsigned choice_value(unsigned p,unsigned i){return i;}
static int set_option(unsigned p,unsigned i){return 0;}
static long long millis(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1000LL+t.tv_nsec/1000000;}
typedef int SSL;
static void SSL_free(SSL *s){}
static int ssl_write_all(SSL *s,const void *p,size_t n){return send(*s,p,n,MSG_NOSIGNAL)==(ssize_t)n;}
#include "../touch.inc"
static int sink;
static void expect(unsigned phase,unsigned x,unsigned y){
    static uint16_t id;
    unsigned char m[16];uint16_t seq;uint32_t u,v;
    assert(recv(sink,m,16,MSG_WAITALL)==16);
    memcpy(&seq,m+6,2);memcpy(&u,m+8,4);memcpy(&v,m+12,4);
    assert(!memcmp(m,"TCH1",4)&&!m[5]&&ntohs(seq)==++id);
    assert(m[4]==phase&&ntohl(u)==x&&ntohl(v)==y);
}
int main(void){
    int pair[2];struct touch_peer peer={0};char ack[4];
    assert(!touch_init()&&!socketpair(AF_UNIX,SOCK_STREAM,0,pair));sink=pair[1];
    struct timeval timeout={1,0};setsockopt(sink,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
    assert(touch_accept(&peer,pair,pair[0],0)&&recv(sink,ack,4,MSG_WAITALL)==4&&!memcmp(ack,"TACK",4));
    alarm(5); /* Imitate a decoder holding mx until a gesture reaches the peer. */
    pthread_mutex_lock(&mx);
    orientation=180;touch_route_locked();
    touch_event(1,100,200,NULL,0);expect(1,65435,65335);
    touch_event(2,110,210,NULL,0);expect(2,65425,65325);
    touch_event(3,110,210,NULL,0);expect(3,65425,65325);
    touch_event(1,7,8,NULL,0);expect(1,65528,65527);
    page=1;touch_route_locked();expect(4,65528,65527);
    pthread_mutex_unlock(&mx);
    touch_event(3,50,50,NULL,0); /* Release in menu, no click. */
    pthread_mutex_lock(&mx);
    page=0;orientation=90;touch_route_locked();
    touch_event(1,32768,101,NULL,0);expect(1,101,32767);
    touch_event(2,100,102,NULL,0);expect(4,101,32767);
    orientation=0;touch_route_locked();
    touch_event(1,50,50,NULL,0);expect(1,50,50);
    connected=0;touch_route_locked();expect(4,50,50);
    touch_event(1,1,1,NULL,0);touch_event(6,0,0,NULL,0);expect(0,0,0);
    pthread_mutex_unlock(&mx);
    touch_stop(&peer);close(sink);
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));sink=pair[1];
    setsockopt(sink,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof(timeout));
    assert(touch_accept(&peer,pair,pair[0],1)&&recv(sink,ack,4,MSG_WAITALL)==4&&!memcmp(ack,"TAK2",4));
    connected=1;orientation=180;touch_route_locked();
    uint8_t two[]={2,0,15,0,10,0,20,0,3,0x40,0,0x80,0};
    uint8_t out[28];
    touch_event(1,10,20,two,sizeof two);
    assert(recv(sink,out,28,MSG_WAITALL)==28&&!memcmp(out,"TCH2",4)&&out[4]==1&&out[5]==2);
    assert(!memcmp(out+16,(uint8_t[]){0,15,255,245,255,235,0,3,191,255,127,255},12));
    uint8_t single[]={1,0,3,0x40,0,0x80,0};
    touch_event(2,16384,32768,single,sizeof single);
    assert(recv(sink,out,22,MSG_WAITALL)==22&&!memcmp(out,"TCH2",4)&&out[4]==2&&out[5]==1);
    assert(!memcmp(out+16,(uint8_t[]){0,3,191,255,127,255},6));
    two[8]=15; /* duplicate ID cancels the entire gesture */
    touch_event(2,10,20,two,sizeof two);
    assert(recv(sink,out,16,MSG_WAITALL)==16&&!memcmp(out,"TCH1",4)&&out[4]==4&&out[5]==0);
    assert(!touch_remote_down);
    /* Don't merge two successive finger changes into a single movement. */
    pthread_mutex_lock(&touch_mx);
    struct touch_packet batch={.phase=2};two[8]=3;
    assert(touch_decode(&batch,0,two,sizeof two));touch_queue_packet_locked(batch);
    assert(touch_decode(&batch,0,single,sizeof single));touch_queue_packet_locked(batch);
    touch_queue_packet_locked(batch);assert(touch_count==2);touch_count=0;
    assert(!touch_decode(&batch,0,two,sizeof two-1));assert(!touch_decode(&batch,90,two,sizeof two));
    pthread_mutex_unlock(&touch_mx);
    touch_stop(&peer);close(sink);
    puts("PASS: TCH1/TCH2, locked decoder, rotation, local menu, letterbox, disconnect, tracking and coalescing");
}
