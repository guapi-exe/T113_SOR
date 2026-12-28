#if defined(_WIN32) || defined(DESK_WITH_CURL)
typedef struct {char *data;size_t length,cap;int large;} Payload;
static size_t append_bytes(char *data,size_t size,size_t count,void *arg){
    Payload *p=arg;size_t n=count*size;
    if((size&&n/size!=count)||n>LINK_MAX_RESPONSE-p->length){p->large=1;return 0;}
    size_t need=p->length+n+1;
    if(need>p->cap){size_t cap=need+8192;char *b=realloc(p->data,cap);if(!b)return 0;p->data=b;p->cap=cap;}
    memcpy(p->data+p->length,data,n);p->length+=n;p->data[p->length]=0;return n;
}
#ifdef _WIN32
static int cancelled(Job *j){return InterlockedCompareExchange(&j->cancel,0,0)!=0;}
static int request_bytes(Job *j,const char *url,const char *token,const char *post,Payload *p){
    WCHAR address[512],host[128],path[384],header[TOKEN_LIMIT+128];URL_COMPONENTS parts={0};
    HINTERNET client=NULL,conn=NULL,req=NULL;DWORD result=0,got=0,length=sizeof(result),redirect=WINHTTP_DISABLE_REDIRECTS;
    char buffer[8192];uint64_t start=desk_millis();int ok=0;
    parts.dwStructSize=sizeof(parts);parts.lpszHostName=host;parts.dwHostNameLength=128;parts.lpszUrlPath=path;parts.dwUrlPathLength=384;
    if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,url,-1,address,512)||!WinHttpCrackUrl(address,0,0,&parts))return 0;
    client=WinHttpOpen(L"DSC/" L"1.0",WINHTTP_ACCESS_TYPE_NO_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
    if(!client)goto finish;
    WinHttpSetTimeouts(client,2500,2500,3000,4500);
    conn=WinHttpConnect(client,host,parts.nPort,0);if(!conn)goto finish;
    req=WinHttpOpenRequest(conn,post?L"POST":L"GET",path,NULL,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,parts.nScheme==INTERNET_SCHEME_HTTPS?WINHTTP_FLAG_SECURE:0);
    if(!req||!WinHttpSetOption(req,WINHTTP_OPTION_DISABLE_FEATURE,&redirect,sizeof(redirect)))goto finish;
    if(token){
        swprintf(header,TOKEN_LIMIT+128,L"Authorization: Bearer %hs\r\nContent-Type: application/json\r\n",token);
        if(!WinHttpAddRequestHeaders(req,header,(DWORD)-1L,WINHTTP_ADDREQ_FLAG_ADD))goto finish;
    }
    DWORD bytes=post?(DWORD)strlen(post):0;
    if(cancelled(j)||!WinHttpSendRequest(req,WINHTTP_NO_ADDITIONAL_HEADERS,0,(LPVOID)post,bytes,bytes,0)||!WinHttpReceiveResponse(req,NULL))goto finish;
    if(!WinHttpQueryHeaders(req,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&result,&length,WINHTTP_NO_HEADER_INDEX))goto finish;
    while(!cancelled(j)&&desk_millis()-start<8000){
        if(!WinHttpReadData(req,buffer,sizeof(buffer),&got))break;
        if(!got){ok=1;break;}
        if(append_bytes(buffer,1,got,p)!=got)break;
    }
finish:
    if(req)WinHttpCloseHandle(req);
    if(conn)WinHttpCloseHandle(conn);
    if(client)WinHttpCloseHandle(client);
    return ok?(int)result:0;
}
#else
static int cancelled(Job *j){return __atomic_load_n(&j->cancel,__ATOMIC_ACQUIRE);}
static int check_stop(void *arg,curl_off_t a,curl_off_t b,curl_off_t c,curl_off_t d){
    (void)a;(void)b;(void)c;(void)d;return cancelled((Job *)arg);
}
static int request_bytes(Job *j,const char *url,const char *token,const char *post,Payload *p){
    CURL *c=curl_easy_init();if(!c)return 0;
    struct curl_slist *headers=NULL;char auth[TOKEN_LIMIT+32];long status=0;
    const char *ca=getenv("CURL_CA_BUNDLE");
    curl_easy_setopt(c,CURLOPT_URL,url);curl_easy_setopt(c,CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(c,CURLOPT_PROXY,"");curl_easy_setopt(c,CURLOPT_FOLLOWLOCATION,0L);
    curl_easy_setopt(c,CURLOPT_USERAGENT,"DSC/" DESK_VERSION);
    curl_easy_setopt(c,CURLOPT_SSL_VERIFYPEER,1L);curl_easy_setopt(c,CURLOPT_SSL_VERIFYHOST,2L);
    curl_easy_setopt(c,CURLOPT_CAINFO,ca&&*ca?ca:"/opt/dsc/assets/certs/cacert.pem");
    curl_easy_setopt(c,CURLOPT_CONNECTTIMEOUT_MS,3000L);curl_easy_setopt(c,CURLOPT_TIMEOUT_MS,8000L);
    curl_easy_setopt(c,CURLOPT_XFERINFOFUNCTION,check_stop);curl_easy_setopt(c,CURLOPT_XFERINFODATA,j);curl_easy_setopt(c,CURLOPT_NOPROGRESS,0L);
    curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,append_bytes);curl_easy_setopt(c,CURLOPT_WRITEDATA,p);
    if(token){
        snprintf(auth,sizeof(auth),"Authorization: Bearer %s",token);
        headers=curl_slist_append(NULL,auth);
        struct curl_slist *next=headers?curl_slist_append(headers,"Content-Type: application/json"):NULL;
        if(!next){curl_slist_free_all(headers);curl_easy_cleanup(c);return 0;}
        headers=next;curl_easy_setopt(c,CURLOPT_HTTPHEADER,headers);
    }
    if(post)curl_easy_setopt(c,CURLOPT_POSTFIELDS,post);
    CURLcode code=curl_easy_perform(c);curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&status);
    curl_easy_cleanup(c);curl_slist_free_all(headers);
    return code==CURLE_OK?(int)status:code==CURLE_PEER_FAILED_VERIFICATION?-1:0;
}
#endif
static char *fetch(Job *j,const char *url,const char *post){
    Payload p={0};const char *token=j->index==FEED_HA?dj_str(j->config,"token",NULL):NULL;
    int code=cancelled(j)?0:request_bytes(j,url,token,post,&p);
    if(code>=200&&code<300&&p.data&&!memchr(p.data,0,p.length))return p.data;
    free(p.data);
    j->failure=p.large?"数据超过 1 MiB":code==-1?"证书校验失败":code==429||(code==403&&j->index==FEED_GIT)?"请求受限":
        code==401||code==403?"授权失效":code==404?"地址或账号不存在":code==0?"连接失败":"响应异常";
    return NULL;
}
static cJSON *fetch_json(Job *j,const char *url){
    char *s=fetch(j,url,NULL);if(!s)return NULL;
    cJSON *out=dj_parse(s);free(s);if(!out)j->failure="数据格式异常";return out;
}
#endif
#include "links_github.inc"
#if defined(_WIN32) || defined(DESK_WITH_CURL)
static void github_fetch(Job *j){
    char url[320];const char *login=dj_str(j->config,"login",""),*repo=dj_str(j->config,"repo","");
    snprintf(url,sizeof(url),"https://api.github.com/users/%s/events/public?per_page=24",login);
    cJSON *v=fetch_json(j,url);j->output=desk_links_events(v);cJSON_Delete(v);
    if(!j->output){
        j->output=cJSON_CreateObject();
        cJSON_AddStringToObject(j->output,"eventsError",j->failure?j->failure:"公开动态不可用");j->failure=NULL;
        const cJSON *old=dj_get(j->previous,"items");if(old)cJSON_AddItemToObject(j->output,"items",dj_clone(old));
    }
    if(!cancelled(j))git_public(j,login,0);
    if(!cancelled(j))git_public(j,login,1);
    if(!*repo||cancelled(j))return;
    snprintf(url,sizeof(url),"https://api.github.com/repos/%s",repo);
    v=fetch_json(j,url);
    if(dj_num(v,"stargazers_count",-1)>=0&&dj_num(v,"forks_count",-1)>=0&&dj_num(v,"open_issues_count",-1)>=0){
        cJSON *r=cJSON_AddObjectToObject(j->output,"repository");
        cJSON_AddStringToObject(r,"name",repo);
        short_field(r,"language",dj_str(v,"language",""),32);
        short_field(r,"branch",dj_str(v,"default_branch",""),60);
        short_field(r,"description",dj_str(v,"description",""),176);
        int64_t pushed=github_utc(dj_str(v,"pushed_at",""));
        if(pushed)cJSON_AddNumberToObject(r,"pushedAt",(double)pushed);
        cJSON_AddNumberToObject(r,"stars",dj_num(v,"stargazers_count",0));cJSON_AddNumberToObject(r,"forks",dj_num(v,"forks_count",0));
        cJSON_AddNumberToObject(r,"issues",dj_num(v,"open_issues_count",0));
    }else{const cJSON *old=dj_get(j->previous,"repository");if(old)cJSON_AddItemToObject(j->output,"repository",dj_clone(old));cJSON_AddStringToObject(j->output,"repoError",j->failure?j->failure:"仓库不可用");j->failure=NULL;}
    cJSON_Delete(v);
}
static int can_apply(const Job *j,const cJSON *a){
    return dj_bool(a,"control",0)&&dj_bool(a,"available",0)&&eq(dj_str(a,"state",""),j->expected)&&
        (j->operation<3||(dj_bool(a,"dimmer",0)&&(int)dj_num(a,"brightness",-1)==j->brightness));
}
static void home_fetch(Job *j){
    char url[256];const char *base=dj_str(j->config,"base","");
    if(j->operation){
        /* Recheck the precise entity just before applying an explicit target.
         * A failed POST is never retried, even if the reply was lost. */
        snprintf(url,sizeof(url),"%s/api/states/%s",base,j->entity);
        cJSON *raw=fetch_json(j,url),*entity=home_projection(j->entity,raw);
        int received=raw!=NULL;
        int match=!home_readonly(j->config,j->entity)&&eq(dj_str(raw,"entity_id",""),j->entity)&&can_apply(j,entity);
        cJSON_Delete(raw);cJSON_Delete(entity);
        if(match){
            char data[192],domain[16];size_t n=(size_t)(strchr(j->entity,'.')-j->entity);
            memcpy(domain,j->entity,n);domain[n]=0;
            snprintf(url,sizeof(url),"%s/api/services/%s/%s",base,domain,j->operation==2?"turn_off":"turn_on");
            if(j->operation>=3){
                j->brightness=(int)fmax(1,fmin(255,j->brightness+(j->operation==3?-26:26)));
                snprintf(data,sizeof(data),"{\"entity_id\":\"%s\",\"brightness\":%d}",j->entity,j->brightness);
            }else snprintf(data,sizeof(data),"{\"entity_id\":\"%s\"}",j->entity);
            char *reply=fetch(j,url,data);if(!reply)j->message="操作未确认，请检查设备";free(reply);
        }else j->message=received?"状态已变化，未执行":"未获取状态，未执行";
        j->failure=NULL;
    }
    snprintf(url,sizeof(url),"%s/api/states",base);
    cJSON *v=fetch_json(j,url);j->output=desk_links_entities(v,dj_get(j->config,"entities"));
    /* Explicit paired discovery only. Do not send the entire HA state tree to
     * either a Lua card or the client; drop the directory after retrieval. */
    if(j->discovery&&j->output){
        cJSON *entry;j->catalog=cJSON_CreateArray();int n=0;
        cJSON_ArrayForEach(entry,v){
            const char *id=dj_str(entry,"entity_id","");if(!entity_kind(id))continue;
            const char *name=dj_str(dj_get(entry,"attributes"),"friendly_name",id);
            cJSON *summary=cJSON_CreateObject();cJSON_AddItemToArray(j->catalog,summary);
            cJSON_AddStringToObject(summary,"id",id);cJSON_AddStringToObject(summary,"name",safe_text(name,80)?name:id);
            if(++n>=1024)break;
        }
    }
    cJSON_Delete(v);
    if(j->operation&&!j->message){
        const cJSON *a;j->message="已发送，等待设备更新";
        cJSON_ArrayForEach(a,dj_get(j->output,"items"))if(eq(dj_str(a,"id",""),j->entity)&&eq(dj_str(a,"state",""),j->operation==2?"off":"on")&&
            (j->operation<3||abs((int)dj_num(a,"brightness",-100)-j->brightness)<=2))j->message="已更新";
    }
}
#ifdef _WIN32
static DWORD WINAPI fetch_worker(void *ctx){
#else
static void *fetch_worker(void *ctx){
#endif
    Job *j=ctx;
    if(j->index==FEED_GIT)github_fetch(j);
    else if(j->index==FEED_HA)home_fetch(j);
    else if(ssh_config(j->config))ssh_fetch(j);
    else{
        char url[96];snprintf(url,sizeof(url),"%s/metrics",dj_str(j->config,"base",""));
        char *bytes=fetch(j,url,NULL);
        if(bytes)j->output=desk_links_metrics(bytes,dj_str(j->config,"mount","/"),j->previous);
        free(bytes);
    }
    if(!j->output&&!j->failure)j->failure="未找到有效数据";
#ifdef _WIN32
    InterlockedExchange(&j->done,1);return 0;
#else
    __atomic_store_n(&j->done,1,__ATOMIC_RELEASE);return NULL;
#endif
}
#endif
static int run_job(Job *j){
#ifdef _WIN32
    j->thread=CreateThread(NULL,0,fetch_worker,j,0,NULL);return j->thread!=NULL;
#elif defined(DESK_WITH_CURL)
    return pthread_create(&j->thread,NULL,fetch_worker,j)==0;
#else
    (void)j;return 0;
#endif
}
static void cancel_job(Job *j){
#ifdef _WIN32
    InterlockedExchange(&j->cancel,1);
#elif defined(DESK_WITH_CURL)
    __atomic_store_n(&j->cancel,1,__ATOMIC_RELEASE);
#else
    (void)j;
#endif
}
static int done(Job *j){
#ifdef _WIN32
    return InterlockedCompareExchange(&j->done,0,0)!=0;
#elif defined(DESK_WITH_CURL)
    return __atomic_load_n(&j->done,__ATOMIC_ACQUIRE);
#else
    (void)j;return 1;
#endif
}
static void join_job(Job *j){
#ifdef _WIN32
    WaitForSingleObject(j->thread,INFINITE);CloseHandle(j->thread);
#elif defined(DESK_WITH_CURL)
    pthread_join(j->thread,NULL);
#else
    (void)j;
#endif
}
static void free_job(Job *j){
    cJSON_Delete(j->config);cJSON_Delete(j->previous);cJSON_Delete(j->output);cJSON_Delete(j->catalog);free(j);
}
