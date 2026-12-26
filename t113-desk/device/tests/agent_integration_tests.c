/* Offline real Desk/companion integration. DESK_COMPANION_TEST never contacts a provider. */
#include "desk.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
char *desk_companion_test_request_body(Desk *d);
static char error[DESK_ERR];
static long oom_budget=-1,oom_count;
static void *oom_malloc(size_t size){oom_count++;if(oom_budget==0)return NULL;if(oom_budget>0)oom_budget--;return malloc(size);}
static void request_oom(Desk *d){cJSON_Hooks hooks={oom_malloc,free};char *baseline,*actual;long n,total;oom_budget=-1;oom_count=0;cJSON_InitHooks(&hooks);baseline=desk_companion_test_request_body(d);total=oom_count;cJSON_InitHooks(NULL);assert(baseline&&total>0);for(n=0;n<total;n++){oom_budget=n;cJSON_InitHooks(&hooks);actual=desk_companion_test_request_body(d);cJSON_InitHooks(NULL);if(actual){assert(!strcmp(actual,baseline));free(actual);}}actual=desk_companion_test_request_body(d);assert(actual&&!strcmp(actual,baseline));free(actual);free(baseline);oom_budget=-1;printf("request_body OOM: %ld allocation failure positions + healthy recovery passed\n",total);}

