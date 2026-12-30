#include "desk.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#ifdef __linux__
#include "lcd_watch.h"
#include "wifi_name.h"
#include <arpa/inet.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/statvfs.h>
#include <dirent.h>
#include <errno.h>
#endif
#endif
#ifdef DESK_WITH_CURL
#include <curl/curl.h>
#endif
#ifdef DESK_WITH_ALSA
#include <alsa/asoundlib.h>
#endif
typedef struct Providers {
    uint64_t next_system,next_audio,last_total,last_idle;
    double cpu_values[60];uint64_t cpu_times[60];unsigned cpu_count;
    double memory_values[60],temperature_values[60];
    uint64_t memory_times[60],temperature_times[60];
    unsigned memory_count,temperature_count;
#ifdef __linux__
    int wifi_socket,wifi_query;uint64_t wifi_next,wifi_sent;
    LcdWatch lcd;int lcd_recovered,lcd_verifying;
#endif
#ifdef DESK_WITH_CURL
    CURLM *multi;CURL *easy;char *response;size_t response_size;char symbol[24];
#endif
#ifdef DESK_WITH_ALSA
    snd_pcm_t *pcm;unsigned audio_revision,audio_channels;uint64_t audio_retry,audio_last;
#endif
} Providers;
enum { STOCK_REQUEST_INTERVAL=3600, STOCK_QUOTA_BACKOFF=24*3600 };

int desk_https_available(void){
#ifdef DESK_WITH_CURL
    const curl_version_info_data *info=curl_version_info(CURLVERSION_NOW);
    const char *const *protocol;
    if(!info||!(info->features&CURL_VERSION_SSL)||!info->ssl_version||!*info->ssl_version||!info->protocols)return 0;
    for(protocol=info->protocols;*protocol;protocol++)if(!strcmp(*protocol,"https"))return 1;
#endif
    return 0;
}

static int save_stock_budget(Desk *d,time_t next,unsigned index,char *error){
    char path[DESK_PATH];cJSON *budget=cJSON_CreateObject();int ok;
    cJSON_AddNumberToObject(budget,"schemaVersion",1);
    cJSON_AddNumberToObject(budget,"nextAllowedAtEpoch",(double)next);
    cJSON_AddNumberToObject(budget,"nextSymbolIndex",index);
    snprintf(path,sizeof(path),"%s/provider-budget.json",d->state_dir);
    ok=desk_write_json(path,budget,error);cJSON_Delete(budget);return ok;
}

void desk_stock_budget_load(Desk *d){
    char path[DESK_PATH],*text;cJSON *budget;double next,index;
    snprintf(path,sizeof(path),"%s/provider-budget.json",d->state_dir);
    text=desk_read(path,1024);budget=text?dj_parse(text):NULL;free(text);
    next=dj_num(budget,"nextAllowedAtEpoch",0);index=dj_num(budget,"nextSymbolIndex",0);
    if(dj_num(budget,"schemaVersion",0)==1&&next>=0&&floor(next)==next&&
       next<=(sizeof(time_t)<=4?2147483647.0:4102444800.0)&&
       index>=0&&floor(index)==index&&index<=4294967295.0){
        d->stock_next_allowed=(time_t)next;d->stock_next_index=(unsigned)index;
    }
    cJSON_Delete(budget);
}

int desk_stock_claim(Desk *d,time_t now,char *error){
    time_t next;unsigned index;
    if(now<=0||now<d->stock_next_allowed){snprintf(error,DESK_ERR,"Stock provider hourly budget is not yet available");return 0;}
    next=now+STOCK_REQUEST_INTERVAL;index=d->stock_next_index+1u;
    /* Commit the reservation before curl can send any request. A failed write
     * fails closed, so an ordinary restart cannot spend the same slot twice. */
    if(!save_stock_budget(d,next,index,error))return 0;
    d->stock_next_allowed=next;d->stock_next_index=index;return 1;
}

int desk_stock_defer(Desk *d,time_t until,char *error){
    int ok;if(until<=d->stock_next_allowed)return 1;
    ok=save_stock_budget(d,until,d->stock_next_index,error);
    /* Retain the conservative delay in memory even if storage becomes full. */
    d->stock_next_allowed=until;return ok;
}

