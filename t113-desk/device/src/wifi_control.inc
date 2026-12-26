/* Board-local station controls. No passwords in commands, scene JSON or logs. */
#include <ctype.h>
#include <stdint.h>
#ifdef __linux__
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <fcntl.h>
#include <net/if.h>
#include <arpa/inet.h>
#include <poll.h>
#include <dlfcn.h>
#include <dirent.h>
#include <signal.h>
#endif

enum { NET_OPEN, NET_PSK, NET_OTHER };
typedef struct { char name[33];int secure,dbm,mhz,saved; } Network;
typedef struct {
    Network list[40], target;
    char current[33],address[24],password[65],digest[65],notice[120];
    int count,rssi,current_id,scan,monitor,joining,previous,temporary,associated;
    int previous_enabled[64],enabled_count;
    int scan_tries,waiting_scan,scan_error,scanning_status;
    int preparing,select_attempts,was_saved,snapshot,associating_id;
    uint64_t next,deadline;
} Wifi;
static void wifi_zero(void *p,size_t n){volatile unsigned char *q=p;while(n--)*q++=0;}
static void wifi_clear(Wifi *w){wifi_zero(w->password,sizeof(w->password));wifi_zero(w->digest,sizeof(w->digest));}
static void wifi_note(Wifi *w,const char *s){snprintf(w->notice,sizeof(w->notice),"%s",s);}
static int wifi_request(const char *cmd,char *out,int cap,int *monitor){
    out[0]=0;
#ifdef DSC_WIFI_TEST
    return fake_request(cmd,out,cap,monitor);
#elif defined(__linux__)
    struct sockaddr_un local={.sun_family=AF_UNIX},peer={.sun_family=AF_UNIX};
    int fd=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
    if(fd<0)return 0;
    /* Linux autobinds a private, ephemeral address. */
    snprintf(peer.sun_path,sizeof(peer.sun_path),"/var/sockets/wlan0");
    struct pollfd ready={fd,POLLIN,0};int n=-1;
    if(!bind(fd,(struct sockaddr*)&local,sizeof(local.sun_family))&&
       !connect(fd,(struct sockaddr*)&peer,sizeof(peer))&&
       send(fd,cmd,strlen(cmd),0)==(ssize_t)strlen(cmd)&&poll(&ready,1,90)>0)
        n=recv(fd,out,cap-1,0);
    if(monitor&&n>=2&&!memcmp(out,"OK",2))*monitor=fd+1;else close(fd);
    if(n<1||n==cap-1){out[0]=0;return 0;}
    while(n>0&&(out[n-1]=='\n'||out[n-1]=='\r'))--n;
    out[n]=0;return strncmp(out,"FAIL",4)&&strncmp(out,"UNKNOWN",7);
#else
    (void)cmd;(void)cap;return 0;
#endif
}
static int wifi_cmd(const char *cmd,char *out,int cap){return wifi_request(cmd,out,cap,NULL);}
static void wifi_detach(Wifi *w){
#if defined(__linux__) && !defined(DSC_WIFI_TEST)
    if(w->monitor){int fd=w->monitor-1;send(fd,"DETACH",6,MSG_DONTWAIT);close(fd);}
#endif
    w->scan=w->monitor=w->waiting_scan=0;
}
static int wifi_scan_done(Wifi *w){
#ifdef DSC_WIFI_TEST
    return fake_event();
#elif defined(__linux__)
    char event[384];int n;
    if(w->monitor)while((n=recv(w->monitor-1,event,sizeof(event)-1,MSG_DONTWAIT))>0){
        event[n]=0;if(strstr(event,"CTRL-EVENT-SCAN-RESULTS"))return 1;
        if(strstr(event,"CTRL-EVENT-SCAN-FAILED"))return -1;
    }
#endif
    return 0;
}
static int wifi_do(const char *verb,int id,const char *field){
    char buf[180],res[64];snprintf(buf,sizeof(buf),"%s %d%s%s",verb,id,field?" ":"",field?field:"");
    int ok=wifi_cmd(buf,res,sizeof(res))&&!strcmp(res,"OK");wifi_zero(buf,sizeof(buf));return ok;
}
static int wifi_digit(char v){return v<='9'?v-'0':tolower((unsigned char)v)-'a'+10;}
static int wifi_name(char *dst,const char *src){
    int n=0;dst[0]=0;
    while(*src){
        unsigned char c=*src++;
        if(c=='\\'&&*src){c=*src++;
            if(c=='x'&&isxdigit((unsigned char)src[0])&&isxdigit((unsigned char)src[1])){c=wifi_digit(src[0])*16+wifi_digit(src[1]);src+=2;}
            else if(c!='\\'&&c!='"')return 0;
        }
        if(n>=32||c<32||c==127)return 0;
        dst[n++]=(char)c;dst[n]=0;
    }
    /* Never pass malformed UTF-8 through the frame API. */
    for(const unsigned char *q=(const unsigned char*)dst;*q;){
        int a=*q++;if(a<128)continue;
        if(a<194||a>244||(a==224&&*q<160)||(a==237&&*q>=160)||(a==240&&*q<144)||(a==244&&*q>=144))return 0;
        for(int j=a<224?1:a<240?2:3;j;j--)if((*q++&192)!=128)return 0;
    }
    return n>0;
}
static void wifi_hex(char *out,const void *data,int length){
    const unsigned char *p=data;const char *hex="0123456789abcdef";
    for(int i=0;i<length;i++){*out++=hex[p[i]>>4];*out++=hex[p[i]&15];}*out=0;
}
static int wifi_derive(Wifi *w){
    int n=(int)strlen(w->password);
    if(n==64){for(int i=0;i<n;i++)if(!isxdigit((unsigned char)w->password[i]))return 0;memcpy(w->digest,w->password,65);return 1;}
    if(n<8||n>63)return 0;
#ifdef __linux__
    void *lib=dlopen("libcrypto.so.1.1",RTLD_NOW|RTLD_LOCAL);if(!lib)lib=dlopen("libcrypto.so",RTLD_NOW|RTLD_LOCAL);
    if(!lib)return 0;
    unsigned char key[32];
    int (*derive)(const char*,int,const unsigned char*,int,int,int,unsigned char*)=dlsym(lib,"PKCS5_PBKDF2_HMAC_SHA1");
    int ok=derive&&derive(w->password,n,(unsigned char*)w->target.name,(int)strlen(w->target.name),4096,32,key)==1;
    if(ok)wifi_hex(w->digest,key,sizeof(key));wifi_zero(key,sizeof(key));dlclose(lib);return ok;
#else
    return 0;
#endif
}
#if defined(_MSC_VER) && !defined(strtok_r)
#define strtok_r strtok_s
#define DSC_WIFI_UNDEF_STRTOK_R
#endif
static int wifi_status(Wifi *w){
    char res[2048],*save=NULL,name[33]={0};int linked=0,id=-1;
    if(!wifi_cmd("STATUS",res,sizeof(res))||!strstr(res,"wpa_state="))return 0;
    w->current[0]=w->address[0]=0;w->current_id=-1;w->rssi=0;
    w->scanning_status=strstr(res,"wpa_state=SCANNING")!=NULL;
    for(char *p=strtok_r(res,"\n",&save);p;p=strtok_r(NULL,"\n",&save)){
        if(!strcmp(p,"wpa_state=COMPLETED"))linked=1;
        else if(!strncmp(p,"id=",3))id=atoi(p+3);
        else if(!strncmp(p,"ssid=",5)&&!wifi_name(name,p+5))name[0]=0;
        else if(!strncmp(p,"ip_address=",11)&&strcmp(p+11,"0.0.0.0"))snprintf(w->address,sizeof(w->address),"%.23s",p+11);
    }
    w->associating_id=!linked&&!strcmp(name,w->target.name)?id:-1;
    if(!linked){w->address[0]=0;return 1;}
    if(!*name||id<0){w->address[0]=0;return 0;}
    strcpy(w->current,name);w->current_id=id;
    if(wifi_cmd("SIGNAL_POLL",res,sizeof(res))){char *r=strstr(res,"RSSI=");if(r)w->rssi=atoi(r+5);}
    return 1;
}
#include "wifi_profiles.inc"
/* IDs belong to one supplicant session. Always resolve the target by SSID and
 * take a rollback snapshot before SELECT_NETWORK can disable the other IDs. */
