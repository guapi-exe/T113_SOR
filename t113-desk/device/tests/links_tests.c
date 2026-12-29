#include "desk_links.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
static char err[DESK_ERR];
#define CHECK(a) do{if(!(a)){fprintf(stderr,"links:%d %s: %s\n",__LINE__,#a,err);exit(1);}}while(0)
static cJSON *net_sample(double time,double boot,int n,const cJSON *previous){
    char text[860];snprintf(text,sizeof(text),
        "node_boot_time_seconds %.0f\nnode_time_seconds %.1f\nnode_load1 1.4\nnode_load5 2.5\nnode_load15 0.8\n"
        "node_network_receive_bytes_total{device=\"lo\"} 12345678\nnode_network_transmit_bytes_total{device=\"lo\"} 987654\n"
        "node_network_receive_bytes_total{device=\"eth0\"} %d\nnode_network_transmit_bytes_total{device=\"eth0\"} %d\n"
        "node_memory_MemTotal_bytes 2147483648\nnode_memory_MemAvailable_bytes 1073741824\n"
        "node_filesystem_size_bytes{mountpoint=\"/\"} 8589934592\nnode_filesystem_avail_bytes{mountpoint=\"/\"} 1073741824\n",
        boot,time,n*4500,n*600);
    return desk_links_metrics(text,"/",previous);
}
static void series_test(void){
    cJSON *last=NULL;
    for(int i=1;i<=35;i++){
        cJSON *next=net_sample(1000+15*i,20,i,last);
        CHECK(next&&!strcmp(dj_str(next,"interface",""),"eth0"));
        if(i==1)CHECK(!dj_get(next,"rxBps")&&!dj_get(next,"txBps"));
        else CHECK(dj_num(next,"rxBps",0)==300&&dj_num(next,"txBps",0)==40);
        cJSON_Delete(last);last=next;
    }
    CHECK(cJSON_GetArraySize(dj_get(last,"memoryHistory"))==30&&cJSON_GetArraySize(dj_get(last,"rxHistory"))==30);
    CHECK(dj_num(last,"diskGiB",0)==8&&dj_num(last,"freeGiB",0)==1&&dj_num(last,"availableGiB",0)==1&&dj_num(last,"load5",0)==2.5);
    cJSON *reset=net_sample(1540,20,1,last),*booted=net_sample(1540,1500,40,last),*delay=net_sample(2400,20,40,last);
    CHECK(!dj_get(reset,"rxBps")&&!dj_get(booted,"rxBps")&&!dj_get(delay,"rxBps"));
    cJSON_Delete(reset);cJSON_Delete(last);cJSON_Delete(booted);cJSON_Delete(delay);
}
static void calendar_test(void){
    char html[32768]="<h2>1,234 contributions in the last year</h2>";
    size_t n=strlen(html);
    /* The public grid is grouped by weekday. Leave a hole at March 1. */
    for(int w=0;w<7;w++)for(int i=w;i<366;i+=7){
        if(i==60)continue;
        time_t t=1704067200+(time_t)i*86400;char iso[11];
        CHECK(strftime(iso,sizeof(iso),"%Y-%m-%d",gmtime(&t))==10);
        n+=snprintf(html+n,sizeof(html)-n,"<td data-level='%d' id='day' data-date=\"%s\"></td>",i%5,iso);
    }
    cJSON *c=desk_links_calendar(html),*v=dj_get(c,"levels"),*months=dj_get(c,"months");
    CHECK(c&&dj_num(c,"total",0)==1234&&dj_num(c,"weekday",0)==1&&dj_num(c,"active",0)==292);
    CHECK(cJSON_GetArraySize(v)==366&&cJSON_GetArrayItem(v,59)->valuedouble==1&&cJSON_GetArrayItem(v,60)->valuedouble==-1);
    CHECK(dj_num(c,"longest",0)==4&&dj_num(c,"gaps",0)==1&&cJSON_GetArraySize(months)==12);
    CHECK(!strcmp(dj_str(c,"last",""),"2024-12-31"));cJSON_Delete(c);
    snprintf(html+n,sizeof(html)-n,"<td data-date='2024-01-01' data-level='4'>");CHECK(!desk_links_calendar(html));
    snprintf(html+n,sizeof(html)-n,"<td data-date='2024-02-30' data-level='0'>");CHECK(!desk_links_calendar(html));
    CHECK(!desk_links_calendar("<html>limit</html>"));
}
static void projections(void){
    calendar_test();series_test();
    cJSON *events=dj_parse("[{\"type\":\"PushEvent\",\"repo\":{\"name\":\"owner/project\"},\"created_at\":\"2026-12-21T10:00:00Z\",\"payload\":{\"ref\":\"refs/heads/fix/ui\",\"head\":\"12345678abcdef\"}},{\"type\":\"PullRequestEvent\",\"repo\":{\"name\":\"owner/project\"},\"created_at\":\"2026-12-21T09:00:00Z\",\"payload\":{\"pull_request\":{\"title\":\"Layout\",\"number\":12,\"merged\":true}}}]");
    cJSON *out=desk_links_events(events),*push=dj_get(out,"items")->child;
    CHECK(!strcmp(dj_str(push,"ref",""),"fix/ui")&&!strcmp(dj_str(push,"sha",""),"1234567"));
    CHECK(!strcmp(dj_str(push->next,"subject",""),"Layout")&&dj_num(push->next,"number",0)==12);
    cJSON_Delete(out);cJSON_Delete(events);
    cJSON *sensors=dj_parse("[{\"entity_id\":\"sensor.room\",\"state\":\"-3.5\",\"last_changed\":\"2024-01-01T00:00:00.123456+00:00\",\"attributes\":{\"unit_of_measurement\":\"C\",\"device_class\":\"temperature\"}}]"),*one=dj_parse("[\"sensor.room\"]");
    out=desk_links_entities(sensors,one);cJSON *room=dj_get(out,"items")->child;
    CHECK(dj_num(room,"numeric",10)==-3.5&&dj_num(room,"changedAt",0)==1704067200&&!strcmp(dj_str(room,"class",""),"temperature"));
    cJSON_Delete(out);cJSON_Delete(sensors);cJSON_Delete(one);
    char s1[]="node_cpu_seconds_total{cpu=\"0\",mode=\"idle\"} 10\nnode_cpu_seconds_total{cpu=\"0\",mode=\"user\"} 10\n";
    char s2[]="node_cpu_seconds_total{cpu=\"0\",mode=\"idle\"} 13\nnode_cpu_seconds_total{mode=\"user\",cpu=\"0\"} 11\nnode_cpu_seconds_total{mode=\"guest\",cpu=\"0\"} 8\n"
        "node_memory_MemTotal_bytes 2.0e+09\nnode_memory_MemAvailable_bytes 0\nnode_filesystem_size_bytes{mountpoint=\"/volume1\",fstype=\"ext4\"} 200\n"
        "node_filesystem_avail_bytes{mountpoint=\"/volume1\"} 50\nnode_filesystem_avail_bytes{mountpoint=\"/\"} 180\n";
    char s3[]="node_memory_MemTotal_bytes NaN\nnot_prometheus";
    cJSON *a=desk_links_metrics(s1,"/",NULL),*b=desk_links_metrics(s2,"/volume1",a);
    CHECK(a&&!dj_get(a,"cpu")&&!dj_get(a,"disk"));CHECK(dj_num(b,"cpu",-1)==25&&dj_num(b,"disk",-1)==75&&dj_num(b,"memory",-1)==100);
    CHECK(!desk_links_metrics(s3,"/",a));cJSON_Delete(a);cJSON_Delete(b);
    cJSON *v=dj_parse("[{\"type\":\"ReleaseEvent\",\"repo\":{\"name\":\"a/demo\"},\"created_at\":\"2024-01-01T00:00:00Z\"},{}]");
    a=desk_links_events(v);cJSON *items=dj_get(a,"items");CHECK(cJSON_GetArraySize(items)==1&&dj_num(items->child,"time",0)==1704067200&&dj_bool(items->child,"important",0));cJSON_Delete(v);cJSON_Delete(a);
    v=dj_parse("[{\"entity_id\":\"light.desk\",\"state\":\"on\",\"attributes\":{\"brightness\":120,\"extra\":\"private\"}},{\"entity_id\":\"switch.unknown\"}]");
    cJSON *ids=dj_parse("[\"light.desk\",\"sensor.room\",\"lock.entry\"]");a=desk_links_entities(v,ids);items=dj_get(a,"items");
    CHECK(cJSON_GetArraySize(items)==2&&dj_bool(items->child,"dimmer",0)&&!dj_bool(items->child->next,"available",1));
    char *raw=cJSON_PrintUnformatted(a);CHECK(!strstr(raw,"private")&&!strstr(raw,"unknown"));free(raw);cJSON_Delete(a);cJSON_Delete(v);cJSON_Delete(ids);
}
static void save(Desk *d,int revision,const char *source,const char *config,int expect){
    int status=0;cJSON *cmd=cJSON_CreateObject();cJSON_AddStringToObject(cmd,"type","save");cJSON_AddStringToObject(cmd,"source",source);
    cJSON_AddNumberToObject(cmd,"revision",revision);cJSON_AddItemToObject(cmd,"config",dj_parse(config));
    cJSON *out=desk_links_exchange(d,cmd,&status);CHECK(status==expect);
    if(status==200){char *text=cJSON_PrintUnformatted(out);CHECK(!strstr(text,"secret-for-test")&&!strstr(text,"\"token\""));free(text);}
    cJSON_Delete(out);cJSON_Delete(cmd);
}
static void render(Desk *d,DeskCard *card){
    int enabled=d->home.enabled;
    for(int i=0;i<3;i++){
        d->home.enabled=i==0;d->focused=i>0;d->width=i==2?1536:2048;d->height=i==2?2048:1536;
        cJSON *scene=desk_card_scene(d,card);if(*card->error)fprintf(stderr,"%s: %s\n",card->id,card->error);
        CHECK(scene&&!*card->error&&desk_scene_valid(scene,err));cJSON_Delete(scene);
    }
    d->home.enabled=enabled;
}
#ifdef _WIN32
static cJSON *await_home(Desk *d){
    uint64_t end=desk_millis()+12000;
    while(desk_millis()<end){
        desk_links_tick(d);cJSON *v=desk_links_snapshot(d,"smart-home");
        if(!dj_bool(v,"loading",0)&&(dj_get(v,"age")||dj_get(v,"error")))return v;
        cJSON_Delete(v);desk_sleep(20);
    }
    CHECK(0);return NULL;
}
static void tap(Desk *d,const char *id,int physical){
    cJSON *a;double x=-1,y=-1;
    cJSON_ArrayForEach(a,dj_get(d->frame,"actions"))if(!strcmp(id,dj_str(a,"id",""))){
        x=(dj_num(a,"x",0)+dj_num(a,"width",0)*.5)/dj_num(d->frame,"width",1);
        y=(dj_num(a,"y",0)+dj_num(a,"height",0)*.5)/dj_num(d->frame,"height",1);break;
    }
    CHECK(x>0&&y>0);
    for(int i=0;i<2;i++){
        cJSON *e=cJSON_CreateObject();cJSON_AddStringToObject(e,"type","touch");cJSON_AddStringToObject(e,"phase",i?"up":"down");
        cJSON_AddNumberToObject(e,"x",x);cJSON_AddNumberToObject(e,"y",y);
        CHECK(physical?desk_local_event(d,e,err):desk_event(d,e,err));cJSON_Delete(e);
    }
}
static unsigned attempt(Desk *d,DeskCard *card,cJSON *v,int physical){
    char id[64];snprintf(id,sizeof(id),"switch-1-%u",(unsigned)dj_num(v,"serial",0));d->physical_input=physical;
    CHECK(desk_links_action(d,card,id));cJSON *prompt=desk_links_snapshot(d,"smart-home");
    unsigned serial=(unsigned)dj_num(dj_get(prompt,"confirm"),"serial",0);cJSON_Delete(prompt);return serial;
}
static void integration(Desk *d,int port,const char *revoked){
    char cfg[512],id[64];DeskCard *home=desk_find(d,"smart-home");home->enabled=1;
    dj_set(d->settings,"activeCardId",cJSON_CreateString("smart-home"));d->focused=1;
    snprintf(cfg,sizeof(cfg),"{\"base\":\"http://127.0.0.1:%d\",\"token\":\"secret-for-test-only\",\"entities\":[\"light.desk\",\"sensor.room\"]}",port);
    save(d,0,"smart-home",cfg,200);
    snprintf(cfg,sizeof(cfg),"{\"hosts\":[{\"base\":\"http://127.0.0.1:%d\",\"name\":\"NAS\",\"mount\":\"/volume1\"}]}",port);
    save(d,1,"servers",cfg,200);desk_find(d,"servers")->enabled=1;
    cJSON *v=await_home(d);CHECK(!dj_get(v,"error")&&dj_bool(dj_get(v,"items")->child,"available",0));
    d->home.enabled=1;d->width=1024;d->height=768;CHECK(desk_render(d,err));
    snprintf(id,sizeof(id),"switch-1-%u",(unsigned)dj_num(v,"serial",0));cJSON_Delete(v);
    tap(d,id,0);v=desk_links_snapshot(d,"smart-home");CHECK(!dj_get(v,"confirm"));cJSON_Delete(v);
    tap(d,id,1);v=desk_links_snapshot(d,"smart-home");
    unsigned serial=(unsigned)dj_num(dj_get(v,"confirm"),"serial",0);CHECK(serial);cJSON_Delete(v);
    snprintf(id,sizeof(id),"apply-%u",serial);tap(d,id,1);
    d->physical_input=1;CHECK(desk_links_action(d,home,id));d->physical_input=0;
    v=await_home(d);CHECK(!strcmp(dj_str(dj_get(v,"items")->child,"state",""),"off"));
    serial=attempt(d,home,v,1);CHECK(serial);cJSON_Delete(v);
    snprintf(id,sizeof(id),"apply-%u",serial);CHECK(desk_links_action(d,home,id));
    v=await_home(d);CHECK(!strcmp(dj_str(dj_get(v,"items")->child,"state",""),"on"));
    CHECK(strstr(dj_str(v,"message",""),"未执行"));cJSON_Delete(v);
    uint64_t end=desk_millis()+6000;int sampled=0;
    while(desk_millis()<end){
        desk_links_tick(d);v=desk_links_snapshot(d,"servers");
        cJSON *node=dj_get(v,"items")->child;
        if(dj_num(node,"cpu",-1)==25&&dj_num(node,"disk",-1)==80)sampled=1;
        cJSON_Delete(v);if(sampled)break;desk_sleep(25);
    }
    CHECK(sampled);render(d,desk_find(d,"servers"));
    int status=0;const char *catalog="{\"type\":\"discover\",\"source\":\"smart-home\",\"revision\":2}";
    cJSON *cmd=dj_parse(catalog);v=desk_links_exchange(d,cmd,&status);CHECK(status==200&&dj_bool(v,"pending",0));
    dj_set(cmd,"type",cJSON_CreateString("catalog"));dj_set(cmd,"ticket",dj_clone(dj_get(v,"ticket")));cJSON_Delete(v);
    end=desk_millis()+4000;
    do{
        desk_links_tick(d);v=desk_links_exchange(d,cmd,&status);CHECK(status==200);
        if(!dj_bool(v,"pending",0))break;
        cJSON_Delete(v);v=NULL;desk_sleep(25);
    }while(desk_millis()<end);
    CHECK(v&&cJSON_GetArraySize(dj_get(v,"entities"))==3);
    cJSON_Delete(v);v=desk_links_exchange(d,cmd,&status);CHECK(!dj_get(v,"entities"));cJSON_Delete(v);cJSON_Delete(cmd);
    v=desk_links_snapshot(d,"smart-home");CHECK(cJSON_GetArraySize(dj_get(v,"items"))==2);cJSON_Delete(v);
    FILE *flag=fopen(revoked,"wb");CHECK(flag);fclose(flag);
    desk_sleep(2600);
    CHECK(desk_links_action(d,home,"refresh"));v=await_home(d);
    CHECK(dj_get(v,"error")&&dj_bool(v,"stale",0)&&!strcmp(dj_str(dj_get(v,"items")->child,"state",""),"on"));
    CHECK(!attempt(d,home,v,1));cJSON_Delete(v);
    /* Change the order and the label while adding a second volume on the
       same host. No new tick: all readings here must be retained samples. */
    snprintf(cfg,sizeof(cfg),"{\"hosts\":[{\"base\":\"http://127.0.0.1:%d\",\"name\":\"root\",\"mount\":\"/\"},"
      "{\"base\":\"http://127.0.0.1:%d\",\"name\":\"archive\",\"mount\":\"/volume1\"}]}",port,port);
    save(d,2,"servers",cfg,200);v=desk_links_snapshot(d,"servers");
    cJSON *a=dj_get(v,"items")->child;
    CHECK(!dj_get(a,"cpu")&&!dj_get(a,"disk")&&!dj_get(a,"history"));
    CHECK(a->next&&!strcmp(dj_str(a->next,"name",""),"archive")&&dj_num(a->next,"disk",0)==80);
    CHECK(dj_num(a->next,"cpu",0)==25&&cJSON_GetArraySize(dj_get(a->next,"history"))>0);cJSON_Delete(v);
    snprintf(cfg,sizeof(cfg),"{\"hosts\":[{\"base\":\"http://127.0.0.1:%d\",\"name\":\"archive\",\"mount\":\"/volume2\"}]}",port);
    save(d,3,"servers",cfg,200);v=desk_links_snapshot(d,"servers");
    CHECK(!dj_get(dj_get(v,"items")->child,"disk"));cJSON_Delete(v);
}
#endif
static void fleet_test(Desk *d,const char *cards,const char *dir){
    static const char *bad[]={
      "\"base\":\"ssh://192.168.1.2:22\",\"user\":\"-option\"",
      "\"base\":\"ssh://192.168.1.2:22\",\"user\":\"dsc\",\"mount\":\"/a/../b\"",
      "\"base\":\"ssh://192.168.1.2:22\",\"user\":\"dsc\",\"fingerprint\":\"SHA256:abc\"",
      "\"base\":\"ssh://198.51.100.2:22\",\"user\":\"dsc\""};
    char buf[32768];
    for(size_t i=0;i<sizeof(bad)/sizeof(bad[0]);i++){
        snprintf(buf,sizeof(buf),"{\"hosts\":[{\"name\":\"NAS\",%s}]}",bad[i]);save(d,5,"servers",buf,400);
    }
    for(int count=17;count>=16;count--){
        size_t n=snprintf(buf,sizeof(buf),"{\"hosts\":[");
        for(int i=1;i<=count;i++)n+=snprintf(buf+n,sizeof(buf)-n,
            "%s{\"name\":\"NAS-%d\",\"base\":\"%s://192.168.1.%d:%d\"%s}",
            i>1?",":"",i,i%2?"ssh":"http",i,i%2?22:9100,i%2?",\"user\":\"viewer\",\"fingerprint\":\"SHA256:ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopq\"":"");
        strcpy(buf+n,"]}");save(d,5,"servers",buf,count==16?200:400);
    }
    for(int count=49;count>=48;count--){
        size_t n=snprintf(buf,sizeof(buf),"{\"base\":\"http://192.168.1.23:8123\",\"token\":\"secret-for-test-only\",\"entities\":[");
        for(int i=0;i<count;i++)n+=snprintf(buf+n,sizeof(buf)-n,"%s\"light.device_in_the_family_abcdefghijk_0123456789_large_house_temperature_control_unit_id%d\"",i?",":"",i);
        n+=snprintf(buf+n,sizeof(buf)-n,"],\"options\":{");
        for(int i=0;i<count;i++)n+=snprintf(buf+n,sizeof(buf)-n,
            "%s\"light.device_in_the_family_abcdefghijk_0123456789_large_house_temperature_control_unit_id%d\":{\"favorite\":true,\"readOnly\":true,\"alias\":\"Desk light living area central work surface beside bookshelf %d\",\"room\":\"room shared workspace east second building %d\"}",i?",":"",i,i,i/3);
        CHECK(n>16384&&n+3<sizeof buf);strcpy(buf+n,"}}");save(d,6,"smart-home",buf,count==48?200:400);
    }
    desk_close(d);CHECK(desk_init(d,cards,dir,err));
    int status=0;cJSON *v=desk_links_exchange(d,NULL,&status),*caps=dj_get(v,"features"),*data=dj_get(v,"data");
    CHECK(status==200&&dj_num(caps,"entities",0)==48&&dj_num(caps,"hosts",0)==16);
    cJSON *hosts=dj_get(dj_get(data,"servers"),"items"),*entities=dj_get(dj_get(data,"smart-home"),"items");
    CHECK(cJSON_GetArraySize(hosts)==16&&cJSON_GetArraySize(entities)==48);
    CHECK(!strcmp(dj_str(hosts->child,"via",""),"SSH")&&!dj_get(hosts->child,"user")&&!dj_get(hosts->child,"fingerprint"));
    CHECK(!strcmp(dj_str(entities->child,"name",""),"Desk light living area central work surface beside bookshelf 0")&&dj_bool(entities->child,"favorite",0)&&!dj_bool(entities->child,"control",0));
    cJSON_Delete(v);render(d,desk_find(d,"smart-home"));render(d,desk_find(d,"servers"));
}
static void paired_source_test(Desk *d){
    const char *base="desktop-ssh://0123456789abcdef0123456789abcdef";
    int status=0;cJSON *v=desk_links_exchange(d,NULL,&status);
    int rev=(int)dj_num(dj_get(v,"config"),"revision",-1);
    CHECK(dj_bool(dj_get(v,"features"),"desktopSsh",0)&&rev>=0);cJSON_Delete(v);
    save(d,rev,"servers","{\"hosts\":[{\"name\":\"s\",\"base\":\"desktop-ssh://alice@host\"}]}",400);
    save(d,rev,"servers","{\"hosts\":[{\"name\":\"s\",\"base\":\"desktop-ssh://0123456789abcdef0123456789abcdef\"}]}",200);
    cJSON *cmd=dj_parse("{\"type\":\"desktop-sample\",\"source\":\"servers\",\"mount\":\"/\"}");
    cJSON_AddNumberToObject(cmd,"revision",rev);cJSON_AddStringToObject(cmd,"base",base);
    CHECK(!desk_links_exchange(d,cmd,&status)&&status==409);
    dj_set(cmd,"revision",cJSON_CreateNumber(rev+1));
    CHECK(!desk_links_exchange(d,cmd,&status)&&status==400);
    cJSON_AddStringToObject(cmd,"metrics","node_memory_MemTotal_bytes 400\nnode_memory_MemAvailable_bytes 100\n");
    v=desk_links_exchange(d,cmd,&status);CHECK(status==200&&dj_bool(v,"accepted",0));cJSON_Delete(v);
    desk_links_tick(d);v=desk_links_snapshot(d,"servers");cJSON *m=dj_get(v,"items")->child;
    CHECK(m&&dj_num(m,"memory",0)==75&&!dj_bool(m,"loading",1)&&!dj_get(m,"base"));cJSON_Delete(v);
    dj_set(cmd,"mount",cJSON_CreateString("/other"));CHECK(!desk_links_exchange(d,cmd,&status)&&status==409);
    cJSON_Delete(cmd);
}
int main(int argc,char **argv){
    Desk d;char dir[DESK_PATH];CHECK(argc>=3);CHECK(desk_mkdir(argv[2]));projections();
    snprintf(dir,sizeof dir,"%s/run-%llu",argv[2],(unsigned long long)desk_millis());CHECK(desk_init(&d,argv[1],dir,err));
#ifdef _WIN32
    if(argc>4){integration(&d,atoi(argv[3]),argv[4]);desk_close(&d);return 0;}
#endif
    const char *names[]={"github","servers","smart-home","smart-slot"};
    for(int i=0;i<4;i++){
        DeskCard *card=desk_find(&d,names[i]);CHECK(card&&card->builtin&&!card->enabled);render(&d,card);
        card->builtin=0;cJSON *ctx=desk_context(&d,card);CHECK(!dj_get(ctx,"link"));card->builtin=1;cJSON_Delete(ctx);
    }
    save(&d,0,"github","{\"login\":\"octocat\",\"repo\":\"octocat/Hello-World\"}",200);
    save(&d,0,"github","{}",409);
    save(&d,1,"github","{\"login\":\"a/b\"}",400);
    save(&d,1,"servers","{\"hosts\":[{\"name\":\"node\",\"base\":\"http://169.254.169.254:80\"}]}",400);
    save(&d,1,"smart-home","{\"base\":\"http://192.168.1.23:8123\",\"token\":\"secret-for-test-only\",\"entities\":[\"light.desk\"]}",200);
    save(&d,2,"smart-home","{\"base\":\"http://192.168.1.24:8123\",\"entities\":[\"light.desk\"]}",400);
    save(&d,2,"smart-home","{\"base\":\"http://192.168.1.23:8123\",\"entities\":[\"lock.door\"]}",400);
    save(&d,2,"smart-home","{\"base\":\"http://192.168.1.23:8123\",\"entities\":[\"switch.desk\"]}",200);
    save(&d,3,"smart-slot","{\"sources\":[\"timer\",\"printers\"],\"pin\":\"timer\",\"hold\":10}",200);
    desk_close(&d);CHECK(desk_init(&d,argv[1],dir,err));int status=0;
    cJSON *v=desk_links_exchange(&d,NULL,&status);const cJSON *cfg=dj_get(v,"config"),*data=dj_get(v,"data");
    CHECK(status==200&&dj_num(cfg,"revision",0)==4&&dj_bool(dj_get(cfg,"smart-home"),"hasToken",0));
    CHECK(!dj_get(dj_get(data,"smart-home"),"confirm")&&dj_bool(dj_get(data,"smart-slot"),"waiting",0));
    char *s=cJSON_PrintUnformatted(v);CHECK(!strstr(s,"secret-for-test"));free(s);cJSON_Delete(v);
    save(&d,4,"smart-home","{\"entities\":[]}",200);
    fleet_test(&d,argv[1],dir);paired_source_test(&d);desk_close(&d);return 0;
}
