/* The optional task endpoint is independent of the status subscription.
 * Private download URLs never appear in the device API or the scene. */
static int cover_host(const char *url){
    if(strncmp(url,"https://",8)||!clean(url,2047))return 0;
    const char *host=url+8,*end=strchr(host,'/');
    if(!end||host==end||end-host>253||strspn(host,"0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.-")!=(size_t)(end-host))return 0;
    const char *zones[]={"bambulab.cn","bambulab.com","bblmw.cn","bblmw.com","makerworld.com","makerworld.cn"};
    for(unsigned i=0;i<sizeof(zones)/sizeof(*zones);i++){
        size_t n=strlen(zones[i]);
        if((size_t)(end-host)>=n&&(end-host==(ptrdiff_t)n||end[-(ptrdiff_t)n-1]=='.')&&!strncasecmp(end-n,zones[i],n))return 1;
    }
    return 0;
}
static cJSON *task_list(const cJSON *reply){
    const cJSON *hits=dj_get(reply,"hits");if(!cJSON_IsArray(hits))return NULL;
    cJSON *list=cJSON_CreateArray();
    for(const cJSON *h=hits->child;h&&cJSON_GetArraySize(list)<32;h=h->next){
        const char *sn=dj_str(h,"deviceId",""),*url=dj_str(h,"cover","");uint64_t id=0;
        if(!ident(sn)||!numeric_flag(dj_get(h,"id"),10,&id)||!id||id>=9007199254740992ULL)continue;
        cJSON *v=cJSON_CreateObject();cJSON_AddItemToArray(list,v);
        text(v,"sn",sn);cJSON_AddNumberToObject(v,"id",(double)id);
        if(cover_host(url))text(v,"url",url);
        number(v,"grams",dj_get(h,"weight"),1,0.001,100000);
    }
    return list;
}
/* Called with the publisher lock held. Never guess the current job by title. */
static const cJSON *cloud_task(Printers *p,const char *sn,const cJSON *s){
    if(!p->cloud||!p->cloud->tasks||!*sn||dj_bool(s,"localTask",0))return NULL;
    for(const cJSON *r=p->cloud->tasks->child;r;r=r->next){
        double id=dj_num(r,"id",0);
        if(!strcasecmp(sn,dj_str(r,"sn",""))&&id>0&&(id==dj_num(s,"taskId",0)||id==dj_num(s,"subtaskId",0)))return r;
    }
    return NULL;
}
static void cloud_sync_tasks(DeskCloud *c,uint64_t now){
    if(now<c->task_due)return;
    int need=0;
    for(unsigned i=0;i<c->count;i++){
        const cJSON *s=c->devices[i].status;
        if(!dj_bool(s,"localTask",0)&&(dj_get(s,"taskId")||dj_get(s,"subtaskId"))){need=1;break;}
    }
    if(!need)return;
    c->task_due=now+90000;
    cJSON *v=cloud_api(c,"/v1/user-service/my/tasks?limit=32",NULL,c->token);
    cJSON *tasks=task_list(v);cloud_erase_reply(v);
    if(tasks){
        Printers *p=c->owner;LOCK(p);cJSON *old=c->tasks;c->tasks=tasks;p->changed=1;UNLOCK(p);cJSON_Delete(old);
    }
}
