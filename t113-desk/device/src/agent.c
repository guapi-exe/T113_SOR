/* Native bounded adaptation of Cortico Core bus/types/loop and Cormini workspace
 * memory semantics, upstream 2b18fd247783e0c59c189d1a303678910579e288.
 * No Coopanion AGPL source is included. This is not the upstream Node runtime.
 *
 * MIT License — Copyright (c) 2026 Phantivia
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */
#include "desk_agent.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <errno.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#else
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#endif
#define MEMORY_LIMIT 32768
#define SAFE_REV 9007199254740991.0
struct DeskAgent {
    char path[DESK_PATH],warning[DESK_ERR],events[4][1025],ids[8][65],last_tool[65];
    unsigned head,count,rounds,calls;int running,corrupt;double revision;
    cJSON *entries;
};
static int fail(char *error,const char *text){if(error)snprintf(error,DESK_ERR,"%s",text);return 0;}
/* 0 absent, 1 regular, -1 unsafe/unreadable. Never follow a link to memory. */
static int regular(const char *path){
#ifdef _WIN32
 DWORD attr=GetFileAttributesA(path);if(attr==INVALID_FILE_ATTRIBUTES){DWORD e=GetLastError();return e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND?0:-1;}return attr&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_DEVICE)?-1:1;
#else
 struct stat st;if(lstat(path,&st))return errno==ENOENT?0:-1;return S_ISREG(st.st_mode)?1:-1;
#endif
}
static FILE *read_regular(const char *path){
#ifdef _WIN32
    HANDLE h=CreateFileA(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);BY_HANDLE_FILE_INFORMATION info;int fd;FILE *f;
    if(h==INVALID_HANDLE_VALUE)return NULL;
    if(!GetFileInformationByHandle(h,&info)||(info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_DEVICE))){CloseHandle(h);return NULL;}
    fd=_open_osfhandle((intptr_t)h,_O_RDONLY|_O_BINARY);if(fd<0){CloseHandle(h);return NULL;}f=_fdopen(fd,"rb");if(!f)_close(fd);return f;
