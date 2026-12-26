/* On-demand P1/A1 live view and current cloud task covers. One worker,
 * one selected device, one latest image. No pixel data goes through Lua. */
#if defined(DESK_WITH_CURL) && !defined(_WIN32)
#include "printer_decode.inc"
typedef struct {
    char id[72],sn[65],url[2048],pin[65],access[33],lan[256],file[257];
    unsigned plate;
    unsigned epoch;
    int cover;
    double task,subtask;
} MediaRequest;
typedef struct PrinterMedia {
    pthread_t worker;
    MediaRequest request,material;
    PrinterImage image;
    unsigned frame;
    char message[128];
} PrinterMedia;
static void media_reset(PrinterMedia *m){
    unsigned next=m->request.epoch+1;
    cloud_wipe(&m->request,sizeof(m->request));m->request.epoch=next;
    free(m->image.data);memset(&m->image,0,sizeof(m->image));m->message[0]=0;
}
static const cJSON *media_row(Printers *p,const char *id){
    const cJSON *sources[]={dj_get(p->published,"printers"),farm_cloud_rows(p)};
    for(int j=0;j<2;j++)for(const cJSON *r=sources[j]?sources[j]->child:NULL;r;r=r->next)
        if(!strcmp(dj_str(dj_get(r,"profile"),"id",""),id))return r;
    return NULL;
}
/* UI thread, under publisher lock. Switching devices invalidates in-flight work. */
static void printer_media_select(Printers *p,const cJSON *state,int play){
    PrinterMedia *m=p->media;if(!m)return;
    const char *id=dj_str(state,"selected","");
    int cover=dj_bool(state,"cover",0);
    int continuing=!m->request.cover&&*id&&!strcmp(m->request.id,id);
    const cJSON *r=*id&&(cover||play||continuing)&&!strcmp(dj_str(state,"section",""),"camera")?media_row(p,id):NULL;
    const cJSON *pr=dj_get(r,"profile"),*s=dj_get(r,"status");
    if(!r||!farm_live(s)){if(*m->request.id)media_reset(m);return;}
    const char *sn=dj_str(pr,"serial","");
    const cJSON *task=cover?cloud_task(p,sn,s):NULL;
    const char *url=dj_str(task,"url","");
    double job=dj_num(s,"taskId",0),sub=dj_num(s,"subtaskId",0);
    MediaRequest *q=&m->request;
    unsigned index=(unsigned)dj_num(s,"plateIndex",1);
    const char *title=dj_str(s,"jobName","");
    if(!clean(title,240)||strpbrk(title,"/\\")||!strcmp(title,".")||!strcmp(title,".."))title="";
    const char *msg=NULL;
    if(strcmp(dj_str(pr,"kind",""),"bambu"))msg="当前机型暂不支持图像预览";
    else if(cover&&!*url&&!*title)msg=p->cloud&&dj_bool(p->cloud->public_view,"loggedIn",0)?"当前任务没有匹配的缩略图":"登录拓竹云后查看任务缩略图";
    if(!strcmp(q->id,id)&&!strcmp(q->sn,sn)&&cover==q->cover&&(!cover||(job==q->task&&sub==q->subtask&&index==q->plate&&!strcmp(title,q->file)&&!strcmp(q->url,url)))){
        if(msg&&strcmp(m->message,msg)){snprintf(m->message,sizeof(m->message),"%s",msg);p->changed=1;}
        return;
    }
    media_reset(m);p->changed=1;q->cover=cover;q->task=job;q->subtask=sub;
    snprintf(q->id,sizeof(q->id),"%s",id);snprintf(q->sn,sizeof(q->sn),"%s",sn);
    if(cover){snprintf(q->url,sizeof(q->url),"%s",url);strcpy(q->file,title);q->plate=index;}
    snprintf(m->message,sizeof(m->message),"%s",msg?msg:cover?"正在加载模型…":"正在连接摄像头…");
}
/* Only the LAN worker reads the saved pairing. Camera TLS must present the
 * same pinned certificate as the paired printer before any data is sent. */
