/* Keep only a bounded sample window. We expose measured rates for one named
 * interface, never a sum of a bridge, its ports and its virtual guests. */
static double percent(double amount,double total){return fmin(100,fmax(0,100.0*amount/total));}
static void trace(cJSON *out,const cJSON *last,const char *key,double value){
    cJSON *items=cJSON_AddArrayToObject(out,key),*old=dj_get(last,key),*point;
    int skip=cJSON_GetArraySize(old)-29;
    cJSON_ArrayForEach(point,old)if(skip--<=0&&cJSON_IsNumber(point))cJSON_AddItemToArray(items,dj_clone(point));
    cJSON_AddItemToArray(items,cJSON_CreateNumber(value));
}
typedef struct { char name[32]; double rx,tx; } LinkPort;
static LinkPort *match_port(LinkPort *ports,int *count,const char *labels){
    const char *s=strstr(labels,"device=\"");if(!s)return NULL;
    s+=8;const char *end=strchr(s,'"');if(!end||end==s||end-s>=32)return NULL;
    char name[32];memcpy(name,s,end-s);name[end-s]=0;
    if(eq(name,"lo")||starts(name,"veth")||starts(name,"docker")||starts(name,"br-")||!safe_text(name,31))return NULL;
    for(int i=0;i<*count;i++)if(eq(ports[i].name,name))return ports+i;
    if(*count>=32)return NULL;
    LinkPort *p=ports+(*count)++;strcpy(p->name,name);p->rx=p->tx=-1;return p;
}
static void port_stats(cJSON *out,const cJSON *last,LinkPort *ports,int count,double stamp){
    LinkPort *best=NULL;
    for(int i=0;i<count;i++){
        LinkPort *p=ports+i;if(p->rx<0||p->tx<0)continue;
        if(!best||p->rx+p->tx>best->rx+best->tx)best=p;
    }
    if(!best)return;
    int remote=stamp>=0;
    if(!remote)stamp=desk_millis()/1000.0;
    cJSON_AddStringToObject(out,"interface",best->name);
    cJSON_AddNumberToObject(out,"_stamp",stamp);cJSON_AddBoolToObject(out,"_remote",remote);
    cJSON_AddNumberToObject(out,"_rx",best->rx);cJSON_AddNumberToObject(out,"_tx",best->tx);
    double dt=stamp-dj_num(last,"_stamp",stamp),rx=dj_num(last,"_rx",-1),tx=dj_num(last,"_tx",-1);
    if(!eq(dj_str(last,"interface",""),best->name)||dj_bool(last,"_remote",0)!=remote||
       dt<0.25||dt>300||rx<0||tx<0||rx>best->rx||tx>best->tx)return;
    rx=(best->rx-rx)/dt;tx=(best->tx-tx)/dt;
    cJSON_AddNumberToObject(out,"rxBps",rx);cJSON_AddNumberToObject(out,"txBps",tx);
    trace(out,last,"rxHistory",rx);trace(out,last,"txHistory",tx);
}
cJSON *desk_links_metrics(char *text,const char *mount,const cJSON *last){
    double idle=0,total=0,mem=-1,avail=-1,fs=-1,freefs=-1,boot=-1,stamp=-1,load[3]={-1,-1,-1};
    LinkPort ports[32];int count=0,cores=0;
    char match[128];snprintf(match,sizeof(match),"mountpoint=\"%s\"",mount);
    for(char *line=text;line&&*line;){
        char *eol=strchr(line,'\n'),*cur=line;if(eol)*eol=0;line=eol?eol+1:NULL;
        if(!starts(cur,"node_"))continue;
        char *pos=strpbrk(cur,"{ \t");if(!pos)continue;
        char *labels=*pos=='{'?pos+1:NULL,*start=labels?strrchr(pos,'}'):pos;
        if(!start||(labels&&!isspace((unsigned char)start[1])))continue;
        *pos=0;*start=0;char *end=NULL;double value=strtod(start+1,&end);
        if(end==start+1||(*end&&!isspace((unsigned char)*end))||!isfinite(value)||value<0||value>1e22)continue;
        if(eq(cur,"node_cpu_seconds_total")&&labels){
            if(strstr(labels,"mode=\"guest")||!strstr(labels,"mode=\""))continue;
            total+=value;
            if(strstr(labels,"mode=\"idle\"")){idle+=value;cores++;}
        }else if(eq(cur,"node_memory_MemTotal_bytes"))mem=value;
        else if(eq(cur,"node_memory_MemAvailable_bytes"))avail=value;
        else if(eq(cur,"node_boot_time_seconds"))boot=value;
        else if(eq(cur,"node_time_seconds"))stamp=value;
        else if(eq(cur,"node_load1"))load[0]=value;
        else if(eq(cur,"node_load5"))load[1]=value;
        else if(eq(cur,"node_load15"))load[2]=value;
        else if(labels&&(eq(cur,"node_network_receive_bytes_total")||eq(cur,"node_network_transmit_bytes_total"))){
            LinkPort *p=match_port(ports,&count,labels);if(!p)continue;
            if(eq(cur,"node_network_receive_bytes_total"))p->rx=value;else p->tx=value;
        }else if(labels&&strstr(labels,match)){
            if(eq(cur,"node_filesystem_size_bytes"))fs=value;
            if(eq(cur,"node_filesystem_avail_bytes"))freefs=value;
        }
    }
    if(!cores&&mem<=0&&fs<=0&&!count)return NULL;
    if(dj_num(last,"_boot",-1)!=boot)last=NULL;
    cJSON *a=cJSON_CreateObject();
    if(cores){
        cJSON_AddNumberToObject(a,"cores",cores);cJSON_AddNumberToObject(a,"_idle",idle);cJSON_AddNumberToObject(a,"_total",total);
        double t=total-dj_num(last,"_total",total),i=idle-dj_num(last,"_idle",idle);
        if(dj_num(last,"cores",0)==cores&&t>0&&i>=0&&i<=t){
            double busy=percent(t-i,t);cJSON_AddNumberToObject(a,"cpu",busy);trace(a,last,"history",busy);
        }
    }
    if(mem>0&&avail>=0&&avail<=mem){
        cJSON_AddNumberToObject(a,"ramGiB",mem/1073741824.0);cJSON_AddNumberToObject(a,"availableGiB",avail/1073741824.0);
        double used=percent(mem-avail,mem);cJSON_AddNumberToObject(a,"memory",used);trace(a,last,"memoryHistory",used);
    }
    if(fs>0&&freefs>=0&&freefs<=fs){
        cJSON_AddNumberToObject(a,"freeGiB",freefs/1073741824.0);cJSON_AddNumberToObject(a,"diskGiB",fs/1073741824.0);
        cJSON_AddNumberToObject(a,"disk",percent(fs-freefs,fs));
    }
    if(boot>=0){cJSON_AddNumberToObject(a,"_boot",boot);if(stamp>=boot)cJSON_AddNumberToObject(a,"uptime",stamp-boot);}
    const char *names[]={"load1","load5","load15"};
    for(int i=0;i<3;i++)if(load[i]>=0)cJSON_AddNumberToObject(a,names[i],load[i]);
    port_stats(a,last,ports,count,stamp);
    return a;
}
static int64_t github_utc(const char *s){
    int y,m,d,h,i,sec;char tail;
    if(strlen(s)!=20||sscanf(s,"%4d-%2d-%2dT%2d:%2d:%2d%c",&y,&m,&d,&h,&i,&sec,&tail)!=7||tail!='Z'||y<1970||y>2200||m<1||m>12||d<1||d>31||h<0||h>23||i<0||i>59||sec<0||sec>60)return 0;
    static const int days[]={0,31,59,90,120,151,181,212,243,273,304,334};
    int n=y-1,leap=y%4==0&&(y%100!=0||y%400==0);
    int span=(y-1970)*365+n/4-n/100+n/400-477+days[m-1]+(m>2&&leap)+d-1;
    return (int64_t)span*86400+h*3600+i*60+sec;
}
/* Keep UI-safe fields only. GitHub's compact payload may omit a subject,
 * number or SHA; the corresponding detail is absent in that case. */
