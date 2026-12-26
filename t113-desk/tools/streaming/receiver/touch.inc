/* Video publishes only the committed input route. Lock order is mx ->
 * touch_mx. Neither the desktop gesture path nor TLS writes need mx. */
static pthread_mutex_t touch_mx=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t touch_pending;
static int touch_route=-1; /* -1 no frame, -2 local menu, otherwise degrees */
/* TCH2: same 16-byte header, byte 5 is the active contact count. Each
 * record is BE16(id, x, y). Up/cancel/heartbeat still use the TCH1 header. */
enum { TOUCH_POINTS=10, TOUCH_BYTES=6*TOUCH_POINTS };
static unsigned touch_multi;
struct touch_packet {unsigned phase,x,y,n;uint8_t points[TOUCH_BYTES];};
#include "menu_gesture.h"
static struct menu_gesture menu_drag;
static struct touch_packet touch_queue[64];
static unsigned touch_count,touch_events,touch_sent,touch_subscribed,touch_remote_down;
static unsigned touch_x,touch_y,touch_sequence;
static int touch_pressed;
static unsigned touch_page,touch_start_x,touch_start_y;
static long long touch_owner_at;

static int touch_same_ids(const struct touch_packet *a,const struct touch_packet *b){
    if(a->n!=b->n)return 0;
    for(unsigned i=0;i<a->n;i++)if(memcmp(a->points+6*i,b->points+6*i,2))return 0;
    return 1;
}
static void touch_queue_packet_locked(struct touch_packet packet){
    if(!touch_subscribed)return;
    unsigned phase=packet.phase;
    if(phase==2&&touch_count&&touch_queue[touch_count-1].phase==2&&
       touch_same_ids(&packet,&touch_queue[touch_count-1])){
        touch_queue[touch_count-1]=packet;return;
    }
    if(touch_count==64){
        touch_queue[0]=(struct touch_packet){.phase=4,.x=touch_x,.y=touch_y};touch_count=1;
        touch_remote_down=0;
        if(phase!=1)return;
    }
    touch_queue[touch_count++]=packet;
    if(touch_count==1)pthread_cond_signal(&touch_pending);
}
static void touch_queue_locked(unsigned phase,unsigned x,unsigned y){
    touch_queue_packet_locked((struct touch_packet){.phase=phase,.x=x,.y=y});
}
static void touch_cancel_locked(void){
    if(touch_remote_down)touch_queue_locked(4,touch_x,touch_y);
    touch_remote_down=0;
}
static void touch_route_locked(void){
    int next=page?-2:(connected&&have_frame?(int)orientation:-1);
    pthread_mutex_lock(&touch_mx);
    if(touch_route!=next){menu_drag=(struct menu_gesture){0};touch_cancel_locked();touch_pressed=0;touch_route=next;}
    pthread_mutex_unlock(&touch_mx);
}
/* Invalidate both a local drag and a captured remote contact before a
 * wheel action, an orientation change or switching transports. */
static void touch_reset_locked(void){
    touch_pressed=0;
    pthread_mutex_lock(&touch_mx);
    touch_cancel_locked();
    pthread_mutex_unlock(&touch_mx);
}
struct touch_peer { SSL *ssl; int fd; pthread_t thread; };
static int touch_init(void){
    pthread_condattr_t attr;
    if(pthread_condattr_init(&attr))return -1;
    int rc=pthread_condattr_setclock(&attr,CLOCK_MONOTONIC);
    if(!rc)rc=pthread_cond_init(&touch_pending,&attr);
    pthread_condattr_destroy(&attr);
    return rc;
}
static void touch_unsubscribe(void){
    pthread_mutex_lock(&touch_mx);
    touch_multi=touch_subscribed=touch_count=touch_remote_down=0;
    pthread_cond_signal(&touch_pending);
    pthread_mutex_unlock(&touch_mx);
}
/* TCH1 uses a separate writer. Accepting another control connection (or
 * waiting for its TLS handshake) must not stall a finger already down. */
