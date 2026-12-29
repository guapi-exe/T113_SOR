/* One temporary autonomous Wi-Fi Direct group shared by the existing display,
 * mobile cast and DLNA receivers. No saved networks, router, NAT or shell. */
#include "direct_dhcp.h"

static void direct_clear(DeskDirect *p,DirectPhase phase,const char *message){
    volatile unsigned char *ptr=(volatile unsigned char*)p;
    for(size_t i=0;i<sizeof(*p);i++)ptr[i]=0;
    p->phase=phase;
    snprintf(p->message,sizeof p->message,"%s",message);
}

#if defined(__linux__) || defined(DSC_DIRECT_TEST)
#include <ctype.h>
static int direct_name(const char *name){
    const char *tail;
    if(!strcmp(name,"wlan0"))return 1;
    if(strlen(name)>=16||strncmp(name,"p2p-wlan0-",10))return 0;
    tail=name+10;
    if(!*tail)return 0;
    while(*tail)if(!isdigit((unsigned char)*tail++))return 0;
    return 1;
}
static int direct_field(const char *text,const char *name,char *out,size_t size){
    size_t n=strlen(name);
    while(*text){
        if(!strncmp(text,name,n)){
            size_t length=strcspn(text+n,"\r\n");
            if(!length||length>=size)return 0;
            memcpy(out,text+n,length);out[length]=0;return 1;
        }
        text=strchr(text,'\n');if(!text)break;text++;
    }
    return 0;
}
static int direct_go(const char *status){
    char mode[32];return direct_field(status,"mode=",mode,sizeof mode)&&!strcmp(mode,"P2P GO");
}
/* Only accept a GO event for our pending creation. Never take down a wildcard,
 * the discovery device, a client group or a pre-existing group. */
static int direct_started(const char *event,char iface[16]){
    char name[16],role[12];
    if(sscanf(event,"P2P-GROUP-STARTED %15s %11s",name,role)!=2||strcmp(role,"GO")||!direct_name(name))return 0;
    strcpy(iface,name);return 1;
}
static int direct_credentials(DeskDirect *p,const char *status,const char *pass){
    char ssid[33];size_t n=strlen(pass);
    if(!direct_go(status)||!direct_field(status,"ssid=",ssid,sizeof ssid)||strncmp(ssid,"DIRECT-",7)||
       strlen(ssid)<9||n<8||n>63)return 0;
    for(const char *s=ssid;*s;s++)if((unsigned char)*s<32||*s=='\\')return 0;
    for(size_t i=0;i<n;i++)if((unsigned char)pass[i]<32||(unsigned char)pass[i]>126)return 0;
    strcpy(p->ssid,ssid);memcpy(p->key,pass,n+1);return 1;
}
static void direct_wifi_uri(const DeskDirect *p,char out[224]){
    char *s=out;
    s+=sprintf(s,"WIFI:T:WPA;S:");
    for(int i=0;i<2;i++){
        if(i)s+=sprintf(s,";P:");
        for(const char *f=i?p->key:p->ssid;*f;f++){
            if(strchr("\\;,\":",*f))*s++='\\';
            *s++=*f;
        }
    }
    strcpy(s,";;");
}
#endif

#if defined(__linux__) && !defined(DSC_DIRECT_TEST)
#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/un.h>
#include <unistd.h>
#if defined(DSC_PHONE_VIDEO) && defined(DESK_WITH_CURL) && defined(DESK_WITH_ALSA)
#include "src/extra/libs/qrcode/qrcodegen.h"
#endif

static void direct_qr(DeskDirect *p){
#if defined(DSC_PHONE_VIDEO) && defined(DESK_WITH_CURL) && defined(DESK_WITH_ALSA)
    char uri[224];unsigned char buf[qrcodegen_BUFFER_LEN_FOR_VERSION(4)],qr[sizeof buf];
    direct_wifi_uri(p,uri);
    if(qrcodegen_encodeText(uri,buf,qr,qrcodegen_Ecc_LOW,4,4,qrcodegen_Mask_AUTO,true))
        for(int i=0;i<33*33;i++)p->matrix[i]=qrcodegen_getModule(qr,i%33,i/33)?'1':'0';
#else
    (void)p;
#endif
}
/* Never put a password in a process argument, config file or log. The event
 * monitor uses its own socket so asynchronous events cannot become replies. */