int desk_stock_is_rate_limit(const cJSON *response){
    const char *fields[]={"Information","Note"};size_t field,i;
    for(field=0;field<2;field++){
        const char *message=dj_str(response,fields[field],"");char lower[1024];
        for(i=0;i<sizeof(lower)-1&&message[i];i++)lower[i]=(char)tolower((unsigned char)message[i]);lower[i]=0;
        if(strstr(lower,"rate limit")||strstr(lower,"call frequency")||
           strstr(lower,"requests per day")||strstr(lower,"calls per day")||strstr(lower,"quota"))return 1;
    }
    return 0;
}

static void set_number(cJSON *v,const char *key,double n){dj_set(v,key,cJSON_CreateNumber(n));}
static void record_history(cJSON *system,const char *key,const char *field,
                           double *values,uint64_t *times,unsigned *count,double value,int valid){
    uint64_t now=desk_millis();unsigned expired=0;
    while(expired<*count&&now-times[expired]>=60000)expired++;
    if(expired){*count-=expired;memmove(times,times+expired,*count*sizeof(*times));memmove(values,values+expired,*count*sizeof(*values));}
    if(valid&&isfinite(value)){
        if(*count==60){memmove(times,times+1,59*sizeof(*times));memmove(values,values+1,59*sizeof(*values));(*count)--;}
        values[*count]=value;times[(*count)++]=now;
    }
    cJSON *history=cJSON_CreateArray();
    for(unsigned i=0;i<*count;i++){cJSON *point=cJSON_CreateObject();cJSON_AddNumberToObject(point,"ageSeconds",(now-times[i])/1000.);cJSON_AddNumberToObject(point,field,values[i]);cJSON_AddItemToArray(history,point);}
    dj_set(system,key,history);
}
static void record_cpu(cJSON *system,Providers *p,double cpu){
    uint64_t now=desk_millis();unsigned expired=0;
    while(expired<p->cpu_count&&now-p->cpu_times[expired]>=60000)expired++;
    if(expired){p->cpu_count-=expired;memmove(p->cpu_times,p->cpu_times+expired,p->cpu_count*sizeof(*p->cpu_times));memmove(p->cpu_values,p->cpu_values+expired,p->cpu_count*sizeof(*p->cpu_values));}
    if(p->cpu_count==60){memmove(p->cpu_times,p->cpu_times+1,59*sizeof(*p->cpu_times));memmove(p->cpu_values,p->cpu_values+1,59*sizeof(*p->cpu_values));p->cpu_count--;}
    cpu=fmax(0,fmin(100,cpu));p->cpu_values[p->cpu_count]=cpu;p->cpu_times[p->cpu_count++]=now;
    set_number(system,"cpuPercent",cpu);cJSON *history=cJSON_CreateArray();
    for(unsigned i=0;i<p->cpu_count;i++){cJSON *point=cJSON_CreateObject();cJSON_AddNumberToObject(point,"ageSeconds",(now-p->cpu_times[i])/1000.);cJSON_AddNumberToObject(point,"percent",p->cpu_values[i]);cJSON_AddItemToArray(history,point);}
    dj_set(system,"cpuHistory",history);
}
#ifdef __linux__
/* sysfs attributes often report st_size=0 or 4096; read bytes rather than seek. */
static char *read_attribute(const char *path,size_t limit){
    FILE *f=fopen(path,"r");if(!f)return NULL;
    char *value=malloc(limit+1);if(!value){fclose(f);return NULL;}
    size_t n=fread(value,1,limit,f);int failed=ferror(f);fclose(f);
    if(failed||!n){free(value);return NULL;}value[n]=0;return value;
}
/* Asynchronous local supplicant queries: never fork iw or wait on the UI thread. */
static void wifi_poll(Desk *d,Providers *p,uint64_t now){
    static const char *paths[]={"/var/sockets/wlan0","/var/run/wpa_supplicant/wlan0","/run/wpa_supplicant/wlan0"};
    cJSON *sys=dj_get(d->data,"system");
    if(p->wifi_socket){
        char reply[2048];int n=(int)recv(p->wifi_socket-1,reply,sizeof(reply)-1,0);
        if(n>0){
            reply[n]=0;
            if(p->wifi_query==0){
                int rssi=0,freq=0;char *field=strstr(reply,"RSSI=");
                if(field)sscanf(field,"RSSI=%d",&rssi);field=strstr(reply,"FREQUENCY=");
                if(field)sscanf(field,"FREQUENCY=%d",&freq);
                dj_set(sys,"wifiRssiDbm",rssi<0&&rssi>=-127?cJSON_CreateNumber(rssi):cJSON_CreateNull());
                dj_set(sys,"wifiFrequencyMhz",freq>=2400&&freq<=7125?cJSON_CreateNumber(freq):cJSON_CreateNull());
            }else{
                char ssid[33]={0},ip[16]={0},*save=NULL;int linked=0;
                for(char *s=strtok_r(reply,"\r\n",&save);s;s=strtok_r(NULL,"\r\n",&save)){
                    if(!strcmp(s,"wpa_state=COMPLETED"))linked=1;
                    else if(!strncmp(s,"ssid=",5)&&!wifi_name(ssid,s+5))ssid[0]=0;
                    else if(!strncmp(s,"ip_address=",11)&&strlen(s+11)<sizeof ip)strcpy(ip,s+11);
                }
                if(!linked)ssid[0]=0;
                desk_lan_observe(&d->lan,ssid,ip);
                dj_set(sys,"networkName",*ssid?cJSON_CreateString(ssid):cJSON_CreateNull());
            }
            p->wifi_sent=0;p->wifi_query=!p->wifi_query;
        }
        if((p->wifi_sent&&now-p->wifi_sent>1200)||(n<0&&errno!=EAGAIN&&errno!=EWOULDBLOCK)){
            close(p->wifi_socket-1);p->wifi_socket=0;p->wifi_sent=0;
            dj_set(sys,"wifiRssiDbm",cJSON_CreateNull());dj_set(sys,"wifiFrequencyMhz",cJSON_CreateNull());
            desk_lan_reset(&d->lan);
            dj_set(sys,"networkName",cJSON_CreateNull());
        }
    }
    if(now<p->wifi_next||p->wifi_sent)return;
    p->wifi_next=now+(p->wifi_query?3000:(!*d->lan.address?600:3000));
    if(!p->wifi_socket)for(size_t i=0;i<sizeof(paths)/sizeof(paths[0]);i++){
        struct sockaddr_un addr;int fd=socket(AF_UNIX,SOCK_DGRAM|SOCK_CLOEXEC|SOCK_NONBLOCK,0);
        if(fd<0)break;
        memset(&addr,0,sizeof(addr));addr.sun_family=AF_UNIX;
        if(bind(fd,(struct sockaddr*)&addr,sizeof(addr.sun_family))<0){close(fd);continue;}
        snprintf(addr.sun_path,sizeof(addr.sun_path),"%s",paths[i]);
        if(connect(fd,(struct sockaddr*)&addr,sizeof(addr))<0){close(fd);continue;}
        p->wifi_socket=fd+1;break;
    }
    const char *query=p->wifi_query?"STATUS":"SIGNAL_POLL";size_t length=strlen(query);
    if(p->wifi_socket&&send(p->wifi_socket-1,query,length,MSG_NOSIGNAL)==(int)length)p->wifi_sent=now;
}
#include "lcd_recovery.inc"
static void sample_lcd(Desk *d,Providers *p,cJSON *sys,const char *lcd){
    LcdSample s={0};unsigned total=0,bad=0;
    int valid=lcd_read_sample(lcd,&s);
    uint64_t now=desk_millis();
    int eligible=panel_can_recover(d);
    LcdAction attempt=lcd_watch_tick(&p->lcd,s,now,valid,eligible,eligible&&panel_idle(d,now),&total,&bad);
    if(p->lcd.bad==2&&!dj_bool(sys,"lcdOutputFault",0))
        fprintf(stderr,"LCD output errors at %llu ms: %u of %u IRQs\n",(unsigned long long)now,bad,total);
    if(p->lcd_verifying){
        /* The first sample after a modeset is a fresh counter baseline. */
        if(!eligible||!valid||bad){
            fprintf(stderr,"LCD recovery check %s: eligible=%d valid=%d errors=%u/%u\n",
                !eligible||!valid?"interrupted":"failed",eligible,valid,bad,total);
            p->lcd_verifying=0;
        }else if(total>=30&&total<=120&&!--p->lcd_verifying){
            p->lcd_recovered=1;
            fprintf(stderr,"LCD recovery verified on five clean desktop samples\n");
        }
    }
    if(attempt){
        fprintf(stderr,"LCD %s fault at %llu ms: err=%u irq=%llu affected=%u\n",
            attempt==LCD_INTERMITTENT?"intermittent":"sustained",(unsigned long long)now,s.err,s.irq,p->lcd.affected);
        p->lcd_recovered=0;
        p->lcd_verifying=panel_restore(d,attempt)?5:0;
    }
    dj_set(sys,"lcdIrqDelta",total?cJSON_CreateNumber(total):cJSON_CreateNull());
    dj_set(sys,"lcdErrorDelta",total?cJSON_CreateNumber(bad):cJSON_CreateNull());
    dj_set(sys,"lcdAffectedSamples",cJSON_CreateNumber(p->lcd.affected));
    dj_set(sys,"lcdIntermittent",cJSON_CreateBool(p->lcd.intermittent));
    dj_set(sys,"lcdOutputFault",cJSON_CreateBool(p->lcd.bad>=2||p->lcd.intermittent));
    dj_set(sys,"lcdRecoveryAttempts",cJSON_CreateNumber(p->lcd.attempts));
    dj_set(sys,"lcdLastRecoveryOk",p->lcd.attempts&&!p->lcd_verifying?cJSON_CreateBool(p->lcd_recovered):cJSON_CreateNull());
}
static void update_device_details(Desk *d,Providers *p,cJSON *sys){
    char *text=read_attribute("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq",128);double n=0;
    dj_set(sys,"cpuFrequencyMhz",text&&sscanf(text,"%lf",&n)==1&&n>0?cJSON_CreateNumber(n/1000):cJSON_CreateNull());free(text);
    text=read_attribute("/sys/class/disp/disp/attr/sys",8192);char *lcd=text?strstr(text,"lcd output"):NULL,*fps=lcd?strstr(lcd,"fps:"):NULL;
    sample_lcd(d,p,sys,lcd);
    n=0;dj_set(sys,"refreshHz",fps&&sscanf(fps,"fps:%lf",&n)==1&&n>0?cJSON_CreateNumber(n):cJSON_CreateNull());free(text);
    set_number(sys,"displayWidth",d->width);set_number(sys,"displayHeight",d->height);
    set_number(sys,"brightnessPercent",d->display.effective);
    struct statvfs fs;
    /* Report the same filesystem the card installer and firmware service write. */
    if(!statvfs(d->state_dir,&fs)&&fs.f_blocks){
        set_number(sys,"dataTotalMiB",(double)fs.f_blocks*fs.f_frsize/1048576.);
        set_number(sys,"dataUsedMiB",(double)(fs.f_blocks-fs.f_bavail)*fs.f_frsize/1048576.);
    }else{dj_set(sys,"dataTotalMiB",cJSON_CreateNull());dj_set(sys,"dataUsedMiB",cJSON_CreateNull());}
    DIR *dir=opendir("/sys/class/udc");struct dirent *entry;int usb=0,known=0;
    if(dir){while((entry=readdir(dir))){
        if(entry->d_name[0]=='.')continue;char path[512];snprintf(path,sizeof(path),"/sys/class/udc/%s/state",entry->d_name);
        text=read_attribute(path,128);if(text){known=1;if(!strncmp(text,"configured",10))usb=1;free(text);}
    }closedir(dir);}
    dj_set(sys,"usbConnected",known?cJSON_CreateBool(usb):cJSON_CreateNull());
    int managed=d->management_last_seen&&desk_millis()-d->management_last_seen<30000;
    dj_set(sys,"hostConnected",cJSON_CreateBool(managed));
    dj_set(sys,"hostTransport",managed&&d->management_transport?cJSON_CreateString(d->management_transport==1?"usb":"lan"):cJSON_CreateNull());
}
#endif
static void update_system(Desk *d,Providers *p){
    cJSON *system=dj_get(d->data,"system");
#ifdef __linux__
    struct ifreq wifi;
    int sock=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC,0);
    char address[INET_ADDRSTRLEN];
    memset(&wifi,0,sizeof(wifi));snprintf(wifi.ifr_name,sizeof(wifi.ifr_name),"wlan0");
    /* A station can retain its last DHCP address after radio link loss. */
    char *carrier=read_attribute("/sys/class/net/wlan0/carrier",8);
    int associated=!carrier||carrier[0]!='0';free(carrier);
    if(associated&&sock>=0&&ioctl(sock,SIOCGIFADDR,&wifi)==0&&inet_ntop(AF_INET,&((struct sockaddr_in *)&wifi.ifr_addr)->sin_addr,address,sizeof(address))){
        dj_set(system,"ipAddress",cJSON_CreateString(address));dj_set(system,"connectionType",cJSON_CreateString("wifi"));
    }else{
        desk_lan_reset(&d->lan);
        snprintf(wifi.ifr_name,sizeof(wifi.ifr_name),"eth0");
        if(sock>=0&&ioctl(sock,SIOCGIFADDR,&wifi)==0&&inet_ntop(AF_INET,&((struct sockaddr_in *)&wifi.ifr_addr)->sin_addr,address,sizeof(address))){dj_set(system,"ipAddress",cJSON_CreateString(address));dj_set(system,"connectionType",cJSON_CreateString("ethernet"));}
        else{dj_set(system,"ipAddress",cJSON_CreateNull());dj_set(system,"connectionType",cJSON_CreateString("unknown"));}
    }
    if(sock>=0)close(sock);
    dj_set(system,"desktopLanConnected",cJSON_CreateBool(desk_lan_recent(&d->lan,dj_str(system,"ipAddress",""),desk_millis())));
    update_device_details(d,p,system);