static void short_field(cJSON *dst,const char *key,const char *src,size_t limit){
    if(!safe_text(src,4096)||limit>240)return;
    if(strlen(src)<=limit){cJSON_AddStringToObject(dst,key,src);return;}
    while(limit>0&&((unsigned char)src[limit]&0xc0)==0x80)limit--;
    char temp[244];memcpy(temp,src,limit);strcpy(temp+limit,"…");cJSON_AddStringToObject(dst,key,temp);
}
static void git_extra(cJSON *a,const char *kind,const cJSON *payload){
    const cJSON *issue=dj_get(payload,"issue"),*pr=dj_get(payload,"pull_request"),*release=dj_get(payload,"release");
    const char *ref=dj_str(payload,"ref",""),*head=dj_str(payload,"head",""),*subject=dj_str(issue,"title",dj_str(pr,"title",dj_str(release,"name","")));
    double number=dj_num(payload,"number",dj_num(issue,"number",dj_num(pr,"number",-1)));
    if(chars(kind,48,"_"))cJSON_AddStringToObject(a,"kind",kind);
    if(number>=1&&number<=1e10&&number==floor(number))cJSON_AddNumberToObject(a,"number",number);
    if(starts(ref,"refs/heads/"))ref+=11;
    else if(starts(ref,"refs/tags/"))ref+=10;
    if(!*ref)ref=dj_str(release,"tag_name",dj_str(dj_get(pr,"head"),"ref",""));
    short_field(a,"ref",ref,100);short_field(a,"subject",subject,192);
    if(strlen(head)>=7&&strspn(head,"0123456789abcdefABCDEF")==strlen(head)){
        char sha[8];memcpy(sha,head,7);sha[7]=0;cJSON_AddStringToObject(a,"sha",sha);
    }
}
cJSON *desk_links_events(const cJSON *array){
    if(!cJSON_IsArray(array))return NULL;
    const cJSON *e;cJSON *out=cJSON_CreateObject(),*items=cJSON_AddArrayToObject(out,"items");
    cJSON_ArrayForEach(e,array){
        const char *repo=dj_str(dj_get(e,"repo"),"name",""),*kind=dj_str(e,"type",""),*label="更新";
        int64_t at=github_utc(dj_str(e,"created_at",""));if(!at||!*kind||!repo_name(repo))continue;
        int important=0;
        if(eq(kind,"PushEvent"))label="推送";
        else if(eq(kind,"PullRequestEvent")){
            const cJSON *payload=dj_get(e,"payload");const char *action=dj_str(payload,"action","");
            label=dj_bool(dj_get(payload,"pull_request"),"merged",0)?"合并 PR":eq(action,"closed")?"关闭 PR":eq(action,"opened")?"新建 PR":"更新 PR";important=1;
        }else if(eq(kind,"IssuesEvent"))label="议题";
        else if(eq(kind,"IssueCommentEvent"))label="评论";
        else if(starts(kind,"PullRequestReview"))label="评审";
        else if(eq(kind,"WatchEvent"))label="收藏";
        else if(eq(kind,"CreateEvent"))label="创建";
        else if(eq(kind,"ForkEvent"))label="派生";
        else if(eq(kind,"ReleaseEvent")){label="发布";important=1;}
        else if(eq(kind,"DeleteEvent"))label="删除";
        cJSON *a=cJSON_CreateObject();cJSON_AddItemToArray(items,a);
        cJSON_AddStringToObject(a,"repo",repo);cJSON_AddStringToObject(a,"label",label);
        cJSON_AddNumberToObject(a,"time",(double)at);cJSON_AddBoolToObject(a,"important",important);
        git_extra(a,kind,dj_get(e,"payload"));
        if(cJSON_GetArraySize(items)==24)break;
    }
    return out;
}
static cJSON *home_projection(const char *id,const cJSON *entity){
    cJSON *a=cJSON_CreateObject(),*attr=dj_get(entity,"attributes");
    const char *name=dj_str(attr,"friendly_name",id),*unit=dj_str(attr,"unit_of_measurement",""),*state=dj_str(entity,"state","unavailable");
    int kind=entity_kind(id),known=eq(state,"on")||eq(state,"off");char text[128];
    if(!safe_text(state,60))state="unavailable";
    int live=*state&&!eq(state,"unavailable")&&!eq(state,"unknown")&&(kind==3||known);
    double brightness=dj_num(attr,"brightness",-1);
    int dimmer=kind==2&&brightness>=0&&brightness<=255&&eq(state,"on");
    cJSON_AddStringToObject(a,"id",id);cJSON_AddStringToObject(a,"name",safe_text(name,80)?name:id);
    cJSON_AddStringToObject(a,"state",state);cJSON_AddBoolToObject(a,"control",kind==1||kind==2);
    cJSON_AddBoolToObject(a,"available",live);cJSON_AddBoolToObject(a,"dimmer",dimmer);
    const char *cls=dj_str(attr,"device_class",""),*changed=dj_str(entity,"last_changed","");
    if(chars(cls,40,"_"))cJSON_AddStringToObject(a,"class",cls);
    if(safe_text(unit,20))cJSON_AddStringToObject(a,"unit",unit);
    if(live&&(starts(id,"sensor.")||starts(id,"number."))){
        char *end=NULL;double val=strtod(state,&end);
        if(end!=state&&!*end&&isfinite(val)&&fabs(val)<1e12)cJSON_AddNumberToObject(a,"numeric",val);
    }
    if(strlen(changed)>=20){
        const char *tail=changed+19;
        if(*tail=='.'){tail++;while(isdigit((unsigned char)*tail))tail++;}
        if(eq(tail,"Z")||eq(tail,"+00:00")){
            char stamp[21];memcpy(stamp,changed,19);stamp[19]='Z';stamp[20]=0;
            int64_t time=github_utc(stamp);if(time)cJSON_AddNumberToObject(a,"changedAt",(double)time);
        }
    }
    if(live&&starts(id,"climate.")){
        double t=dj_num(attr,"current_temperature",-999),target=dj_num(attr,"temperature",-999);
        if(t>-100&&t<250)cJSON_AddNumberToObject(a,"current",t);
        if(target>-100&&target<250)cJSON_AddNumberToObject(a,"target",target);
    }
    if(live&&starts(id,"cover.")){
        double level=dj_num(attr,"current_position",-1);
        if(level>=0&&level<=100)cJSON_AddNumberToObject(a,"position",level);
    }
    if(live&&starts(id,"humidifier.")){
        double humidity=dj_num(attr,"current_humidity",-1);
        if(humidity>=0&&humidity<=100)cJSON_AddNumberToObject(a,"humidity",humidity);
    }
    if(live&&starts(id,"fan.")){
        double speed=dj_num(attr,"percentage",-1);
        if(speed>=0&&speed<=100)cJSON_AddNumberToObject(a,"speed",speed);
    }
    if(dimmer){cJSON_AddNumberToObject(a,"brightness",brightness);snprintf(text,sizeof(text),"已开  %.0f%%",100*brightness/255);}
    else if(known)snprintf(text,sizeof(text),"%s",eq(state,"on")?"开":"关");
    else snprintf(text,sizeof(text),"%s%s%s",state,safe_text(unit,20)?" ":"",safe_text(unit,20)?unit:"");
    cJSON_AddStringToObject(a,"display",text);return a;
}
cJSON *desk_links_entities(const cJSON *array,const cJSON *ids){
    if(!cJSON_IsArray(array)||!cJSON_IsArray(ids))return NULL;
    cJSON *out=cJSON_CreateObject(),*items=cJSON_AddArrayToObject(out,"items");const cJSON *id,*entry;
    cJSON_ArrayForEach(id,ids){
        if(!cJSON_IsString(id)||!entity_kind(id->valuestring))continue;
        cJSON_ArrayForEach(entry,array)if(eq(id->valuestring,dj_str(entry,"entity_id","")))break;
        cJSON_AddItemToArray(items,home_projection(id->valuestring,entry));
    }
    return out;
}

