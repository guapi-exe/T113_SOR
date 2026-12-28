/* UI thread owns the history and state machines. Read one coherent pair of
 * LAN/cloud snapshots under the publisher lock. Only the worker writes flash. */
static void farm_load(Printers *p,const char *dir){
    Farm *f=&p->farm;
    if(p->writable)snprintf(f->path,sizeof(f->path),"%s/print-log.json",dir);
    char *buf=*f->path?desk_read(f->path,65536):NULL;
    f->history=buf?dj_parse(buf):NULL;free(buf);
    if(!cJSON_IsArray(f->history)||cJSON_GetArraySize(f->history)>FARM_HISTORY){
        cJSON_Delete(f->history);f->history=cJSON_CreateArray();
    }
}
static void farm_flush(Printers *p){
    LOCK(p);cJSON *pending=p->farm.pending;p->farm.pending=NULL;UNLOCK(p);
    if(!pending)return;
    char err[DESK_ERR];
    int ok=*p->farm.path&&desk_write_json(p->farm.path,pending,err);
    LOCK(p);p->farm.failed=!ok;p->changed=1;UNLOCK(p);
    cJSON_Delete(pending);
}
static void farm_key(const cJSON *profile,char key[72]){
    const char *serial=dj_str(profile,"serial","");
    int bambu=*serial&&!strcmp(dj_str(profile,"kind",""),"bambu");
    snprintf(key,72,"%s%.64s",bambu?"b-":"l-",bambu?serial:dj_str(profile,"id",""));
    if(bambu)for(char *c=key;*c;c++)*c=tolower((unsigned char)*c);
}
static FarmMachine *farm_find(Farm *f,const char *key){
    FarmMachine *old=f->units;
    for(unsigned i=0;i<FARM_MAX;i++){
        FarmMachine *u=&f->units[i];
        if(!strcmp(u->key,key))return u;
        if(u->seen<old->seen)old=u;
    }
    memset(old,0,sizeof(*old));snprintf(old->key,sizeof(old->key),"%s",key);
    return old;
}
static void farm_record(Farm *f,FarmMachine *u,int success,double now,const char *zone){
    cJSON *r=cJSON_CreateObject();char display[24]="—";struct tm local;int offset=0;
    if(now>1577836800&&desk_local_time(zone,(time_t)now,&local,&offset))strftime(display,sizeof(display),"%m-%d %H:%M",&local);
    text(r,"date",display);text(r,"key",u->key);text(r,"title",u->title);
    cJSON_AddNumberToObject(r,"endedAt",now);
    if(u->task>0)cJSON_AddNumberToObject(r,"taskId",u->task);
    cJSON_AddBoolToObject(r,"success",success);
    if(u->elapsed>=0)cJSON_AddNumberToObject(r,"elapsed",u->elapsed);
    else if(now>=u->start&&now-u->start<31536000){
        cJSON_AddNumberToObject(r,"elapsed",now-u->start);
        if(u->partial)cJSON_AddTrueToObject(r,"partial");
    }
    if(u->grams>=0)cJSON_AddNumberToObject(r,"grams",u->grams);
    if(u->mm>=0)cJSON_AddNumberToObject(r,"mm",u->mm);
    cJSON_InsertItemInArray(f->history,0,r);
    if(cJSON_GetArraySize(f->history)>FARM_HISTORY)cJSON_DeleteItemFromArray(f->history,FARM_HISTORY);
    f->dirty=1;
}
static const char *farm_step(Farm *f,FarmMachine *u,const cJSON *s,double now,int target,const char *zone){
    const char *state=dj_str(s,"state","unknown"),*title=dj_str(s,"jobName",""),*issue=dj_str(s,"issue","");
    const char *notice=NULL;
    double task=dj_num(s,"taskId",0),subtask=dj_num(s,"subtaskId",0),bed=dj_num(dj_get(s,"bed"),"actual",-100);
    int done=!strcmp(state,"complete"),active=!strcmp(state,"printing")||!strcmp(state,"paused");
    int stopped=!strcmp(state,"error")||!strcmp(state,"cancelled")||!strcmp(state,"idle");
    if(!*issue&&!strcmp(state,"paused"))issue="暂停";
    if(!*issue&&!strcmp(state,"error"))issue="故障";
    if(*issue&&strcmp(issue,u->last_issue))notice=!strcmp(issue,"断料")?"打印机断料":!strcmp(issue,"暂停")?"打印已暂停":"打印机故障";
    snprintf(u->last_issue,sizeof(u->last_issue),"%s",issue);
    int replaced=u->active&&((u->task>0&&task>0&&task!=u->task)||
        (u->subtask>0&&subtask>0&&u->subtask!=subtask)||
        ((!u->task||!task)&&*title&&*u->title&&strcmp(title,u->title)));
    if(replaced&&(active||done)){
        /* A changed job is not a known failure. The missed result is unknown. */
        u->active=0;u->cooling=0;u->armed=0;
    }
    if(active&&!u->active){
        u->active=1;u->cooling=u->armed=0;u->start=now;u->task=task;u->title[0]=0;
        u->elapsed=u->grams=u->mm=-1;u->subtask=subtask;u->plate=1;
        u->material_attempts=0;u->material_after=desk_millis()+3500;
        u->partial=dj_num(s,"progress",1)>0;
    }
    if(u->active){
        if(*title&&clean(title,256))snprintf(u->title,sizeof(u->title),"%s",title);
        if(task>0)u->task=task;
        if(subtask>0)u->subtask=subtask;
        u->plate=(unsigned)dj_num(s,"plateIndex",u->plate);
        double start=dj_num(s,"startEpoch",0);
        if(start>0&&start<=now&&now-start<31536000){u->start=start;u->partial=0;}
        u->grams=dj_num(s,"filamentGrams",u->grams);u->mm=dj_num(s,"filamentMm",u->mm);
        double elapsed=dj_num(s,"elapsedSeconds",-1);if(elapsed>=0&&elapsed>u->elapsed)u->elapsed=elapsed;
        if(bed>target)u->armed=1;
        if(done||stopped){
            farm_record(f,u,done,now,zone);
            u->active=0;u->cooling=done&&target>0;
            if(!done)notice=!strcmp(state,"error")?"打印故障中止":"打印已中止";
        }
    }
    if(!target)u->cooling=u->armed=0;
    if(u->cooling&&bed>target)u->armed=1;
    if(u->cooling&&u->armed&&bed>=0&&bed<=target){u->cooling=0;notice="热床已冷却，可取件";}
    return notice;
}
static int farm_live(const cJSON *s){
    return !dj_bool(s,"stale",1)&&!strcmp(dj_str(s,"connection",""),"online");
}
static const cJSON *farm_cloud_rows(Printers *p){
#if defined(DESK_WITH_CURL) && !defined(_WIN32)
    if(p->cloud)return dj_get(p->cloud->public_view,"devices");
#else
    (void)p;
#endif
    return NULL;
}
static void farm_update(Desk *d,Printers *p,DeskCard *card){
    const cJSON *sources[]={dj_get(p->published,"printers"),farm_cloud_rows(p)};
    const cJSON *prefs=card?card->state:NULL;
    const char *zone=dj_str(d->settings,"timeZone","UTC");
    Farm *f=&p->farm;
    char seen[FARM_MAX][72];unsigned count=0;
    for(int j=0;j<2;j++){
        for(const cJSON *row=sources[j]?sources[j]->child:NULL;row&&count<FARM_MAX;row=row->next){
            const cJSON *pr=dj_get(row,"profile"),*s=dj_get(row,"status");
            if(!farm_live(s))continue;
            char key[72];farm_key(pr,key);
            unsigned i=0;for(;i<count;i++)if(!strcmp(seen[i],key))break;
            if(i<count)continue;
            strcpy(seen[count++],key);
            FarmMachine *u=farm_find(f,key);u->seen=desk_millis()+1;
            const char *stamp=dj_str(s,"updatedAt","");
            if(*stamp&&strcmp(stamp,u->stamp)<0)continue;
            snprintf(u->stamp,sizeof(u->stamp),"%.31s",stamp);
            int temp=(int)dj_num(dj_get(prefs,"cool"),key,0);
            if(temp<30||temp>50||temp%5)temp=0;
#if defined(DESK_WITH_CURL) && !defined(_WIN32)
            const cJSON *task=cloud_task(p,dj_str(pr,"serial",""),s);
            if(task&&u->active&&(!u->task||dj_num(s,"taskId",0)==u->task)&&(!u->subtask||dj_num(s,"subtaskId",0)==u->subtask))u->grams=dj_num(task,"grams",u->grams);
#endif
            const char *notice=farm_step(f,u,s,(double)time(NULL),temp,zone);
            const char *mode=dj_str(dj_get(prefs,"alerts"),key,"sound");
            if(notice&&(strcmp(mode,"off")||!strcmp(notice,"热床已冷却，可取件"))){
                char body[420];snprintf(body,sizeof(body),"%s%s%s",dj_str(pr,"name","打印机"),*u->title?" · ":"",u->title);
                desk_notify_from(d,DSC_MSG_PRINTER,notice,body,!strcmp(mode,"sound"));
            }
        }
    }
    if(f->dirty){cJSON_Delete(f->pending);f->pending=dj_clone(f->history);f->dirty=0;}
}
