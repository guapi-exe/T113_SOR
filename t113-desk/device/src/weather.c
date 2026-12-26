/* Screen-owned weather. Only completed, validated snapshots cross into the UI.
 * The card can name a city, never a host, URL, file or HTTP header. */
#include "desk_weather.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#if defined(DESK_WITH_CURL) && !defined(_WIN32)
#include <curl/curl.h>
#include <pthread.h>

#define WX_LIMIT (240u * 1024u)
#define WX_INTERVAL 1800000u
#define WX_RETRY 180000u
#define WX_SEARCH 1
#define WX_LOCATE 2
#define WX_LOAD 3

typedef struct WxJob {
    int kind, done, cancel, saved;
    pthread_t thread;
    char text[97],file[DESK_PATH];
    cJSON *site,*result;
    const char *failure;
} WxJob;
typedef struct DeskWeather {
    WxJob *job;
    cJSON *data,*places;
    uint64_t deadline,last_manual;
    const char *notice;
    int stale;
} Weather;
typedef struct {char *buf;size_t length;} Response;

static int valid_name(const char *p){
    if(!p||!*p||strlen(p)>96)return 0;
    for(;*p;p++)if((unsigned char)*p<32)return 0;
    return 1;
}
static int valid_site(const cJSON *s){
    return valid_name(dj_str(s,"city",NULL))&&fabs(dj_num(s,"lat",999))<=90&&fabs(dj_num(s,"lon",999))<=180;
}
static cJSON *place(const char *city,const char *region,double lat,double lon,const char *method){
    if(!valid_name(city)||!isfinite(lat)||!isfinite(lon)||fabs(lat)>90||fabs(lon)>180)return NULL;
    cJSON *s=cJSON_CreateObject();cJSON_AddStringToObject(s,"city",city);
    if(valid_name(region))cJSON_AddStringToObject(s,"region",region);
    cJSON_AddNumberToObject(s,"lat",round(lat*1000)/1000);cJSON_AddNumberToObject(s,"lon",round(lon*1000)/1000);
    cJSON_AddStringToObject(s,"source",method);return s;
}
static size_t collect(char *data,size_t size,size_t n,void *ctx){
    Response *r=ctx;if(!size||n>(WX_LIMIT-r->length)/size)return 0;
    size_t len=size*n;char *p=realloc(r->buf,r->length+len+1);if(!p)return 0;
    memcpy(p+r->length,data,len);r->buf=p;r->length+=len;p[r->length]=0;return len;
}
static int progress(void *ctx,curl_off_t a,curl_off_t b,curl_off_t x,curl_off_t y){
    (void)a;(void)b;(void)x;(void)y;return __atomic_load_n(&((WxJob*)ctx)->cancel,__ATOMIC_ACQUIRE);
}
static cJSON *fetch(WxJob *j,const char *url){
    if(__atomic_load_n(&j->cancel,__ATOMIC_ACQUIRE))return NULL;
    CURL *c=curl_easy_init();if(!c)return NULL;
    Response r={0};long status=0;const char *ca=getenv("T113_DESK_CA_BUNDLE");
    curl_easy_setopt(c,CURLOPT_URL,url);curl_easy_setopt(c,CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(c,CURLOPT_SSL_VERIFYPEER,1L);curl_easy_setopt(c,CURLOPT_SSL_VERIFYHOST,2L);
    curl_easy_setopt(c,CURLOPT_CAINFO,ca&&*ca?ca:"/opt/dsc/assets/certs/cacert.pem");
    curl_easy_setopt(c,CURLOPT_USERAGENT,"DSC/" DESK_VERSION);
    curl_easy_setopt(c,CURLOPT_CONNECTTIMEOUT_MS,4500L);curl_easy_setopt(c,CURLOPT_TIMEOUT_MS,11500L);
    curl_easy_setopt(c,CURLOPT_WRITEFUNCTION,collect);curl_easy_setopt(c,CURLOPT_WRITEDATA,&r);
    curl_easy_setopt(c,CURLOPT_XFERINFOFUNCTION,progress);curl_easy_setopt(c,CURLOPT_XFERINFODATA,j);curl_easy_setopt(c,CURLOPT_NOPROGRESS,0L);
    CURLcode rc=curl_easy_perform(c);curl_easy_getinfo(c,CURLINFO_RESPONSE_CODE,&status);curl_easy_cleanup(c);
    cJSON *json=rc==CURLE_OK&&status==200?dj_parse(r.buf):NULL;free(r.buf);
    if(!cJSON_IsObject(json)||dj_bool(json,"error",0)){
        cJSON_Delete(json);j->failure=status==429?"请求过于频繁，请稍后再试":rc==CURLE_PEER_FAILED_VERIFICATION?"证书校验失败，请检查时间":"网络暂不可用，请稍后再试";return NULL;
    }
    return json;
}

static cJSON *search(WxJob *j){
    cJSON *list=cJSON_CreateArray(),*root=NULL;
    if(j->kind==WX_LOCATE){
        root=fetch(j,"https://ipwho.is/?fields=success,city,region,latitude,longitude");
        if(dj_bool(root,"success",0)){
            const char *city=dj_str(root,"city","");
            cJSON *s=place(city,dj_str(root,"region",""),dj_num(root,"latitude",999),dj_num(root,"longitude",999),"network");
            if(s)cJSON_AddItemToArray(list,s);
        }
    }else{
        char url[512];char *q=curl_easy_escape(NULL,j->text,0);
        if(q){snprintf(url,sizeof(url),"https://geocoding-api.open-meteo.com/v1/search?count=9&language=zh&name=%s",q);curl_free(q);root=fetch(j,url);}
        cJSON *row;cJSON_ArrayForEach(row,dj_get(root,"results")){
            if(cJSON_GetArraySize(list)>=9)break;
            char loc[128];const char *province=dj_str(row,"admin1","");
            snprintf(loc,sizeof(loc),"%s%s%s",province,*province?" · ":"",dj_str(row,"country",""));
            cJSON *s=place(dj_str(row,"name",""),loc,dj_num(row,"latitude",999),dj_num(row,"longitude",999),"manual");
            if(s)cJSON_AddItemToArray(list,s);
        }
    }
    cJSON_Delete(root);if(!list->child){if(!j->failure)j->failure=j->kind==WX_SEARCH?"未找到城市，请换用拼音":"无法识别位置，请手动选城";cJSON_Delete(list);return NULL;}
    return list;
}
static const struct {const char *key,*field;double scale;} fields[]={
    {"temp","temperature_2m",1},{"feels","apparent_temperature",1},{"code","weather_code",1},{"day","is_day",1},
    {"humidity","relative_humidity_2m",1},{"wind","wind_speed_10m",1},{"pressure","pressure_msl",1},
    {"gust","wind_gusts_10m",1},{"direction","wind_direction_10m",1},{"cloud","cloud_cover",1},
    {"dew","dew_point_2m",1},{"uv","uv_index",1},{"visibility","visibility",.001},{"pop","precipitation_probability",1},
    {"mm","precipitation",1},{"hi","temperature_2m_max",1},{"lo","temperature_2m_min",1},{"rain","precipitation_sum",1}
};
static void copy_fields(cJSON *out,const cJSON *in,int row,int from,int to){
    for(int k=from;k<to;k++){
        cJSON *x=dj_get(in,fields[k].field);if(row>=0)x=cJSON_GetArrayItem(x,row);
        if(cJSON_IsNumber(x)&&isfinite(x->valuedouble)&&fabs(x->valuedouble)<1e7)
            cJSON_AddNumberToObject(out,fields[k].key,round(x->valuedouble*fields[k].scale*10)*.1);
    }
}
static const char *str_at(const cJSON *obj,const char *key,int i){
    cJSON *s=cJSON_GetArrayItem(dj_get(obj,key),i);return cJSON_IsString(s)?s->valuestring:"";
}
static int stamp_valid(const char *stamp){return stamp&&strlen(stamp)==16&&stamp[4]=='-'&&stamp[7]=='-'&&stamp[10]=='T'&&stamp[13]==':';}
static int snapshot_ok(const cJSON *v){
    return valid_site(dj_get(v,"site"))&&stamp_valid(dj_str(v,"time",NULL))&&cJSON_IsNumber(dj_get(v,"temp"))&&
        cJSON_GetArraySize(dj_get(v,"hours"))==24&&cJSON_GetArraySize(dj_get(v,"days"))>=7&&cJSON_GetArraySize(dj_get(v,"days"))<=46&&
        dj_num(v,"index",-1)>=0&&dj_num(v,"index",-1)<=cJSON_GetArraySize(dj_get(v,"days"))-7;
}
static cJSON *weather_data(const cJSON *root,const cJSON *site){
    const cJSON *c=dj_get(root,"current"),*d=dj_get(root,"daily"),*h=dj_get(root,"hourly");const char *now=dj_str(c,"time","");
    if(!stamp_valid(now))return NULL;
    cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"time",now);cJSON_AddItemToObject(v,"site",dj_clone(site));
    cJSON_AddNumberToObject(v,"savedAt",(double)time(NULL));copy_fields(v,c,-1,0,10);
    cJSON *days=cJSON_AddArrayToObject(v,"days"),*hours=cJSON_AddArrayToObject(v,"hours");
    int len=cJSON_GetArraySize(dj_get(d,"time"));if(len>46)goto reject;
    for(int i=0;i<len;i++){
        const char *date=str_at(d,"time",i);if(strlen(date)!=10||date[4]!='-'||date[7]!='-')goto reject;
        cJSON *item=cJSON_CreateObject();cJSON_AddItemToArray(days,item);cJSON_AddStringToObject(item,"date",date);
        copy_fields(item,d,i,2,3);copy_fields(item,d,i,15,18);
        if(!strncmp(date,now,10)){
            cJSON_AddNumberToObject(v,"index",i);const char *rise=str_at(d,"sunrise",i),*set=str_at(d,"sunset",i);
            if(stamp_valid(rise))cJSON_AddStringToObject(v,"rise",rise+11);
            if(stamp_valid(set))cJSON_AddStringToObject(v,"set",set+11);
        }
    }
    int start=0;cJSON *t;cJSON_ArrayForEach(t,dj_get(h,"time")){
        if(cJSON_IsString(t)&&!strncmp(t->valuestring,now,13))break;
        if(++start>1199)goto reject;
    }
    if(!t)goto reject;
    copy_fields(v,h,start,10,14);
    for(int i=start;i<start+24;i++){
        const char *when=str_at(h,"time",i);if(!stamp_valid(when))goto reject;
        cJSON *item=cJSON_CreateObject();cJSON_AddItemToArray(hours,item);cJSON_AddStringToObject(item,"time",when+11);
        copy_fields(item,h,i,0,7);copy_fields(item,h,i,13,15);
    }
    if(snapshot_ok(v))return v;
reject:cJSON_Delete(v);return NULL;
}
static cJSON *load(WxJob *j){
    char q[140],url[900];snprintf(q,sizeof(q),"latitude=%.3f&longitude=%.3f&timezone=auto",dj_num(j->site,"lat",0),dj_num(j->site,"lon",0));
    snprintf(url,sizeof(url),"https://api.open-meteo.com/v1/forecast?%s&forecast_days=14&past_days=31&forecast_hours=26"
        "&current=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m,is_day,pressure_msl,wind_gusts_10m,wind_direction_10m,cloud_cover"
        "&hourly=temperature_2m,relative_humidity_2m,apparent_temperature,weather_code,wind_speed_10m,is_day,pressure_msl,dew_point_2m,visibility,uv_index,precipitation_probability,precipitation"
        "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset,precipitation_sum",q);
    cJSON *root=fetch(j,url);if(!root)return NULL;
    cJSON *v=weather_data(root,j->site);cJSON_Delete(root);
    if(!v){j->failure="天气数据不完整，请稍后重试";return NULL;}
    snprintf(url,sizeof(url),"https://air-quality-api.open-meteo.com/v1/air-quality?%s&current=us_aqi",q);
    root=fetch(j,url);double aq=dj_num(dj_get(root,"current"),"us_aqi",-1);cJSON_Delete(root);
    if(aq>=0&&aq<=1000)cJSON_AddNumberToObject(v,"aqi",aq);
    j->failure=NULL;return v;
}