static int wifi_known(Wifi *w,WifiPlan *plan,int capture){
    char res[8192],*save=NULL;int ok=1;
    if(!wifi_cmd("LIST_NETWORKS",res,sizeof(res))||!strchr(res,'/'))return 0;
    if(capture)w->enabled_count=0;
    for(int i=0;i<w->count;i++)w->list[i].saved=-1;
    w->target.saved=-1;
    strtok_r(res,"\n",&save);
    for(char *p=strtok_r(NULL,"\n",&save);p;p=strtok_r(NULL,"\n",&save)){
        char *name=strchr(p,'\t'),*end=name?strchr(name+1,'\t'):NULL,ssid[33];
        if(!end||!isdigit((unsigned char)*p))continue;
        int id=atoi(p);*end++=0;
        int disabled=strstr(end,"[DISABLED]")!=NULL;
        if(capture&&!disabled){
            if(w->enabled_count>=64)return 0;
            w->previous_enabled[w->enabled_count++]=id;
        }
        if(!wifi_name(ssid,name+1))continue;
        if(!strcmp(ssid,w->target.name))w->target.saved=id;
        for(int i=0;i<w->count;i++)if(!strcmp(w->list[i].name,ssid))w->list[i].saved=id;
        if(!plan||id==w->temporary||(w->joining&&id==w->current_id))continue;
        for(int i=0;i<plan->count;i++){
            WifiProfile *entry=&plan->item[i];
            if(i==plan->replace||strcmp(entry->name,ssid))continue;
            char field[40];snprintf(field,sizeof(field),"priority %d",entry->rank);
            if(!wifi_do("SET_NETWORK",id,field))ok=0;
            if(disabled&&!wifi_do("ENABLE_NETWORK",id,"no-connect"))ok=0;
        }
    }
    return ok;
}
static int wifi_order(const void *a,const void *b){return ((const Network*)b)->dbm-((const Network*)a)->dbm;}
static void wifi_results(Wifi *w,char *res){
    char *save=NULL;w->count=0;strtok_r(res,"\n",&save);
    for(char *p=strtok_r(NULL,"\n",&save);p;p=strtok_r(NULL,"\n",&save)){
        char *f[4];int j=0;Network ap={.saved=-1};
        for(;j<4;j++){char *next=strchr(p,'\t');if(!next)break;*next=0;f[j]=p;p=next+1;}
        if(j!=4||!wifi_name(ap.name,p))continue;
        ap.mhz=atoi(f[1]);ap.dbm=atoi(f[2]);
        ap.secure=strstr(f[3],"PSK")?NET_PSK:(strstr(f[3],"[ESS]")&&!strstr(f[3],"WPA")&&!strstr(f[3],"RSN")&&!strstr(f[3],"WEP")&&!strstr(f[3],"OWE")&&!strstr(f[3],"SAE")&&!strstr(f[3],"EAP"))?NET_OPEN:NET_OTHER;
        int i=0;while(i<w->count&&(strcmp(w->list[i].name,ap.name)||w->list[i].secure!=ap.secure))i++;
        if(i<w->count){if(w->list[i].dbm<ap.dbm)w->list[i]=ap;}
        else if(i<40)w->list[w->count++]=ap;
    }
    qsort(w->list,w->count,sizeof(Network),wifi_order);
}
#ifdef DSC_WIFI_UNDEF_STRTOK_R
#undef strtok_r
#undef DSC_WIFI_UNDEF_STRTOK_R
#endif
static void wifi_scan(Wifi *w){
    wifi_detach(w);w->scan_tries=w->scan_error=0;w->scan=1;w->next=desk_millis();
    wifi_note(w,"");
}
/* Retry in the same page. A busy radio can be scanning for another client;
 * attach to that scan, and poll the results if there is no monitor socket. */