static void *touch_worker(void *arg){
    struct touch_peer *peer=arg;
    while(!stopping){
        struct touch_packet pending[64];
        struct timespec until;
        clock_gettime(CLOCK_MONOTONIC,&until);
        until.tv_nsec+=500000000L;
        if(until.tv_nsec>=1000000000L){until.tv_sec++;until.tv_nsec-=1000000000L;}
        pthread_mutex_lock(&touch_mx);
        while(touch_subscribed&&!stopping&&!touch_count){
            if(pthread_cond_timedwait(&touch_pending,&touch_mx,&until))break;
        }
        if(!touch_subscribed||stopping){pthread_mutex_unlock(&touch_mx);break;}
        if(touch_remote_down&&millis()-touch_owner_at>1800)touch_cancel_locked();
        unsigned count=touch_count;
        memcpy(pending,touch_queue,count*sizeof(*pending));touch_count=0;
        pthread_mutex_unlock(&touch_mx);
        if(!count)pending[count++]=(struct touch_packet){0};
        uint8_t batch[64*(16+TOUCH_BYTES)];size_t used=0;
        for(unsigned i=0;i<count;i++){
            uint8_t *data=batch+used;
            memcpy(data,pending[i].n?"TCH2":"TCH1",4);
            data[4]=pending[i].phase;data[5]=pending[i].n;
            memcpy(data+16,pending[i].points,pending[i].n*6);
            used+=16+pending[i].n*6;
            uint16_t sequence=htons(++touch_sequence);
            uint32_t x=htonl(pending[i].x),y=htonl(pending[i].y);
            memcpy(data+6,&sequence,2);memcpy(data+8,&x,4);memcpy(data+12,&y,4);
        }
        if(!ssl_write_all(peer->ssl,batch,used))break;
        pthread_mutex_lock(&touch_mx);touch_sent+=count;pthread_mutex_unlock(&touch_mx);
    }
    touch_unsubscribe();shutdown(peer->fd,SHUT_RDWR);return NULL;
}
static void touch_stop(struct touch_peer *peer){
    if(!peer->ssl)return;
    touch_unsubscribe();shutdown(peer->fd,SHUT_RDWR);pthread_join(peer->thread,NULL);
    SSL_free(peer->ssl);close(peer->fd);peer->ssl=NULL;
}
static int touch_accept(struct touch_peer *peer,SSL *s,int fd,int multi){
    int one=1;struct timeval tv={0,250000};
    setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof(one));
    setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));
    if(!ssl_write_all(s,multi?"TAK2":"TACK",4))return 0;
    touch_stop(peer);
    peer->ssl=s;peer->fd=fd;
    pthread_mutex_lock(&touch_mx);
    touch_count=touch_remote_down=0;touch_multi=multi;touch_subscribed=1;
    pthread_mutex_unlock(&touch_mx);
    if(pthread_create(&peer->thread,NULL,touch_worker,peer)){
        peer->ssl=NULL;touch_unsubscribe();return 0;
    }
    return 1;
}
static void touch_brightness_locked(unsigned x){
    int pixel=(int)((uint64_t)x*W/65536);
    int value=BRIGHT_MIN+(pixel-112)*(BRIGHT_MAX-BRIGHT_MIN)/1824;
    if(value<BRIGHT_MIN)value=BRIGHT_MIN;
    if(value>BRIGHT_MAX)value=BRIGHT_MAX;
    if(edit!=(unsigned)value){edit=value;pwm_level(edit);draw_ui();}
}
static int touch_project(unsigned degrees,unsigned *x,unsigned *y){
    double u=*x/65535.,v=*y/65535.;
    if(!dsc_stream_unproject(degrees,&u,&v))return 0;
    *x=(unsigned)(u*65535.+.5);*y=(unsigned)(v*65535.+.5);return 1;
}
static int touch_decode(struct touch_packet *p,unsigned degrees,const uint8_t *data,size_t bytes){
    if(!bytes||data[0]>TOUCH_POINTS||bytes!=1u+6u*data[0])return 0;
    if(!data[0])return p->phase==3;
    if(p->phase!=1&&p->phase!=2)return 0;
    p->n=data[0];
    for(unsigned i=0;i<p->n;i++){
        const uint8_t *src=data+1+i*6;uint8_t *dst=p->points+i*6;
        for(unsigned j=0;j<i;j++)if(!memcmp(src,p->points+j*6,2))return 0;
        unsigned x=src[2]*256u+src[3],y=src[4]*256u+src[5];
        if(!touch_project(degrees,&x,&y))return 0;
        dst[0]=src[0];dst[1]=src[1];dst[2]=x>>8;dst[3]=x;dst[4]=y>>8;dst[5]=y;
    }
    return 1;
}
static void touch_event(unsigned phase,unsigned x,unsigned y,const uint8_t *snapshot,size_t bytes){
    pthread_mutex_lock(&touch_mx);
    touch_owner_at=millis();
    if(phase==6){pthread_mutex_unlock(&touch_mx);return;}
    touch_events++;
    if(phase==5){pthread_mutex_unlock(&touch_mx);action_do(BACK,0);return;}
    if(touch_route!=-2){
        struct touch_packet packet={.phase=phase};
        if(phase==4||touch_route<0||!touch_project(touch_route,&x,&y)||
           (bytes&&touch_multi&&!touch_decode(&packet,touch_route,snapshot,bytes)))touch_cancel_locked();
        else if(touch_subscribed){
            /* Reserve three fingers from the top edge only. A two-finger
             * pan/pinch remains native, including when one finger lifts. */
            int menu=menu_swipe(&menu_drag,&packet,touch_owner_at);
            if(menu){
                touch_cancel_locked();
                pthread_mutex_unlock(&touch_mx);
                if(menu==2)action_do(OPEN_MENU,0);
                return;
            }
            if(phase==1){touch_cancel_locked();touch_remote_down=1;}
            if(touch_remote_down){
                touch_x=packet.x=x;touch_y=packet.y=y;touch_queue_packet_locked(packet);
                if(phase==3)touch_remote_down=0;
            }
        }
        pthread_mutex_unlock(&touch_mx);return;
    }
    pthread_mutex_unlock(&touch_mx);

    /* A local contact must never migrate onto the desktop. Recheck the
     * menu after taking mx, since a paired controller can also close it. */
    int activate=-1;
    pthread_mutex_lock(&mx);
    if(!page||phase==4||!touch_project(orientation,&x,&y)){
        touch_pressed=0;pthread_mutex_unlock(&mx);return;
    }
    if(phase==1){touch_pressed=1;touch_page=page;touch_start_x=x;touch_start_y=y;}
    else if(!touch_pressed||page!=touch_page){touch_pressed=0;pthread_mutex_unlock(&mx);return;}
    int px=(int)((uint64_t)x*W/65536),py=(int)((uint64_t)y*H/65536);
    if(page==2&&py>=590&&py<=740)touch_brightness_locked(x);
    if(phase==3){
        touch_pressed=0;
        int moved=abs((int)x-(int)touch_start_x)>1800||abs((int)y-(int)touch_start_y)>1800;
        if(page&&py<155&&px<430)activate=BACK;
        else if(page>=2&&py>1320){
            if(px>W/2)activate=BACK;else activate=CLICK;
        }else if(page==1&&!moved&&px>=416&&px<1936&&py>=ROW_Y-10){
            unsigned offset=py-(ROW_Y-10),row=offset/ROW_STEP;
            if(row<MENU_ITEMS&&offset%ROW_STEP<ROW_HEIGHT){focus=row;activate=CLICK;}
        }else if(page==2){
            if(set_option(2,edit))perror("touch brightness");
        }else if(page>=3&&page<=7&&!moved&&px>=112&&px<1936&&py>=470&&py<580){
            unsigned count=choice_count(page);
            unsigned cell=(1824-12*(count-1))/count,index=(px-112)/(cell+12);
            if(index<count&&(px-112)%(cell+12)<cell){edit=choice_value(page,index);activate=CLICK;}
        }
    }
    pthread_mutex_unlock(&mx);
    if(activate>=0)action_do((enum action)activate,0);
}
