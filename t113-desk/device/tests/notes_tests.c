#include "desk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int checks,failures;
#define CHECK(v) do{checks++;if(!(v)){fprintf(stderr,"FAIL %d: %s\n",__LINE__,#v);failures++;}}while(0)
static int act(Desk *d,const char *text){char error[DESK_ERR]={0};cJSON *a=dj_parse(text);int status=desk_notes_action(d,a,error);cJSON_Delete(a);return status;}
/* Run both halves of the editor with the actual Lua sandbox, not a separate
 * dictionary test. In particular the second commit must see the unconsumed tail. */
static cJSON *find_id(const cJSON *frame,const char *key,const char *id){
    cJSON *items=dj_get(frame,key);
    for(cJSON *it=items?items->child:NULL;it;it=it->next)
        if(!strcmp(dj_str(it,"id",""),id))return it;
    return NULL;
}
static cJSON *view(Desk *d,const char *src,int tall,const char *id,double x){
    char error[DESK_ERR]={0};
    cJSON *ctx=dj_parse("{\"surface\":\"detail\",\"focused\":true,\"actionFocus\":0,\"state\":{}}");
    cJSON_AddNumberToObject(ctx,"width",tall?1536:2048);
    cJSON_AddNumberToObject(ctx,"height",tall?2048:1536);
    cJSON_AddStringToObject(ctx,"theme",tall?"light":"dark");
    cJSON_AddItemToObject(ctx,"notes",desk_notes_snapshot(d));
    desk_notes_editor_context(d,ctx);
    if(id){
        cJSON *event=dj_parse("{\"type\":\"action\"}");
        cJSON_AddStringToObject(event,"id",id);
        if(x>=0)cJSON_AddNumberToObject(event,"fractionX",x);
        cJSON *s=desk_lua_call(src,"on_event",ctx,event,error);
        CHECK(s && dj_get(s,"_draft"));
        if(s)desk_notes_take_draft(d,cJSON_DetachItemFromObjectCaseSensitive(s,"_draft"));
        else fprintf(stderr,"%s: %s\n",id,error);
        cJSON_Delete(s);cJSON_Delete(event);cJSON_Delete(ctx);
        return NULL;
    }
    cJSON *f=desk_lua_call(src,"render",ctx,NULL,error);
    if(!f || !desk_scene_valid(f,error)){CHECK(0);fprintf(stderr,"notes render: %s\n",error);}
    cJSON_Delete(ctx);return f;
}
static void spell(Desk *d,const char *src,const char *str){
    const char *rows[]={"qwertyuiop","asdfghjkl","zxcvbnm"};
    for(;*str;str++){
        char id[32]="kbd-separate";
        for(int r=0;r<3;r++){
            const char *p=strchr(rows[r],*str);
            if(p)snprintf(id,sizeof(id),"key-%d-%d",r+1,(int)(p-rows[r])+1);
        }
        view(d,src,0,id,-1);
    }
}
static int gesture(Desk *d,const char *id,double at,double dx,double dy){
    cJSON *a=find_id(d->frame,"actions",id);char err[DESK_ERR]={0};
    if(!a){fprintf(stderr,"Missing action %s\n",id);return 0;}
    double x=(dj_num(a,"x",0)+at*dj_num(a,"width",0))/dj_num(d->frame,"width",1);
    double y=(dj_num(a,"y",0)+.5*dj_num(a,"height",0))/dj_num(d->frame,"height",1);
    if(!desk_home_touch(d,"down",x,y,err)||
       ((dx||dy)&&!desk_home_touch(d,"move",x+dx,y+dy,err))||
       !desk_home_touch(d,"up",x+dx,y+dy,err)){
        fprintf(stderr,"Gesture %s: %s\n",id,err);return 0;
    }
    return 1;
}
static void touch_tests(Desk *parent,const char *src){
    Desk *d=calloc(1,sizeof(*d));CHECK(d!=NULL);if(!d)return;
    char error[DESK_ERR]={0};d->notes=parent->notes;d->headless=d->focused=d->home.enabled=1;
    snprintf(d->state_dir,sizeof(d->state_dir),"%s",parent->state_dir);
    d->width=2048;d->height=1536;d->settings=dj_parse("{\"mode\":\"cards\",\"activeCardId\":\"notes\",\"rotation\":0}");
    d->data=desk_default_data();d->card_count=1;
    DeskCard *c=d->cards;c->source=(char*)src;strcpy(c->id,"notes");c->builtin=c->enabled=1;
    c->manifest=dj_parse("{\"permissions\":[\"notes.local\",\"storage.state\"]}");
    c->settings=cJSON_CreateObject();c->state=cJSON_CreateObject();
    CHECK(desk_render(d,error));
    const char *keys[]={"edit-new","key-2-2","key-2-6","key-1-8"};
    for(unsigned i=0;i<sizeof(keys)/sizeof(keys[0]);++i)CHECK(gesture(d,keys[i],.5,0,0));
    CHECK(gesture(d,"cand-3",.5,-.14,0));CHECK(find_id(d->frame,"actions","cand-prev"));
    CHECK(gesture(d,"cand-3",.5,.14,0));CHECK(!find_id(d->frame,"actions","cand-prev"));
    const char *lines[]={"cand-clear","kbd-mode","key-2-1","kbd-enter","key-3-5","kbd-enter","key-3-3","kbd-enter","key-2-3","kbd-enter","key-1-3"};
    for(unsigned i=0;i<sizeof(lines)/sizeof(lines[0]);++i)CHECK(gesture(d,lines[i],.5,0,0));
    CHECK(!strcmp(dj_str(find_id(d->frame,"nodes","field-body-text"),"text",""),"b"));
    CHECK(gesture(d,"field-body",.5,0,.26));
    CHECK(!strcmp(dj_str(find_id(d->frame,"nodes","field-body-text"),"text",""),"a"));
    CHECK(gesture(d,"field-body",.02,0,0));CHECK(gesture(d,"key-3-1",.5,0,0));
    cJSON *n=dj_get(dj_get(find_id(d->frame,"actions","edit-save"),"notes"),"note");
    CHECK(!strcmp(dj_str(n,"body",""),"za\nb\nc\nd\ne"));
    desk_notes_take_draft(d,NULL);cJSON_Delete(d->frame);cJSON_Delete(d->data);cJSON_Delete(d->settings);
    cJSON_Delete(c->settings);cJSON_Delete(c->state);cJSON_Delete(c->manifest);free(d);
}
static void editor_tests(Desk *d,const char *src){
    view(d,src,0,"edit-new",-1);
    view(d,src,0,"field-title",-1);
    spell(d,src,"nihao");
    cJSON *f=view(d,src,0,NULL,-1);
    CHECK(!strcmp(dj_str(find_id(f,"actions","cand-1"),"label",""),"你好"));
    CHECK(!find_id(f,"actions","edit-save"));cJSON_Delete(f);
    view(d,src,0,"kbd-space",-1);view(d,src,0,"kbd-enter",-1);
    spell(d,src,"mingtianxiawusandiankaihui");
    f=view(d,src,0,NULL,-1);
    CHECK(!strcmp(dj_str(find_id(f,"actions","cand-1"),"label",""),"明天下午三点开会"));
    CHECK(!strcmp(dj_str(find_id(f,"actions","cand-2"),"label",""),"明天"));cJSON_Delete(f);
    view(d,src,0,"cand-2",-1);
    f=view(d,src,1,NULL,-1);
    CHECK(!strcmp(dj_str(find_id(f,"nodes","pinyin"),"text",""),"xia wu san dian kai hui"));cJSON_Delete(f);
    view(d,src,0,"kbd-period",-1);view(d,src,0,"kbd-enter",-1);
    spell(d,src,"xi'an");view(d,src,0,"kbd-space",-1);
    view(d,src,0,"kbd-num",-1);view(d,src,0,"key-1-1",-1);view(d,src,0,"kbd-num",-1);
    spell(d,src,"cezh");view(d,src,0,"kbd-erase",-1);view(d,src,0,"kbd-erase",-1);
    spell(d,src,"shi");view(d,src,0,"kbd-space",-1);
    f=view(d,src,0,NULL,-1);
    cJSON *n=dj_get(dj_get(find_id(f,"actions","edit-save"),"notes"),"note");
    CHECK(!strcmp(dj_str(n,"body",""),"明天下午三点开会。\n西安1测试"));cJSON_Delete(f);
    view(d,src,0,"field-body",0.0);view(d,src,0,"kbd-mode",-1);spell(d,src,"a");
    f=view(d,src,0,NULL,-1);
    CHECK(!strcmp(dj_str(find_id(f,"nodes","field-body-text"),"text",""),"a明天下午三点开会。"));cJSON_Delete(f);
    char full[4097];memset(full,'W',4096);full[4096]=0;
    for(int i=0;i<2;i++){
        cJSON *ctx=cJSON_CreateObject();desk_notes_editor_context(d,ctx);
        cJSON *draft=cJSON_DetachItemFromObjectCaseSensitive(ctx,"noteDraft");
        dj_set(dj_get(draft,"note"),"body",cJSON_CreateString(full));
        dj_set(draft,"cursor",cJSON_CreateNumber(4096));
        desk_notes_take_draft(d,draft);cJSON_Delete(ctx);
        f=view(d,src,i,NULL,-1);
        CHECK(find_id(f,"nodes","entry-cursor")!=NULL);
        CHECK(find_id(f,"actions",i?"field-body-12":"field-body-4")!=NULL);
        n=dj_get(dj_get(find_id(f,"actions","edit-save"),"notes"),"note");
        CHECK(!strcmp(dj_str(n,"body",""),full));cJSON_Delete(f);
        view(d,src,i,"kbd-up",-1);view(d,src,i,"kbd-down",-1);
        memset(full,'\n',4096);
    }
    view(d,src,0,"back",-1);
    view(d,src,0,"edit-new",-1);spell(d,src,"mingt");view(d,src,0,"kbd-space",-1);
    view(d,src,0,"kbd-enter",-1);spell(d,src,"nh");view(d,src,0,"kbd-space",-1);
    f=view(d,src,0,NULL,-1);
    n=dj_get(dj_get(find_id(f,"actions","edit-save"),"notes"),"note");
    CHECK(!strcmp(dj_str(n,"title",""),"明天"));
    CHECK(!strcmp(dj_str(n,"body",""),"明天\n你好"));
    cJSON_Delete(f);
    view(d,src,0,"back",-1);
    touch_tests(d,src);
}
int main(int argc,char **argv){if(argc!=3)return 2;Desk d={0};desk_mkdir(argv[1]);snprintf(d.state_dir,sizeof(d.state_dir),"%s/run-%llu",argv[1],(unsigned long long)desk_millis());desk_mkdir(d.state_dir);desk_notes_load(&d);
 cJSON *s=desk_notes_snapshot(&d);CHECK(dj_bool(s,"writable",0));CHECK(cJSON_GetArraySize(dj_get(s,"notes"))==0);cJSON_Delete(s);
 const char *note="{\"type\":\"note.upsert\",\"expectedRevision\":0,\"note\":{\"id\":\"first\",\"title\":\"我的清单\",\"body\":\"独立存储\",\"kind\":\"checklist\",\"color\":\"blue\",\"pinned\":false,\"archived\":false,\"tasks\":[{\"id\":\"one\",\"text\":\"完成第一项\",\"done\":false}]}}";
 CHECK(act(&d,note)==200);CHECK(act(&d,note)==409);
 /* Exercise the real bundled detail card through the production JSON bridge.
  * A plain Lua render misses object/array conversion errors in action.notes. */
 {char error[DESK_ERR]={0};char *source=desk_read(argv[2],DESK_MAX_SOURCE);
  cJSON *ctx=dj_parse("{\"width\":2048,\"height\":1536,\"surface\":\"detail\",\"focused\":true,\"actionFocus\":0,\"theme\":\"dark\",\"state\":{}}"),*frame=NULL;
  cJSON_AddItemToObject(ctx,"notes",desk_notes_snapshot(&d));CHECK(source!=NULL);
  if(source)frame=desk_lua_call(source,"render",ctx,NULL,error);CHECK(frame!=NULL);if(!frame)fprintf(stderr,"Notes card: %s\n",error);
  cJSON *actions=dj_get(frame,"actions"),*toggle=NULL;CHECK(cJSON_IsArray(actions));
  for(cJSON *a=actions?actions->child:NULL;a;a=a->next)if(!strcmp(dj_str(a,"id",""),"toggle-one"))toggle=dj_get(a,"notes");
  CHECK(cJSON_IsObject(toggle));CHECK(!strcmp(dj_str(toggle,"type",""),"task.toggle"));CHECK(!strcmp(dj_str(toggle,"noteId",""),"first"));
  cJSON_Delete(frame);cJSON_Delete(ctx);if(source)editor_tests(&d,source);free(source);}
 CHECK(act(&d,"{\"type\":\"task.toggle\",\"noteId\":\"first\",\"taskId\":\"one\",\"done\":true,\"expectedRevision\":1}")==200);
 CHECK(act(&d,"{\"type\":\"task.toggle\",\"noteId\":\"first\",\"taskId\":\"missing\",\"done\":true}")==404);
 CHECK(act(&d,"{\"type\":\"note.pin\",\"noteId\":\"first\",\"value\":1}")==400);
 CHECK(act(&d,"{\"type\":\"note.pin\",\"noteId\":\"first\",\"value\":true}")==200);
 desk_notes_close(&d);desk_notes_load(&d);s=desk_notes_snapshot(&d);cJSON *n=cJSON_GetArrayItem(dj_get(s,"notes"),0);CHECK(!strcmp(dj_str(n,"title",""),"我的清单"));CHECK(dj_bool(n,"pinned",0));CHECK(dj_bool(cJSON_GetArrayItem(dj_get(n,"tasks"),0),"done",0));CHECK(dj_num(s,"revision",-1)==3);cJSON_Delete(s);
 CHECK(act(&d,"{\"type\":\"note.archive\",\"noteId\":\"first\",\"value\":true}")==200);
 CHECK(act(&d,"{\"type\":\"terminal.run\",\"noteId\":\"first\"}")==400);
 CHECK(act(&d,"{\"type\":\"note.remove\",\"noteId\":\"first\"}")==200);desk_notes_close(&d);desk_notes_load(&d);s=desk_notes_snapshot(&d);CHECK(cJSON_GetArraySize(dj_get(s,"notes"))==0);cJSON_Delete(s);
 desk_notes_close(&d);char path[DESK_PATH];snprintf(path,sizeof(path),"%s/notes.json",d.state_dir);FILE *f=fopen(path,"wb");CHECK(f!=NULL);if(f){fputs("{broken",f);fclose(f);}desk_notes_load(&d);s=desk_notes_snapshot(&d);CHECK(!dj_bool(s,"writable",1));CHECK(cJSON_GetArraySize(dj_get(s,"warnings"))==1);cJSON_Delete(s);CHECK(act(&d,note)==503);desk_notes_close(&d);
 printf("Local notes: %d checks, %d failures\n",checks,failures);return failures?1:0;}