static int wifi_scan_retry(Wifi *w,uint64_t now,int error){
    wifi_detach(w);
    int slow=w->scan_tries>=3;
    if(slow)w->scan_tries=0;
    w->scan=1;w->waiting_scan=slow?2:0;w->scan_error=slow?error:0;
    w->next=now+(slow?8000:350*w->scan_tries);
    return slow;
}
static int wifi_scan_step(Wifi *w,uint64_t now){
    char res[8192];
    if(w->waiting_scan!=1){
        int slow=w->waiting_scan==2;
        w->scan_tries++;w->waiting_scan=w->scan_error=0;
        if(!wifi_status(w))return wifi_scan_retry(w,now,1)||slow;
        wifi_request("ATTACH",res,sizeof(res),&w->monitor);
        if(!wifi_cmd("SCAN",res,sizeof(res))&&strcmp(res,"FAIL-BUSY")&&!w->scanning_status)
            return wifi_scan_retry(w,now,1)||slow;
        w->waiting_scan=1;w->deadline=now+(w->monitor?4600:1500);w->next=now+180;return 1;
    }
    int event=wifi_scan_done(w);
    if(!event&&now<w->deadline){w->next=now+120;return 0;}
    if(event<0||!wifi_cmd("SCAN_RESULTS",res,sizeof(res)))return wifi_scan_retry(w,now,1);
    Wifi fresh={0};wifi_results(&fresh,res);
    if(!fresh.count)return wifi_scan_retry(w,now,0);
    if(!wifi_known(&fresh,NULL,0))return wifi_scan_retry(w,now,1);
    memcpy(w->list,fresh.list,sizeof(w->list));w->count=fresh.count;
    wifi_detach(w);wifi_status(w);w->next=now+4000;return 1;
}
/* The normal boot path also upgrades devices with legacy equal priorities.
 * Do not SELECT_NETWORK or renew DHCP during migration. */
