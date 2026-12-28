/* A dynamic slot owns a stable place in the grid. It never mutates card order
 * or activeCardId on a background update. Alerts sort first, then user order. */
static cJSON *candidate(Desk *d,const char *key,const char *title,const char *value,const char *line,int alert,double progress){
    cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"key",key);
    cJSON_AddStringToObject(v,"title",title);cJSON_AddStringToObject(v,"value",value);cJSON_AddStringToObject(v,"line",line);
    cJSON_AddBoolToObject(v,"alert",alert);if(progress>=0)cJSON_AddNumberToObject(v,"progress",fmin(100,progress));
    cJSON_AddBoolToObject(v,"open",enabled(d,eq(key,"timer")?"clock":key));return v;
}
static cJSON *slot_printer(Desk *d){
    if(!d->printers||!enabled(d,"printers"))return NULL;
    cJSON *v=desk_printer_card_snapshot(d),*cloud=dj_get(v,"cloud"),*r,*best=NULL;int rank=0;
    for(int i=0;i<2;i++){
        if(i&&!dj_bool(cloud,"loggedIn",0))continue;
        cJSON *rows=i?dj_get(cloud,"devices"):dj_get(v,"printers");
        cJSON_ArrayForEach(r,rows){
            cJSON *s=dj_get(r,"status");const char *state=dj_str(s,"state","");
            if(!eq(dj_str(s,"connection",""),"online")||dj_bool(s,"stale",0))continue;
            int score=eq(state,"failed")||eq(state,"error")?3:eq(state,"paused")?2:eq(state,"printing")?1:0;
            if(score>rank){rank=score;best=r;}
        }
    }
    cJSON *item=NULL;
    if(best){
        const char *name=dj_str(dj_get(best,"profile"),"name","3D 打印机");
        double pct=dj_num(dj_get(best,"status"),"progress",-1);char text[64];
        if(rank==1&&pct>=0)snprintf(text,sizeof(text),"%.0f%%",pct);
        else snprintf(text,sizeof(text),"%s",rank==3?"打印异常":rank==2?"已暂停":"打印中");
        item=candidate(d,"printers","3D 打印",text,name,rank>1,pct);
        const cJSON *status=dj_get(best,"status");
        short_field(item,"job",dj_str(status,"jobName",""),128);
        const char *fields[]={"currentLayer","totalLayers","remainingSeconds"};
        for(int n=0;n<3;n++){
            double value=dj_num(status,fields[n],-1);if(value>=0)cJSON_AddNumberToObject(item,fields[n],value);
        }
        const char *temps[]={"nozzle","bed"};
        for(int n=0;n<2;n++){
            double value=dj_num(dj_get(status,temps[n]),"actual",-1);if(value>=0)cJSON_AddNumberToObject(item,temps[n],value);
        }
    }
    cJSON_Delete(v);return item;
}
static cJSON *slot_server(Desk *d,uint64_t now){
    Links *l=d->links;int count=0,best=0; cJSON *item=NULL;
    for(int i=FEED_NODE;i<FEED_COUNT;i++){
        Feed *f=&l->feed[i];const cJSON *v=config_for(l,i);if(!v)continue;
        int offline=f->failures>=2;
        if(!offline&&stale(f,i,now))continue;
        const char *name=dj_str(v,"name","");
        double disk=dj_num(f->data,"disk",-1),mem=dj_num(f->data,"memory",-1),cpu=dj_num(f->data,"cpu",-1);
        double use=fmax(fmax(disk,mem),cpu);
        if(!offline&&use<90)continue;
        count++;
        int rank=offline?101:(int)use;
        if(rank<=best)continue;
        best=rank;char text[64];
        if(offline)snprintf(text,sizeof(text),"主机离线");
        else snprintf(text,sizeof(text),"%s %.0f%%",disk==use?"磁盘":mem==use?"内存":"CPU",use);
        cJSON_Delete(item);item=candidate(d,"servers","服务器与 NAS",text,name,1,offline?-1:use);
        if(!offline){
            const char *keys[]={"history","disk","cpu","memory"};
            for(int k=0;k<4;k++)if(dj_get(f->data,keys[k]))cJSON_AddItemToObject(item,keys[k],dj_clone(dj_get(f->data,keys[k])));
        }
        short_field(item,"via",ssh_config(v)?"SSH":"Exporter",16);
    }
    if(item)cJSON_AddNumberToObject(item,"affected",count);
    return item;
}
static cJSON *slot_timer(Desk *d,const char *zone,time_t wall,uint64_t now){
    if(!d->clock)return NULL;
    cJSON *v=desk_clock_snapshot(d->clock,now,(int64_t)wall,zone),*timer=dj_get(v,"timer"),*item=NULL;
    if(eq(dj_str(timer,"state",""),"running")){
        int seconds=(int)ceil(dj_num(timer,"remainingMs",0)/1000.0);char text[40];
        snprintf(text,sizeof(text),"%02d:%02d:%02d",seconds/3600,seconds/60%60,seconds%60);
        const char *label=dj_str(timer,"label","");double total=dj_num(timer,"durationSeconds",0);
        item=candidate(d,"timer","定时器",text,*label?label:"剩余时间",0,total>0?percent(total-seconds,total):-1);
        cJSON_AddNumberToObject(item,"durationSeconds",total);cJSON_AddNumberToObject(item,"remainingSeconds",seconds);
    }
    cJSON_Delete(v);return item;
}
static cJSON *slot_source(Desk *d,const char *key,uint64_t now,time_t wall,const char *zone){
    if(eq(key,"timer"))return slot_timer(d,zone,wall,now);
    if(eq(key,"servers"))return slot_server(d,now);
    if(eq(key,"printers"))return slot_printer(d);
    if(eq(key,"github")){
        Feed *f=&d->links->feed[FEED_GIT];cJSON *item=cJSON_GetArrayItem(dj_get(f->data,"items"),0);
        double elapsed=(double)wall-dj_num(item,"time",0);
        if(!dj_get(f->data,"eventsError")&&!stale(f,FEED_GIT,now)&&item&&elapsed>=0&&elapsed<=3600){
            cJSON *v=candidate(d,key,"GitHub 动态",dj_str(item,"label",""),dj_str(item,"repo",""),0,-1);
            short_field(v,"subject",dj_str(item,"subject",dj_str(item,"ref","")),160);
            cJSON_AddNumberToObject(v,"time",dj_num(item,"time",0));return v;
        }
    }
    if(eq(key,"music")&&enabled(d,key)){
        cJSON *m=desk_music_snapshot(d),*item=NULL;
        if(dj_bool(m,"playing",0)){
            double length=dj_num(m,"durationMs",0),position=dj_num(m,"positionMs",-1);
            item=candidate(d,key,"正在播放",dj_str(m,"title","音乐"),dj_str(m,"artist",""),0,length>0&&position>=0?percent(position,length):-1);
            if(length>0)cJSON_AddNumberToObject(item,"durationSeconds",length/1000.0);
            if(position>=0)cJSON_AddNumberToObject(item,"positionSeconds",position/1000.0);
        }
        cJSON_Delete(m);return item;
    }
    return NULL;
}
static int slot_index(const cJSON *items,const char *key){
    const cJSON *item;int i=1;
    cJSON_ArrayForEach(item,items){if(eq(dj_str(item,"key",""),key))return i;i++;}
    return 0;
}
static void make_slot(Desk *d,uint64_t now){
    Links *l=d->links;const cJSON *prefs=dj_get(l->config,"smart-slot"),*src;
    const char *pin=dj_str(prefs,"pin",""),*zone=dj_str(d->settings,"timeZone","UTC");
    cJSON *v=cJSON_CreateObject(),*items=cJSON_AddArrayToObject(v,"items");int alerts=0,timer=0;
    time_t wall=time(NULL);struct tm local;char stamp[32]="--:--",date[48]="";
    if(desk_local_time(zone,wall,&local,NULL)){
        strftime(stamp,sizeof(stamp),"%H:%M",&local);
        snprintf(date,sizeof(date),"%04d 年 %02d 月 %02d 日",local.tm_year+1900,local.tm_mon+1,local.tm_mday);
    }
    cJSON *inactive=cJSON_AddObjectToObject(v,"inactive");
    cJSON_ArrayForEach(src,dj_get(prefs,"sources")){
        const char *source=src->valuestring;
        cJSON *item=slot_source(d,source,now,wall,zone);
        if(!item){
            const char *reason="暂无活动";
            if(eq(source,"printers"))reason=enabled(d,source)?"没有进行中的打印":"打印卡片未启用";
            else if(eq(source,"music"))reason=enabled(d,source)?"未播放":"音乐卡片未启用";
            else if(eq(source,"timer"))reason="没有进行中的计时";
            else if(eq(source,"servers"))reason=config_for(l,FEED_NODE)?"暂无告警":"未添加主机";
            else if(eq(source,"github"))reason=!config_for(l,FEED_GIT)?"未关联账号":stale(&l->feed[FEED_GIT],FEED_GIT,now)?"等待更新":"近一小时没有动态";
            cJSON_AddStringToObject(inactive,source,reason);continue;
        }
        if(eq(src->valuestring,"timer"))timer=1;
        if(dj_bool(item,"alert",0))cJSON_InsertItemInArray(items,alerts++,item);
        else cJSON_AddItemToArray(items,item);
    }
    cJSON_AddItemToArray(items,candidate(d,"clock","时钟",stamp,date,0,-1));
    int old=slot_index(items,l->chosen),selected=slot_index(items,pin);
    int viewing=d->focused&&eq(dj_str(d->settings,"activeCardId",""),"smart-slot");
    if(!selected){
        if(*pin)selected=slot_index(items,"clock");
        else if(old&&(viewing||(!alerts&&now<l->hold_until&&!eq(l->chosen,"clock"))))selected=old;
        else selected=1;
    }
    const char *key=dj_str(cJSON_GetArrayItem(items,selected-1),"key","clock");
    if(!eq(key,l->chosen)){
        snprintf(l->chosen,sizeof(l->chosen),"%s",key);
        l->hold_until=now+(uint64_t)dj_num(prefs,"hold",15)*1000;
    }
    cJSON_AddNumberToObject(v,"hold",dj_num(prefs,"hold",15));
    cJSON_AddStringToObject(v,"pin",pin);cJSON_AddNumberToObject(v,"alerts",alerts);
    if(dj_get(prefs,"sources"))cJSON_AddItemToObject(v,"sources",dj_clone(dj_get(prefs,"sources")));
    cJSON_AddNumberToObject(v,"selected",selected);cJSON_AddBoolToObject(v,"pinned",*pin!=0);
    if(*pin&&!eq(pin,key))cJSON_AddBoolToObject(v,"waiting",1);
    cJSON_Delete(l->slot);l->slot=v;l->slot_at=now+(timer?1000:4000);
}
