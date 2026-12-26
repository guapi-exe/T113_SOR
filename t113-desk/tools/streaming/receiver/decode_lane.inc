/* One in-flight hardware decode. The network thread keeps ownership of TLS,
 * the display lock and the socket. The worker only calls video_decode;
 * it never takes mx. A completed job is joined before the buffer is reused.
 * Only the AVCC path can read ahead: the current unit lives in scratch,
 * so the 8 MiB patch buffer is already free for the next wire packet. */
#include <semaphore.h>
#include <sys/eventfd.h>
#include <sys/resource.h>

/* On the Tina dual-A7 board the display, Cedar and transport IRQs all default
 * to CPU0. Move only the LCD IRQ while streaming 60 Hz native frames.
 * Match the BSP action and HW IRQ, never assume Linux IRQ numbering. */
static int irq_attr_is(const char *path,const char *expected){
    char value[64];
    FILE *file=fopen(path,"r");
    if(!file)return 0;
    int ok=fgets(value,sizeof(value),file)!=NULL;
    fclose(file);
    if(!ok)return 0;
    value[strcspn(value,"\r\n")]=0;
    return !strcmp(value,expected);
}
static int irq_mask(unsigned id,const char *expected,const char *value){
    char path[72];
    snprintf(path,sizeof(path),"/proc/irq/%u/smp_affinity",id);
    if(!irq_attr_is(path,expected))return 0; /* respect manual changes */
    int fd=open(path,O_WRONLY|O_CLOEXEC);
    if(fd<0)return 0;
    ssize_t n;
    do n=write(fd,value,2);while(n<0&&errno==EINTR);
    close(fd);
    return n==2;
}
static int irq_on_first(unsigned id){
    char path[72];
    snprintf(path,sizeof(path),"/proc/irq/%u/effective_affinity_list",id);
    return irq_attr_is(path,"0");
}
static unsigned split_display_irq(unsigned wifi){
    if(!irq_attr_is("/sys/devices/system/cpu/online","0-1")||
       !irq_attr_is("/proc/device-tree/compatible","allwinner,r528"))return 0;
    FILE *file=fopen("/proc/interrupts","r");
    if(!file)return 0;
    char line[256],name[48],extra;unsigned id,hw,lcd=0,io=0,ve=0;
    while(fgets(line,sizeof(line),file)){
        if(sscanf(line," %u: %*s %*s GIC-0 %u Level %47s %c",&id,&hw,name,&extra)!=3)continue;
        if(hw==124&&!strcmp(name,"dispaly"))lcd=id; /* vendor spelling */
        if(wifi ? (hw==73&&!strcmp(name,"mmc1")) : (hw==61&&!strcmp(name,"sunxi_usb_udc")))io=id;
        if(hw==98&&!strcmp(name,"cedar_dev"))ve=id;
    }
    fclose(file);
    if(!lcd||!io||!ve||!irq_on_first(lcd)||!irq_on_first(io)||!irq_on_first(ve))return 0;
    return irq_mask(lcd,"3","2\n")?lcd:0;
}
static void restore_display_irq(unsigned irq){
    if(irq&&!irq_mask(irq,"2","3\n"))fprintf(stderr,"LCD IRQ %u mask changed or unavailable on close\n",irq);
}

