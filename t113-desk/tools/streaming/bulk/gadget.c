/* The UI exits on mode changes. Keep ep0 alive independently so changing
 * modes never detaches the composite device (including the ADB function).
 * The data plane carries the existing mutually authenticated TLS stream. */
#define _GNU_SOURCE
#include <linux/usb/functionfs.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <arpa/inet.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error The DSC FunctionFS wire descriptors require little endian
#endif
#define PACKED __attribute__((packed))
#define LABEL "DSC Video"
#define PROP "DeviceInterfaceGUID"
#define GUID "{6DAD7071-F317-49AC-A38A-4B2029FA9732}"
#define EP(n) "/dev/usb-ffs/dsc/ep" #n
struct speed {
    struct usb_interface_descriptor iface;
    struct usb_endpoint_descriptor_no_audio out, in;
} PACKED;
#define SPEED(n) {{9,4,0,0,2,0xff,0x44,1,1},{7,5,1,2,n,0},{7,5,0x82,2,n,0}}
struct property {
    struct usb_ext_prop_desc head;
    char name[sizeof PROP];
    uint32_t len;
    char guid[sizeof GUID];
} PACKED;
struct descriptors {
    struct usb_functionfs_descs_head_v2 desc;
    uint32_t fs_count,hs_count,os_count;
    struct speed fs,hs;
    struct usb_os_desc_header compat;
    struct usb_ext_compat_desc win;
    struct usb_os_desc_header os;
    struct property prop;
} PACKED;
/* f_fs converts UTF-8 property strings to UTF-16 on the control pipe. */
static const struct descriptors desc = {
    {FUNCTIONFS_DESCRIPTORS_MAGIC_V2,sizeof desc,FUNCTIONFS_HAS_FS_DESC|FUNCTIONFS_HAS_HS_DESC|FUNCTIONFS_HAS_MS_OS_DESC},
    3,3,2,SPEED(64),SPEED(512),
    {.dwLength=sizeof desc.compat+sizeof desc.win,.bcdVersion=1,.wIndex=4,.bCount=1},
    {.Reserved1=1,.CompatibleID="WINUSB"},
    {.dwLength=sizeof desc.os+sizeof desc.prop,.bcdVersion=1,.wIndex=5,.wCount=1},
    {{sizeof desc.prop,1,sizeof PROP},PROP,sizeof GUID,GUID}
};
static const struct {
    struct usb_functionfs_strings_head head;
    uint16_t lang; char name[sizeof LABEL];
} PACKED strings = {{FUNCTIONFS_STRINGS_MAGIC,sizeof strings,1,1},0x409,LABEL};

enum { OPEN=1, DATA=2, CLOSE=3, READY=4, BLOCK=16384 };
struct block { uint32_t magic,id,kind,len; uint8_t payload[BLOCK-16]; };
#define MAGIC 0x31564244u /* DBV1 */
/* Every transfer ends with a short packet or exactly fills the peer's
 * request. Avoid a 512-byte write stranding the final TLS bytes in USB. */