static int wifi_prefer(Wifi *w){
#if defined(__linux__) || defined(DSC_WIFI_TEST)
    WifiPlan plan;
    if(!wifi_save_file(w,&plan))return 0;
    if(!w){
        if(!plan.changed)return 1;
        Wifi boot={.temporary=-1};return wifi_known(&boot,&plan,0);
    }
    char field[40];snprintf(field,sizeof(field),"priority %d",plan.preferred);
    int applied=wifi_do("SET_NETWORK",w->current_id,field);
    if(w->temporary>=0&&w->target.saved>=0&&w->target.saved!=w->temporary){
        /* Password replacement: never re-enable the superseded credential. */
        int old=w->target.saved;
        if(!wifi_do("REMOVE_NETWORK",old,NULL))applied=0;
        for(int i=0;i<w->enabled_count;i++)if(w->previous_enabled[i]==old)w->previous_enabled[i]=-1;
    }
    return wifi_known(w,&plan,0)&&applied;
#else
    (void)w;return 0;
#endif
}
/* This image runs a dedicated BusyBox client per interface, without /var/run. */
static int wifi_lease(int release){
#ifdef DSC_WIFI_TEST
    return fake_lease(release);
#elif defined(__linux__)
    DIR *procs=opendir("/proc");if(!procs)return 0;
    struct dirent *e;int sent=0;
    while((e=readdir(procs))){
        if(!isdigit((unsigned char)e->d_name[0]))continue;
        char name[50],args[512]={0};int pid=atoi(e->d_name);if(pid<2)continue;
        snprintf(name,sizeof(name),"/proc/%d/cmdline",pid);
        int fd=open(name,O_RDONLY|O_CLOEXEC);if(fd<0)continue;
        int n=read(fd,args,sizeof(args)-1);close(fd);if(n<1)continue;
        char *base=strrchr(args,'/');if(strcmp(base?base+1:args,"udhcpc"))continue;
        for(char *s=args+strlen(args)+1;s<args+n;s+=strlen(s)+1){
            if(!strcmp(s,"-iwlan0")||(!strcmp(s,"-i")&&s+3<args+n&&!strcmp(s+3,"wlan0"))){sent=kill(pid,release?SIGUSR2:SIGUSR1)==0;break;}
        }
        if(sent)break;
    }
    closedir(procs);return sent;
#else
    (void)release;return 0;
#endif
}
static void wifi_fallbacks(Wifi *w,int except){
    for(int i=0;i<w->enabled_count;i++){
        int id=w->previous_enabled[i];if(id>=0&&id!=except)wifi_do("ENABLE_NETWORK",id,"no-connect");
    }
}
static void wifi_restore(Wifi *w){
    if(w->temporary>=0)wifi_do("REMOVE_NETWORK",w->temporary,NULL);
    if(w->snapshot&&w->select_attempts){
        if(w->previous>=0)wifi_do("SELECT_NETWORK",w->previous,NULL);
        else if(w->target.saved>=0)wifi_do("DISABLE_NETWORK",w->target.saved,NULL);
        wifi_fallbacks(w,w->previous);
        if(w->previous<0&&w->enabled_count){char res[32];wifi_cmd("RECONNECT",res,sizeof(res));}
    }
    if(w->associated)wifi_lease(0);
    w->temporary=-1;w->joining=w->associated=w->preparing=0;wifi_clear(w);
}
static void wifi_join(Wifi *w){
    Network *t=&w->target;
    if(!*t->name){wifi_note(w,"请输入网络名称");return;}
    if(t->secure==NET_OTHER){wifi_note(w,"当前系统不支持该认证方式");return;}
    wifi_detach(w);w->previous=w->temporary=-1;w->associated=w->snapshot=0;
    w->was_saved=t->saved>=0&&!*w->password;
    w->joining=w->preparing=1;w->select_attempts=0;
    w->next=desk_millis();w->deadline=w->next+5500;wifi_note(w,"正在连接…");
}
static int wifi_join_failed(Wifi *w,const char *why){
    wifi_restore(w);wifi_note(w,why);return 1;
}
static int wifi_prepare(Wifi *w,uint64_t now){
    char res[80],field[96];Network *t=&w->target;
    w->next=now+350;
    if(!wifi_status(w))return 0;
    int id=w->temporary>=0?w->temporary:t->saved;
    /* A slow SELECT may already have succeeded. Confirm that before retrying. */
    if(w->select_attempts&&id>=0&&(w->associating_id==id||
       (w->current_id==id&&!strcmp(w->current,t->name))))goto selected;
    if(w->select_attempts&&w->scanning_status)return 0;
    if(w->select_attempts>=3)return wifi_join_failed(w,"无法切换，请检查网络状态");
    if(w->temporary<0){
        if(!wifi_known(w,NULL,!w->snapshot))return 0;
        if(!w->snapshot){w->snapshot=1;w->previous=w->current_id;}
        id=t->saved;
        if(w->was_saved&&id<0)return 0;
        if(id<0||*w->password){
            if(t->secure&&!wifi_derive(w)){wifi_note(w,"请输入 8–63 位密码或 64 位十六进制密钥");w->joining=w->preparing=0;return 1;}
            wifi_zero(w->password,sizeof(w->password));
            if(!wifi_cmd("ADD_NETWORK",res,sizeof(res))||!isdigit((unsigned char)*res))goto failed;
            id=w->temporary=atoi(res);
            strcpy(field,"ssid ");wifi_hex(field+5,t->name,strlen(t->name));
            if(!wifi_do("SET_NETWORK",id,field)||!wifi_do("SET_NETWORK",id,"scan_ssid 1")||
               !wifi_do("SET_NETWORK",id,t->secure?"key_mgmt WPA-PSK":"key_mgmt NONE"))goto failed;
            if(t->secure){
                snprintf(field,sizeof(field),"psk %s",w->digest);int ok=wifi_do("SET_NETWORK",id,field);
                wifi_zero(field,sizeof(field));if(!ok)goto failed;
            }
        }
    }
    w->select_attempts++;
    if(!wifi_do("SELECT_NETWORK",id,NULL)){
        w->next=now+850;return 0;
    }
selected:
    w->preparing=0;w->next=now+450;w->deadline=now+26000;return 0;
failed:
    return wifi_join_failed(w,"未能添加网络，请检查无线服务");
}
static int wifi_tick(Wifi *w,uint64_t now){
    if(now<w->next)return 0;
    if(w->scan)return wifi_scan_step(w,now);
    w->next=now+(w->joining?550:4500);
    if(w->joining&&now>=w->deadline)return wifi_join_failed(w,w->preparing?"无线服务繁忙，请重新连接":"连接超时，请检查密码与信号");
    if(w->preparing)return wifi_prepare(w,now);
    char last[33],ip[24];int rssi=w->rssi;
    strcpy(last,w->current);strcpy(ip,w->address);
    if(!wifi_status(w))return 0;
    if(!w->joining)return strcmp(last,w->current)||strcmp(ip,w->address)||rssi!=w->rssi;
    if(w->current_id!=(w->temporary>=0?w->temporary:w->target.saved)||strcmp(w->current,w->target.name))return 0;
    if(!w->associated){w->associated=wifi_lease(1)?1:2;wifi_note(w,"正在获取 IP 地址…");return 1;}
    if(w->associated==1){wifi_lease(0);w->associated=2;return 0;}
    if(!*w->address)return 0;
    int saved=wifi_prefer(w);
    wifi_fallbacks(w,w->current_id);
    wifi_note(w,saved?"已连接":"已连接，未能更新首选网络");wifi_clear(w);w->joining=0;w->temporary=-1;
    wifi_known(w,NULL,0);return 2;
}