#endif
#ifdef _WIN32
    MEMORYSTATUSEX memory;FILETIME idle,kernel,user;ULARGE_INTEGER a,b,c;uint64_t total,idle_value;
    memset(&memory,0,sizeof(memory));memory.dwLength=sizeof(memory);if(GlobalMemoryStatusEx(&memory)){set_number(system,"memoryTotalMb",(double)memory.ullTotalPhys/1048576);set_number(system,"memoryUsedMb",(double)(memory.ullTotalPhys-memory.ullAvailPhys)/1048576);}
    set_number(system,"uptimeSeconds",(double)GetTickCount64()/1000);
    if(GetSystemTimes(&idle,&kernel,&user)){a.LowPart=idle.dwLowDateTime;a.HighPart=idle.dwHighDateTime;b.LowPart=kernel.dwLowDateTime;b.HighPart=kernel.dwHighDateTime;c.LowPart=user.dwLowDateTime;c.HighPart=user.dwHighDateTime;total=b.QuadPart+c.QuadPart;idle_value=a.QuadPart;if(p->last_total&&total>p->last_total)record_cpu(system,p,100.0*(1.0-(double)(idle_value-p->last_idle)/(double)(total-p->last_total)));p->last_total=total;p->last_idle=idle_value;}
#else
    FILE *file;char line[256];unsigned long long user,nice,sys,idle,iowait,irq,soft,steal,total,idle_value;double uptime,temperature;unsigned long mem_total=0,available=0;
    file=fopen("/proc/stat","r");if(file){if(fgets(line,sizeof(line),file)&&sscanf(line,"cpu %llu %llu %llu %llu %llu %llu %llu %llu",&user,&nice,&sys,&idle,&iowait,&irq,&soft,&steal)==8){total=user+nice+sys+idle+iowait+irq+soft+steal;idle_value=idle+iowait;if(p->last_total&&total>p->last_total)record_cpu(system,p,100.0*(1.0-(double)(idle_value-p->last_idle)/(double)(total-p->last_total)));p->last_total=total;p->last_idle=idle_value;}fclose(file);}
    file=fopen("/proc/meminfo","r");if(file){while(fgets(line,sizeof(line),file)){sscanf(line,"MemTotal: %lu",&mem_total);sscanf(line,"MemAvailable: %lu",&available);}fclose(file);if(mem_total){set_number(system,"memoryTotalMb",mem_total/1024.0);set_number(system,"memoryUsedMb",(mem_total-available)/1024.0);}}
    file=fopen("/proc/uptime","r");if(file){if(fscanf(file,"%lf",&uptime)==1)set_number(system,"uptimeSeconds",uptime);fclose(file);}
    dj_set(system,"temperatureC",cJSON_CreateNull());
    file=fopen("/sys/class/thermal/thermal_zone0/temp","r");if(file){if(fscanf(file,"%lf",&temperature)==1&&temperature>=-40000&&temperature<=150000)set_number(system,"temperatureC",temperature/1000.0);fclose(file);}
