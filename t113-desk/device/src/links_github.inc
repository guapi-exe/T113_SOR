/* Public contribution grids are laid out by weekday, not by date. Do not infer
 * contributions from the much shorter timeline of public events. */
typedef struct { int day,month,date,level; char iso[11]; } GitDay;
static int day_order(const void *a,const void *b){return ((const GitDay*)a)->day-((const GitDay*)b)->day;}
static int tag_value(const char *p,const char *end,const char *attr,char *out,int size){
    size_t len=strlen(attr);
    for(;p<end;p++){
        if(*p!='d'||p+1>=end||!isspace((unsigned char)p[-1])||len>=(size_t)(end-p)||memcmp(p,attr,len))continue;
        const char *s=p+len;
        while(s<end&&isspace((unsigned char)*s))s++;
        if(s>=end||*s!='=')continue;
        do{s++;}while(s<end&&isspace((unsigned char)*s));
        if(s>=end||(*s!='"'&&*s!='\''))return 0;
        char quote=*s++;
        if(end-s<=size||s[size]!=quote)return 0;
        memcpy(out,s,size);out[size]=0;return 1;
    }
    return 0;
}
static int git_day(GitDay *d,const char *p,const char *end){
    char level[2],date[22];int year;
    if(!tag_value(p,end,"data-date",d->iso,10)||!tag_value(p,end,"data-level",level,1)||level[0]<'0'||level[0]>'4')return 0;
    for(int k=0;k<10;k++)if((k==4||k==7)?d->iso[k]!='-':!isdigit((unsigned char)d->iso[k]))return 0;
    if(sscanf(d->iso,"%4d-%2d-%2d",&year,&d->month,&d->date)!=3||year<2008||year>2200||d->month<1||d->month>12)return 0;
    static const int days[]={0,31,28,31,30,31,30,31,31,30,31,30,31};
    if(d->date<1||d->date>days[d->month]+(d->month==2&&year%4==0&&(year%100||year%400==0)))return 0;
    snprintf(date,sizeof(date),"%sT00:00:00Z",d->iso);
    d->day=(int)(github_utc(date)/86400);d->level=level[0]-'0';return 1;
}
static int git_total(const char *html){
    const char *p=strstr(html," contributions in the last year");
    if(!p)p=strstr(html," contribution in the last year");
    if(!p||p==html)return -1;
    const char *q=p;while(q>html&&(isdigit((unsigned char)q[-1])||q[-1]==','))q--;
    if(q==p||p-q>11||(q>html&&q[-1]!='>'&&!isspace((unsigned char)q[-1])))return -1;
    int n=0;for(;q<p;q++){if(*q!=','){if(n>9999999)return -1;n=n*10+*q-'0';}}
    return n;
}
cJSON *desk_links_calendar(const char *html){
    if(!html||strlen(html)>LINK_MAX_RESPONSE)return NULL;
    GitDay dates[378];int count=0;
    for(const char *p=html;(p=strstr(p,"<td"))!=NULL;){
        p+=3;if(!isspace((unsigned char)*p))continue;
        const char *end=strchr(p,'>');if(!end||end-p>2048)return NULL;
        char stamp[11];
        if(tag_value(p,end,"data-date",stamp,10)){
            if(count>=378||!git_day(&dates[count],p,end))return NULL;
            count++;
        }
        p=end+1;
    }
    if(count<350)return NULL; /* no partial graph on an error or challenge page */
    qsort(dates,count,sizeof(dates[0]),day_order);
    int end=dates[count-1].day,start=dates[0].day;
    if(end-start>377||end-start+1-count>7)return NULL;
    for(int i=1;i<count;i++)if(dates[i].day==dates[i-1].day)return NULL;
    if(end-start>365)start=end-365;
    int active=0,longest=0,streak=0,gaps=0,month=0,monthly=0,i=0;
    while(i<count&&dates[i].day<start)i++;
    cJSON *out=cJSON_CreateObject(),*days=cJSON_AddArrayToObject(out,"levels"),*months=cJSON_AddArrayToObject(out,"months"),*summary=NULL;
    cJSON_AddNumberToObject(out,"weekday",(start+4)%7); /* 1970-01-01 was a Thursday */
    cJSON_AddStringToObject(out,"first",dates[i].iso);cJSON_AddStringToObject(out,"last",dates[count-1].iso);
    for(int day=start;day<=end;day++){
        if(i>=count||dates[i].day!=day){cJSON_AddItemToArray(days,cJSON_CreateNumber(-1));streak=0;gaps++;continue;}
        GitDay *d=dates+i++;
        if(month!=d->month){
            if(summary)cJSON_AddNumberToObject(summary,"active",monthly);
            monthly=0;month=d->month;summary=cJSON_CreateObject();cJSON_AddItemToArray(months,summary);
            cJSON_AddNumberToObject(summary,"month",month);cJSON_AddNumberToObject(summary,"offset",day-start);
        }
        cJSON_AddItemToArray(days,cJSON_CreateNumber(d->level*0.25));
        if(d->level){monthly++;active++;if(++streak>longest)longest=streak;}else streak=0;
    }
    if(summary)cJSON_AddNumberToObject(summary,"active",monthly);
    int total=git_total(html);
    if(total>=active)cJSON_AddNumberToObject(out,"total",total);
    cJSON_AddNumberToObject(out,"active",active);cJSON_AddNumberToObject(out,"longest",longest);
    cJSON_AddNumberToObject(out,"streak",streak);cJSON_AddNumberToObject(out,"gaps",gaps);
    return out;
}
#if defined(_WIN32) || defined(DESK_WITH_CURL)
static cJSON *public_avatar(Job *j,double id){
    if(!(id>0&&id<=9007199254740991.0&&id==floor(id))||cancelled(j))return NULL;
    char url[128];Payload p={0};
    snprintf(url,sizeof(url),"https://avatars.githubusercontent.com/u/%.0f?s=96&v=4",id);
    int status=request_bytes(j,url,NULL,NULL,&p);
    uint16_t *pixels=status==200&&p.length>8&&p.length<=131072?desk_cover_decode((const uint8_t*)p.data,p.length,64,64):NULL;
    free(p.data);if(!pixels)return NULL;
    const char hex[]="0123456789abcdef";
    cJSON *parts=cJSON_CreateArray();
    for(int k=0;k<4;k++){
        char row[4097];
        for(int i=0;i<1024;i++)for(int b=0;b<4;b++)row[i*4+b]=hex[pixels[k*1024+i]>>(12-4*b)&15];
        row[4096]=0;cJSON_AddItemToArray(parts,cJSON_CreateString(row));
    }
    free(pixels);return parts;
}
static cJSON *public_profile(Job *j,const char *login){
    char url[160];snprintf(url,sizeof(url),"https://api.github.com/users/%s",login);
    cJSON *v=fetch_json(j,url);if(!v)return NULL;
    double id=dj_num(v,"id",0);
    if(id<=0||!cJSON_IsString(dj_get(v,"login"))){cJSON_Delete(v);return NULL;}
    cJSON *profile=cJSON_CreateObject();
    short_field(profile,"name",dj_str(v,"name",""),84);
    const char *fields[]={"public_repos","followers","following"};
    for(int i=0;i<3;i++){
        double n=dj_num(v,fields[i],-1);if(n>=0&&n<1e10&&n==floor(n))cJSON_AddNumberToObject(profile,fields[i],n);
    }
    cJSON_Delete(v);
    cJSON *avatar=public_avatar(j,id);
    if(!avatar&&dj_get(dj_get(j->previous,"profile"),"avatar"))avatar=dj_clone(dj_get(dj_get(j->previous,"profile"),"avatar"));
    if(avatar)cJSON_AddItemToObject(profile,"avatar",avatar);
    return profile;
}
/* Profile and calendar have their own expiry. A broken HTML grid or avatar
 * must not discard a good event list or erase an older successful sample. */
static void git_public(Job *j,const char *login,int profile){
    const char *key=profile?"profile":"calendar",*stamp=profile?"_profileAt":"_calendarAt",*error=profile?"profileError":"calendarError";
    const cJSON *old=dj_get(j->previous,key);double sampled=dj_num(j->previous,stamp,0),now=(double)desk_millis();
    cJSON *fresh=NULL;
    if(!old||sampled<=0||now<sampled||now-sampled>=(profile?21600000:3600000)){
        if(profile)fresh=public_profile(j,login);
        else{
            char url[160];snprintf(url,sizeof(url),"https://github.com/users/%s/contributions",login);
            char *html=fetch(j,url,NULL);fresh=desk_links_calendar(html);free(html);
        }
        if(!fresh)cJSON_AddStringToObject(j->output,error,j->failure?j->failure:"公开数据暂不可用");
        j->failure=NULL;
    }
    if(fresh||old){
        cJSON_AddItemToObject(j->output,key,fresh?fresh:dj_clone(old));
        cJSON_AddNumberToObject(j->output,stamp,fresh?now:sampled);
    }
}
#endif
