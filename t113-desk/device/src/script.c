#include "desk.h"
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { LUA_MEMORY_LIMIT=4*1024*1024, LUA_INSTRUCTION_LIMIT=200000, LUA_HOOK_STEP=1000 };
typedef struct Call {
    size_t used;unsigned instructions;
    const char *source,*function;
    const cJSON *ctx,*event;
    cJSON *result;
    const void *ancestors[20];
    unsigned entries;
    char error[DESK_ERR];
} Call;
static void *limited_alloc(void *ud,void *ptr,size_t old,size_t size){
    Call *call=(Call*)ud;void *next;if(!ptr)old=0;
    if(!size){free(ptr);call->used-=old;return NULL;}
    if(size>old&&size-old>LUA_MEMORY_LIMIT-call->used)return NULL;
    next=realloc(ptr,size);if(next)call->used=call->used-old+size;return next;
}
static void instruction_hook(lua_State *L,lua_Debug *debug){
    Call *call;void *ud;(void)debug;lua_getallocf(L,&ud);call=(Call*)ud;
    call->instructions+=LUA_HOOK_STEP;if(call->instructions>=LUA_INSTRUCTION_LIMIT)luaL_error(L,"Card instruction budget exceeded");
}
static void push_json(lua_State *L,const cJSON *v,int depth){
    cJSON *it;int i=1;if(depth>32)luaL_error(L,"Context nesting limit");
    if(!lua_checkstack(L,4))luaL_error(L,"Context stack budget exceeded");
    if(!v||dj_type(v,cJSON_NULL))lua_pushnil(L);
    else if(dj_type(v,cJSON_True)||dj_type(v,cJSON_False))lua_pushboolean(L,dj_type(v,cJSON_True));
    else if(dj_type(v,cJSON_Number)){double n=v->valuedouble;if(isfinite(n)&&floor(n)==n&&n>=-9007199254740991.0&&n<=9007199254740991.0)lua_pushinteger(L,(lua_Integer)n);else lua_pushnumber(L,n);}
    else if(dj_type(v,cJSON_String))lua_pushstring(L,v->valuestring);
    else{lua_newtable(L);for(it=v->child;it;it=it->next){push_json(L,it,depth+1);if(dj_type(v,cJSON_Array))lua_rawseti(L,-2,i++);else lua_setfield(L,-2,it->string);}}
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
    if(luaL_loadbufferx(L,call->source,strlen(call->source),"card.lua","t")!=LUA_OK)return lua_error(L);
    lua_call(L,0,1);if(lua_istable(L,-1))module=lua_gettop(L);
    if(module)lua_getfield(L,module,call->function);else lua_getglobal(L,call->function);
    if(lua_isnil(L,-1)&&module){lua_pop(L,1);lua_getglobal(L,call->function);}
    if(!lua_isfunction(L,-1)){
        if(!strcmp(call->function,"on_event")){call->result=cJSON_CreateNull();return 0;}
        return luaL_error(L,"Card must export render(ctx)");
    }
    push_json(L,call->ctx,0);if(call->event)push_json(L,call->event,0);
    lua_call(L,call->event?2:1,1);
    call->result=pull_json(L,-1,0,0,call);if(!call->result)return luaL_error(L,"%s",*call->error?call->error:"Card output limit exceeded");
    return 0;
}
cJSON *desk_lua_call(const char *source,const char *function,const cJSON *ctx,const cJSON *event,char *error){
    Call call;lua_State *L;int status;memset(&call,0,sizeof(call));
    if(!source||strlen(source)>DESK_MAX_SOURCE){snprintf(error,DESK_ERR,"Card source must be at most 128 KiB");return NULL;}
    call.source=source;call.function=function;call.ctx=ctx;call.event=event;
    L=lua_newstate(limited_alloc,&call);if(!L){snprintf(error,DESK_ERR,"Cannot allocate card sandbox");return NULL;}
    lua_sethook(L,instruction_hook,LUA_MASKCOUNT,LUA_HOOK_STEP);
    lua_pushcfunction(L,protected_call);lua_pushlightuserdata(L,&call);
    status=lua_pcall(L,1,0,0);
    if(status!=LUA_OK){const char *message=lua_tostring(L,-1);snprintf(error,DESK_ERR,"%s",message?message:"Card sandbox failed");cJSON_Delete(call.result);call.result=NULL;}
    lua_close(L);return call.result;
}
