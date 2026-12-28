#include "desk.h"
#include "lua.h"
#include "card_kit.inc"
#include "lauxlib.h"
#include "lualib.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LUA_MEMORY_LIMIT=4*1024*1024, LUA_INSTRUCTION_LIMIT=200000, LUA_HOOK_STEP=1000 };
typedef struct Call {
    size_t used,peak;unsigned instructions;
    const char *source,*function;
    DeskChunk *kit,*program;
    const cJSON *ctx,*event,*daily;
    cJSON *result;
    const void *ancestors[20];
    unsigned entries;
    char error[DESK_ERR];
} Call;
static void *limited_alloc(void *ud,void *ptr,size_t old,size_t size){
    Call *call=(Call*)ud;void *next;if(!ptr)old=0;
    if(!size){free(ptr);call->used-=old;return NULL;}
    if(size>old&&size-old>LUA_MEMORY_LIMIT-call->used)return NULL;
    next=realloc(ptr,size);if(next){call->used=call->used-old+size;if(call->used>call->peak)call->peak=call->used;}return next;
}
static void instruction_hook(lua_State *L,lua_Debug *debug){
    Call *call;void *ud;(void)debug;lua_getallocf(L,&ud);call=(Call*)ud;
    call->instructions+=LUA_HOOK_STEP;if(call->instructions>=LUA_INSTRUCTION_LIMIT)luaL_error(L,"Card instruction budget exceeded");
}
/* Only opt-in renderers with a canonical history can omit redundant day arrays.
 * This read-only conversion never removes a field from the persisted snapshot. */
typedef enum { AS_IS, AS_CTX, AS_DATA, AS_USAGE, AS_PERIODS, AS_PERIOD } FeedPart;
static int daily_slice(lua_State *L);
static void push_json(lua_State *L,const cJSON *v,int depth,FeedPart part,const cJSON *slice){
    cJSON *it;int i=1;if(depth>32)luaL_error(L,"Context nesting limit");
    if(!lua_checkstack(L,4))luaL_error(L,"Context stack budget exceeded");
    if(!v||dj_type(v,cJSON_NULL))lua_pushnil(L);
    else if(dj_type(v,cJSON_True)||dj_type(v,cJSON_False))lua_pushboolean(L,dj_type(v,cJSON_True));
    else if(dj_type(v,cJSON_Number)){double n=v->valuedouble;if(isfinite(n)&&floor(n)==n&&n>=-9007199254740991.0&&n<=9007199254740991.0)lua_pushinteger(L,(lua_Integer)n);else lua_pushnumber(L,n);}
    else if(dj_type(v,cJSON_String))lua_pushstring(L,v->valuestring);
    else{
        int count=cJSON_GetArraySize(v),array=dj_type(v,cJSON_Array);
        lua_createtable(L,array?count:0,array?0:count);
        for(it=v->child;it;it=it->next){
            FeedPart child=AS_IS;
            if(part==AS_PERIODS)child=AS_PERIOD;
            else if(part!=AS_IS&&it->string){
                if((part==AS_USAGE||part==AS_PERIOD)&&!strcmp(it->string,"daily"))continue;
                if(part==AS_CTX&&!strcmp(it->string,"data"))child=AS_DATA;
                if(part==AS_DATA&&!strcmp(it->string,"usage"))child=AS_USAGE;
                if(part==AS_USAGE&&!strcmp(it->string,"windows"))child=AS_PERIODS;
            }
            if(it==slice)lua_pushcfunction(L,daily_slice);
            else push_json(L,it,depth+1,child,slice);
            if(dj_type(v,cJSON_Array))lua_rawseti(L,-2,i++);else lua_setfield(L,-2,it->string);
        }
    }
}
/* The built-in AI renderer requests its own inclusive bounds after resolving
 * source timezone, coverage and period. No date arithmetic is duplicated in C.
 * Retain duplicates, input order and unrecognised dates for Lua validation. */