static int direct_cmd(const char *path,const char *cmd,char *out,size_t cap,int *monitor){
    struct sockaddr_un a={.sun_family=AF_UNIX},b={.sun_family=AF_UNIX};
    int fd=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0),n=-1;
    struct pollfd ready={fd,POLLIN,0};out[0]=0;
    if(fd<0)return 0;
    snprintf(b.sun_path,sizeof b.sun_path,"%s",path);
    if(!bind(fd,(void*)&a,sizeof(a.sun_family))&&!connect(fd,(void*)&b,sizeof b)&&
       send(fd,cmd,strlen(cmd),0)==(ssize_t)strlen(cmd)){
        if(poll(&ready,1,120)>0)n=recv(fd,out,cap-1,0);
        else n=-2;
    }
    /* Absent WFD device info is a successful zero-byte datagram. A timeout
     * must never be mistaken for permission to replace another sink. */
    if(!n&&(!strcmp(cmd,"WFD_SUBELEM_GET 0")||!strcmp(cmd,"WFD_SUBELEM_GET 7")||!strcmp(cmd,"WFD_SUBELEM_GET 11"))){close(fd);return 1;}
    if(n<1||(size_t)n>=cap-1){close(fd);out[0]=0;return n==-2?-1:0;}
    while(n>0&&(out[n-1]=='\n'||out[n-1]=='\r'))n--;
    out[n]=0;
    if(monitor&&!strcmp(out,"OK"))*monitor=fd+1;else close(fd);
    return n>0&&strncmp(out,"FAIL",4)&&strncmp(out,"UNKNOWN",7);
}
static int direct_ctrl(DeskDirect *p,const char *name,const char *cmd,char *out,size_t len){
    char path[108];snprintf(path,sizeof path,"%.*s/%s",(int)(strrchr(p->ctrl,'/')-p->ctrl),p->ctrl,name);
    return direct_cmd(path,cmd,out,len,NULL)==1;
}
static int direct_conflict(void){
    FILE *routes=fopen("/proc/net/route","r");char row[320];unsigned dest,mask,flags;int conflict=0;
    if(!routes)return 1;
    while(fgets(row,sizeof row,routes)){
        if(sscanf(row,"%*s %x %*x %x %*d %*d %*d %x",&dest,&flags,&mask)==3&&
           (flags&1)&&mask&&!((dest^inet_addr(DIRECT_HOST))&mask&inet_addr("255.255.255.0"))){conflict=1;break;}
    }
    fclose(routes);return conflict;
}
static int direct_address(int fd,const char *name,unsigned long op,uint32_t address){
    struct ifreq req={0};strcpy(req.ifr_name,name);
    struct sockaddr_in a={.sin_family=AF_INET,.sin_addr.s_addr=address};
    memcpy(&req.ifr_addr,&a,sizeof a);return !ioctl(fd,op,&req);
}
static int direct_live(DeskDirect *p){
    struct ifreq req={0};strcpy(req.ifr_name,p->iface);
    return p->index>0&&if_nametoindex(p->iface)==(unsigned)p->index&&p->dhcp&&
        !ioctl(p->dhcp-1,SIOCGIFADDR,&req)&&((struct sockaddr_in *)&req.ifr_addr)->sin_addr.s_addr==inet_addr(DIRECT_HOST);
}
static int direct_listen(DeskDirect *p){
    struct ifreq req={0};strcpy(req.ifr_name,p->iface);
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_port=htons(67)};
    int one=1,fd=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
    if(fd<0)return 0;
    p->dhcp=fd+1;
    if(!p->index||if_nametoindex(p->iface)!=(unsigned)p->index||
       setsockopt(fd,SOL_SOCKET,SO_BINDTODEVICE,p->iface,strlen(p->iface)+1)||
       setsockopt(fd,SOL_SOCKET,SO_BROADCAST,&one,sizeof one)||bind(fd,(void*)&addr,sizeof addr)||
       ioctl(fd,SIOCGIFFLAGS,&req)||!(req.ifr_flags&IFF_UP))return 0;
    if(!ioctl(fd,SIOCGIFADDR,&req)||errno!=EADDRNOTAVAIL||direct_conflict())return 0;
    p->address_set=direct_address(fd,p->iface,SIOCSIFADDR,inet_addr(DIRECT_HOST));
    return p->address_set&&direct_address(fd,p->iface,SIOCSIFNETMASK,inet_addr("255.255.255.0"))&&direct_live(p);
}
static void direct_serve(DeskDirect *p,uint64_t now){
    unsigned char packet[1500],reply[300];struct sockaddr_in from;
    struct sockaddr_in to={.sin_family=AF_INET,.sin_port=htons(68),.sin_addr.s_addr=INADDR_BROADCAST};
    /* Limit work even under a broadcast storm. No blocking network I/O in the render loop. */
    for(int i=0;i<5;i++){
        socklen_t len=sizeof from;
        int n=recvfrom(p->dhcp-1,packet,sizeof packet,MSG_TRUNC,(void*)&from,&len);
        if(n<0)break;
        if(n>(int)sizeof packet||from.sin_port!=htons(68))continue;
        int bytes=direct_reply(p->leases,now,packet,(size_t)n,reply);
        if(bytes)sendto(p->dhcp-1,reply,bytes,0,(void*)&to,sizeof to);
    }
}
static int direct_index(const char *iface){return (int)if_nametoindex(iface);}
static int direct_ctrl_exists(DeskDirect *p){return !access(p->ctrl,F_OK);}
static int direct_event(DeskDirect *p,char *data,size_t cap){return recv(p->monitor-1,data,cap,0);}
static void direct_release(DeskDirect *p){
    if(p->address_set&&direct_live(p))direct_address(p->dhcp-1,p->iface,SIOCSIFADDR,INADDR_ANY);
    if(p->dhcp)close(p->dhcp-1);
    if(p->monitor){send(p->monitor-1,"DETACH",6,MSG_DONTWAIT);close(p->monitor-1);}
}
#endif
#if defined(__linux__) || defined(DSC_DIRECT_TEST)
/* The parent may be a separate P2P management interface. STATUS and the
 * passphrase query must use the actual group, never the station's profile. */