#else
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);struct stat st;FILE *f;if(fd<0)return NULL;if(fstat(fd,&st)||!S_ISREG(st.st_mode)){close(fd);return NULL;}f=fdopen(fd,"rb");if(!f)close(fd);return f;
#endif
}
static int utf8(const char *s,size_t max){
    const unsigned char *p=(const unsigned char*)s;size_t n,i=0;if(!s)return 0;n=strlen(s);if(n>max)return 0;
    while(i<n){unsigned c=p[i++],v,more,min;if(c<128){if(c<32&&c!='\n'&&c!='\t')return 0;continue;}
        if(c>=0xc2&&c<=0xdf){v=c&31;more=1;min=0x80;}else if(c>=0xe0&&c<=0xef){v=c&15;more=2;min=0x800;}else if(c>=0xf0&&c<=0xf4){v=c&7;more=3;min=0x10000;}else return 0;
        if(i+more>n)return 0;while(more--){c=p[i++];if((c&0xc0)!=0x80)return 0;v=(v<<6)|(c&63);}if(v<min||v>0x10ffff||(v>=0xd800&&v<=0xdfff))return 0;
    }return 1;
}
static int safe(const char *s,size_t max){size_t i,n;if(!s)return 0;n=strlen(s);if(!n||n>max)return 0;for(i=0;i<n;i++){unsigned char c=(unsigned char)s[i];if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'))return 0;}return 1;}
static int object(const cJSON *v,const char *const *names,size_t count){const cJSON *p,*q;size_t i;if(!cJSON_IsObject(v))return 0;for(p=v->child;p;p=p->next){if(!p->string)return 0;for(q=v->child;q!=p;q=q->next)if(!strcmp(q->string,p->string))return 0;for(i=0;i<count;i++)if(!strcmp(names[i],p->string))break;if(i==count)return 0;}return 1;}
static int tree(const cJSON *v,unsigned depth){const cJSON *p,*q;if(!v||depth>12)return 0;if(cJSON_IsString(v))return utf8(v->valuestring,4096);if(cJSON_IsNumber(v))return isfinite(v->valuedouble);if(cJSON_IsObject(v)||cJSON_IsArray(v)){unsigned count=0;for(p=v->child;p;p=p->next){if(++count>64)return 0;if(cJSON_IsObject(v)){if(!p->string||!utf8(p->string,64))return 0;for(q=v->child;q!=p;q=q->next)if(!strcmp(q->string,p->string))return 0;}if(!tree(p,depth+1))return 0;}return 1;}return cJSON_IsBool(v)||cJSON_IsNull(v);}
static cJSON *entry(const DeskAgent *a,const char *key){cJSON *p;for(p=a->entries->child;p;p=p->next)if(!strcmp(dj_str(p,"key",""),key))return p;return NULL;}
static int valid_entries(const cJSON *v){const char *keys[]={"key","value"};const cJSON *p,*q;if(!cJSON_IsArray(v)||cJSON_GetArraySize(v)>16)return 0;for(p=v->child;p;p=p->next){if(!object(p,keys,2)||!safe(dj_str(p,"key",NULL),32)||!utf8(dj_str(p,"value",NULL),1024))return 0;for(q=v->child;q!=p;q=q->next)if(!strcmp(dj_str(q,"key",""),dj_str(p,"key","")))return 0;}return 1;}
DeskAgent *desk_agent_open(const char *dir,char *error){
    DeskAgent *a;FILE *f;char *raw=NULL;long length;cJSON *v=NULL;const char *keys[]={"schemaVersion","revision","entries"};
    if(!dir||strlen(dir)+20>=DESK_PATH){fail(error,"Agent state path too long");return NULL;}a=(DeskAgent*)calloc(1,sizeof(*a));if(!a){fail(error,"Agent out of memory");return NULL;}
    a->entries=cJSON_CreateArray();if(!a->entries){free(a);fail(error,"Agent out of memory");return NULL;}snprintf(a->path,sizeof(a->path),"%s/agent-memory.json",dir);
    {int kind=regular(a->path);if(kind<0){a->corrupt=1;snprintf(a->warning,sizeof(a->warning),"Unsafe agent-memory.json preserved; memory access disabled");return a;}if(!kind)return a;}
    f=read_regular(a->path);if(!f){a->corrupt=1;snprintf(a->warning,sizeof(a->warning),"Unreadable agent-memory.json preserved; writes disabled");return a;}
    if(fseek(f,0,SEEK_END)|| (length=ftell(f))<0||length>MEMORY_LIMIT||fseek(f,0,SEEK_SET)){a->corrupt=1;goto done;}
    raw=(char*)malloc((size_t)length+1);if(!raw){fclose(f);desk_agent_close(a);fail(error,"Agent out of memory");return NULL;}
    if(fread(raw,1,(size_t)length,f)!=(size_t)length){a->corrupt=1;goto done;}raw[length]=0;
    if(memchr(raw,0,(size_t)length)||strstr(raw,"\\u0000")){a->corrupt=1;goto done;}v=dj_parse(raw);
    if(!object(v,keys,3)||dj_num(v,"schemaVersion",0)!=1||!cJSON_IsNumber(dj_get(v,"revision"))||!isfinite(dj_num(v,"revision",-1))||dj_num(v,"revision",-1)<0||dj_num(v,"revision",-1)>SAFE_REV||floor(dj_num(v,"revision",-1))!=dj_num(v,"revision",-1)||!valid_entries(dj_get(v,"entries"))){a->corrupt=1;goto done;}
    a->revision=dj_num(v,"revision",0);cJSON_Delete(a->entries);a->entries=cJSON_DetachItemFromObjectCaseSensitive(v,"entries");
done:fclose(f);free(raw);cJSON_Delete(v);if(a->corrupt)snprintf(a->warning,sizeof(a->warning),"Invalid or oversized agent-memory.json preserved; memory writes disabled");return a;
}
void desk_agent_close(DeskAgent *a){if(a){cJSON_Delete(a->entries);memset(a,0,sizeof(*a));free(a);}}
int desk_agent_enqueue(DeskAgent *a,const char *text,char *error){if(!a||!text||!*text||!utf8(text,1024))return fail(error,"Invalid agent event UTF-8 or size");if(a->count>=4)return fail(error,"Agent event queue full");snprintf(a->events[(a->head+a->count)%4],1025,"%s",text);a->count++;return 1;}
int desk_agent_begin(DeskAgent *a,char event[1025],char *error){if(!a||a->running||!a->count)return fail(error,"Agent busy or event queue empty");strcpy(event,a->events[a->head]);memset(a->events[a->head],0,1025);a->head=(a->head+1)%4;a->count--;a->rounds=a->calls=0;memset(a->ids,0,sizeof(a->ids));memset(a->last_tool,0,sizeof(a->last_tool));a->running=1;return 1;}
static void reset(DeskAgent *a){if(a){a->running=0;a->head=a->count=0;memset(a->ids,0,sizeof(a->ids));memset(a->events,0,sizeof(a->events));}}
void desk_agent_cancel(DeskAgent *a){reset(a);}
/* Finishing one event preserves later FIFO events; only cancellation discards them. */
void desk_agent_finish(DeskAgent *a){if(a){a->running=0;memset(a->ids,0,sizeof(a->ids));}}
cJSON *desk_agent_status(const DeskAgent *a){cJSON *v;if(!a)return NULL;v=cJSON_CreateObject();if(!v)return NULL;if(!cJSON_AddBoolToObject(v,"running",a->running)||!cJSON_AddNumberToObject(v,"queued",a->count)||!cJSON_AddNumberToObject(v,"rounds",a->rounds)||!cJSON_AddNumberToObject(v,"toolCalls",a->calls)||!cJSON_AddNumberToObject(v,"memoryRevision",a->revision)||!cJSON_AddNumberToObject(v,"memoryEntries",cJSON_GetArraySize(a->entries))||!cJSON_AddBoolToObject(v,"memoryAvailable",!a->corrupt)||!(a->last_tool[0]?cJSON_AddStringToObject(v,"lastTool",a->last_tool):cJSON_AddNullToObject(v,"lastTool"))||!cJSON_AddStringToObject(v,"warning",a->warning)){cJSON_Delete(v);return NULL;}return v;}
cJSON *desk_agent_memory_list(const DeskAgent *a){cJSON *v,*entries;if(!a)return NULL;v=cJSON_CreateObject();entries=cJSON_Duplicate(a->entries,1);if(!v||!entries){cJSON_Delete(v);cJSON_Delete(entries);return NULL;}if(!cJSON_AddItemToObject(v,"entries",entries)){cJSON_Delete(entries);cJSON_Delete(v);return NULL;}if(!cJSON_AddNumberToObject(v,"schemaVersion",1)||!cJSON_AddNumberToObject(v,"revision",a->revision)||!cJSON_AddBoolToObject(v,"available",!a->corrupt)||!cJSON_AddStringToObject(v,"error",a->warning)){cJSON_Delete(v);return NULL;}return v;}
cJSON *desk_agent_memory_read(const DeskAgent *a,const char *key,char *error){cJSON *p;if(!a||!safe(key,32)){fail(error,"Invalid memory key");return NULL;}if(a->corrupt){fail(error,a->warning);return NULL;}p=entry(a,key);if(!p){fail(error,"Memory key not found");return NULL;}return cJSON_Duplicate(p,1);}
static int commit(DeskAgent *a,cJSON *next,double revision,char *error){cJSON *v;char *raw;int ok;char temporary[DESK_PATH];snprintf(temporary,sizeof(temporary),"%s.new",a->path);if(regular(temporary)<0){cJSON_Delete(next);return fail(error,"Unsafe temporary memory file; write refused");}if(a->corrupt){cJSON_Delete(next);return fail(error,a->warning);}if(regular(a->path)<0){cJSON_Delete(next);a->corrupt=1;snprintf(a->warning,sizeof(a->warning),"Unsafe memory file; writes disabled");return fail(error,a->warning);}if(!isfinite(revision)||revision!=a->revision||a->revision>=SAFE_REV){cJSON_Delete(next);return fail(error,"Memory revision conflict or exhausted");}v=cJSON_CreateObject();if(!v){cJSON_Delete(next);return fail(error,"Agent out of memory");}if(!cJSON_AddNumberToObject(v,"schemaVersion",1)||!cJSON_AddNumberToObject(v,"revision",a->revision+1)||!cJSON_AddItemToObject(v,"entries",next)){cJSON_Delete(next);cJSON_Delete(v);return fail(error,"Agent out of memory");}raw=cJSON_PrintUnformatted(v);if(!raw){cJSON_Delete(v);return fail(error,"Agent out of memory");}if(strlen(raw)>MEMORY_LIMIT){cJSON_free(raw);cJSON_Delete(v);return fail(error,"Memory storage limit exceeded");}ok=desk_write_atomic(a->path,raw,error);cJSON_free(raw);if(ok){cJSON_Delete(a->entries);a->entries=cJSON_DetachItemFromObjectCaseSensitive(v,"entries");a->revision++;}cJSON_Delete(v);return ok;}
int desk_agent_memory_write(DeskAgent *a,const char *key,const char *value,double revision,char *error){cJSON *next,*item;int index=0;if(!a||!safe(key,32)||!utf8(value,1024))return fail(error,"Invalid memory key/value");if(!entry(a,key)&&cJSON_GetArraySize(a->entries)>=16)return fail(error,"Memory entry limit exceeded");next=cJSON_Duplicate(a->entries,1);item=cJSON_CreateObject();if(!next||!item){cJSON_Delete(next);cJSON_Delete(item);return fail(error,"Agent out of memory");}if(!cJSON_AddStringToObject(item,"key",key)||!cJSON_AddStringToObject(item,"value",value)){cJSON_Delete(item);cJSON_Delete(next);return fail(error,"Agent out of memory");}{cJSON *p;for(p=next->child;p;p=p->next,index++)if(!strcmp(dj_str(p,"key",""),key))break;if(p)cJSON_DeleteItemFromArray(next,index);}if(!cJSON_AddItemToArray(next,item)){cJSON_Delete(item);cJSON_Delete(next);return fail(error,"Agent out of memory");}return commit(a,next,revision,error);}
int desk_agent_memory_delete(DeskAgent *a,const char *key,double revision,char *error){cJSON *next,*p;int i=0;if(!a||!safe(key,32)||!entry(a,key))return fail(error,"Memory key not found");next=cJSON_Duplicate(a->entries,1);if(!next)return fail(error,"Agent out of memory");for(p=next->child;p;p=p->next,i++)if(!strcmp(dj_str(p,"key",""),key))break;cJSON_DeleteItemFromArray(next,i);return commit(a,next,revision,error);}
int desk_agent_memory_clear(DeskAgent *a,char *error){cJSON *empty;if(!a)return fail(error,"Agent unavailable");empty=cJSON_CreateArray();if(!empty)return fail(error,"Agent out of memory");return commit(a,empty,a->revision,error);}
static int builtin(const char *name){return !strcmp(name,"memory_list")||!strcmp(name,"memory_read")||!strcmp(name,"memory_write")||!strcmp(name,"memory_delete");}
static int memory_args(const char *name,const cJSON *args){const char *keys[]={"key","value","expectedRevision"};if(!strcmp(name,"memory_list"))return object(args,keys,0);if(!strcmp(name,"memory_read"))return object(args,keys,1)&&safe(dj_str(args,"key",NULL),32);if(!object(args,keys,3)||!safe(dj_str(args,"key",NULL),32)||!cJSON_IsNumber(dj_get(args,"expectedRevision"))||!isfinite(dj_num(args,"expectedRevision",-1))||dj_num(args,"expectedRevision",-1)<0||floor(dj_num(args,"expectedRevision",-1))!=dj_num(args,"expectedRevision",-1)||dj_num(args,"expectedRevision",-1)>SAFE_REV)return 0;if(!strcmp(name,"memory_delete"))return !dj_get(args,"value");return utf8(dj_str(args,"value",NULL),1024);}
static cJSON *memory_exec(DeskAgent *a,const char *name,const cJSON *args,char *error){if(!strcmp(name,"memory_list"))return desk_agent_memory_list(a);if(!strcmp(name,"memory_read"))return desk_agent_memory_read(a,dj_str(args,"key",""),error);if(!strcmp(name,"memory_write")){if(!desk_agent_memory_write(a,dj_str(args,"key",""),dj_str(args,"value",""),dj_num(args,"expectedRevision",-1),error))return NULL;}else if(!desk_agent_memory_delete(a,dj_str(args,"key",""),dj_num(args,"expectedRevision",-1),error))return NULL;return desk_agent_status(a);}
int desk_agent_process_reply(DeskAgent *a,const cJSON *message,DeskAgentValidate validate,DeskAgentExecute execute,void *context,cJSON **messages,char *error){
    const char *mkeys[]={"role","content","tool_calls","reasoning_content"},*tkeys[]={"id","type","function"},*fkeys[]={"name","arguments"};
    const cJSON *calls,*call,*fn;const char *ids[8],*names[8];cJSON *args[8]={0},*out=NULL,*assistant=NULL,*results[8]={0};unsigned n=0,i,j;int success=0;
    if(messages)*messages=NULL;if(!a||!messages||!a->running)return fail(error,"Agent is not running");if(a->rounds>=4)return fail(error,"Agent round limit reached");
    if(!object(message,mkeys,4)||strcmp(dj_str(message,"role","assistant"),"assistant")||!tree(message,0))return fail(error,"Invalid assistant message");
    if(dj_get(message,"content")&&!cJSON_IsNull(dj_get(message,"content"))&&!cJSON_IsString(dj_get(message,"content")))return fail(error,"Invalid assistant content");
    calls=dj_get(message,"tool_calls");if(!calls){a->rounds++;return 1;}if(!cJSON_IsArray(calls)||(n=(unsigned)cJSON_GetArraySize(calls))==0||n>8||a->calls+n>8||a->rounds>=3)return fail(error,"Agent tool/round budget exceeded");
    for(i=0;i<n;i++){const char *raw;call=cJSON_GetArrayItem(calls,(int)i);fn=dj_get(call,"function");if(!object(call,tkeys,3)||strcmp(dj_str(call,"type",""),"function")||!object(fn,fkeys,2)){fail(error,"Invalid tool call structure");goto done;}ids[i]=dj_str(call,"id",NULL);names[i]=dj_str(fn,"name",NULL);raw=dj_str(fn,"arguments",NULL);if(!safe(ids[i],64)||!safe(names[i],64)||!raw||strlen(raw)>4096||strstr(raw,"\\u0000")){fail(error,"Invalid tool ID/name/arguments");goto done;}for(j=0;j<i;j++)if(!strcmp(ids[i],ids[j])){fail(error,"Duplicate tool ID");goto done;}for(j=0;j<a->calls;j++)if(!strcmp(ids[i],a->ids[j])){fail(error,"Replayed tool ID");goto done;}args[i]=dj_parse(raw);if(!cJSON_IsObject(args[i])||!tree(args[i],0)){fail(error,"Invalid tool arguments JSON");goto done;}if(builtin(names[i])){if(!memory_args(names[i],args[i])){fail(error,"Invalid memory tool arguments");goto done;}}if(!validate||!validate(context,names[i],args[i],error))goto done;if(!builtin(names[i])&&!execute){fail(error,"Tool executor unavailable");goto done;}}
    /* Allocate the wire skeleton before any effects; every effect has a reserved result. */
    out=cJSON_CreateArray();assistant=cJSON_Duplicate(message,1);if(!out||!assistant){fail(error,"Agent out of memory");goto done;}if(!cJSON_AddItemToArray(out,assistant)){fail(error,"Agent out of memory");goto done;}assistant=NULL;
    for(i=0;i<n;i++){results[i]=cJSON_CreateObject();if(!results[i]||!cJSON_AddStringToObject(results[i],"role","tool")||!cJSON_AddStringToObject(results[i],"tool_call_id",ids[i])||!cJSON_AddStringToObject(results[i],"content","{\"error\":\"Tool result unavailable\"}")){fail(error,"Agent out of memory");goto done;}}
    a->rounds++;for(i=0;i<n;i++){char tool_error[DESK_ERR]={0};cJSON *result;char *encoded;if(!a->running){fail(error,"Agent cancelled during tool batch");goto done;}strcpy(a->last_tool,names[i]);strcpy(a->ids[a->calls++],ids[i]);result=builtin(names[i])?memory_exec(a,names[i],args[i],tool_error):execute(context,names[i],args[i],tool_error);if(!a->running){cJSON_Delete(result);fail(error,"Agent cancelled during tool execution");goto done;}if(!result){result=cJSON_CreateObject();if(result&&!cJSON_AddStringToObject(result,"error",*tool_error?tool_error:"Tool failed")){cJSON_Delete(result);result=NULL;}}encoded=result?cJSON_PrintUnformatted(result):NULL;cJSON_Delete(result);if(encoded&&strlen(encoded)<=32768)cJSON_SetValuestring(dj_get(results[i],"content"),encoded);cJSON_free(encoded);if(!cJSON_AddItemToArray(out,results[i])){fail(error,"Agent out of memory after tool execution");goto done;}results[i]=NULL;}
    *messages=out;out=NULL;success=1;
done:for(i=0;i<8;i++){cJSON_Delete(args[i]);cJSON_Delete(results[i]);}cJSON_Delete(out);cJSON_Delete(assistant);return success;
}
