#include "desk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "note_pinyin.h"
#include "note_ime.inc"
enum { NOTE_LIMIT=24, TASK_LIMIT=16, NOTES_BYTES=196608 };
typedef struct {cJSON *document,*draft;char path[DESK_PATH],error[DESK_ERR];int writable;} Notes;
static int ident(const char *s){if(!s||!*s||strlen(s)>64)return 0;for(;*s;s++)if(!((*s>='a'&&*s<='z')||(*s>='A'&&*s<='Z')||(*s>='0'&&*s<='9')||*s=='-'||*s=='_'))return 0;return 1;}
static int text_ok(const char *s,unsigned max,int multiline){
    if(!s||strlen(s)>max)return 0;const unsigned char *p=(const unsigned char*)s;
    while(*p){unsigned cp=*p++,more=0,min=0;if(cp<128){if(cp<32&&!(multiline&&(cp==10||cp==9)))return 0;if(cp==127)return 0;continue;}
        if(cp>=0xc2&&cp<=0xdf){cp&=31;more=1;min=128;}else if(cp>=0xe0&&cp<=0xef){cp&=15;more=2;min=2048;}else if(cp>=0xf0&&cp<=0xf4){cp&=7;more=3;min=65536;}else return 0;
        while(more--){unsigned b=*p++;if((b&0xc0)!=0x80)return 0;cp=(cp<<6)|(b&63);}if(cp<min||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff))return 0;
    }return 1;
}
static int boolean(const cJSON *v,const char *key){return cJSON_IsBool(dj_get(v,key));}
static int note_valid(const cJSON *v){
    const char *kind=dj_str(v,"kind",""),*color=dj_str(v,"color","");cJSON *tasks=dj_get(v,"tasks");
    if(!cJSON_IsObject(v)||!ident(dj_str(v,"id",NULL))||!text_ok(dj_str(v,"title",NULL),96,0)||!*dj_str(v,"title","")||!text_ok(dj_str(v,"body",NULL),4096,1)||
       (strcmp(kind,"note")&&strcmp(kind,"checklist"))||(strcmp(color,"gray")&&strcmp(color,"blue")&&strcmp(color,"amber")&&strcmp(color,"green"))||
       !boolean(v,"pinned")||!boolean(v,"archived")||!cJSON_IsArray(tasks)||cJSON_GetArraySize(tasks)>TASK_LIMIT)return 0;
    for(cJSON *t=tasks->child;t;t=t->next){if(!ident(dj_str(t,"id",NULL))||!text_ok(dj_str(t,"text",NULL),160,0)||!*dj_str(t,"text","")||!boolean(t,"done"))return 0;for(cJSON *b=tasks->child;b!=t;b=b->next)if(!strcmp(dj_str(b,"id",""),dj_str(t,"id","")))return 0;}
    return 1;
}
static cJSON *canonical_note(const cJSON *v){cJSON *n=cJSON_CreateObject();const char *keys[]={"id","title","body","kind","color","pinned","archived","tasks"};for(unsigned i=0;i<8;i++)cJSON_AddItemToObject(n,keys[i],dj_clone(dj_get(v,keys[i])));char stamp[32];desk_iso(time(NULL),stamp);cJSON_AddStringToObject(n,"updatedAt",stamp);return n;}
static cJSON *empty(void){return dj_parse("{\"schemaVersion\":1,\"revision\":0,\"notes\":[]}");}
static int valid(const cJSON *doc){double rev=dj_num(doc,"revision",-1);cJSON *list=dj_get(doc,"notes");if(dj_num(doc,"schemaVersion",0)!=1||rev<0||rev>9007199254740990.||floor(rev)!=rev||!cJSON_IsArray(list)||cJSON_GetArraySize(list)>NOTE_LIMIT)return 0;for(cJSON *n=list->child;n;n=n->next){if(!note_valid(n))return 0;for(cJSON *b=list->child;b!=n;b=b->next)if(!strcmp(dj_str(b,"id",""),dj_str(n,"id","")))return 0;}return 1;}
void desk_notes_load(Desk *d){
    Notes *n=calloc(1,sizeof(*n));if(!n)return;d->notes=n;n->document=empty();
    const char *root=getenv("DSC_NOTES_STATE");if(!root||!*root)root=getenv("DSC_CLOCK_STATE");if(!root||!*root)root=d->state_dir;
    if(!desk_mkdir(root)){snprintf(n->error,sizeof(n->error),"便签存储不可用");return;}
    snprintf(n->path,sizeof(n->path),"%s/notes.json",root);FILE *f=fopen(n->path,"rb");
    if(f){fclose(f);char *text=desk_read(n->path,NOTES_BYTES);cJSON *saved=text?dj_parse(text):NULL;free(text);if(!saved||!valid(saved)){cJSON_Delete(saved);snprintf(n->error,sizeof(n->error),"便签文件无法读取，原文件已保留");return;}cJSON_Delete(n->document);n->document=saved;n->writable=1;return;}
    n->writable=1;DeskCard *old=desk_find(d,"notes");
    if(old&&*dj_str(old->settings,"body","")){
        cJSON *seed=dj_parse("{\"id\":\"imported-note\",\"title\":\"桌面便签\",\"body\":\"\",\"kind\":\"note\",\"color\":\"gray\",\"pinned\":true,\"archived\":false,\"tasks\":[]}");
        dj_set(seed,"title",cJSON_CreateString(dj_str(old->settings,"title","桌面便签")));dj_set(seed,"body",cJSON_CreateString(dj_str(old->settings,"body","")));
        if(note_valid(seed)){cJSON_AddItemToArray(dj_get(n->document,"notes"),canonical_note(seed));if(!desk_write_json(n->path,n->document,n->error))n->writable=0;}cJSON_Delete(seed);
    }
}
void desk_notes_close(Desk *d){Notes *n=d->notes;if(n){cJSON_Delete(n->draft);cJSON_Delete(n->document);free(n);d->notes=NULL;}}
void desk_notes_take_draft(Desk *d,cJSON *draft){
    Notes *n=d->notes;
    if(!n){cJSON_Delete(draft);return;}
    cJSON_Delete(n->draft);n->draft=cJSON_IsObject(draft)?draft:NULL;
    if(!n->draft)cJSON_Delete(draft);
}
void desk_notes_editor_context(Desk *d,cJSON *ctx){
    Notes *n=d->notes;if(!n)return;
    char id[64];snprintf(id,sizeof(id),"screen-%lx-%llx",(unsigned long)time(NULL),(unsigned long long)desk_millis());
    cJSON_AddStringToObject(ctx,"newNoteId",id);
    if(!n->draft)return;
    cJSON_AddItemToObject(ctx,"noteDraft",dj_clone(n->draft));
    cJSON *widths=desk_renderer_note_widths(d);
    if(widths)cJSON_AddItemToObject(ctx,"noteWidths",widths);
    py_candidates(ctx,dj_str(n->draft,"composition",""));
}
int desk_notes_editor_error(Desk *d,const char *message){
    Notes *n=d->notes;if(!n||!n->draft)return 0;
    if(strstr(message,"另存"))dj_set(n->draft,"conflict",cJSON_CreateTrue());
    dj_set(n->draft,"error",cJSON_CreateString(message));return 1;
}
const cJSON *desk_notes_readonly(const Desk *d){const Notes *n=d->notes;return n?n->document:NULL;}
cJSON *desk_notes_snapshot(Desk *d){Notes *n=d->notes;cJSON *v=n?dj_clone(n->document):empty();cJSON *limits=cJSON_AddObjectToObject(v,"limits"),*warnings=cJSON_AddArrayToObject(v,"warnings");cJSON_AddNumberToObject(limits,"notes",NOTE_LIMIT);cJSON_AddNumberToObject(limits,"tasks",TASK_LIMIT);cJSON_AddBoolToObject(v,"writable",n&&n->writable);if(!n||*n->error)cJSON_AddItemToArray(warnings,cJSON_CreateString(n?n->error:"便签存储不可用"));return v;}
int desk_notes_action(Desk *d,const cJSON *action,char *error){
    Notes *store=d->notes;if(!store||!store->writable){snprintf(error,DESK_ERR,"便签存储不可写");return 503;}
    if(!cJSON_IsObject(action)){snprintf(error,DESK_ERR,"便签操作无效");return 400;}
    const cJSON *expected=dj_get(action,"expectedRevision");if(expected&&(!cJSON_IsNumber(expected)||expected->valuedouble!=dj_num(store->document,"revision",0))){snprintf(error,DESK_ERR,"便签已在另一端修改，请刷新后重试");return 409;}
    cJSON *next=dj_clone(store->document),*list=dj_get(next,"notes"),*note=NULL;int index=0;
    const char *type=dj_str(action,"type",""),*id=dj_str(action,"noteId","");
    for(cJSON *v=list->child;v;v=v->next,index++)if(!strcmp(dj_str(v,"id",""),id)){note=v;break;}
    int status=200;
    if(!strcmp(type,"note.upsert")){
        const cJSON *input=dj_get(action,"note");if(!note_valid(input)){status=400;goto done;}
        id=dj_str(input,"id","");index=0;note=NULL;for(cJSON *v=list->child;v;v=v->next,index++)if(!strcmp(dj_str(v,"id",""),id)){note=v;break;}
        const cJSON *base=dj_get(action,"expectedNote");
        if(dj_bool(action,"createOnly",0)&&note){
            cJSON_Delete(next);snprintf(error,DESK_ERR,"标识已被使用，请另存为副本");return 409;
        }
        if(base&&((cJSON_IsNull(base)&&note)||(!cJSON_IsNull(base)&&(!note||!cJSON_Compare(base,note,1))))){
            cJSON_Delete(next);snprintf(error,DESK_ERR,"这条便签已在另一端修改，可将当前草稿另存为副本");return 409;
        }
        if(!note&&cJSON_GetArraySize(list)>=NOTE_LIMIT){status=409;goto done;}
        cJSON *value=canonical_note(input);if(note)cJSON_ReplaceItemInArray(list,index,value);else cJSON_AddItemToArray(list,value);
    }else if(!note){status=404;goto done;}
    else if(!strcmp(type,"note.remove"))cJSON_DeleteItemFromArray(list,index);
    else if(!strcmp(type,"note.pin")||!strcmp(type,"note.archive")){
        if(!boolean(action,"value")){status=400;goto done;}dj_set(note,!strcmp(type,"note.pin")?"pinned":"archived",dj_clone(dj_get(action,"value")));
    }else if(!strcmp(type,"task.toggle")){
        if(!boolean(action,"done")){status=400;goto done;}cJSON *task=NULL;
        for(cJSON *t=dj_get(note,"tasks")->child;t;t=t->next)if(!strcmp(dj_str(t,"id",""),dj_str(action,"taskId",""))){task=t;break;}
        if(!task){status=404;goto done;}dj_set(task,"done",dj_clone(dj_get(action,"done")));
    }else{status=400;goto done;}
    dj_set(next,"revision",cJSON_CreateNumber(dj_num(next,"revision",0)+1));
    {char *serialized=cJSON_PrintUnformatted(next);if(!serialized||strlen(serialized)>NOTES_BYTES){free(serialized);status=413;goto done;}free(serialized);}
    if(!desk_write_json(store->path,next,error)){status=500;goto done;}
    cJSON_Delete(store->document);store->document=next;desk_renderer_forget_pages(d);return 200;
done:cJSON_Delete(next);if(status!=500)snprintf(error,DESK_ERR,"%s",status==404?"便签或待办不存在":status==409?"便签数量已达上限":status==413?"便签内容超过存储上限":"便签格式无效");return status;
}