static size_t wire_size(size_t len){
    size_t size=16+len;
    return size+(size<BLOCK && size%512==0);
}
static int ep_in,ep_out,legacy;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static int client=-1,enabled;
static uint32_t active;
static unsigned long long received;
static int write_block(struct block *p,uint32_t id,uint32_t kind,size_t len){
    p->magic=MAGIC;p->id=id;p->kind=kind;p->len=len;
    size_t size=wire_size(len);
    if(size>16+len)p->payload[len]=0;
    return write(ep_in,p,size)==(ssize_t)size;
}
static int connect_receiver(void){
    int fd=socket(legacy?AF_INET:AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    if(fd<0)return -1;
    struct timeval timeout={.tv_sec=2};
    setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof timeout);
    if(legacy){
        int one=1;
        struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(49351),.sin_addr.s_addr=htonl(INADDR_LOOPBACK)};
        setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&one,sizeof one);
        if(!connect(fd,(void*)&addr,sizeof addr))return fd;
    }else{
        struct sockaddr_un addr={.sun_family=AF_UNIX,.sun_path="\0dsc.video.v1"};
        if(!connect(fd,(void*)&addr,offsetof(struct sockaddr_un,sun_path)+sizeof("dsc.video.v1")))return fd;
    }
    close(fd);return -1;
}
static pthread_cond_t changed=PTHREAD_COND_INITIALIZER;
static pthread_t replies;
static int sending;
static void interrupt(int sig){(void)sig;}
static void disconnect_locked(void){
    if(client>=0){shutdown(client,SHUT_RDWR);close(client);client=-1;}
    active=0;
    if(sending)pthread_kill(replies,SIGUSR1);
}
static void *reply_loop(void *arg){
    (void)arg;
    struct block p;
    for(;;){
        pthread_mutex_lock(&lock);
        while(!active)pthread_cond_wait(&changed,&lock);
        uint32_t id=active;
        int fd=client<0?-1:dup(client);
        sending=1;
        pthread_mutex_unlock(&lock);
        if(write_block(&p,id,fd<0?CLOSE:READY,0)&&fd>=0){
            for(;;){
                ssize_t n=recv(fd,p.payload,sizeof p.payload,0);
                if(n<=0){write_block(&p,id,CLOSE,0);break;}
                if(!write_block(&p,id,DATA,(size_t)n))break;
            }
        }
        if(fd>=0)close(fd);
        pthread_mutex_lock(&lock);
        sending=0;
        if(id==active)disconnect_locked();
        pthread_mutex_unlock(&lock);
    }
    return NULL;
}
static void *out_loop(void *arg){
    (void)arg;
    struct block p;
    for(;;){
        pthread_mutex_lock(&lock);
        while(!enabled)pthread_cond_wait(&changed,&lock);
        pthread_mutex_unlock(&lock);
        ssize_t n=read(ep_out,&p,sizeof p);
        if(n<=0){if(errno!=EINTR)usleep(10000);continue;}
        if(n<16||p.magic!=MAGIC||!p.id||p.len>sizeof p.payload||wire_size(p.len)!=(size_t)n)continue;
        pthread_mutex_lock(&lock);
        if(enabled&&p.kind==OPEN&&!p.len){
            disconnect_locked();
            client=connect_receiver();active=p.id;
            pthread_cond_broadcast(&changed);
        }else if(active==p.id){
            if(p.kind!=DATA||!p.len||client<0||send(client,p.payload,p.len,MSG_NOSIGNAL)!=(ssize_t)p.len)disconnect_locked();
            else received+=p.len;
        }
        pthread_mutex_unlock(&lock);
    }
    return NULL;
}
int main(int argc,char **argv){
    legacy=argc==2&&!strcmp(argv[1],"--legacy");
    if(!legacy&&argc!=1)return 2;
    struct sigaction sa={.sa_handler=interrupt};sigemptyset(&sa.sa_mask);
    sigaction(SIGUSR1,&sa,NULL);signal(SIGPIPE,SIG_IGN);signal(SIGHUP,SIG_IGN);
    int ctl=open(EP(0),O_RDWR|O_CLOEXEC);
    if(ctl<0||write(ctl,&desc,sizeof desc)!=sizeof desc||write(ctl,&strings,sizeof strings)!=sizeof strings){perror("descriptors");return 3;}
    ep_out=open(EP(1),O_RDWR|O_CLOEXEC);ep_in=open(EP(2),O_RDWR|O_CLOEXEC);
    if(ep_in<0||ep_out<0){perror("data endpoints");return 4;}
    pthread_t reader;
    if(pthread_create(&replies,NULL,reply_loop,NULL)||pthread_create(&reader,NULL,out_loop,NULL))return 5;
    fprintf(stderr,"DSC FFS ready\n");
    for(;;){
        struct usb_functionfs_event ev;
        struct pollfd f={ctl,POLLIN,0};
        int n=poll(&f,1,500);
        if(n<0&&errno==EINTR)continue;
        if(!n){
            pthread_mutex_lock(&lock);
            if(sending&&!active)pthread_kill(replies,SIGUSR1);
            pthread_mutex_unlock(&lock);continue;
        }
        if(n<0||read(ctl,&ev,sizeof ev)!=sizeof ev)break;
        if(ev.type==FUNCTIONFS_SETUP){ /* stall unknown requests */
            if(ev.u.setup.bRequestType&USB_DIR_IN)read(ctl,NULL,0);else write(ctl,NULL,0);
            continue;
        }
        pthread_mutex_lock(&lock);
        if(ev.type==FUNCTIONFS_ENABLE){enabled=1;pthread_cond_broadcast(&changed);}
        else if(ev.type==FUNCTIONFS_DISABLE||ev.type==FUNCTIONFS_UNBIND){enabled=0;disconnect_locked();}
        fprintf(stderr,"event=%u bytes=%llu\n",ev.type,received);
        pthread_mutex_unlock(&lock);
    }
    return 6;
}