static void *worker(void *arg){
    WxJob *j=arg;
    j->result=j->kind==WX_LOAD?load(j):search(j);
    if(j->kind==WX_LOAD&&j->result&&!__atomic_load_n(&j->cancel,__ATOMIC_ACQUIRE)){
        char error[DESK_ERR];j->saved=desk_write_json(j->file,j->result,error);
    }
    __atomic_store_n(&j->done,1,__ATOMIC_RELEASE);return NULL;
}
static void release_job(WxJob *j){if(!j)return;cJSON_Delete(j->site);cJSON_Delete(j->result);free(j);}
static int queue(Desk *d,int kind,const char *query,const cJSON *site){
    Weather *w=d->weather;if(!w||w->job)return 409;
    WxJob *j=calloc(1,sizeof(*j));if(!j)return 503;
    j->kind=kind;if(site)j->site=dj_clone(site);
    if(query)snprintf(j->text,sizeof(j->text),"%s",query);
    snprintf(j->file,sizeof(j->file),"%s/weather-v1.json",d->state_dir);
    if(pthread_create(&j->thread,NULL,worker,j)!=0){release_job(j);w->notice="无法启动更新";return 503;}
    w->job=j;w->notice=NULL;
    if(kind!=WX_LOAD){cJSON_Delete(w->places);w->places=NULL;}
    return 202;
}
void desk_weather_init(Desk *d){
    if(d->weather)return;
    Weather *w=calloc(1,sizeof(*w));if(!w)return;
    if(curl_global_init(CURL_GLOBAL_DEFAULT)!=CURLE_OK){free(w);return;}
    d->weather=w;char path[DESK_PATH];snprintf(path,sizeof(path),"%s/weather-v1.json",d->state_dir);
    char *text=desk_read(path,65536);cJSON *v=dj_parse(text);free(text);
    if(snapshot_ok(v)){
        w->data=v;double age=difftime(time(NULL),(time_t)dj_num(v,"savedAt",0));w->stale=age<0||age>=1800;
        w->deadline=desk_millis()+(w->stale?1500:(uint64_t)((1800-age)*1000));
    }else cJSON_Delete(v);
}
void desk_weather_close(Desk *d){
    Weather *w=d->weather;if(!w)return;
    if(w->job){__atomic_store_n(&w->job->cancel,1,__ATOMIC_RELEASE);pthread_join(w->job->thread,NULL);release_job(w->job);}
    cJSON_Delete(w->data);cJSON_Delete(w->places);free(w);d->weather=NULL;curl_global_cleanup();
}
int desk_weather_tick(Desk *d){
    Weather *w=d->weather;if(!w)return 0;
    WxJob *j=w->job;uint64_t now=desk_millis();
    if(j){
        if(!__atomic_load_n(&j->done,__ATOMIC_ACQUIRE))return 0;
        pthread_join(j->thread,NULL);w->notice=j->failure;
        if(j->kind==WX_LOAD){
            if(j->result){
                cJSON_Delete(w->data);w->data=j->result;j->result=NULL;w->stale=0;
                w->deadline=now+WX_INTERVAL;if(!j->saved)w->notice="空间不足，未保存天气";
            }else if(w->data){w->stale=1;w->deadline=now+WX_RETRY;}
        }else{w->places=j->result;j->result=NULL;}
        w->job=NULL;release_job(j);return 1;
    }
    if(w->data&&now>=w->deadline){DeskCard *card=desk_find(d,"weather");
        if(card&&card->enabled){w->deadline=now+WX_RETRY;return queue(d,WX_LOAD,NULL,dj_get(w->data,"site"))==202;}
        w->deadline=now+30000;
    }
    return 0;
}
int desk_weather_request(Desk *d,const cJSON *cmd){
    Weather *w=d->weather;if(!w)return 503;
    const char *op=dj_str(cmd,"type","");uint64_t now=desk_millis();
    if(w->job)return 409;
    if(w->last_manual&&now-w->last_manual<900){w->notice="请稍后再试";return 429;}
    if(!strcmp(op,"search")){
        const char *q=dj_str(cmd,"query","");if(!valid_name(q)||strlen(q)<2)return 400;
        w->last_manual=now;return queue(d,WX_SEARCH,q,NULL);
    }
    if(!strcmp(op,"locate")){w->last_manual=now;return queue(d,WX_LOCATE,NULL,NULL);}
    if(!strcmp(op,"refresh")&&w->data){w->last_manual=now;return queue(d,WX_LOAD,NULL,dj_get(w->data,"site"));}
    if(!strcmp(op,"set")&&valid_site(cmd)){
        const char *mode=dj_str(cmd,"source","manual");
        if(strcmp(mode,"manual")&&strcmp(mode,"network")&&strcmp(mode,"computer"))return 400;
        cJSON *s=place(dj_str(cmd,"city",""),dj_str(cmd,"region",""),dj_num(cmd,"lat",999),dj_num(cmd,"lon",999),mode);
        if(!s)return 400;w->last_manual=now;int rc=queue(d,WX_LOAD,NULL,s);cJSON_Delete(s);return rc;
    }
    return 400;
}
cJSON *desk_weather_snapshot(Desk *d,int full){
    Weather *w=d->weather;cJSON *out=cJSON_CreateObject();
    if(!w){cJSON_AddStringToObject(out,"notice","天气服务不可用");return out;}
    cJSON_AddNumberToObject(out,"pending",w->job?w->job->kind:0);
    if(w->notice)cJSON_AddStringToObject(out,"notice",w->notice);
    if(w->places&&full)cJSON_AddItemToObject(out,"places",dj_clone(w->places));
    if(w->data){
        cJSON *v=w->data;double age=difftime(time(NULL),(time_t)dj_num(v,"savedAt",0));
        cJSON_AddBoolToObject(out,"stale",w->stale||age<0||age>3600);
        if(full)cJSON_AddItemToObject(out,"data",dj_clone(v));
        else{
            cJSON *small=cJSON_AddObjectToObject(out,"data"),*hours=cJSON_AddArrayToObject(small,"hours");
            const char *fields[]={"site","time","temp","feels","code","day","humidity","wind","aqi","direction","savedAt",NULL};
            for(int i=0;fields[i];i++)if(dj_get(v,fields[i]))dj_set(small,fields[i],dj_clone(dj_get(v,fields[i])));
            dj_set(small,"today",dj_clone(cJSON_GetArrayItem(dj_get(v,"days"),(int)dj_num(v,"index",0))));
            for(int i=0;i<7;i++)cJSON_AddItemToArray(hours,dj_clone(cJSON_GetArrayItem(dj_get(v,"hours"),i)));
        }
    }
    return out;
}
#else
void desk_weather_init(Desk *d){(void)d;}
void desk_weather_close(Desk *d){(void)d;}
int desk_weather_tick(Desk *d){(void)d;return 0;}
int desk_weather_request(Desk *d,const cJSON *cmd){(void)d;(void)cmd;return 503;}
cJSON *desk_weather_snapshot(Desk *d,int full){(void)d;(void)full;return cJSON_CreateObject();}
#endif
