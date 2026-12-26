#include "desk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int failures;
#define CHECK(condition,message) do{if(!(condition)){fprintf(stderr,"FAIL: %s\n",message);failures++;}}while(0)
int main(void){
    char error[DESK_ERR]={0};cJSON *ctx,*scene,*state,*event,*v;Desk d;DeskCard card;char deep[256];int i;
    memset(&d,0,sizeof(d));memset(&card,0,sizeof(card));d.width=480;d.height=300;d.headless=1;d.display_lock=-1;d.gpio_fd=-1;d.settings=desk_default_settings();d.data=desk_default_data();
    card.manifest=dj_parse("{\"permissions\":[\"clock\",\"storage.state\"]}");card.settings=cJSON_CreateObject();card.state=dj_parse("{\"count\":3}");ctx=desk_context(&d,&card);
    CHECK(!strcmp(dj_str(ctx,"timeZone",""),"Asia/Shanghai"),"device-local time zone");CHECK(strstr(dj_str(ctx,"now",""),"+08:00")!=NULL,"local ISO offset");
    scene=desk_lua_call("return {render=function(ctx) assert(os==nil and io==nil and require==nil and load==nil and debug==nil and pcall==nil); return {width=ctx.width,height=ctx.height,background='#000000',nodes={},actions={}} end}","render",ctx,NULL,error);
    CHECK(scene&&desk_scene_valid(scene,error),"module sandbox and empty node/action arrays");cJSON_Delete(scene);
    scene=desk_lua_call("function render(ctx) return {width=ctx.width,height=ctx.height,background='#000000',nodes={{id='x',type='text',x=1,y=2,text='hello'}}} end","render",ctx,NULL,error);
    CHECK(scene&&desk_scene_valid(scene,error),"global render compatibility");cJSON_Delete(scene);
    scene=desk_lua_call("return {render=function() while true do end end}","render",ctx,NULL,error);CHECK(!scene&&strstr(error,"budget"),"infinite loop instruction budget");cJSON_Delete(scene);
    scene=desk_lua_call("return {render=function() return string.rep('a',32*1024*1024) end}","render",ctx,NULL,error);CHECK(!scene,"allocator memory budget");cJSON_Delete(scene);
    scene=desk_lua_call("return {render=function() local t={};t.self=t;return t end}","render",ctx,NULL,error);CHECK(!scene&&strstr(error,"cycle"),"cyclic output rejected");cJSON_Delete(scene);
    scene=desk_lua_call("return {render=function() return {text=string.gsub('2026T12','T',' ')} end}","render",ctx,NULL,error);CHECK(scene&&!strcmp(dj_str(scene,"text",""),"2026 12"),"bounded literal string operations");cJSON_Delete(scene);
    scene=desk_lua_call("return {render=function() return string.match(string.rep('a',100),'a*a*a*a*a*a*b') end}","render",ctx,NULL,error);CHECK(!scene&&strstr(error,"patterns"),"native pattern backtracking cannot bypass instruction budget");cJSON_Delete(scene);
    scene=desk_lua_call("return {render=function() return string.match('abc',string.char(0)..'a*a*b') end}","render",ctx,NULL,error);CHECK(!scene&&strstr(error,"patterns"),"embedded NUL cannot bypass pattern validation");cJSON_Delete(scene);
    event=dj_parse("{\"type\":\"click\"}");state=desk_lua_call("return {on_event=function(ctx,event) return {count=ctx.state.count+1} end}","on_event",ctx,event,error);CHECK(state&&dj_num(state,"count",0)==4,"event returns explicit state");cJSON_Delete(state);cJSON_Delete(event);
    state=desk_lua_call("return {render=function(ctx) return {text=tostring(ctx.state.count)} end}","render",ctx,NULL,error);CHECK(state&&!strcmp(dj_str(state,"text",""),"3"),"JSON integer semantics survive Lua roundtrip");cJSON_Delete(state);
    state=desk_lua_call("return {}","on_event",ctx,NULL,error);CHECK(dj_type(state,cJSON_NULL),"missing event callback preserves state");cJSON_Delete(state);
    v=desk_default_settings();dj_set(v,"rotation",cJSON_CreateNumber(45));CHECK(!desk_settings_valid(v,error),"invalid settings rejected");cJSON_Delete(v);
    memset(deep,0,sizeof(deep));for(i=0;i<40;i++)deep[i]='[';deep[40]='0';for(i=41;i<81;i++)deep[i]=']';CHECK(!dj_parse(deep),"JSON nesting preflight");CHECK(!dj_parse("{} trailing"),"JSON trailing data rejected");
    CHECK(desk_id_valid("ai-usage")&&!desk_id_valid("../secret")&&!desk_id_valid("a/b"),"card path traversal rejected");
    dj_set(d.data,"demo",cJSON_CreateTrue());cJSON_Delete(ctx);ctx=desk_context(&d,&card);CHECK(dj_bool(dj_get(ctx,"data"),"demo",0),"demo annotation preserved");CHECK(!strcmp(dj_str(dj_get(dj_get(ctx,"data"),"usage"),"freshness",""),"unconfigured"),"ungranted usage stays unavailable");
    scene=dj_parse("{\"width\":480,\"height\":300,\"background\":\"#112233\",\"nodes\":[{\"id\":\"rect\",\"type\":\"rect\",\"x\":20,\"y\":20,\"width\":100,\"height\":100,\"color\":\"#00FF00\"},{\"id\":\"line\",\"type\":\"line\",\"x\":1,\"y\":1,\"width\":100,\"height\":20},{\"id\":\"progress\",\"type\":\"progress\",\"x\":20,\"y\":150,\"width\":120,\"height\":12,\"value\":0.5},{\"id\":\"spark\",\"type\":\"sparkline\",\"x\":160,\"y\":20,\"width\":100,\"height\":100,\"values\":[1,2,0,4]},{\"id\":\"bars\",\"type\":\"bars\",\"x\":280,\"y\":20,\"width\":100,\"height\":100,\"values\":[0.2,0.5,0.8]},{\"id\":\"text\",\"type\":\"text\",\"x\":30,\"y\":220,\"text\":\"Native LVGL\",\"fontSize\":20}]}");
    CHECK(desk_renderer_init(&d,NULL,error),"headless native renderer initialization");CHECK(desk_renderer_scene(&d,scene,error),"all six native node renderers");desk_renderer_close(&d);cJSON_Delete(scene);
    cJSON_Delete(ctx);cJSON_Delete(card.manifest);cJSON_Delete(card.settings);cJSON_Delete(card.state);cJSON_Delete(d.settings);cJSON_Delete(d.data);
    if(!failures)puts("Runtime contract checks passed: sandbox, budgets, JSON, permissions, time, six native node types.");return failures?1:0;
}