static int daily_slice(lua_State *L){
    void *ud;lua_getallocf(L,&ud);Call *call=(Call *)ud;
    const cJSON *days=call->daily;call->daily=NULL;
    if(!days)return luaL_error(L,"Daily range already consumed");
    size_t n,m;const char *from=luaL_checklstring(L,1,&n),*to=luaL_checklstring(L,2,&m);
    int filter=n==10&&m==10&&strcmp(from,to)<=0;
    lua_newtable(L);int i=0;
    for(const cJSON *row=days->child;row;row=row->next){
        const char *day=dj_str(row,"date","");
        if(filter&&strlen(day)==10&&day[4]=='-'&&day[7]=='-'&&strspn(day,"0123456789-")==10&&
           (strcmp(day,from)<0||strcmp(day,to)>0))continue;
        push_json(L,row,5,AS_IS,NULL);lua_rawseti(L,-2,++i);
    }
    return 1;
}
/* `notes` in CardAction is a command object, not the snapshot's note list.
 * Nonempty Lua lists already carry numeric indices; only unambiguous empty
 * list fields belong here. */
static int array_key(const char *key){const char *keys[]={"nodes","actions","values","xValues","palette","series","bands","history","conversations","stocks","models","daily","warnings","weekdays","alarms","laps","ringing","tasks"};size_t i;for(i=0;i<sizeof(keys)/sizeof(*keys);i++)if(!strcmp(keys[i],key))return 1;return 0;}
/* Lua pattern backtracking executes in C and cannot be interrupted by the
 * instruction hook. Keep these useful APIs, but only for bounded literals. */
static int literal_pattern(lua_State *L){
    size_t input_size,pattern_size,i;const char *pattern;int arguments=lua_gettop(L),plain=lua_toboolean(L,lua_upvalueindex(2))&&lua_toboolean(L,4);
    (void)luaL_checklstring(L,1,&input_size);pattern=luaL_checklstring(L,2,&pattern_size);
    if(input_size>65536||pattern_size>256)return luaL_error(L,"String search size budget exceeded");
    if(!plain)for(i=0;i<pattern_size;i++)if(pattern[i]&&strchr("^$()%.[]*+-?",pattern[i]))return luaL_error(L,"Lua patterns are disabled; use literal strings (or string.find with plain=true)");
    lua_pushvalue(L,lua_upvalueindex(1));lua_insert(L,1);lua_call(L,arguments,LUA_MULTRET);return lua_gettop(L);
}
static cJSON *pull_json(lua_State *L,int index,int depth,int array_hint,Call *call){
    cJSON *value=NULL,*child;int type,i;size_t len;const char *s;const void *pointer;unsigned count=0;
    index=lua_absindex(L,index);type=lua_type(L,index);
    if(!lua_checkstack(L,4)){snprintf(call->error,sizeof(call->error),"Output stack budget exceeded");return NULL;}
    if(depth>16||++call->entries>8192){snprintf(call->error,sizeof(call->error),"Card output nesting/size limit");return NULL;}
    switch(type){
    case LUA_TNIL:return cJSON_CreateNull();
    case LUA_TBOOLEAN:return cJSON_CreateBool(lua_toboolean(L,index));
    case LUA_TNUMBER:{double n=lua_tonumber(L,index);if(isfinite(n))return cJSON_CreateNumber(n);break;}
    case LUA_TSTRING:s=lua_tolstring(L,index,&len);if(len<=16384&&strlen(s)==len)return cJSON_CreateString(s);break;
    case LUA_TTABLE:
        pointer=lua_topointer(L,index);for(i=0;i<depth;i++)if(call->ancestors[i]==pointer){snprintf(call->error,sizeof(call->error),"Card output contains a cycle");return NULL;}call->ancestors[depth]=pointer;
        len=lua_rawlen(L,index);if(len>8192)break;
        value=(len||array_hint)?cJSON_CreateArray():cJSON_CreateObject();
        lua_pushnil(L);
        while(lua_next(L,index)){
            if(++count>8192){lua_pop(L,2);cJSON_Delete(value);return NULL;}
            if(dj_type(value,cJSON_Array)){
                lua_Integer k=lua_isinteger(L,-2)?lua_tointeger(L,-2):0;
                if(k<1||(size_t)k>len){lua_pop(L,2);cJSON_Delete(value);snprintf(call->error,sizeof(call->error),"Card arrays must have consecutive integer indices");return NULL;}
            }else if(lua_type(L,-2)!=LUA_TSTRING){lua_pop(L,2);cJSON_Delete(value);snprintf(call->error,sizeof(call->error),"Card object keys must be strings");return NULL;}
            lua_pop(L,1);
        }
        if(dj_type(value,cJSON_Array)){
            for(i=1;i<=(int)len;i++){lua_rawgeti(L,index,i);child=pull_json(L,-1,depth+1,0,call);lua_pop(L,1);if(!child){cJSON_Delete(value);return NULL;}cJSON_AddItemToArray(value,child);}
        }else{
            lua_pushnil(L);while(lua_next(L,index)){s=lua_tostring(L,-2);if(strlen(s)>128){lua_pop(L,2);cJSON_Delete(value);return NULL;}child=pull_json(L,-1,depth+1,array_key(s),call);lua_pop(L,1);if(!child){lua_pop(L,1);cJSON_Delete(value);return NULL;}cJSON_AddItemToObject(value,s,child);}
        }
        return value;
    default:break;
    }
    snprintf(call->error,sizeof(call->error),"Card returned a non-JSON or oversized value");return NULL;
}
/* Only the trusted C loader can populate this cache, from source accepted by
 * Lua's text parser. Never persist or import bytecode. Each invocation still
 * creates a fresh sandbox with its own globals, allocation and instruction limits. */