/* Keep the history on the board; order changes must never swap sensor data. */
static void sensor_history(cJSON *next,const cJSON *last){
    cJSON *item,*old;
    cJSON_ArrayForEach(item,dj_get(next,"items")){
        if(!dj_get(item,"numeric"))continue;
        cJSON_ArrayForEach(old,dj_get(last,"items")){
            if(eq(dj_str(old,"id",""),dj_str(item,"id",""))&&eq(dj_str(old,"unit",""),dj_str(item,"unit",""))&&
               eq(dj_str(old,"class",""),dj_str(item,"class","")))break;
        }
        trace(item,old,"history",dj_num(item,"numeric",0));
    }
}

/* One physical entity, one observation. Label/room edits cannot change the
 * target used for a service call. Apply view preferences to copies only. */
static int home_readonly(const cJSON *cfg,const char *id){
    return dj_bool(dj_get(dj_get(cfg,"options"),id),"readOnly",0);
}
static void apply_home_preferences(cJSON *out,const cJSON *cfg){
    cJSON *item;
    cJSON_ArrayForEach(item,dj_get(out,"items")){
        const char *id=dj_str(item,"id","");
        cJSON *o=dj_get(dj_get(cfg,"options"),id);if(!o)continue;
        if(dj_get(o,"alias"))dj_set(item,"name",dj_clone(dj_get(o,"alias")));
        const char *labels[]={"room","icon","favorite","readOnly"};
        for(size_t k=0;k<sizeof(labels)/sizeof(*labels);k++)if(dj_get(o,labels[k]))dj_set(item,labels[k],dj_clone(dj_get(o,labels[k])));
        if(home_readonly(cfg,id)){
            dj_set(item,"control",cJSON_CreateBool(0));dj_set(item,"dimmer",cJSON_CreateBool(0));
        }
    }
}