#endif
    double total_mb=dj_num(system,"memoryTotalMb",0),used_mb=dj_num(system,"memoryUsedMb",-1);
    record_history(system,"memoryHistory","percent",p->memory_values,p->memory_times,&p->memory_count,total_mb>0?100*used_mb/total_mb:0,total_mb>0&&used_mb>=0);
    record_history(system,"temperatureHistory","temperatureC",p->temperature_values,p->temperature_times,&p->temperature_count,dj_num(system,"temperatureC",0),cJSON_IsNumber(dj_get(system,"temperatureC")));
}
static void update_audio(Desk *d,Providers *p){
    cJSON *audio=dj_get(d->data,"audio");
#ifdef DESK_WITH_ALSA
    int16_t samples[1024],latest[1024];snd_pcm_sframes_t count=0,got;double rms=0,peak=0,levels[8];unsigned j,attempt;int rc;uint64_t now=desk_millis();char stamp[32];cJSON *bands;
    if(p->audio_revision!=d->audio_revision||!d->audio_enabled){
        if(p->pcm){snd_pcm_close(p->pcm);p->pcm=NULL;}p->audio_revision=d->audio_revision;p->audio_retry=0;
        if(!d->audio_enabled){dj_set(audio,"available",cJSON_CreateFalse());return;}
    }
    if(!p->pcm){
        if(now<p->audio_retry)return;p->audio_retry=now+5000;
        rc=snd_pcm_open(&p->pcm,d->audio_device,SND_PCM_STREAM_CAPTURE,SND_PCM_NONBLOCK);
        if(rc>=0){p->audio_channels=2;rc=snd_pcm_set_params(p->pcm,SND_PCM_FORMAT_S16_LE,SND_PCM_ACCESS_RW_INTERLEAVED,2,48000,1,100000);
            if(rc<0&&d->audio_channel==0){p->audio_channels=1;rc=snd_pcm_set_params(p->pcm,SND_PCM_FORMAT_S16_LE,SND_PCM_ACCESS_RW_INTERLEAVED,1,48000,1,100000);}}
        if(rc<0){if(p->pcm)snd_pcm_close(p->pcm);p->pcm=NULL;snprintf(d->audio_error,sizeof(d->audio_error),"ALSA capture: %.180s",snd_strerror(rc));dj_set(audio,"available",cJSON_CreateFalse());return;}
        d->audio_error[0]=0;p->audio_last=now;
    }
    /* Drain a bounded backlog to the most recent block. Never save or transmit PCM. */
    for(attempt=0;attempt<10;attempt++){
        got=snd_pcm_readi(p->pcm,samples,512);if(got==-EAGAIN||got==0)break;
        if(got<0){rc=snd_pcm_recover(p->pcm,(int)got,1);if(rc<0){snprintf(d->audio_error,sizeof(d->audio_error),"ALSA capture: %.180s",snd_strerror(rc));snd_pcm_close(p->pcm);p->pcm=NULL;p->audio_retry=now+5000;dj_set(audio,"available",cJSON_CreateFalse());return;}break;}
        count=got;memcpy(latest,samples,(size_t)count*p->audio_channels*sizeof(int16_t));
    }
    if(count<32){if(now-p->audio_last>2000){dj_set(audio,"available",cJSON_CreateFalse());snprintf(d->audio_error,sizeof(d->audio_error),"ALSA capture has not delivered frames for 2 seconds");}return;}
    p->audio_last=now;
    desk_audio_analyze(latest,(unsigned)count,p->audio_channels,(unsigned)d->audio_channel,d->audio_gain,&rms,&peak,levels);
    bands=cJSON_CreateArray();for(j=0;j<8;j++)cJSON_AddItemToArray(bands,cJSON_CreateNumber(levels[j]));
    d->audio_error[0]=0;dj_set(audio,"available",cJSON_CreateTrue());set_number(audio,"rms",rms);set_number(audio,"peak",peak);dj_set(audio,"bands",bands);desk_iso(time(NULL),stamp);dj_set(audio,"updatedAt",cJSON_CreateString(stamp));dj_set(audio,"source",cJSON_CreateString("ALSA board microphone"));
#else
    (void)p;(void)audio;
#endif
}
static cJSON *quote_for(Desk *d,const char *symbol){
    cJSON *stocks=dj_get(d->data,"stocks"),*q;for(q=stocks?stocks->child:NULL;q;q=q->next)if(!strcmp(dj_str(q,"symbol",""),symbol))return q;
    q=cJSON_CreateObject();cJSON_AddStringToObject(q,"symbol",symbol);cJSON_AddStringToObject(q,"name",symbol);cJSON_AddStringToObject(q,"currency","");cJSON_AddNullToObject(q,"price");cJSON_AddNullToObject(q,"changePercent");cJSON_AddItemToObject(q,"history",cJSON_CreateArray());cJSON_AddNullToObject(q,"updatedAt");cJSON_AddStringToObject(q,"freshness","unconfigured");cJSON_AddItemToArray(stocks,q);return q;
}
static int next_symbol(Desk *d,Providers *p,char out[24]){
    char copy[512],*part;unsigned i=0,count=1,target;const char *s;(void)p;if(!*d->stock_symbols)return 0;for(s=d->stock_symbols;*s;s++)if(*s==',')count++;target=d->stock_next_index%count;snprintf(copy,sizeof(copy),"%s",d->stock_symbols);part=strtok(copy,",");while(part){if(i++==target){snprintf(out,24,"%s",part);return 1;}part=strtok(NULL,",");}return 0;
}
#ifdef DESK_WITH_CURL
static size_t stock_write(char *data,size_t size,size_t count,void *arg){Providers *p=(Providers*)arg;size_t bytes=size*count;char *next;if(bytes>65536-p->response_size)return 0;next=(char*)realloc(p->response,p->response_size+bytes+1);if(!next)return 0;p->response=next;memcpy(next+p->response_size,data,bytes);p->response_size+=bytes;next[p->response_size]=0;return bytes;}
static void finish_stock(Desk *d,Providers *p,CURLcode code,long status){
    cJSON *q=quote_for(d,p->symbol),*root=NULL,*global,*history;double price,change;char *end,stamp[32];const char *raw;
    if(code==CURLE_OK&&status==200&&p->response)root=dj_parse(p->response);global=dj_get(root,"Global Quote");raw=dj_str(global,"05. price","");price=strtod(raw,&end);
    if(status==429||desk_stock_is_rate_limit(root)){char error[DESK_ERR];desk_stock_defer(d,time(NULL)+STOCK_QUOTA_BACKOFF,error);}
    if(*raw&&!*end&&isfinite(price)&&price>=0){
        set_number(q,"price",price);raw=dj_str(global,"10. change percent","");change=strtod(raw,&end);if(*raw&&isfinite(change)&&(!*end||!strcmp(end,"%")))set_number(q,"changePercent",change);else dj_set(q,"changePercent",cJSON_CreateNull());
        history=dj_get(q,"history");if(!dj_type(history,cJSON_Array)){dj_set(q,"history",cJSON_CreateArray());history=dj_get(q,"history");}cJSON_AddItemToArray(history,cJSON_CreateNumber(price));while(cJSON_GetArraySize(history)>120)cJSON_DeleteItemFromArray(history,0);desk_iso(time(NULL),stamp);dj_set(q,"updatedAt",cJSON_CreateString(stamp));dj_set(q,"freshness",cJSON_CreateString("current"));
    }else dj_set(q,"freshness",cJSON_CreateString(dj_type(dj_get(q,"price"),cJSON_Number)?"cached":"error"));
    cJSON_Delete(root);curl_multi_remove_handle(p->multi,p->easy);curl_easy_cleanup(p->easy);p->easy=NULL;free(p->response);p->response=NULL;p->response_size=0;
    {char error[DESK_ERR],path[DESK_PATH];snprintf(path,sizeof(path),"%s/provider-stocks.json",d->state_dir);desk_write_json(path,dj_get(d->data,"stocks"),error);desk_render(d,error);}
}
static void poll_stocks(Desk *d,Providers *p,uint64_t now){
    int running=0,remaining=0;CURLMsg *message;long status=0;char url[1024],error[DESK_ERR];char *key;const char *ca_bundle=getenv("T113_DESK_CA_BUNDLE");time_t wall=time(NULL);
    if(p->easy){curl_multi_perform(p->multi,&running);while((message=curl_multi_info_read(p->multi,&remaining)))if(message->msg==CURLMSG_DONE){curl_easy_getinfo(p->easy,CURLINFO_RESPONSE_CODE,&status);finish_stock(d,p,message->data.result,status);break;}}
    if(now<d->next_provider||p->easy)return;d->next_provider=now+1000;
    if(!next_symbol(d,p,p->symbol))return;
    if(!*d->stock_key){dj_set(quote_for(d,p->symbol),"freshness",cJSON_CreateString("unconfigured"));d->next_provider=now+(uint64_t)STOCK_REQUEST_INTERVAL*1000;return;}
    if(!desk_https_available()){
        cJSON *quote=quote_for(d,p->symbol);
        dj_set(quote,"freshness",cJSON_CreateString(dj_type(dj_get(quote,"price"),cJSON_Number)?"cached":"error"));
        d->next_provider=now+(uint64_t)STOCK_REQUEST_INTERVAL*1000;
        fprintf(stderr,"Stock provider unavailable: linked libcurl has no SSL/HTTPS support\n");return;
    }
    if(wall<d->stock_next_allowed)return;
    if(!p->multi){curl_global_init(CURL_GLOBAL_DEFAULT);p->multi=curl_multi_init();}if(!p->multi)return;
    p->easy=curl_easy_init();if(!p->easy)return;key=curl_easy_escape(p->easy,d->stock_key,0);snprintf(url,sizeof(url),"https://www.alphavantage.co/query?function=GLOBAL_QUOTE&symbol=%s&apikey=%s",p->symbol,key?key:"");curl_free(key);
    curl_easy_setopt(p->easy,CURLOPT_URL,url);curl_easy_setopt(p->easy,CURLOPT_WRITEFUNCTION,stock_write);curl_easy_setopt(p->easy,CURLOPT_WRITEDATA,p);curl_easy_setopt(p->easy,CURLOPT_TIMEOUT,12L);curl_easy_setopt(p->easy,CURLOPT_CONNECTTIMEOUT,5L);curl_easy_setopt(p->easy,CURLOPT_NOSIGNAL,1L);curl_easy_setopt(p->easy,CURLOPT_FOLLOWLOCATION,0L);curl_easy_setopt(p->easy,CURLOPT_SSL_VERIFYPEER,1L);curl_easy_setopt(p->easy,CURLOPT_SSL_VERIFYHOST,2L);
    if(ca_bundle&&*ca_bundle)curl_easy_setopt(p->easy,CURLOPT_CAINFO,ca_bundle);
    if(!desk_stock_claim(d,wall,error)){curl_easy_cleanup(p->easy);p->easy=NULL;return;}
    curl_multi_add_handle(p->multi,p->easy);curl_multi_perform(p->multi,&running);
}
#endif
void desk_providers_tick(Desk *d){
    Providers *p=(Providers*)d->providers;uint64_t now=desk_millis();if(!p){p=(Providers*)calloc(1,sizeof(*p));if(!p)return;d->providers=p;}
    if(now>=p->next_audio){update_audio(d,p);p->next_audio=now+50;}
    if(desk_renderer_animating(d))return;
#ifdef __linux__
    wifi_poll(d,p,now);
#endif
    if(now>=p->next_system){update_system(d,p);p->next_system=now+1000;}
#ifdef DESK_WITH_CURL
    poll_stocks(d,p,now);
#else
    if(now>=d->next_provider){char symbol[24];d->next_provider=now+(uint64_t)STOCK_REQUEST_INTERVAL*1000;if(next_symbol(d,p,symbol))dj_set(quote_for(d,symbol),"freshness",cJSON_CreateString(*d->stock_key?"error":"unconfigured"));}
#endif
}
/* Stop the optional inputs without losing CPU and temperature histories.
 * The next provider tick after leaving TV reopens only enabled sources. */
void desk_providers_pause(Desk *d){
    Providers *p=d->providers;if(!p)return;
#ifdef __linux__
    if(p->wifi_socket){close(p->wifi_socket-1);p->wifi_socket=0;}
    p->wifi_query=p->wifi_sent=p->wifi_next=0;
#endif
#ifdef DESK_WITH_ALSA
    if(p->pcm){snd_pcm_close(p->pcm);p->pcm=NULL;}
    p->audio_retry=p->audio_last=0;
#endif
#ifdef DESK_WITH_CURL
    if(p->easy){curl_multi_remove_handle(p->multi,p->easy);curl_easy_cleanup(p->easy);p->easy=NULL;}
    free(p->response);p->response=NULL;p->response_size=0;
#endif
}
void desk_providers_close(Desk *d){
    Providers *p=d->providers;if(!p)return;
    desk_providers_pause(d);
#ifdef DESK_WITH_CURL
    if(p->multi){curl_multi_cleanup(p->multi);curl_global_cleanup();}
#endif
    free(p);d->providers=NULL;
}