#define CHUNK_BYTES (128u*1024u)
#define ALL_CHUNKS (384u*1024u)
typedef struct { unsigned char *bytes; size_t used,capacity; } ChunkWriter;
static int write_chunk(lua_State *L,const void *src,size_t size,void *ud){
    (void)L;ChunkWriter *w=ud;
    if(!size)return 0;
    if(size>CHUNK_BYTES-w->used)return 1;
    if(w->used+size>w->capacity){
        size_t next=w->capacity?w->capacity:4096;
        while(next<w->used+size)next*=2;
        void *p=realloc(w->bytes,next);if(!p)return 1;
        w->bytes=p;w->capacity=next;
    }
    memcpy(w->bytes+w->used,src,size);w->used+=size;return 0;
}
static int load_chunk(lua_State *L,const char *source,size_t size,const char *name,DeskChunk *target){
    if(target&&target->bytes){
        target->used_at=desk_millis();
        return luaL_loadbufferx(L,(const char*)target->bytes,target->size,name,"b");
    }
    int status=luaL_loadbufferx(L,source,size,name,"t");
    if(status==LUA_OK&&target){
        ChunkWriter out={0};
        if(lua_dump(L,write_chunk,&out,0)||!out.used)free(out.bytes);
        else{
            void *fit=realloc(out.bytes,out.used);
            if(fit){target->bytes=fit;target->size=out.used;target->used_at=desk_millis();}
            else free(out.bytes);
        }
    }
    return status;
}
static void trim_chunks(Desk *d){
    for(;;){
        size_t n=d->kit_chunk.size;DeskChunk *old=NULL;
        for(size_t i=0;i<d->card_count;i++){
            DeskChunk *v=&d->cards[i].chunk;n+=v->size;
            if(v->size&&(!old||v->used_at<old->used_at))old=v;
        }
        if(n<=ALL_CHUNKS||!old)return;
        free(old->bytes);memset(old,0,sizeof(*old));
    }
}
static int protected_call(lua_State *L){
    Call *call=(Call*)lua_touserdata(L,1);int module=0;const char *blocked[]={"dofile","loadfile","load","collectgarbage","print","warn","pcall","xpcall","require","package","io","os","debug","coroutine"};size_t i;
    luaL_requiref(L,"_G",luaopen_base,1);lua_pop(L,1);
    luaL_requiref(L,LUA_TABLIBNAME,luaopen_table,1);lua_pop(L,1);
    luaL_requiref(L,LUA_STRLIBNAME,luaopen_string,1);lua_pop(L,1);
    luaL_requiref(L,LUA_MATHLIBNAME,luaopen_math,1);lua_pop(L,1);
    luaL_requiref(L,LUA_UTF8LIBNAME,luaopen_utf8,1);lua_pop(L,1);
    for(i=0;i<sizeof(blocked)/sizeof(*blocked);i++){lua_pushnil(L);lua_setglobal(L,blocked[i]);}
    lua_getglobal(L,"string");lua_pushnil(L);lua_setfield(L,-2,"dump");lua_pop(L,1);
    {const char *names[]={"find","match","gmatch","gsub"};lua_getglobal(L,"string");for(i=0;i<4;i++){lua_getfield(L,-1,names[i]);lua_pushboolean(L,i==0);lua_pushcclosure(L,literal_pattern,2);lua_setfield(L,-2,names[i]);}lua_pop(L,1);}
    if(strstr(call->source,"DSC.")){
        if(load_chunk(L,(const char*)desk_card_kit,sizeof(desk_card_kit),"card-kit.lua",call->kit)!=LUA_OK)return lua_error(L);
        lua_call(L,0,1);lua_setglobal(L,"DSC");
    }
    if(load_chunk(L,call->source,strlen(call->source),"card.lua",call->program)!=LUA_OK)return lua_error(L);
    lua_call(L,0,1);if(lua_istable(L,-1))module=lua_gettop(L);
    if(module)lua_getfield(L,module,call->function);else lua_getglobal(L,call->function);
    if(lua_isnil(L,-1)&&module){lua_pop(L,1);lua_getglobal(L,call->function);}
    if(!lua_isfunction(L,-1)){
        if(!strcmp(call->function,"on_event")){call->result=cJSON_CreateNull();return 0;}
        return luaL_error(L,"Card must export render(ctx)");
    }
    static const char marker[]="-- dsc-feed: usage-history-v1\n";
    FeedPart part=AS_IS;
    if(!strncmp(call->source,marker,sizeof marker-1)){
        const cJSON *u=dj_get(dj_get(call->ctx,"data"),"usage");
        const cJSON *days=dj_get(dj_get(u,"history"),"daily");
        if(cJSON_IsArray(days)&&days->child)part=AS_CTX;
    }
    static const char range_marker[]="-- dsc-days: selected-v1\n";
    if(call->program&&part==AS_CTX&&!strcmp(call->function,"render")&&
       !strncmp(call->source+sizeof marker-1,range_marker,sizeof range_marker-1)){
        const cJSON *u=dj_get(dj_get(call->ctx,"data"),"usage");
        call->daily=dj_get(dj_get(u,"history"),"daily");
    }
    push_json(L,call->ctx,0,part,call->daily);if(call->event)push_json(L,call->event,0,AS_IS,NULL);
    lua_call(L,call->event?2:1,1);
    call->result=pull_json(L,-1,0,0,call);if(!call->result)return luaL_error(L,"%s",*call->error?call->error:"Card output limit exceeded");
    return 0;
}
static cJSON *invoke(const char *source,const char *function,const cJSON *ctx,const cJSON *event,
                     char *error,size_t *peak,DeskChunk *kit,DeskChunk *program){
    if(peak)*peak=0;
    Call call;lua_State *L;int status;memset(&call,0,sizeof(call));
    if(!source||strlen(source)>DESK_MAX_SOURCE){snprintf(error,DESK_ERR,"Card source must be at most 128 KiB");return NULL;}
    call.kit=kit;call.program=program;
    call.source=source;call.function=function;call.ctx=ctx;call.event=event;
    L=lua_newstate(limited_alloc,&call);if(!L){snprintf(error,DESK_ERR,"Cannot allocate card sandbox");return NULL;}
    lua_sethook(L,instruction_hook,LUA_MASKCOUNT,LUA_HOOK_STEP);
    lua_pushcfunction(L,protected_call);lua_pushlightuserdata(L,&call);
    status=lua_pcall(L,1,0,0);
    if(status!=LUA_OK){const char *message=lua_tostring(L,-1);snprintf(error,DESK_ERR,"%s",message?message:"Card sandbox failed");cJSON_Delete(call.result);call.result=NULL;}
    if(peak)*peak=call.peak;
    lua_close(L);return call.result;
}
cJSON *desk_lua_measured(const char *source,const char *function,const cJSON *ctx,const cJSON *event,char *error,size_t *peak){
    return invoke(source,function,ctx,event,error,peak,NULL,NULL);
}
cJSON *desk_run_card(Desk *d,DeskCard *card,const char *fn,const cJSON *ctx,const cJSON *event,char *error,size_t *peak){
    /* The built-in source is immutable for the lifetime of an installed card. */
    if(!card->builtin)return desk_lua_measured(card->source,fn,ctx,event,error,peak);
    cJSON *v=invoke(card->source,fn,ctx,event,error,peak,&d->kit_chunk,&card->chunk);
    trim_chunks(d);return v;
}
cJSON *desk_lua_call(const char *source,const char *function,const cJSON *ctx,const cJSON *event,char *error){
    return desk_lua_measured(source,function,ctx,event,error,NULL);
}
