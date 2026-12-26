/* Shared with printers.c for its bounded MQTT codec and status normalizer.
 * This client owns its TLS session separately from every LAN printer. Only
 * display fields are copied out; no login data goes through Lua or HTTP. */
#if defined(DESK_WITH_CURL) && !defined(_WIN32)
#include <strings.h>
#define BC_MAX 16
#define BC_TOKEN 4096
#define BC_SMS "/v1/user-service/user/sendsmscode"
#define BC_MAIL "/v1/user-service/user/sendemail/code"
#define BC_LOGIN "/v1/user-service/user/login"
#define BC_BIND "/v1/iot-service/api/user/bind"
#define BC_SELF "/v1/design-user-service/my/preference"
typedef struct {
    int global, remember;
    char op[16], id[72], account[161], code[9];
} CloudRequest;
typedef struct DeskCloud {
    /* Only inbox, busy and public_view are shared, under the printer lock. */
    CloudRequest inbox;
    cJSON *public_view,*tasks;
    uint64_t task_due;
    int busy;
    pthread_t thread;
    Printers *owner;
    char file[DESK_PATH], message[DESK_ERR];
    char token[BC_TOKEN], user[32], challenge[161];
    int global, saved, denied, truncated, need_list;
    uint64_t code_at, fetched, retry, last_ping, last_rx;
    unsigned failures, count;
    Printer devices[BC_MAX];
    CURL *broker;
} DeskCloud;
static void cloud_wipe(void *ptr,size_t n){volatile unsigned char *s=ptr;while(n--)*s++=0;}
static int all_digits(const char *s,size_t lo,size_t hi){
    size_t n=strlen(s);return n>=lo&&n<=hi&&strspn(s,"0123456789")==n;
}
static int cloud_valid_account(const char *id,int global){
    const char *at=strchr(id,'@');
    if(!at)return !global&&all_digits(id,11,11)&&id[0]=='1'&&id[1]>='3';
    const char *dot=strrchr(at,'.');
    return clean(id,160)&&at!=id&&dot&&dot>at+1&&dot[1]&&!strchr(at+1,'@')&&!strchr(id,' ');
}
static int cloud_valid_token(const char *s){
    size_t n=strlen(s);if(!n||n>=BC_TOKEN)return 0;
    for(;*s;s++)if(*s<33||(unsigned char)*s>126)return 0;
    return 1;
}
static void cloud_message(DeskCloud *c,const char *msg){snprintf(c->message,sizeof(c->message),"%s",msg);}
static void cloud_erase_reply(cJSON *v){
    for(cJSON *item=v?v->child:NULL;item;item=item->next){
        if(item->valuestring)cloud_wipe(item->valuestring,strlen(item->valuestring));
    }
    cJSON_Delete(v);
}
static void cloud_publish(DeskCloud *c,int finish){
    Printers *p=c->owner;
    cJSON *v=cJSON_CreateObject(),*rows=cJSON_CreateArray();
    cJSON_AddBoolToObject(v,"available",1);cJSON_AddBoolToObject(v,"loggedIn",!!*c->token);
    cJSON_AddBoolToObject(v,"remembered",c->saved);cJSON_AddBoolToObject(v,"global",c->global);
    cJSON_AddBoolToObject(v,"blocked",c->denied);cJSON_AddBoolToObject(v,"limited",c->truncated);
    cJSON_AddBoolToObject(v,"live",c->broker!=NULL);
    cJSON_AddNumberToObject(v,"codeAt",(double)c->code_at);
    text(v,"message",c->message);cJSON_AddItemToObject(v,"devices",rows);
    for(unsigned i=0;i<c->count;i++){
        Printer *r=c->devices+i;cJSON *entry=cJSON_CreateObject();
        cJSON_AddItemToObject(entry,"profile",dj_clone(dj_get(r->pair,"profile")));
        cJSON_AddItemToObject(entry,"status",dj_clone(r->status));
        cJSON_AddItemToArray(rows,entry);
    }
    LOCK(p);
    if(finish)c->busy=0;
    for(unsigned i=0;i<c->count;i++)queue_completion(p,c->devices+i,1);
    cJSON *old=c->public_view;c->public_view=v;p->changed=1;
    UNLOCK(p);cJSON_Delete(old);
}
static CURL *cloud_tls(DeskCloud *c,const char *url){
    CURL *h=transport(c->owner,url);if(!h)return NULL;
    const char *ca=getenv("T113_DESK_CA_BUNDLE");
    if(ca&&*ca)curl_easy_setopt(h,CURLOPT_CAINFO,ca);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(h,CURLOPT_PROTOCOLS_STR,"https");
#else
    curl_easy_setopt(h,CURLOPT_PROTOCOLS,(long)CURLPROTO_HTTPS);
#endif
    curl_easy_setopt(h,CURLOPT_SSL_VERIFYPEER,1L);curl_easy_setopt(h,CURLOPT_SSL_VERIFYHOST,2L);
    curl_easy_setopt(h,CURLOPT_CONNECTTIMEOUT_MS,6000L);curl_easy_setopt(h,CURLOPT_TIMEOUT_MS,12000L);
    curl_easy_setopt(h,CURLOPT_USERAGENT,"DSC/" DESK_VERSION);
    return h;
}
static int cloud_success(const cJSON *v){
    const cJSON *code=dj_get(v,"code");
    return cJSON_IsObject(v)&&!cJSON_IsFalse(dj_get(v,"success"))&&!*dj_str(v,"error","")&&
        (!code||cJSON_IsNull(code)||(cJSON_IsNumber(code)&&code->valuedouble==0)||!strcmp(dj_str(v,"code",""),"0"));
}
static cJSON *cloud_api(DeskCloud *c,const char *path,cJSON *payload,const char *token){
    int sms=!strcmp(path,BC_SMS),send=sms||!strcmp(path,BC_MAIL);
    const char *stage=sms?"发送短信":send?"发送邮件":!strcmp(path,BC_LOGIN)?"验证码登录":!strcmp(path,BC_BIND)?"读取打印机列表":"读取账号信息";
    char url[192],auth[BC_TOKEN+32]={0};long status=0;
    snprintf(url,sizeof(url),"https://api.bambulab.%s%s",c->global?"com":"cn",path);
    CURL *h=cloud_tls(c,url);Reply reply={NULL,0,c->owner};
    struct curl_slist *headers=NULL;char *body=payload?cJSON_PrintUnformatted(payload):NULL;
    CURLcode rc=CURLE_FAILED_INIT;cJSON *v=NULL;
    if(h&&(!payload||body)){
        headers=curl_slist_append(NULL,"Content-Type: application/json");
        headers=curl_slist_append(headers,"X-BBL-Client-Name: DSC");
        headers=curl_slist_append(headers,"X-BBL-Client-Version: " DESK_VERSION);
        if(token){snprintf(auth,sizeof(auth),"Authorization: Bearer %s",token);headers=curl_slist_append(headers,auth);}
        if(body)curl_easy_setopt(h,CURLOPT_POSTFIELDS,body);
        curl_easy_setopt(h,CURLOPT_HTTPHEADER,headers);
        curl_easy_setopt(h,CURLOPT_WRITEFUNCTION,receive);curl_easy_setopt(h,CURLOPT_WRITEDATA,&reply);
        rc=curl_easy_perform(h);curl_easy_getinfo(h,CURLINFO_RESPONSE_CODE,&status);
    }
    if(h)curl_easy_cleanup(h);
    for(struct curl_slist *s=headers;s;s=s->next)cloud_wipe(s->data,strlen(s->data));
    curl_slist_free_all(headers);cloud_wipe(auth,sizeof(auth));
    if(body){cloud_wipe(body,strlen(body));free(body);}
    if(reply.data){v=dj_parse(reply.data);cloud_wipe(reply.data,reply.len);free(reply.data);}
    if(rc==CURLE_OK&&status>=200&&status<300){
        if(send&&!reply.len)return cJSON_CreateObject();
        if(cloud_success(v))return v;
    }
    if(!strncmp(path,"/v1/user-service/my/tasks?",26)){cloud_erase_reply(v);return NULL;}
    const char *problem=dj_str(v,"error",dj_str(v,"message",""));
    const char *why=rc==CURLE_PEER_FAILED_VERIFICATION?"请检查屏幕时间和证书":rc!=CURLE_OK?"请检查屏幕网络":
        status==429?"请求频繁，请稍后重试":strstr(problem,"captcha")||strstr(problem,"CSRF")||(!v&&status==403)?"请先在官方应用完成安全验证":
        status>=500?"拓竹服务暂不可用":token&&(status==401||status==403)?"授权失效或权限不足，请重新登录":
        send?"请检查账号区域或稍后重试":token?"请稍后重试":"请核对验证码或重新获取";
    if(token&&(status==401||status==403))c->denied=1;
    if(status)snprintf(c->message,sizeof(c->message),"%s失败：%s（%ld）",stage,why,status);
    else snprintf(c->message,sizeof(c->message),"%s失败：%s",stage,why);
    cloud_erase_reply(v);return NULL;
}
/* Read the MQTT username exactly as returned by the account service.
 * It is a routing hint only; the broker validates the account over TLS. */