static void media_lan_route(Printers *p){
    PrinterMedia *m=p->media;if(!m)return;
    LOCK(p);MediaRequest *q=&m->request;
    if(!*q->id){
        /* One low priority query per new print, with one delayed retry. A tap
         * selecting the camera changes the epoch and cancels the read. */
        if(*m->material.lan&&m->material.epoch==q->epoch){UNLOCK(p);return;}
        cloud_wipe(&m->material,sizeof(m->material));
        for(unsigned i=0;i<FARM_MAX;i++){
            FarmMachine *u=p->farm.units+i;
            if(!u->active||u->grams>0||u->material_attempts>=2||strncmp(u->key,"b-",2)||
               !*u->title||u->material_after>desk_millis())continue;
            u->material_attempts++;u->material_after=desk_millis()+90000;
            m->material.epoch=q->epoch;m->material.task=u->task;m->material.subtask=u->subtask;
            m->material.plate=u->plate;m->material.cover=1;
            strcpy(m->material.file,u->title);snprintf(m->material.sn,sizeof(m->material.sn),"%.64s",u->key+2);
            q=&m->material;break;
        }
    }
    if((q->cover&&(!*q->file||*q->url))||!*q->sn){UNLOCK(p);return;}
    char url[256]={0};const char *pin="",*access="";
    for(unsigned i=0;i<p->count;i++){
        const cJSON *pair=p->printers[i].pair,*profile=dj_get(pair,"profile");
        if(strcmp(dj_str(profile,"kind",""),"bambu")||!dj_bool(profile,"enabled",1)||
           strcasecmp(dj_str(profile,"serial",""),q->sn)||!endpoint(profile,url,sizeof(url)))continue;
        char *colon=strrchr(url,':');if(!colon){*url=0;continue;}strcpy(colon,":6000");
        pin=dj_str(pair,"certificateSha256","");access=dj_str(pair,"secret","");
        if(strlen(pin)!=64||!*access||strlen(access)>32){*url=0;pin=access="";}
        break;
    }
    if(q==&m->material){
        strcpy(q->lan,url);strcpy(q->pin,pin);strcpy(q->access,access);
        UNLOCK(p);return;
    }
    if(strcmp(url,q->lan)||strcmp(pin,q->pin)||strcmp(access,q->access)){
        q->epoch++;free(m->image.data);m->image.data=NULL;
        strcpy(q->lan,url);strcpy(q->pin,pin);cloud_wipe(q->access,sizeof(q->access));strcpy(q->access,access);
        p->changed=1;
    }
    if(!*url&&strcmp(m->message,"请先在局域网配对这台打印机")){
        strcpy(m->message,"请先在局域网配对这台打印机");p->changed=1;
    }
    UNLOCK(p);
}
static int media_current(Printers *p,unsigned epoch){
    LOCK(p);int ok=!p->stop&&p->media->request.epoch==epoch;UNLOCK(p);return ok;
}
static int media_publish(Printers *p,unsigned epoch,PrinterImage *image,const char *message){
    LOCK(p);PrinterMedia *m=p->media;int ok=!p->stop&&m->request.epoch==epoch;
    if(ok){
        free(m->image.data);m->image=*image;image->data=NULL;
        m->frame=m->frame%999999+1;
        snprintf(m->message,sizeof(m->message),"%s",message);p->changed=1;
    }
    UNLOCK(p);free(image->data);image->data=NULL;return ok;
}
static int media_bytes(Printers *p,CURL *h,unsigned epoch,unsigned char *ptr,size_t left){
    uint64_t until=desk_millis()+8000;
    while(left&&desk_millis()<until&&media_current(p,epoch)){
        size_t n=0;CURLcode rc=curl_easy_recv(h,ptr,left,&n);
        if(rc==CURLE_AGAIN){desk_sleep(25);continue;}
        if(rc!=CURLE_OK||!n)return 0;
        ptr+=n;left-=n;
    }
    return !left;
}
static const char *camera_frames(Printers *p,MediaRequest *q){
    CURL *h=transport(p,q->lan);if(!h)return "摄像头暂不可用";
    const char *message="相机未连接，正在重试";char hash[65];
    curl_easy_setopt(h,CURLOPT_CONNECT_ONLY,1L);curl_easy_setopt(h,CURLOPT_CERTINFO,1L);
    curl_easy_setopt(h,CURLOPT_SSL_VERIFYPEER,0L);curl_easy_setopt(h,CURLOPT_SSL_VERIFYHOST,0L);
    if(curl_easy_perform(h)!=CURLE_OK)goto done;
    if(!printer_cert(h,hash)||strcmp(hash,q->pin)){
        message="摄像头证书与已配对设备不符";goto done;
    }
    if(!media_current(p,q->epoch))goto done;
    unsigned char login[80]={0x40,0,0,0,0,0x30};
    memcpy(login+16,"bblp",4);memcpy(login+48,q->access,strlen(q->access));
    Mqtt io={h,p,desk_millis()+2000};int sent=wire(&io,login,sizeof(login),1);
    cloud_wipe(login,sizeof(login));if(!sent)goto done;
    message="未收到相机画面，正在重试";
    for(;;){
        unsigned char header[16];if(!media_bytes(p,h,q->epoch,header,16))break;
        uint32_t n=header[0]|(header[1]<<8)|(header[2]<<16)|((uint32_t)header[3]<<24);
        if(n<32||n>512u*1024u){message="此相机不支持 P1 图像流";break;}
        unsigned char *buf=malloc(n);if(!buf)break;
        int full=media_bytes(p,h,q->epoch,buf,n);PrinterImage image={0};
        int valid=full&&printer_decode(&image,buf,n);free(buf);
        if(!valid){if(full)message="无法解码当前相机画面";break;}
        if(!media_publish(p,q->epoch,&image,""))break;
        message="相机连接中断，正在重连";
    }
done:
    curl_easy_cleanup(h);return message;
}
static int media_cover(Printers *p,MediaRequest *q,PrinterImage *image){
    if(!cover_host(q->url))return 0;
    CURL *h=transport(p,q->url);if(!h)return 0;
    const char *ca=getenv("T113_DESK_CA_BUNDLE");if(ca&&*ca)curl_easy_setopt(h,CURLOPT_CAINFO,ca);
    Reply reply={NULL,0,p};long status=0;
    curl_easy_setopt(h,CURLOPT_WRITEFUNCTION,receive);curl_easy_setopt(h,CURLOPT_WRITEDATA,&reply);
    CURLcode rc=curl_easy_perform(h);curl_easy_getinfo(h,CURLINFO_RESPONSE_CODE,&status);curl_easy_cleanup(h);
    int ok=rc==CURLE_OK&&status==200&&media_current(p,q->epoch)&&printer_decode(image,(unsigned char*)reply.data,reply.len);
    free(reply.data);return ok;
}
#include "printer_plate.inc"
static void *media_worker(void *arg){
    Printers *p=arg;unsigned prev=0;uint64_t retry=0;
    while(!stopping(p)){
        MediaRequest q={0};int background=0;LOCK(p);
        if(p->video){UNLOCK(p);desk_sleep(120);continue;}
        const MediaRequest *src=&p->media->request;
        if((*src->url||*src->lan)&&(src->epoch!=prev||desk_millis()>=retry))q=*src;
        else if(!*src->id&&p->media->material.epoch==src->epoch&&*p->media->material.lan){
            q=p->media->material;background=1;
            cloud_wipe(&p->media->material,sizeof(p->media->material));
        }
        UNLOCK(p);
        if(!*q.url&&!*q.lan){desk_sleep(90);continue;}
        prev=q.epoch;PrinterImage image={0};int valid=0;const char *reason;
        if(q.cover&&!*q.url){
            double grams=-1;reason=plate_fetch(p,&q,&image,&grams);valid=image.data!=NULL;
            if(grams>0){LOCK(p);if(q.epoch==p->media->request.epoch){
                for(unsigned i=0;i<FARM_MAX;i++){FarmMachine *u=p->farm.units+i;
                    if(u->active&&u->grams<=0&&*u->key&&!strcasecmp(u->key+2,q.sn)&&u->task==q.task&&
                       u->subtask==q.subtask&&u->plate==q.plate&&!strcmp(u->title,q.file))u->grams=grams;
                }
            }UNLOCK(p);}
        }else if(q.cover){valid=media_cover(p,&q,&image);reason=valid?"":"缩略图暂不可用";}
        else reason=camera_frames(p,&q);
        if(background){free(image.data);cloud_wipe(&q,sizeof(q));continue;}
        media_publish(p,q.epoch,&image,reason);
        retry=(valid||q.cover)?UINT64_MAX:desk_millis()+7000;
        cloud_wipe(&q,sizeof(q));
    }
    return NULL;
}
static void media_start(Printers *p){
    p->media=calloc(1,sizeof(PrinterMedia));
    if(p->media&&pthread_create(&p->media->worker,NULL,media_worker,p)){free(p->media);p->media=NULL;}
}
static void media_close(Printers *p){
    if(!p->media)return;
    pthread_join(p->media->worker,NULL);media_reset(p->media);cloud_wipe(&p->media->material,sizeof(p->media->material));free(p->media);p->media=NULL;
}
static void media_snapshot(Printers *p,cJSON *snapshot){
    PrinterMedia *m=p->media;
    if(!m||!*m->request.id)return;
    cJSON *o=cJSON_AddObjectToObject(snapshot,"media");
    text(o,"id",m->request.id);text(o,"kind",m->request.cover?"cover":"camera");
    text(o,"message",m->message);cJSON_AddBoolToObject(o,"ready",m->image.data!=NULL);
    cJSON_AddNumberToObject(o,"frame",m->frame);
}
uint16_t *desk_printer_pixels(Desk *d,unsigned frame,unsigned *width,unsigned *height){
    Printers *p=d->printers;uint16_t *copy=NULL;
    if(!p||!p->media)return NULL;
    LOCK(p);PrinterMedia *m=p->media;
    if(m->frame==frame&&m->image.data){
        *width=m->image.width;*height=m->image.height;
        size_t n=*width**height*2;copy=malloc(n);if(copy)memcpy(copy,m->image.data,n);
    }
    UNLOCK(p);return copy;
}
#else
static void printer_media_select(Printers *p,const cJSON *s,int play){(void)p;(void)s;(void)play;}
static void media_lan_route(Printers *p){(void)p;}
static void media_start(Printers *p){(void)p;}
static void media_close(Printers *p){(void)p;}
static void media_snapshot(Printers *p,cJSON *s){(void)p;(void)s;}
uint16_t *desk_printer_pixels(Desk *d,unsigned frame,unsigned *w,unsigned *h){(void)d;(void)frame;(void)w;(void)h;return NULL;}
#endif