static int direct_find_group(DeskDirect *p){
    char list[1024],status[2048];
    if(direct_cmd(p->ctrl,"INTERFACES",list,sizeof list,NULL)!=1)return -1;
    for(char *line=list,*next;line&&*line;line=next){
        next=strchr(line,'\n');if(next)*next++=0;
        if(!direct_name(line))continue;
        if(!p->requested&&strcmp(line,"wlan0"))return 1;
        if(!direct_ctrl(p,line,"STATUS",status,sizeof status))return -1;
        if(direct_go(status)){
            if(p->requested){strcpy(p->iface,line);p->index=direct_index(line);}
            return 1;
        }
    }
    return 0;
}
static void direct_finish(DeskDirect *p,const char *problem){
    char reply[96],cmd[64];
    direct_release(p);
    if(p->requested&&p->iface[0]&&direct_name(p->iface)&&
       (!p->index||direct_index(p->iface)==p->index)){
        snprintf(cmd,sizeof cmd,"P2P_GROUP_REMOVE %s",p->iface);
        if(direct_cmd(p->ctrl,cmd,reply,sizeof reply,NULL)!=1||strcmp(reply,"OK")){
            if(direct_index(p->iface))problem="直连组未能关闭，请重启屏幕后重试";
        }
        if(!strcmp(p->iface,"wlan0"))direct_ctrl(p,"wlan0","RECONNECT",reply,sizeof reply);
    }
    direct_clear(p,problem?DIRECT_FAILED:DIRECT_OFF,problem?problem:"");
}
#if defined(__linux__) && !defined(DSC_DIRECT_TEST) && defined(DSC_PHONE_VIDEO) && defined(DESK_WITH_CURL) && defined(DESK_WITH_ALSA)
static int wfd_guard_active(void);
#endif
void desk_direct_start(DeskDirect *p){
    static const char *roots[]={"/var/sockets","/var/run/wpa_supplicant","/run/wpa_supplicant"};
    char status[2048],cmd[80]="P2P_GROUP_ADD",freq[12],reply[128];
    if(p->phase!=DIRECT_OFF&&p->phase!=DIRECT_FAILED)return;
#if defined(__linux__) && !defined(DSC_DIRECT_TEST) && defined(DSC_PHONE_VIDEO) && defined(DESK_WITH_CURL) && defined(DESK_WITH_ALSA)
    if(wfd_guard_active()){direct_clear(p,DIRECT_FAILED,"无线直连正在就绪，请稍后重试");return;}
#endif
    direct_clear(p,DIRECT_STARTING,"");
    if(direct_conflict()){direct_finish(p,"192.168.49.x 与现有网络冲突，请更换网络");return;}
    for(size_t i=0;!p->monitor&&i<sizeof roots/sizeof roots[0];i++){
        for(int k=0;!p->monitor&&k<2;k++){
            snprintf(p->ctrl,sizeof p->ctrl,"%s/%s",roots[i],k?"wlan0":"p2p-dev-wlan0");
            direct_cmd(p->ctrl,"ATTACH",reply,sizeof reply,&p->monitor);
        }
    }
    if(!p->monitor||!direct_ctrl(p,"wlan0","STATUS",status,sizeof status)){
        direct_finish(p,"无线服务未就绪，请检查 Wi-Fi");return;
    }
    if(direct_go(status)||direct_find_group(p)!=0){direct_finish(p,"已有直连组或网卡暂不可用");return;}
    p->station_connected=strstr(status,"wpa_state=COMPLETED")!=NULL;
    if(p->station_connected&&direct_field(status,"freq=",freq,sizeof freq)){
        long mhz=strtol(freq,NULL,10);
        if(mhz>=2412&&mhz<=5900)snprintf(cmd,sizeof cmd,"P2P_GROUP_ADD freq=%ld",mhz);
    }
    /* A timeout is ambiguous. Keep listening in case creation already began. */
    int rc=direct_cmd(p->ctrl,cmd,reply,sizeof reply,NULL);
    if(!rc||(rc>0&&strcmp(reply,"OK"))){direct_finish(p,"当前网卡或信道无法建立直连，请使用局域网");return;}
    p->requested=1;p->deadline=desk_millis()+10500;p->next_probe=desk_millis()+700;
}
void desk_direct_stop(DeskDirect *p){
    if(p->phase==DIRECT_STARTING&&!p->iface[0]){
        p->phase=DIRECT_STOPPING;return; /* Handle a late GROUP-STARTED. */
    }
    if(p->phase!=DIRECT_STOPPING)direct_finish(p,NULL);
}
static void direct_close(DeskDirect *p){
    if(p->requested&&!p->iface[0])direct_find_group(p);
    direct_finish(p,NULL);
}
static int direct_poll(DeskDirect *p,uint64_t now){
    if(!p->monitor)return 0;
    char event[1024];
    for(int i=0;i<8;i++){
        int n=direct_event(p,event,sizeof event-1);
        if(n<=0)break;
        event[n]=0;char *s=event;
        if(*s=='<'&&strchr(s,'>'))s=strchr(s,'>')+1;
        if(!p->iface[0]&&direct_started(s,p->iface)){
            p->index=direct_index(p->iface);p->next_probe=now;
        }else if(!strncmp(s,"P2P-GROUP-REMOVED ",18)&&p->iface[0]&&!strncmp(s+18,p->iface,strlen(p->iface))&&s[18+strlen(p->iface)]==' '){
            p->requested=0;direct_finish(p,p->phase==DIRECT_STOPPING?NULL:"直连已断开，请重新开启");return 1;
        }else if(!strncmp(s,"CTRL-EVENT-TERMINATING",22)){
            direct_finish(p,"无线服务已停止");return 1;
        }
    }
    if(p->phase==DIRECT_READY){
        if(now>=p->next_probe){
            p->next_probe=now+1500;
            if(!direct_live(p)||!direct_ctrl_exists(p)){
                direct_finish(p,"直连接口已断开，请重新开启");return 1;
            }
        }
        direct_serve(p,now);return 0;
    }
    if(now<p->next_probe&&now<p->deadline)return 0;
    if(!p->iface[0])direct_find_group(p);
    if(p->phase==DIRECT_STOPPING){
        if(p->iface[0]||now>=p->deadline){direct_finish(p,NULL);return 1;}
    }else if(p->iface[0]){
        char status[2048],key[80];
        if(!p->index)p->index=direct_index(p->iface);
        if(p->index&&direct_ctrl(p,p->iface,"STATUS",status,sizeof status)&&direct_go(status)&&
           direct_ctrl(p,p->iface,"P2P_GET_PASSPHRASE",key,sizeof key)&&direct_credentials(p,status,key)){
            if(p->station_connected&&!strcmp(p->iface,"wlan0")){
                direct_finish(p,"网卡不支持同时联网和直连，请先断开 Wi-Fi");return 1;
            }
            if(!direct_listen(p)){direct_finish(p,"直连地址分配失败，请检查网卡或地址冲突");return 1;}
            direct_qr(p);p->phase=DIRECT_READY;p->next_probe=now+1500;return 1;
        }
    }
    if(now>=p->deadline){direct_finish(p,"建立直连超时，请重试或使用局域网");return 1;}
    p->next_probe=now+600;return 0;
}
#elif !defined(DSC_DIRECT_TEST)
void desk_direct_start(DeskDirect *p){direct_clear(p,DIRECT_FAILED,"需要支持 Wi-Fi Direct 的实体屏");}
void desk_direct_stop(DeskDirect *p){direct_clear(p,DIRECT_OFF,"");}
static void direct_close(DeskDirect *p){desk_direct_stop(p);}
static int direct_poll(DeskDirect *p,uint64_t now){(void)p;(void)now;return 0;}
#endif