static int cloud_user(const char *token,char user[32]){
    const char *a=strchr(token,'.');if(!a)return 0;
    const char *z=strchr(++a,'.');if(!z||z==a)return 0;
    unsigned acc=0,bits=0;size_t n=0;char buf[BC_TOKEN];
    const char *alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    for(;a<z&&*a!='=';a++){
        const char *s=strchr(alphabet,*a);if(!s)return 0;
        acc=(acc<<6)|(unsigned)(s-alphabet);bits+=6;
        if(bits>=8){bits-=8;if(n+1>=sizeof(buf))return 0;buf[n++]=(char)(acc>>bits);}
    }
    buf[n]=0;cJSON *claims=dj_parse(buf);cloud_wipe(buf,sizeof(buf));
    const char *name=dj_str(claims,"username","");
    int valid=!strncmp(name,"u_",2)&&all_digits(name+2,1,24);
    if(valid)snprintf(user,32,"%s",name);
    cloud_erase_reply(claims);return valid;
}
static void cloud_disconnect(DeskCloud *c){
    if(c->broker)curl_easy_cleanup(c->broker);
    c->broker=NULL;c->last_rx=c->last_ping=0;
}
static void cloud_clear_rows(DeskCloud *c){
    cloud_disconnect(c);
    for(unsigned i=0;i<c->count;i++){
        Printer *r=c->devices+i;disconnect_mqtt(r);cJSON_Delete(r->pair);cJSON_Delete(r->status);
    }
    memset(c->devices,0,sizeof(c->devices));c->count=0;c->truncated=0;
}
static void cloud_stale(Printer *r,const char *why){
    text(r->status,"connection","offline");text(r->status,"message",why);
    dj_set(r->status,"stale",cJSON_CreateTrue());dj_set(r->status,"capabilities",cJSON_CreateArray());
    dj_set(dj_get(r->pair,"profile"),"allowControl",cJSON_CreateFalse());
    r->last_fresh=r->mqtt_last=0;cJSON_Delete(r->mqtt_state);r->mqtt_state=NULL;
}
static void cloud_retry(DeskCloud *c){
    cloud_disconnect(c);
    for(unsigned i=0;i<c->count;i++)cloud_stale(c->devices+i,c->message);
    unsigned pause=c->failures<5?(10u<<c->failures++):300;
    c->retry=desk_millis()+pause*1000u;
}
static int cloud_list(DeskCloud *c,const cJSON *response){
    cJSON *items=dj_get(response,"devices"),*it;
    if(!cJSON_IsArray(items)){cloud_message(c,"未收到绑定打印机列表，请刷新");return 0;}
    cloud_clear_rows(c);
    cJSON_ArrayForEach(it,items){
        const char *sn=dj_str(it,"dev_id","");
        if(!ident(sn)||strlen(sn)<6)continue;
        unsigned i=0;for(;i<c->count;i++)if(!strcasecmp(sn,dj_str(dj_get(c->devices[i].pair,"profile"),"serial","")))break;
        if(i!=c->count)continue;
        if(i==BC_MAX){c->truncated=1;break;}
        const char *name=dj_str(it,"name","");
        if(!*name||!clean(name,96))name=dj_str(it,"dev_product_name","");
        if(!*name||!clean(name,96))name="Bambu Lab";
        char id[72];snprintf(id,sizeof(id),"bc/%s",sn);
        Printer *r=c->devices+c->count++;
        r->pair=cJSON_CreateObject();cJSON *profile=cJSON_AddObjectToObject(r->pair,"profile");
        text(profile,"id",id);text(profile,"name",name);text(profile,"kind","bambu");
        text(profile,"serial",sn);text(profile,"address",c->global?"国际区":"中国大陆");
        text(profile,"source","cloud");cJSON_AddBoolToObject(profile,"allowControl",0);
        r->status=empty_status();int off=cJSON_IsFalse(dj_get(it,"online"));
        text(r->status,"connection",off?"offline":"connecting");text(r->status,"message",off?"打印机离线":"等待拓竹云实时状态");
    }
    c->need_list=0;c->denied=0;c->retry=0;c->failures=0;
    cloud_message(c,c->count?"正在连接拓竹云":"此账号尚未绑定打印机");return 1;
}
static int cloud_fetch(DeskCloud *c){
    c->fetched=desk_millis();cJSON *v=cloud_api(c,BC_BIND,NULL,c->token);
    int ok=v&&cloud_list(c,v);cJSON_Delete(v);
    if(!ok&&(!c->broker||c->denied)){c->need_list=1;cloud_retry(c);}return ok;
}
static int cloud_save(DeskCloud *c){
    char err[DESK_ERR];if(!*c->file)return 0;
    cJSON *v=cJSON_CreateObject();text(v,"token",c->token);text(v,"user",c->user);
    cJSON_AddBoolToObject(v,"global",c->global);
    char *buf=cJSON_PrintUnformatted(v);cloud_erase_reply(v);if(!buf)return 0;
    int ok=desk_write_atomic(c->file,buf,err);cloud_wipe(buf,strlen(buf));free(buf);return ok;
}
static void cloud_load(DeskCloud *c){
    struct stat sb;
    if(!*c->file||lstat(c->file,&sb))return;
    if(!S_ISREG(sb.st_mode)||sb.st_uid!=geteuid()||(sb.st_mode&077)){
        cloud_message(c,"登录文件权限异常，请检查设备存储");c->file[0]=0;return;
    }
    char *buf=desk_read(c->file,8192);if(!buf)return;
    cJSON *v=dj_parse(buf);cloud_wipe(buf,strlen(buf));free(buf);
    const char *token=dj_str(v,"token",""),*user=dj_str(v,"user","");
    if(cloud_valid_token(token)&&!strncmp(user,"u_",2)&&all_digits(user+2,1,24)&&cJSON_IsBool(dj_get(v,"global"))){
        strcpy(c->token,token);strcpy(c->user,user);c->global=dj_bool(v,"global",0);
        c->saved=1;c->need_list=1;cloud_message(c,"正在读取打印机列表");
    }else cloud_message(c,"登录记录不可用，请重新登录");
    cloud_erase_reply(v);
}
static void cloud_login(DeskCloud *c,const CloudRequest *q,int send){
    uint64_t now=desk_millis();
    if(*c->token||!cloud_valid_account(q->account,q->global)){
        cloud_message(c,"请核对账号和区域");return;
    }
    if(send&&c->code_at&&now-c->code_at<60000){cloud_message(c,"请稍后再获取验证码");return;}
    if(!send&&(!c->code_at||now-c->code_at>=600000||strcmp(q->account,c->challenge)||q->global!=c->global||!all_digits(q->code,4,8))){
        cloud_message(c,"请核对验证码或重新获取");return;
    }
    c->global=q->global;int mail=strchr(q->account,'@')!=NULL;
    cJSON *body=cJSON_CreateObject();text(body,send?(mail?"email":"phone"):"account",q->account);
    text(body,send?"type":"code",send?"codeLogin":q->code);
    cJSON *response=cloud_api(c,send?(mail?BC_MAIL:BC_SMS):BC_LOGIN,body,NULL);cloud_erase_reply(body);
    if(!response)return;
    if(send){
        strcpy(c->challenge,q->account);c->code_at=desk_millis();cloud_message(c,"");cloud_erase_reply(response);return;
    }
    const char *token=dj_str(response,"accessToken","");
    if(!cloud_valid_token(token)){
        cloud_message(c,"未完成登录，请在拓竹官方应用检查验证要求");cloud_erase_reply(response);return;
    }
    if(!cloud_user(token,c->user)){
        cJSON *profile=cloud_api(c,BC_SELF,NULL,token);
        if(!profile){cloud_erase_reply(response);return;}
        char buffer[32]={0};const char *id=dj_str(profile,"uid","");
        if(!*id){double n=dj_num(profile,"uid",-1);if(n>=0&&n<=9007199254740991.&&floor(n)==n)snprintf(buffer,sizeof(buffer),"%.0f",n);id=buffer;}
        if(all_digits(id,1,24))snprintf(c->user,sizeof(c->user),"u_%.24s",id);
        else{cloud_message(c,"账号缺少用户标识");cloud_erase_reply(profile);cloud_erase_reply(response);return;}
        cloud_erase_reply(profile);
    }
    strcpy(c->token,token);cloud_erase_reply(response);cloud_wipe(c->challenge,sizeof(c->challenge));
    c->code_at=0;c->saved=q->remember&&cloud_save(c);c->denied=0;c->need_list=1;
    cloud_message(c,"正在读取打印机列表");
}
static void cloud_logout(DeskCloud *c){
    if(*c->file&&unlink(c->file)&&errno!=ENOENT){cloud_message(c,"无法清除登录记录，请检查存储");return;}
    if(*c->file){char dir[DESK_PATH];strcpy(dir,c->file);char *end=strrchr(dir,'/');if(end){*end=0;int fd=open(dir,O_RDONLY|O_DIRECTORY);if(fd>=0){fsync(fd);close(fd);}}}
    Printers *owner=c->owner;LOCK(owner);cJSON *tasks=c->tasks;c->tasks=NULL;UNLOCK(owner);
    cJSON_Delete(tasks);c->task_due=0;
    cloud_clear_rows(c);cloud_wipe(c->token,sizeof(c->token));cloud_wipe(c->user,sizeof(c->user));
    cloud_wipe(c->challenge,sizeof(c->challenge));c->saved=c->global=c->denied=c->need_list=0;
    c->fetched=c->retry=c->code_at=c->failures=0;cloud_message(c,"");
}
static int cloud_connect(DeskCloud *c){
    const char *url=c->global?"https://us.mqtt.bambulab.com:8883":"https://cn.mqtt.bambulab.com:8883";
    CURL *h=cloud_tls(c,url);if(!h)return 0;
    c->broker=h;curl_easy_setopt(h,CURLOPT_CONNECT_ONLY,1L);
    curl_easy_setopt(h,CURLOPT_HTTP_VERSION,(long)CURL_HTTP_VERSION_1_1);
    CURLcode rc=curl_easy_perform(h);
    if(rc!=CURLE_OK){cloud_message(c,rc==CURLE_PEER_FAILED_VERIFICATION?"消息服务证书校验失败，请检查时间":"云消息服务连接失败，稍后重试");return 0;}
    Mqtt m={h,c->owner,desk_millis()+8000};
    unsigned char b[BC_TOKEN+160]={0,4,'M','Q','T','T',4,0xc2,0,60};size_t n=10;
    char client[56];snprintf(client,sizeof(client),"DSC-%lx-%llx",(unsigned long)time(NULL),(unsigned long long)desk_millis());
    n+=utf(b+n,client);n+=utf(b+n,c->user);n+=utf(b+n,c->token);
    int ok=packet(&m,0x10,b,n);cloud_wipe(b,sizeof(b));unsigned char *data=NULL,type=0;
    cloud_message(c,"消息服务连接中断，稍后重试");
    if(!ok||!next_packet(&m,&type,&data,&n)||type!=0x20||n!=2){free(data);return 0;}
    int reason=data[1];free(data);data=NULL;
    if(reason){if(reason==4||reason==5){c->denied=1;cloud_message(c,"消息服务未授权，请重新登录");}return 0;}
    b[1]=1;n=2;
    for(unsigned i=0;i<c->count;i++){
        char name[96];snprintf(name,sizeof(name),"device/%s/report",dj_str(dj_get(c->devices[i].pair,"profile"),"serial",""));
        n+=utf(b+n,name);b[n++]=0;
    }
    if(!packet(&m,0x82,b,n)||!next_packet(&m,&type,&data,&n))return 0;
    ok=type==0x90&&n==c->count+2&&data[0]==0&&data[1]==1;
    if(ok)for(unsigned i=0;i<c->count;i++)if(data[2+i]){c->denied=1;cloud_message(c,"拓竹云未授权状态订阅");ok=0;break;}
    free(data);if(!ok)return 0;
    for(unsigned i=0;i<c->count;i++){
        const char *sn=dj_str(dj_get(c->devices[i].pair,"profile"),"serial","");
        if(!mqtt_publish(&m,sn,"{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\"}}",0))return 0;
        if(i+1<c->count)desk_sleep(125);
    }
    c->last_rx=c->last_ping=desk_millis();c->retry=0;cloud_message(c,"");return 1;
}
/* A cloud subscription cannot control a LAN record, even for the same serial. */
static int cloud_report(Printer *r,cJSON *report){
    if(!strcmp(dj_str(dj_get(report,"event"),"event",""),"client.disconnected")){
        cloud_stale(r,"打印机离线");return 1;
    }
    cJSON *patch=dj_get(report,"print");
    if(!cJSON_IsObject(patch)||(!dj_get(patch,"gcode_state")&&strcmp(dj_str(patch,"command",""),"push_status")))return 0;
    if(dj_num(patch,"msg",-1)==0){cJSON_Delete(r->mqtt_state);r->mqtt_state=NULL;r->mqtt_last=0;}
    cJSON *delta=cJSON_CreateObject();merge(delta,patch);
    if(!delta||!delta->child){cJSON_Delete(delta);return 0;}
    if(!r->mqtt_state)r->mqtt_state=cJSON_CreateObject();
    merge(r->mqtt_state,patch);cJSON_Delete(delta);
    cJSON *s=bambu_status(r->mqtt_state),*pr=dj_get(r->pair,"profile");
    int has_light=cJSON_IsBool(dj_get(s,"lightOn"));
    if(cJSON_IsArray(dj_get(patch,"lights_report")))r->mqtt_last=has_light?desk_millis():0;
    int allow=has_light&&r->mqtt_last&&desk_millis()-r->mqtt_last<90000;
    if(!allow)dj_set(s,"lightOn",cJSON_CreateNull());
    text(s,"message","云端"); /* A lamp report does not grant job control. */
    text(s,"controlAccess","unknown");
    dj_set(pr,"allowControl",cJSON_CreateBool(allow));
    fresh(r,s,0);
    if(allow)cJSON_AddItemToArray(dj_get(s,"capabilities"),cJSON_CreateString(dj_bool(s,"lightOn",0)?"lightOff":"lightOn"));
    return 1;
}
static int cloud_pump(DeskCloud *c){
    uint64_t now=desk_millis();Mqtt m={c->broker,c->owner,now+6000};
    if(now-c->last_rx>70000)return 0;
    if(now-c->last_ping>=20000){if(!packet(&m,0xc0,NULL,0))return 0;c->last_ping=now;}
    unsigned char h,*body=NULL;size_t len=0;
    CURLcode rc=curl_easy_recv(m.c,&h,1,&len);
    if(rc==CURLE_AGAIN){desk_sleep(60);return 1;}
    if(rc!=CURLE_OK||len!=1||!packet_body(&m,&body,&len))return 0;
    c->last_rx=desk_millis();int changed=0;
    if((h>>4)==3)for(unsigned i=0;i<c->count;i++){
        Printer *r=c->devices+i;const char *sn=dj_str(dj_get(r->pair,"profile"),"serial","");
        cJSON *v=mqtt_report(&m,h,body,len,sn);if(!v)continue;
        changed=cloud_report(r,v);cJSON_Delete(v);break;
    }
    free(body);
    if(changed){c->failures=0;cloud_publish(c,0);}return 1;
}
static void cloud_command(DeskCloud *c,CloudRequest *q){
    cloud_message(c,"");
    if(!strcmp(q->op,"send")||!strcmp(q->op,"login")){
        cloud_login(c,q,!strcmp(q->op,"send"));return;
    }
    if(!strcmp(q->op,"logout")){cloud_logout(c);return;}
    if(!*c->token){cloud_message(c,"请先登录拓竹云");return;}
    if(!strcmp(q->op,"refresh")&&!*q->id){
        if(c->fetched&&desk_millis()-c->fetched<30000){cloud_message(c,"设备列表已刷新，请稍后再试");return;}
        c->denied=0;cloud_fetch(c);return;
    }
    if(!c->broker){cloud_message(c,"拓竹云未连接");return;}
    for(unsigned i=0;i<c->count;i++){
        Printer *r=c->devices+i;const cJSON *profile=dj_get(r->pair,"profile");
        if(strcmp(dj_str(profile,"id",""),q->id))continue;
        if(!strcmp(q->op,"refresh")){
            uint64_t start=desk_millis(),prev=r->last_fresh;
            if(r->requested_at&&start-r->requested_at<5000){cloud_message(c,"已请求最新状态，请稍候");return;}
            r->requested_at=start;
            Mqtt m={c->broker,c->owner,start+3000};
            if(mqtt_publish(&m,dj_str(profile,"serial",""),"{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\"}}",0)){
                while(!stopping(c->owner)&&desk_millis()-start<6000){
                    if(!cloud_pump(c)){cloud_retry(c);break;}
                    if(r->last_fresh>prev)return;
                }
            }
            cloud_message(c,"暂未收到新状态");return;
        }
        int on=!strcmp(q->op,"lightOn");
        if((!on&&strcmp(q->op,"lightOff"))||!capable(r->status,q->op)||!r->mqtt_last||
            desk_millis()-r->mqtt_last>=90000||dj_bool(r->status,"stale",1))break;
        uint64_t start=desk_millis();char buf[320];
        snprintf(buf,sizeof(buf),"{\"system\":{\"sequence_id\":\"%llu\",\"command\":\"ledctrl\",\"led_node\":\"chamber_light\",\"led_mode\":\"%s\",\"led_on_time\":500,\"led_off_time\":500,\"loop_times\":0,\"interval_time\":0}}",(unsigned long long)start,on?"on":"off");
        Mqtt m={c->broker,c->owner,start+3000};
        if(mqtt_publish(&m,dj_str(profile,"serial",""),buf,0)){
            while(!stopping(c->owner)&&desk_millis()-start<7000){
                if(!cloud_pump(c)){cloud_retry(c);break;}
                if(r->mqtt_last>=start&&dj_bool(r->status,"lightOn",!on)==on)return;
            }
        }
        cloud_message(c,"照明状态未确认，请查看打印机");return;
    }
    cloud_message(c,"请重新选择打印机或刷新状态");
}
#include "printer_tasks.inc"
static void *cloud_worker(void *arg){
    DeskCloud *c=arg;Printers *p=c->owner;
    while(!stopping(p)){
        CloudRequest q={0};
        LOCK(p);int video=p->video;if(c->inbox.op[0]){q=c->inbox;cloud_wipe(&c->inbox,sizeof(c->inbox));}UNLOCK(p);
        if(*q.op){cloud_command(c,&q);cloud_wipe(&q,sizeof(q));cloud_publish(c,1);continue;}
        uint64_t now=desk_millis();
        if(c->code_at&&now-c->code_at>=600000){cloud_wipe(c->challenge,sizeof(c->challenge));c->code_at=0;cloud_publish(c,0);}
        if(video){cloud_disconnect(c);desk_sleep(120);continue;}
        if(!*c->token||c->denied||now<c->retry){desk_sleep(120);continue;}
        if(c->need_list){cloud_fetch(c);cloud_publish(c,0);continue;}
        if(!c->count){desk_sleep(120);continue;}
        if(!c->broker){if(!cloud_connect(c))cloud_retry(c);cloud_publish(c,0);continue;}
        cloud_sync_tasks(c,now);
        int changed=0;
        for(unsigned i=0;i<c->count;i++){
            Printer *r=c->devices+i;
            if(r->last_fresh&&now-r->last_fresh>=90000){cloud_stale(r,"实时状态已过期");changed=1;}
            else if(r->mqtt_last&&now-r->mqtt_last>=90000){r->mqtt_last=0;dj_set(r->status,"lightOn",cJSON_CreateNull());dj_set(r->status,"capabilities",cJSON_CreateArray());
                dj_set(dj_get(r->pair,"profile"),"allowControl",cJSON_CreateFalse());changed=1;}
        }
        if(changed)cloud_publish(c,0);
        if(!cloud_pump(c)){cloud_message(c,"拓竹云已断开，稍后重连");cloud_retry(c);cloud_publish(c,0);}
    }
    return NULL;
}
static void cloud_init(Printers *p,const char *dir){
    DeskCloud *c=calloc(1,sizeof(*c));if(!c)return;
    p->cloud=c;c->owner=p;
    if(p->writable&&strlen(dir)+24<sizeof(c->file))snprintf(c->file,sizeof(c->file),"%s/bambu-cloud.json",dir);
    cloud_load(c);cloud_publish(c,0);
    if(pthread_create(&c->thread,NULL,cloud_worker,c)){
        cJSON_Delete(c->public_view);cloud_wipe(c,sizeof(*c));free(c);p->cloud=NULL;
    }
}
static void cloud_close(Printers *p){
    DeskCloud *c=p->cloud;if(!c)return;
    pthread_join(c->thread,NULL);cloud_clear_rows(c);cJSON_Delete(c->tasks);cJSON_Delete(c->public_view);
    cloud_wipe(c,sizeof(*c));free(c);p->cloud=NULL;
}
int desk_cloud_request(Desk *d,const char *op,int global,const char *account,const char *code,int remember,const char *id,char *error){
    Printers *p=d->printers;DeskCloud *c=p?p->cloud:NULL;
    if(!c||!op||(!strcmp(op,"send")&&(!account||!cloud_valid_account(account,global)))||
       (!strcmp(op,"login")&&(!account||!cloud_valid_account(account,global)||!code||!all_digits(code,4,8)))){
        snprintf(error,DESK_ERR,"请检查账号或验证码");return 0;
    }
    int busy=0;LOCK(p);
    if(c->busy)busy=1;
    else{
        CloudRequest *q=&c->inbox;c->busy=1;q->global=global;q->remember=remember;
        snprintf(q->op,sizeof(q->op),"%s",op);snprintf(q->id,sizeof(q->id),"%s",id?id:"");
        snprintf(q->account,sizeof(q->account),"%s",account?account:"");snprintf(q->code,sizeof(q->code),"%s",code?code:"");
    }
    UNLOCK(p);if(busy)snprintf(error,DESK_ERR,"请求处理中");return !busy;
}
cJSON *desk_cloud_view(Desk *d){
    Printers *p=d->printers;DeskCloud *c=p?p->cloud:NULL;
    if(!c)return cJSON_CreateObject();
    LOCK(p);cJSON *view=dj_clone(c->public_view);int busy=c->busy;UNLOCK(p);
    cJSON_AddBoolToObject(view,"busy",busy);return view;
}
#else
static void cloud_init(Printers *p,const char *dir){(void)p;(void)dir;}
static void cloud_close(Printers *p){(void)p;}
cJSON *desk_cloud_view(Desk *d){(void)d;return cJSON_CreateObject();}
int desk_cloud_request(Desk *d,const char *op,int global,const char *account,const char *code,int remember,const char *id,char *error){
    (void)d;(void)op;(void)global;(void)account;(void)code;(void)remember;(void)id;
    snprintf(error,DESK_ERR,"此运行环境不支持拓竹云");return 0;
}
#endif
cJSON *desk_printer_card_snapshot(Desk *d){
    cJSON *s=desk_printers_snapshot(d),*v=desk_cloud_view(d);
    Printers *p=d->printers;
    if(p&&d->focused){
        DeskCard *card=desk_find(d,"printers");
        const char *page=card?dj_str(card->state,"section",""):"";
        LOCK(p);
        if(!strcmp(page,"history")){
            cJSON_AddItemToObject(s,"history",dj_clone(p->farm.history));
            if(p->farm.failed)cJSON_AddTrueToObject(s,"saveError");
        }
        if(!strcmp(page,"camera"))media_snapshot(p,s);
        UNLOCK(p);
    }
    if(!v||!dj_bool(v,"available",0)){cJSON_Delete(v);return s;}
    cJSON_DeleteItemFromObjectCaseSensitive(v,"codeAt");
    cJSON_AddItemToObject(s,"cloud",v);return s;
}