static cJSON *status(Desk *d){cJSON *s=desk_companion_status(d);assert(s);return s;}
static double revision(Desk *d){cJSON *s=status(d);double n=dj_num(s,"revision",-1);cJSON_Delete(s);return n;}
static cJSON *persisted(Desk *d){char path[DESK_PATH],*raw;cJSON *s;snprintf(path,sizeof(path),"%s/companion.json",d->state_dir);raw=desk_read(path,32768);assert(raw);s=dj_parse(raw);free(raw);assert(s);return s;}
static void ready(Desk *d){char path[DESK_PATH];cJSON *s=persisted(d);dj_set(s,"nextAllowed",cJSON_CreateNumber(0));snprintf(path,sizeof(path),"%s/companion.json",d->state_dir);assert(desk_write_json(path,s,error));cJSON_Delete(s);desk_companion_close(d);desk_companion_load(d);}
static unsigned budget(Desk *d){cJSON *s=persisted(d);unsigned n=(unsigned)dj_num(s,"count",0);cJSON_Delete(s);return n;}
static void configure(Desk *d,int memory,unsigned rounds){cJSON *s=status(d),*cfg=dj_clone(dj_get(s,"config")),*body=cJSON_CreateObject();cJSON_Delete(s);dj_set(cfg,"enabled",cJSON_CreateFalse());dj_set(cfg,"agentEnabled",cJSON_CreateTrue());dj_set(cfg,"memoryTools",cJSON_CreateBool(memory));dj_set(cfg,"deviceTools",cJSON_CreateTrue());dj_set(cfg,"maxRounds",cJSON_CreateNumber(rounds));cJSON_AddItemToObject(body,"config",cfg);cJSON_AddNumberToObject(body,"expectedRevision",revision(d));assert(desk_companion_save(d,body,error));cJSON_Delete(body);}
static void send(Desk *d){cJSON *b=dj_parse("{\"text\":\"offline fixture task\"}");cJSON_AddNumberToObject(b,"expectedRevision",revision(d));assert(desk_companion_message(d,b,error));cJSON_Delete(b);}
static cJSON *calls(void){return cJSON_CreateArray();}
static void tool(cJSON *a,const char *id,const char *name,const char *arguments){cJSON *call=cJSON_CreateObject(),*fn=cJSON_CreateObject();cJSON_AddStringToObject(call,"id",id);cJSON_AddStringToObject(call,"type","function");cJSON_AddStringToObject(fn,"name",name);cJSON_AddStringToObject(fn,"arguments",arguments);cJSON_AddItemToObject(call,"function",fn);cJSON_AddItemToArray(a,call);}
static int complete(Desk *d,cJSON *a){cJSON *root=cJSON_CreateObject(),*choices=cJSON_CreateArray(),*choice=cJSON_CreateObject(),*message=cJSON_CreateObject();char *raw;int ok;cJSON_AddStringToObject(message,"role","assistant");cJSON_AddItemToObject(message,"content",cJSON_CreateNull());cJSON_AddItemToObject(message,"tool_calls",a);cJSON_AddStringToObject(choice,"finish_reason","tool_calls");cJSON_AddItemToObject(choice,"message",message);cJSON_AddItemToArray(choices,choice);cJSON_AddItemToObject(root,"choices",choices);raw=cJSON_PrintUnformatted(root);assert(raw);ok=desk_companion_complete(d,200,raw,error);free(raw);cJSON_Delete(root);return ok;}
static void final(Desk *d){assert(desk_companion_complete(d,200,"{\"choices\":[{\"finish_reason\":\"stop\",\"message\":{\"role\":\"assistant\",\"content\":\"Offline tools finished.\"}}]}",error));}
static void no_public_tools(Desk *d){cJSON *s=status(d),*m;for(m=dj_get(s,"history")->child;m;m=m->next){assert(strcmp(dj_str(m,"role",""),"tool"));assert(!dj_get(m,"tool_calls"));}cJSON_Delete(s);}
int main(int argc,char **argv){Desk d={0};char path[DESK_PATH],*raw;cJSON *s,*a,*request,*messages,*m;unsigned before,n;int receipts=0,assistant=0;assert(argc==3);assert(desk_mkdir(argv[2]));
    {const char *files[]={"companion.json","companion-key","agent-memory.json"};for(n=0;n<3;n++){snprintf(path,sizeof(path),"%s/%s",argv[2],files[n]);remove(path);}}
    d.width=640;d.height=480;d.headless=1;d.display_lock=-1;assert(desk_init(&d,argv[1],argv[2],error));assert(desk_renderer_init(&d,NULL,error));configure(&d,1,3);
    s=dj_parse("{\"apiKey\":\"offline-fixture-key\"}");assert(desk_companion_credential(&d,s,error));cJSON_Delete(s);
    send(&d);s=status(&d);assert(!dj_bool(dj_get(s,"config"),"enabled",1));assert(!strcmp(dj_str(dj_get(s,"status"),"task",""),"running"));cJSON_Delete(s);
    a=calls();tool(a,"card_1","show_card","{\"id\":\"notes\"}");tool(a,"light_1","set_brightness","{\"percent\":42}");tool(a,"memory_1","memory_write","{\"key\":\"pref\",\"value\":\"likes calm light\",\"expectedRevision\":0}");assert(complete(&d,a));assert(!strcmp(dj_str(d.settings,"activeCardId",""),"notes"));assert(dj_num(d.settings,"brightness",0)==42);s=desk_companion_memory(&d);assert(cJSON_GetArraySize(dj_get(s,"entries"))==1);cJSON_Delete(s);no_public_tools(&d);
    raw=desk_companion_test_request_body(&d);assert(raw);request=dj_parse(raw);free(raw);messages=dj_get(request,"messages");for(m=messages->child;m;m=m->next){if(dj_get(m,"tool_calls")){assistant++;assert(cJSON_GetArraySize(dj_get(m,"tool_calls"))==3);}if(!strcmp(dj_str(m,"role",""),"tool")){const char *id=dj_str(m,"tool_call_id","");assert(!strcmp(id,"card_1")||!strcmp(id,"light_1")||!strcmp(id,"memory_1"));receipts++;}}assert(assistant==1&&receipts==3);cJSON_Delete(request);
    request_oom(&d);before=budget(&d);desk_companion_tick(&d);assert(budget(&d)==before+1);final(&d);no_public_tools(&d);ready(&d);s=desk_companion_memory(&d);assert(cJSON_GetArraySize(dj_get(s,"entries"))==1);cJSON_Delete(s);before=budget(&d);desk_companion_tick(&d);assert(budget(&d)==before);assert(dj_num(d.settings,"brightness",0)==42);
    configure(&d,0,3);send(&d);a=calls();tool(a,"light_denied","set_brightness","{\"percent\":43}");tool(a,"mem_denied","memory_write","{\"key\":\"pref\",\"value\":\"bad\",\"expectedRevision\":1}");assert(!complete(&d,a));assert(dj_num(d.settings,"brightness",0)==42);
    ready(&d);configure(&d,1,3);send(&d);a=calls();tool(a,"light_unknown","set_brightness","{\"percent\":43}");tool(a,"unknown","memory_unknown","{}");assert(!complete(&d,a));assert(dj_num(d.settings,"brightness",0)==42);
    ready(&d);send(&d);a=calls();tool(a,"duplicate","set_brightness","{\"percent\":43}");tool(a,"duplicate","get_time","{}");assert(!complete(&d,a));assert(dj_num(d.settings,"brightness",0)==42);
    ready(&d);send(&d);a=calls();tool(a,"time_cancel","get_time","{}");assert(complete(&d,a));before=budget(&d);assert(desk_companion_cancel(&d,error));desk_companion_tick(&d);assert(budget(&d)==before);assert(!desk_companion_complete(&d,200,"{\"choices\":[{\"finish_reason\":\"stop\",\"message\":{\"content\":\"late\"}}]}",error));
    ready(&d);configure(&d,1,2);send(&d);a=calls();tool(a,"time_last","get_time","{}");assert(complete(&d,a));desk_companion_tick(&d);raw=desk_companion_test_request_body(&d);assert(raw);request=dj_parse(raw);free(raw);assert(!dj_get(request,"tools"));cJSON_Delete(request);a=calls();tool(a,"malicious_last","set_brightness","{\"percent\":43}");assert(!complete(&d,a));assert(dj_num(d.settings,"brightness",0)==42);no_public_tools(&d);
    s=dj_parse("{\"apiKey\":\"\"}");assert(desk_companion_credential(&d,s,error));cJSON_Delete(s);desk_close(&d);
    puts("offline Agent integration: 3 tool receipts, hop budgets, persisted memory, permission/batch/replay boundaries and cancellation passed");return 0;
}
