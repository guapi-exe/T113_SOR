#include "desk.h"
#include "lvgl.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
char *desk_companion_test_request_body(Desk *d);
static cJSON *status(Desk *d){cJSON *w=desk_companion_status(d);assert(w);return w;}
static double revision(Desk *d){cJSON *w=status(d);double r=dj_num(w,"revision",-1);cJSON_Delete(w);return r;}
static cJSON *message(Desk *d){cJSON *b=dj_parse("{\"text\":\"hello\"}");cJSON_AddNumberToObject(b,"expectedRevision",revision(d));return b;}
int main(int argc,char **argv){
    Desk d={0},again={0};char error[DESK_ERR]={0},path[DESK_PATH],*before,*after,*text=NULL;cJSON *w,*b,*cfg,*scene;lv_obj_t *overlay;double rev;
    assert(argc==3);assert(desk_mkdir(argv[2]));snprintf(path,sizeof(path),"%s/companion.json",argv[2]);remove(path);snprintf(path,sizeof(path),"%s/companion-key",argv[2]);remove(path);
    d.width=640;d.height=480;d.headless=1;d.display_lock=-1;assert(desk_init(&d,argv[1],argv[2],error));d.width=640;d.height=480;assert(desk_renderer_init(&d,NULL,error));w=status(&d);assert(!dj_bool(dj_get(w,"config"),"enabled",1));cfg=dj_clone(dj_get(w,"config"));cJSON_Delete(w);dj_set(cfg,"enabled",cJSON_CreateTrue());b=cJSON_CreateObject();cJSON_AddItemToObject(b,"config",cfg);cJSON_AddNumberToObject(b,"expectedRevision",0);assert(desk_companion_save(&d,b,error));cJSON_Delete(b);
    b=message(&d);assert(!desk_companion_message(&d,b,error));assert(strstr(error,"credential"));cJSON_Delete(b);
    b=dj_parse("{\"apiKey\":\"fixture-not-a-real-key\"}");assert(desk_companion_credential(&d,b,error));cJSON_Delete(b);w=status(&d);after=cJSON_PrintUnformatted(w);assert(!strstr(after,"fixture-not-a-real-key"));free(after);cJSON_Delete(w);
    assert(desk_render(&d,error));desk_renderer_poll(&d);assert(lv_obj_get_child_cnt(lv_layer_top())==1);overlay=lv_obj_get_child(lv_layer_top(),0);assert(!lv_obj_has_flag(overlay,LV_OBJ_FLAG_HIDDEN));assert(desk_render(&d,error));assert(lv_obj_get_child(lv_layer_top(),0)==overlay);{lv_gif_t *gif=(lv_gif_t*)lv_obj_get_child(overlay,0);assert(gif->gif->canvas[2]==0);assert(gif->img.pivot.x==0&&gif->img.pivot.y==0);}
    scene=dj_clone(d.settings);dj_set(scene,"layout",cJSON_CreateString("grid"));assert(desk_save_settings(&d,scene,error));cJSON_Delete(scene);assert(lv_obj_get_child(lv_layer_top(),0)==overlay);
    d.display.state=DESK_DISPLAY_OFF;desk_renderer_poll(&d);assert(lv_obj_has_flag(overlay,LV_OBJ_FLAG_HIDDEN));assert(((lv_gif_t*)lv_obj_get_child(overlay,0))->timer->user_data!=NULL);assert(((lv_gif_t*)lv_obj_get_child(overlay,0))->timer->paused);
    d.display.state=DESK_DISPLAY_CLOCK;desk_renderer_poll(&d);assert(lv_obj_has_flag(overlay,LV_OBJ_FLAG_HIDDEN));d.display.state=DESK_DISPLAY_ACTIVE;desk_renderer_poll(&d);assert(!lv_obj_has_flag(overlay,LV_OBJ_FLAG_HIDDEN));
    dj_set(d.settings,"mode",cJSON_CreateString("wired"));desk_renderer_poll(&d);w=status(&d);assert(!dj_bool(dj_get(w,"status"),"overlayAvailable",1));cJSON_Delete(w);assert(lv_obj_has_flag(overlay,LV_OBJ_FLAG_HIDDEN));dj_set(d.settings,"mode",cJSON_CreateString("cards"));
    b=message(&d);assert(desk_companion_message(&d,b,error));assert(!desk_companion_message(&d,b,error));cJSON_Delete(b);w=status(&d);assert(!strcmp(dj_str(dj_get(w,"status"),"task",""),"running"));cJSON_Delete(w);
    {char *encoded=desk_companion_test_request_body(&d);cJSON *request=dj_parse(encoded),*messages=dj_get(request,"messages"),*system=cJSON_GetArrayItem(messages,0),*user=cJSON_GetArrayItem(messages,1);assert(request);assert(!strcmp(dj_str(request,"model",""),"deepseek-flash"));assert(cJSON_IsFalse(dj_get(request,"stream")));assert(dj_num(request,"max_tokens",0)==512);assert(!strcmp(dj_str(dj_get(request,"thinking"),"type",""),"disabled"));assert(!strcmp(dj_str(system,"role",""),"system"));assert(strstr(dj_str(system,"content",""),dj_str(desk_companion_config(&d),"personality","missing")));assert(strstr(dj_str(system,"content",""),"User-authored memory:"));assert(!strcmp(dj_str(user,"role",""),"user")&&!strcmp(dj_str(user,"content",""),"hello"));assert(!strstr(encoded,"fixture-not-a-real-key"));assert(!dj_get(request,"apiKey")&&!dj_get(request,"Authorization"));cJSON_Delete(request);free(encoded);}
    assert(desk_companion_cancel(&d,error));assert(!desk_companion_complete(&d,200,"{\"choices\":[{\"finish_reason\":\"stop\",\"message\":{\"content\":\"late\"}}]}",error));
    b=message(&d);assert(!desk_companion_message(&d,b,error));assert(strstr(error,"budget"));cJSON_Delete(b);
    assert(desk_companion_parse_reply("{\"choices\":[{\"finish_reason\":\"stop\",\"message\":{\"content\":\"你好 DSC\"}}]}",&text,error));assert(strstr(text,"DSC"));free(text);
    assert(!desk_companion_parse_reply("{\"choices\":[{\"finish_reason\":\"length\",\"message\":{\"content\":\"partial\"}}]}",&text,error));assert(!desk_companion_parse_reply("broken",&text,error));
    snprintf(path,sizeof(path),"%s/companion.json",argv[2]);before=desk_read(path,32768);assert(before);w=status(&d);cfg=dj_clone(dj_get(w,"config"));cJSON_Delete(w);dj_set(cfg,"size",cJSON_CreateNumber(900));b=cJSON_CreateObject();cJSON_AddItemToObject(b,"config",cfg);cJSON_AddNumberToObject(b,"expectedRevision",revision(&d));assert(!desk_companion_save(&d,b,error));cJSON_Delete(b);after=desk_read(path,32768);assert(!strcmp(before,after));free(before);free(after);
    /* Inject persisted fixture budget, never a live network endpoint. */
    before=desk_read(path,32768);w=dj_parse(before);free(before);dj_set(w,"nextAllowed",cJSON_CreateNumber(0));assert(desk_write_json(path,w,error));cJSON_Delete(w);desk_companion_close(&d);desk_companion_load(&d);
    b=message(&d);assert(desk_companion_message(&d,b,error));cJSON_Delete(b);assert(desk_companion_complete(&d,200,"{\"choices\":[{\"finish_reason\":\"stop\",\"message\":{\"content\":\"Hello DSC! 你好，小鲸。\"}}]}",error));
    desk_renderer_poll(&d);assert(!strcmp(lv_label_get_text(lv_obj_get_child(overlay,1)),"Hello DSC! 你好，小鲸。"));
    snprintf(path,sizeof(path),"%s/companion-overlay.ppm",argv[2]);assert(desk_render(&d,error));assert(desk_renderer_ppm(&d,path,error));
    {lv_gif_t *gif=(lv_gif_t*)lv_obj_get_child(overlay,0);uint32_t first=gif->last_call;desk_sleep(240);desk_renderer_poll(&d);assert(gif->last_call>first);}
    rev=revision(&d);assert(desk_companion_clear(&d,error));assert(revision(&d)==rev+1);w=status(&d);assert(cJSON_GetArraySize(dj_get(w,"history"))==0);cJSON_Delete(w);
    snprintf(again.state_dir,sizeof(again.state_dir),"%s",argv[2]);desk_companion_load(&again);w=status(&again);assert(dj_num(w,"revision",-1)==revision(&d));assert(dj_bool(dj_get(w,"status"),"keyConfigured",0));cJSON_Delete(w);desk_companion_close(&again);
    /* Daily budget survives restart; malformed state is never silently replaced. */
    snprintf(path,sizeof(path),"%s/companion.json",argv[2]);before=desk_read(path,32768);w=dj_parse(before);free(before);dj_set(w,"nextAllowed",cJSON_CreateNumber(0));dj_set(w,"day",cJSON_CreateNumber((double)(time(NULL)/86400)));dj_set(w,"count",cJSON_CreateNumber(60));assert(desk_write_json(path,w,error));cJSON_Delete(w);desk_companion_close(&d);desk_companion_load(&d);b=message(&d);assert(!desk_companion_message(&d,b,error));assert(strstr(error,"budget"));cJSON_Delete(b);
    assert(desk_write_atomic(path,"bad-json",error));desk_companion_close(&d);desk_companion_load(&d);b=message(&d);assert(!desk_companion_message(&d,b,error));cJSON_Delete(b);after=desk_read(path,32768);assert(!strcmp(after,"bad-json"));free(after);
    {char *large=malloc(65538);memset(large,'x',65537);large[65537]=0;assert(!desk_companion_parse_reply(large,&text,error));free(large);}
    desk_close(&d);
    puts("companion: persistent top-layer GIF, mode/off pause, UTF-8, secret isolation, atomic validation, cancellation, reply validation and persistent budget passed");return 0;
}