enum { VIDEO_SLOT=1024*1024 };
struct decode_lane {
    pthread_t worker;
    sem_t start;
    int enabled,done,fd,flags,result;
    uint8_t header[16];
    unsigned header_used,payload_used,lcd_irq;
    size_t prepared;
    uint32_t seq;
    const uint8_t *unit;
    size_t bytes;
};
static unsigned ahead_frames,ahead_full,converted_ahead;
static uint64_t ahead_bytes,video_bytes;
static int wait_job(sem_t *sem){
    int rc; do rc=sem_wait(sem);while(rc<0&&errno==EINTR);
    return rc;
}
static void *decoder_worker(void *arg){
    struct decode_lane *q=arg;
    /* Linux nice is per thread. This short-lived worker mostly sleeps on
     * Cedar and VSYNC. Give its wakeups an edge over the USB copy threads,
     * without realtime scheduling or changing the host or other processes. */
    if(getpriority(PRIO_PROCESS,0)==0)(void)setpriority(PRIO_PROCESS,0,-3);
    while(!wait_job(&q->start)){
        if(!q->seq)break;
        int rc=video_decode(q->unit,q->bytes,q->seq);
        __atomic_store_n(&q->result,rc,__ATOMIC_RELEASE);
        while(eventfd_write(q->done,1)<0&&errno==EINTR){}
    }
    return NULL;
}
static void start_lane(struct decode_lane *q,int fd,unsigned wifi){
    q->fd=fd;q->flags=fcntl(fd,F_GETFL);
    if(q->flags<0||sem_init(&q->start,0,0))return;
    q->done=eventfd(0,EFD_CLOEXEC);
    if(q->done>=0){
        if(!pthread_create(&q->worker,NULL,decoder_worker,q)){
            q->enabled=1;
            q->lcd_irq=split_display_irq(wifi);
            return;
        }
        close(q->done);
    }
    sem_destroy(&q->start);
}
static void stop_lane(struct decode_lane *q){
    if(!q->enabled)return;
    q->seq=0;sem_post(&q->start);pthread_join(q->worker,NULL);
    restore_display_irq(q->lcd_irq);
    close(q->done);sem_destroy(&q->start);q->enabled=0;
}
/* Read at most the next header and one valid video payload. Never wait
 * for the peer after decode completes: it may be waiting for our last ACK
 * before sending RGB refinements, a heartbeat or a proof request. */
static int prefetch_packet(SSL *ssl,struct decode_lane *q,uint8_t *next){
    struct pollfd watch[2]={{q->done,POLLIN,0},{q->fd,POLLIN,0}};
    while(!stopping){
        uint8_t *dst=q->header;unsigned *used=&q->header_used,limit=sizeof(q->header);
        if(q->header_used==sizeof(q->header)){
            unsigned type=be16(q->header+14),interval=be16(q->header+12);
            limit=be32(q->header+8);
            if(memcmp(q->header,"TDS1",4)||be32(q->header+4)!=q->seq+1||
               (type&~(rgb888?192u:64u))!=(orientation==180?18:16)||!limit||limit>VIDEO_SLOT||q->seq==UINT32_MAX||
               (interval&&(interval<16666||interval>33334)))break;
            if(q->payload_used==limit)break;
            dst=next;used=&q->payload_used;
        }
        int pending=watch[1].events==POLLIN&&SSL_pending(ssl)>0;
        int rc=poll(watch,2,pending?0:-1);
        if(rc<0){if(errno==EINTR)continue;return 0;}
        if(watch[0].revents)break;
        if(!pending&&!(watch[1].revents&watch[1].events))return 0;
        ERR_clear_error();
        int n=SSL_read(ssl,dst+*used,(int)(limit-*used));
        if(n>0){*used+=(unsigned)n;watch[1].events=POLLIN;continue;}
        int err=SSL_get_error(ssl,n);
        if(err==SSL_ERROR_WANT_READ)watch[1].events=POLLIN;
        else if(err==SSL_ERROR_WANT_WRITE)watch[1].events=POLLOUT;
        else return 0;
    }
    return 1;
}
static int receive_and_decode(SSL *ssl,struct decode_lane *q,const uint8_t *unit,
                              size_t bytes,uint8_t *next,uint8_t *alternate,uint32_t seq,int *ready){
    if(!q->enabled||unit==next){*ready=video_decode(unit,bytes,seq);return 1;}
    q->unit=unit;q->bytes=bytes;q->seq=seq;
    if(sem_post(&q->start))return 0;
    int ok=1;
    if(!fcntl(q->fd,F_SETFL,q->flags|O_NONBLOCK)){
        ok=prefetch_packet(ssl,q,next);
        /* Use the idle second MiB of RGB scratch while Cedar owns the first
         * (and vice versa). Plain video only: RGB strip trailers are validated
         * and unpacked by recv_frame before conversion. No additional queue. */
        if(ok&&q->payload_used&&q->payload_used==be32(q->header+8)&&
           be16(q->header+14)==(orientation==180?18:16))
            q->prepared=avc_lengths(next,q->payload_used,alternate,VIDEO_SLOT);
        if(fcntl(q->fd,F_SETFL,q->flags))ok=0;
    }
    eventfd_t count;
    while(eventfd_read(q->done,&count)<0){
        if(errno==EINTR)continue;
        stop_lane(q);return 0;
    }
    *ready=__atomic_load_n(&q->result,__ATOMIC_ACQUIRE);
    return ok;
}
