#include "desk_agent.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define MKDIR(p) mkdir(p,0700)
#endif
static int effects,deny_memory;
static int allow(void *ctx,const char *name,const cJSON *args,char *error){(void)ctx;(void)args;if((!strcmp(name,"get_time"))||(!strncmp(name,"memory_",7)&&!deny_memory))return 1;snprintf(error,DESK_ERR,"Tool not authorized");return 0;}
static cJSON *execute(void *ctx,const char *name,const cJSON *args,char *error){(void)ctx;(void)name;(void)args;(void)error;effects++;return cJSON_CreateString("fixture time");}
static cJSON *cancel_execute(void *ctx,const char *name,const cJSON *args,char *error){(void)name;(void)args;(void)error;desk_agent_cancel((DeskAgent*)ctx);return cJSON_CreateString("cancelled");}
static cJSON *reply(const char *id,const char *name,const char *args){cJSON *v=cJSON_CreateObject(),*calls=cJSON_CreateArray(),*call=cJSON_CreateObject(),*fn=cJSON_CreateObject();cJSON_AddStringToObject(v,"role","assistant");cJSON_AddStringToObject(call,"id",id);cJSON_AddStringToObject(call,"type","function");cJSON_AddStringToObject(fn,"name",name);cJSON_AddStringToObject(fn,"arguments",args);cJSON_AddItemToObject(call,"function",fn);cJSON_AddItemToArray(calls,call);cJSON_AddItemToObject(v,"tool_calls",calls);return v;}
static void start(DeskAgent *a){char error[DESK_ERR],event[1025];desk_agent_finish(a);assert(desk_agent_enqueue(a,"fixture",error));assert(desk_agent_begin(a,event,error));}
static double rev(DeskAgent *a){cJSON *s=desk_agent_status(a);double r=dj_num(s,"memoryRevision",-1);cJSON_Delete(s);return r;}
static long allocations=-1;
static void *limited(size_t size){if(allocations==0)return NULL;if(allocations>0)allocations--;return malloc(size);}
int main(int argc,char **argv){DeskAgent *a,*b;cJSON *v,*out=NULL,*s;char error[DESK_ERR]={0},event[1025],path[DESK_PATH],other[DESK_PATH],large[1026];int i;char *before,*after;FILE *f;
    assert(argc==2);MKDIR(argv[1]);snprintf(path,sizeof(path),"%s/agent-memory.json",argv[1]);remove(path);a=desk_agent_open(argv[1],error);assert(a);
    for(i=0;i<4;i++){char n[8];snprintf(n,sizeof(n),"%d",i);assert(desk_agent_enqueue(a,n,error));}assert(!desk_agent_enqueue(a,"overflow",error));assert(desk_agent_begin(a,event,error)&&!strcmp(event,"0"));assert(!desk_agent_begin(a,event,error));desk_agent_finish(a);assert(desk_agent_begin(a,event,error)&&!strcmp(event,"1"));desk_agent_cancel(a);assert(!desk_agent_begin(a,event,error));
    memset(large,'x',1025);large[1025]=0;assert(!desk_agent_enqueue(a,large,error));assert(!desk_agent_enqueue(a,"\xc0\x80",error));
    assert(desk_agent_memory_write(a,"partner","中文 fixture",0,error));assert(!desk_agent_memory_write(a,"../escape","bad",1,error));assert(!desk_agent_memory_write(a,"partner","stale",0,error));assert(rev(a)==1);
    b=desk_agent_open(argv[1],error);assert(b);s=desk_agent_memory_read(b,"partner",error);assert(s&&!strcmp(dj_str(s,"value",""),"中文 fixture"));cJSON_Delete(s);assert(!desk_agent_begin(b,event,error));desk_agent_close(b);
    /* Entire batch rejects before the first side effect. */
    start(a);v=reply("first","get_time","{}");s=reply("second","unknown","{}");cJSON_AddItemToArray(dj_get(v,"tool_calls"),cJSON_DetachItemFromArray(dj_get(s,"tool_calls"),0));cJSON_Delete(s);assert(!desk_agent_process_reply(a,v,allow,execute,NULL,&out,error)&&effects==0&&!out);cJSON_Delete(v);
    v=reply("same","get_time","{}");cJSON_AddItemToArray(dj_get(v,"tool_calls"),cJSON_Duplicate(cJSON_GetArrayItem(dj_get(v,"tool_calls"),0),1));assert(!desk_agent_process_reply(a,v,allow,execute,NULL,&out,error)&&effects==0);cJSON_Delete(v);
    v=reply("good","get_time","{}");assert(desk_agent_process_reply(a,v,allow,execute,NULL,&out,error)&&effects==1);assert(cJSON_GetArraySize(out)==2);assert(!strcmp(dj_str(cJSON_GetArrayItem(out,1),"tool_call_id",""),"good"));cJSON_Delete(out);out=NULL;assert(!desk_agent_process_reply(a,v,allow,execute,NULL,&out,error)&&effects==1);cJSON_Delete(v);
    start(a);v=reply("cancel_one","get_time","{}");assert(!desk_agent_process_reply(a,v,allow,cancel_execute,a,&out,error)&&!out);cJSON_Delete(v);s=desk_agent_status(a);assert(dj_num(s,"toolCalls",0)==1&&!strcmp(dj_str(s,"lastTool",""),"get_time"));cJSON_Delete(s);
    start(a);deny_memory=1;v=reply("denied","memory_write","{\"key\":\"new\",\"value\":\"bad\",\"expectedRevision\":1}");assert(!desk_agent_process_reply(a,v,allow,execute,NULL,&out,error)&&rev(a)==1);deny_memory=0;assert(desk_agent_process_reply(a,v,allow,execute,NULL,&out,error)&&rev(a)==2);cJSON_Delete(v);cJSON_Delete(out);out=NULL;
    v=reply("duplicate_args","memory_read","{\"key\":\"new\",\"key\":\"partner\"}");assert(!desk_agent_process_reply(a,v,allow,execute,NULL,&out,error));cJSON_Delete(v);
    v=reply("nul","memory_read","{\"key\":\"new\\u0000evil\"}");assert(!desk_agent_process_reply(a,v,allow,execute,NULL,&out,error));cJSON_Delete(v);
    start(a);for(i=0;i<3;i++){char id[10];snprintf(id,sizeof(id),"round%d",i);v=reply(id,"get_time","{}");assert(desk_agent_process_reply(a,v,allow,execute,NULL,&out,error));cJSON_Delete(v);cJSON_Delete(out);out=NULL;}v=reply("last","get_time","{}");assert(!desk_agent_process_reply(a,v,allow,execute,NULL,&out,error));cJSON_Delete(v);v=dj_parse("{\"role\":\"assistant\",\"content\":\"done\"}");assert(desk_agent_process_reply(a,v,allow,execute,NULL,&out,error)&&!out);assert(!desk_agent_process_reply(a,v,allow,execute,NULL,&out,error));cJSON_Delete(v);desk_agent_finish(a);
    for(i=2;i<16;i++){char key[16];snprintf(key,sizeof(key),"item%d",i);assert(desk_agent_memory_write(a,key,"value",rev(a),error));}assert(!desk_agent_memory_write(a,"overflow","value",rev(a),error));
    before=desk_read(path,32768);assert(before);{cJSON_Hooks hooks={limited,free};allocations=0;cJSON_InitHooks(&hooks);assert(!desk_agent_memory_write(a,"partner","oom",rev(a),error));cJSON_InitHooks(NULL);allocations=-1;}after=desk_read(path,32768);assert(after&&!strcmp(before,after));free(before);free(after);
    assert(desk_agent_memory_clear(a,error));s=desk_agent_memory_list(a);assert(cJSON_GetArraySize(dj_get(s,"entries"))==0);cJSON_Delete(s);desk_agent_close(a);
    f=fopen(path,"wb");assert(f);fputs("corrupt evidence",f);fclose(f);a=desk_agent_open(argv[1],error);assert(a&&!desk_agent_memory_clear(a,error));s=desk_agent_status(a);assert(!dj_bool(s,"memoryAvailable",1));cJSON_Delete(s);desk_agent_close(a);before=desk_read(path,32768);assert(!strcmp(before,"corrupt evidence"));free(before);
    f=fopen(path,"wb");assert(f);for(i=0;i<32769;i++)fputc('x',f);fclose(f);a=desk_agent_open(argv[1],error);assert(a&&!desk_agent_memory_write(a,"x","y",0,error));desk_agent_close(a);remove(path);
    /* Missing parent forces disk write failure and leaves in-memory revision untouched. */
    snprintf(other,sizeof(other),"%s/missing-parent",argv[1]);a=desk_agent_open(other,error);assert(a);assert(!desk_agent_memory_write(a,"x","y",0,error)&&rev(a)==0);desk_agent_close(a);
    /* A directory at the memory filename must not be read or overwritten. */
    MKDIR(path);a=desk_agent_open(argv[1],error);assert(a&&!desk_agent_memory_clear(a,error));desk_agent_close(a);
#ifdef _WIN32
    _rmdir(path);
#else
    rmdir(path);
#endif
    puts("agent module: FIFO, budgets, batch validation, replay, authorization, memory bounds, corruption, OOM and rollback passed");return 0;
}
