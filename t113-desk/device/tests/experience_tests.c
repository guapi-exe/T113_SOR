#include "desk.h"
#include "update_sha256.h"
#include "../src/asset_base64.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do {if(!(x)){fprintf(stderr,"experience:%d %s: %s\n",__LINE__,#x,error);return 1;}}while(0)
static cJSON *picture(const char *dir,int number,char id[65]){
    char path[DESK_PATH];snprintf(path,sizeof(path),"%s/music/radio-%d.jpg",dir,number);
    FILE *f=fopen(path,"rb");if(!f)return NULL;
    static unsigned char bytes[96*1024];size_t len=fread(bytes,1,sizeof(bytes),f);fclose(f);
    DscSha256 hash;unsigned char raw[32];dsc_sha_init(&hash);dsc_sha_update(&hash,bytes,len);dsc_sha_final(&hash,raw);dsc_sha_hex(raw,id);
    char *buf=desk_encode64(bytes,len);if(!buf)return NULL;
    cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"jpeg",buf);free(buf);
    cJSON_AddStringToObject(v,"sha256",id);return v;
}
static int has_text(const Desk *d,const char *name,const char *text){
    cJSON *n;cJSON_ArrayForEach(n,dj_get(d->frame,"nodes")){
        if(!strcmp(dj_str(n,"id",""),name)&&!strcmp(dj_str(n,"text",""),text))return 1;
    }return 0;
}
int main(int argc,char **argv){
    static Desk d;char error[DESK_ERR]={0},id[65],other[65];int status;
    CHECK(argc==3);CHECK(desk_init(&d,argv[1],argv[2],error));
    d.width=1024;d.height=768;d.home.enabled=d.headless=d.touch_navigation=1;
    cJSON *settings=desk_default_settings();dj_set(settings,"appearance",cJSON_CreateObject());
    dj_set(settings,"quietNotifications",cJSON_CreateFalse());CHECK(desk_save_settings(&d,settings,error));
    cJSON *photo=picture(argv[1],1,id),*second=picture(argv[1],2,other);CHECK(photo&&second&&strcmp(id,other));
    cJSON *res=desk_wall_exchange(&d,photo,&status,error);CHECK(res&&status==200);cJSON_Delete(res);
    CHECK(desk_wall_slot(&d,id)>=0&&!*desk_wall_id(d.settings));
    cJSON *style=dj_parse("{\"tint\":\"#473671\",\"radius\":30,\"accent\":\"#B8ABFF\",\"shade\":42,\"motion\":\"reduced\"}");
    dj_set(settings,"appearance",style);dj_set(style,"wallpaper",cJSON_CreateString(id));
    CHECK(desk_save_settings(&d,settings,error));CHECK(desk_renderer_init(&d,NULL,error));CHECK(desk_render(&d,error));
    /* Upload is a draft. A failed upload/install must leave the current photo intact. */
    DeskCard *clock=desk_find(&d,"clock");CHECK(clock);
    cJSON *package=desk_card_json(clock);dj_set(package,"source",cJSON_CreateString(clock->source));
    cJSON *options=dj_get(package,"settings");dj_set(options,"dscBackground",cJSON_CreateString(""));
    CHECK(desk_install(&d,"clock",package,error));
    dj_set(options,"dscBackground",cJSON_CreateString(id));
    CHECK(!desk_install(&d,"clock",package,error));*error=0;
    res=desk_card_wall_exchange(&d,"clock",photo,&status,error);CHECK(status==200&&res);cJSON_Delete(res);
    res=desk_card_wall_exchange(&d,"clock",NULL,&status,error);CHECK(res&&!*dj_str(res,"id","x"));cJSON_Delete(res);
    CHECK(desk_install(&d,"clock",package,error));
    CHECK(desk_render(&d,error)&&desk_render(&d,error));
    cJSON *metrics=desk_card_metrics(&d),*row=dj_get(dj_get(metrics,"cards"),"clock");
    CHECK(dj_num(row,"cacheHits",0)>=1&&dj_num(row,"frameSamples",0)>=3&&dj_num(row,"frameBudgetUs",0)>0);
    CHECK(dj_num(row,"cacheBytes",0)>0&&dj_num(row,"compiledBytes",0)>0&&dj_num(row,"luaP95Us",0)>0);cJSON_Delete(metrics);
    cJSON *cached=desk_renderer_status(&d);CHECK(dj_num(cached,"cardPhotoDecodes",0)==1);cJSON_Delete(cached);
    CHECK(desk_home_key(&d,"click",0,error)&&d.focused&&!strcmp(id,dj_str(d.frame,"cardPhoto","")));
    cached=desk_renderer_status(&d);CHECK(dj_num(cached,"cardPhotoDecodes",0)==2&&dj_num(cached,"cardPhotoBytes",0)>0);cJSON_Delete(cached);
    cJSON *exit_card=dj_parse("{\"type\":\"back\"}");CHECK(desk_event(&d,exit_card,error)&&!d.focused);cJSON_Delete(exit_card);
    dj_set(second,"sha256",cJSON_CreateString(id));CHECK(!desk_card_wall_exchange(&d,"clock",second,&status,error)&&status==400);*error=0;
    dj_set(second,"sha256",cJSON_CreateString(other));res=desk_card_wall_exchange(&d,"clock",second,&status,error);CHECK(res&&status==200);cJSON_Delete(res);
    res=desk_card_wall_exchange(&d,"clock",NULL,&status,error);CHECK(res&&!strcmp(id,dj_str(res,"id","")));cJSON_Delete(res);
    dj_set(options,"dscBackground",cJSON_CreateString(other));CHECK(desk_install(&d,"clock",package,error));
    for(int i=0;i<5;i++)CHECK(desk_home_key(&d,"rotate",1,error));
    CHECK(d.selection_due&&d.selection_events==5&&d.selection_saves==0);
    d.selection_due=1;desk_tick(&d);CHECK(!d.selection_due&&d.selection_saves==1);
    cJSON *stats=desk_renderer_status(&d);CHECK(dj_num(stats,"wallpaperDecodes",0)==1);cJSON_Delete(stats);
    CHECK(desk_home_key(&d,"click",0,error)&&d.focused);
    cJSON *back=dj_parse("{\"type\":\"back\"}");CHECK(desk_event(&d,back,error)&&!d.focused);cJSON_Delete(back);
    stats=desk_renderer_status(&d);CHECK(dj_num(stats,"wallpaperDecodes",0)==1);cJSON_Delete(stats);
    dj_set(style,"wallpaper",cJSON_CreateString(other));CHECK(!desk_save_settings(&d,settings,error));*error=0;
    dj_set(second,"sha256",cJSON_CreateString(id));CHECK(!desk_wall_exchange(&d,second,&status,error)&&status==400);*error=0;
    dj_set(second,"sha256",cJSON_CreateString(other));res=desk_wall_exchange(&d,second,&status,error);CHECK(res&&status==200);cJSON_Delete(res);
    res=desk_wall_exchange(&d,NULL,&status,error);CHECK(res&&!strcmp(id,dj_str(res,"id",""))&&!strcmp(dj_str(res,"jpeg",""),dj_str(photo,"jpeg",NULL)));cJSON_Delete(res);
    CHECK(desk_save_settings(&d,settings,error));CHECK(desk_wall_slot(&d,id)<0&&desk_wall_slot(&d,other)>=0);
    stats=desk_renderer_status(&d);CHECK(dj_num(stats,"wallpaperDecodes",0)==2);cJSON_Delete(stats);
    cJSON_DeleteItemFromObject(settings,"appearance");CHECK(desk_save_settings(&d,settings,error));
    CHECK(!strcmp(other,desk_wall_id(d.settings)));cJSON_Delete(photo);cJSON_Delete(second);
    /* Moving and resizing is a draft. Cancel and undo cannot mutate the active desktop. */
    cJSON *ids=desk_card_order(&d);CHECK(cJSON_GetArraySize(ids)>=4);
    const char *first=cJSON_GetArrayItem(ids,0)->valuestring,*next=cJSON_GetArrayItem(ids,1)->valuestring;
    cJSON *blank=cJSON_CreateObject();dj_set(settings,"gridLayout",blank);dj_set(settings,"cardSpans",cJSON_CreateObject());
    dj_set(settings,"activeCardId",cJSON_CreateString(first));CHECK(desk_save_settings(&d,settings,error));
    CHECK(desk_home_control(&d,error));
    int initial_level=(int)dj_num(d.settings,"brightness",35);
    CHECK(desk_home_touch(&d,"down",.16,204./768,error)&&desk_home_dragging_slider(&d));
    CHECK(desk_home_touch(&d,"move",.4,.55,error)&&d.home.brightness>=98);
    CHECK((int)dj_num(d.settings,"brightness",0)==initial_level);
    CHECK(desk_home_touch(&d,"cancel",.4,.55,error)&&!desk_home_dragging_slider(&d)&&d.home.brightness==0);
    /* A device sync of the dragged field wins. Other settings do not steal the pointer. */
    CHECK(desk_home_touch(&d,"down",.16,204./768,error)&&desk_home_dragging_slider(&d));
    cJSON *sync=dj_clone(d.settings);dj_set(sync,"quietNotifications",cJSON_CreateTrue());
    CHECK(desk_save_settings(&d,sync,error)&&desk_home_dragging_slider(&d));
    dj_set(sync,"brightness",cJSON_CreateNumber(64));dj_set(sync,"quietNotifications",cJSON_CreateFalse());
    CHECK(desk_save_settings(&d,sync,error));cJSON_Delete(sync);
    CHECK(!desk_home_dragging_slider(&d)&&!d.home.pressed&&d.home.brightness==0&&d.display.effective==64);
    CHECK(desk_home_touch(&d,"up",.4,.35,error)&&dj_num(d.settings,"brightness",0)==64);
#ifdef DESK_TEST_MIXER
    int mixer=-1;
    sync=dj_clone(d.settings);dj_set(sync,"speakerVolume",cJSON_CreateNumber(46));
    CHECK(desk_save_settings(&d,sync,error));cJSON_Delete(sync);
    CHECK(desk_speaker_level(46,&mixer,error));d.home.volume=-1;
    CHECK(desk_home_touch(&d,"down",.66,204./768,error)&&desk_home_dragging_slider(&d));
    CHECK(desk_home_touch(&d,"cancel",.64,.35,error)&&desk_speaker_level(-1,&mixer,error)&&mixer==46);
    CHECK(desk_home_touch(&d,"down",.66,204./768,error));
    sync=dj_clone(d.settings);dj_set(sync,"speakerVolume",cJSON_CreateNumber(57));
    CHECK(desk_save_settings(&d,sync,error));cJSON_Delete(sync);
    CHECK(desk_home_touch(&d,"up",.88,.35,error)&&desk_speaker_level(-1,&mixer,error)&&mixer==57&&d.home.volume==57);
#endif
    CHECK(desk_home_touch(&d,"down",.18,204./768,error));
    CHECK(desk_home_touch(&d,"up",.4,.35,error)&&dj_num(d.settings,"brightness",0)>=98);
    CHECK(desk_ui_action(&d,"edit-grid",error));
    CHECK(desk_ui_action(&d,"grid-size-5",error)&&desk_ui_action(&d,"grid-new",error));
    CHECK(!dj_get(dj_get(d.settings,"gridLayout"),"landscape"));
    CHECK(desk_ui_action(&d,"grid-undo",error)&&desk_ui_action(&d,"back",error));
    CHECK(!dj_get(dj_get(d.settings,"gridLayout"),"landscape"));
    /* Traverse the history boundary, branch, then redo a move across pages. */
    CHECK(desk_ui_action(&d,"edit-grid",error));
    for(int i=0;i<23;i++)CHECK(desk_ui_action(&d,(i%2)?"grid-size-1":"grid-size-5",error));
    for(int i=0;i<20;i++)CHECK(desk_ui_action(&d,"grid-undo",error));
    CHECK(desk_ui_action(&d,"grid-undo",error)); /* oldest retained entry is step 3 */
    for(int i=0;i<20;i++)CHECK(desk_ui_action(&d,"grid-redo",error));
    CHECK(desk_ui_action(&d,"grid-undo",error)&&desk_ui_action(&d,"grid-size-3",error));
    CHECK(desk_ui_action(&d,"grid-redo",error)); /* must not resurrect discarded tall layout */
    CHECK(desk_ui_action(&d,"grid-new",error));
    CHECK(desk_ui_action(&d,"grid-undo",error)&&desk_ui_action(&d,"grid-undo",error));
    CHECK(desk_ui_action(&d,"grid-redo",error)&&desk_ui_action(&d,"grid-redo",error));
    CHECK(desk_ui_action(&d,"grid-apply",error));
    const cJSON *redone=dj_get(dj_get(dj_get(d.settings,"gridLayout"),"landscape"),first);
    CHECK(dj_num(redone,"cell",0)>=4&&!strcmp(dj_str(redone,"size",""),"wide"));
    CHECK(desk_save_settings(&d,settings,error));
    CHECK(desk_ui_action(&d,"edit-grid",error)&&desk_ui_action(&d,"grid-size-5",error));
    CHECK(desk_ui_action(&d,"grid-move",error)&&desk_ui_action(&d,"grid-pick-1",error));
    CHECK(desk_ui_action(&d,"grid-apply",error));
    const cJSON *positions=dj_get(dj_get(d.settings,"gridLayout"),"landscape");
    CHECK(dj_num(dj_get(positions,first),"cell",-1)==1&&!strcmp(dj_str(dj_get(positions,first),"size",""),"tall"));
    CHECK(dj_num(dj_get(positions,next),"cell",-1)==0);
    unsigned int mask[64]={0};
    for(const cJSON *a=positions->child;a;a=a->next){
        int cell=(int)dj_num(a,"cell",-1);CHECK(cell>=0&&cell<256);
        unsigned int bits=(!strcmp(dj_str(a,"size",""),"tall")?5u:1u)<<(cell%4);
        CHECK(!(mask[cell/4]&bits));mask[cell/4]|=bits;
    }
    CHECK(desk_ui_action(&d,"edit-grid",error)&&desk_ui_action(&d,"grid-new",error));
    CHECK(desk_ui_action(&d,"grid-apply",error));
    positions=dj_get(dj_get(d.settings,"gridLayout"),"landscape");CHECK(dj_num(dj_get(positions,first),"cell",0)>=4);
    CHECK(desk_ui_action(&d,"edit-grid",error)&&desk_ui_action(&d,"grid-size-15",error));
    CHECK(desk_save_settings(&d,settings,error)&&desk_ui_action(&d,"grid-apply",error));
    CHECK(!dj_get(dj_get(d.settings,"gridLayout"),"landscape"));
    desk_ui_close(&d);
    /* A legacy client can change cardSpans without setting gridLayout. */
    CHECK(desk_home_control(&d,error)&&desk_ui_action(&d,"edit-grid",error));
    CHECK(desk_ui_action(&d,"grid-size-15",error));
    dj_set(dj_get(settings,"cardSpans"),first,cJSON_CreateNumber(2));
    CHECK(desk_save_settings(&d,settings,error)&&desk_ui_action(&d,"grid-apply",error));
    CHECK(!dj_get(dj_get(d.settings,"gridLayout"),"landscape")&&dj_num(dj_get(d.settings,"cardSpans"),first,0)==2);
    desk_ui_close(&d);
    /* Exercise actual normalized panel coordinates, not already-inverted hits. */
    cJSON *matrix=dj_clone(settings);dj_set(matrix,"layout",cJSON_CreateString("grid"));
    dj_set(matrix,"cardSpans",cJSON_CreateObject());dj_set(matrix,"gridLayout",cJSON_CreateObject());
    DeskOrientation old_angle=d.orientation;
    const double trace[][4]={{.25,.25,.75,.25},{.75,.25,.25,.25},{.75,.75,.25,.75},{.25,.75,.75,.75}};
    for(int k=0;k<4;k++){
        CHECK(desk_save_settings(&d,matrix,error));
        d.orientation.initialized=1;d.orientation.enabled=0;d.orientation.locked=d.orientation.applied=90*k;
        CHECK(desk_render(&d,error));
        const double *xy=trace[k];int portrait=k&1;
        CHECK(desk_home_touch(&d,"down",xy[0],xy[1],error));d.home.down_ms-=510;
        CHECK(desk_home_sample(&d,desk_millis())&&d.home.gesture==9);
        CHECK(desk_home_touch(&d,"move",xy[2],xy[3],error));
        const cJSON *node,*target=NULL,*ring=NULL;
        cJSON_ArrayForEach(node,dj_get(d.frame,"nodes")){
            const char *name=dj_str(node,"id","");
            if(!strcmp(name,"grid-drop"))target=node;
            if(!strcmp(name,portrait?"home-grid-ring-3":"home-grid-ring-2"))ring=node;
        }
        CHECK(ring&&target);
        double pad=3*dj_num(d.frame,"width",1024)/1024.;
        const char *bounds[]={"x","y","width","height"};
        for(int a=0;a<4;a++){
            double diff=dj_num(target,bounds[a],-99)-dj_num(ring,bounds[a],0)-(a<2?pad:-2*pad);
            CHECK(diff>=-1&&diff<=1);
        }
        CHECK(desk_home_touch(&d,"up",xy[2],xy[3],error)&&!d.home.pressed&&!d.settings_ui);
        const cJSON *pos=dj_get(dj_get(d.settings,"gridLayout"),portrait?"portrait":"landscape");
        CHECK(dj_num(dj_get(pos,first),"cell",-1)==(portrait?2:1)&&dj_num(dj_get(pos,next),"cell",-1)==0);
    }
    d.orientation=old_angle;
    /* A portrait sync must not discard an open landscape draft. */
    CHECK(desk_save_settings(&d,matrix,error));
    CHECK(desk_home_control(&d,error)&&desk_ui_action(&d,"edit-grid",error));
    CHECK(desk_ui_action(&d,"grid-size-3",error));
    cJSON *remote=dj_clone(matrix),*vertical=cJSON_AddObjectToObject(dj_get(remote,"gridLayout"),"portrait");
    dj_set(vertical,first,dj_parse("{\"cell\":2,\"size\":\"wide\"}"));
    CHECK(desk_save_settings(&d,remote,error)&&desk_ui_action(&d,"grid-apply",error));
    const cJSON *merged=dj_get(d.settings,"gridLayout");
    CHECK(!strcmp(dj_str(dj_get(dj_get(merged,"landscape"),first),"size",""),"wide"));
    CHECK(cJSON_Compare(dj_get(merged,"portrait"),vertical,1));desk_ui_close(&d);
    CHECK(desk_save_settings(&d,matrix,error));
    CHECK(desk_home_touch(&d,"down",.25,.25,error));d.home.down_ms-=520;
    CHECK(desk_home_sample(&d,desk_millis())&&d.home.gesture==9);
    CHECK(desk_save_settings(&d,remote,error)&&d.home.pressed);
    CHECK(desk_home_touch(&d,"up",.75,.25,error));
    CHECK(cJSON_Compare(dj_get(dj_get(d.settings,"gridLayout"),"portrait"),vertical,1));
    CHECK(dj_num(dj_get(dj_get(dj_get(d.settings,"gridLayout"),"landscape"),first),"cell",-1)==1);
    cJSON_Delete(remote);
    CHECK(desk_save_settings(&d,matrix,error));
    CHECK(desk_home_touch(&d,"down",.25,.25,error));d.home.down_ms-=520;
    CHECK(desk_home_sample(&d,desk_millis())&&d.home.gesture==9);
    CHECK(desk_home_touch(&d,"move",.75,.25,error));
    dj_set(dj_get(matrix,"cardSpans"),first,cJSON_CreateNumber(2));
    CHECK(desk_save_settings(&d,matrix,error));
    CHECK(desk_home_touch(&d,"up",.25,.64,error)&&!d.settings_ui&&!d.home.pressed);
    CHECK(!dj_get(dj_get(d.settings,"gridLayout"),"landscape"));
    /* A drag out and back is not a stationary long press. */
    CHECK(desk_home_touch(&d,"down",.25,.25,error));d.home.down_ms-=520;
    CHECK(desk_home_sample(&d,desk_millis())&&d.home.gesture==9);
    CHECK(desk_home_touch(&d,"move",.75,.25,error));
    dj_set(matrix,"brightness",cJSON_CreateNumber(51));
    CHECK(desk_save_settings(&d,matrix,error)&&d.home.pressed);
    CHECK(desk_home_touch(&d,"move",.25,.25,error));
    CHECK(desk_home_touch(&d,"up",.25,.25,error)&&!d.settings_ui&&!d.home.pressed);
    CHECK(!dj_get(dj_get(d.settings,"gridLayout"),"landscape"));
    cJSON_Delete(matrix);cJSON_Delete(ids);
    desk_notify(&d,"One","A",0);desk_notify(&d,"One","A",0);
    CHECK(d.unread==1&&d.history[0].repeats==2&&d.notice_count==1);
    for(int i=0;i<45;i++){char title[32];snprintf(title,sizeof(title),"item-%d",i);desk_notify(&d,title,"B",0);}
    CHECK(d.unread==32&&d.history_count==32&&d.notice_count==16);
    CHECK(desk_home_control(&d,error)&&desk_ui_action(&d,"center-tab-1",error));
    CHECK(d.unread==32&&!d.notice_count&&d.scroll.live);
    d.scroll.position=210;d.scroll.dirty=1;d.scroll.next=0;CHECK(desk_scroll_tick(&d,desk_millis()));desk_renderer_poll(&d);
    CHECK(desk_card_touch(&d,.3,128./768,error));CHECK(has_text(&d,"notice-title","item-42")&&d.unread==31);
    CHECK(desk_ui_action(&d,"back",error)&&d.scroll.visible==210);
    desk_notify(&d,"New","C",0);CHECK(desk_render(&d,error));CHECK(!d.notice_count&&d.unread==31&&d.scroll.visible==315);
    CHECK(desk_card_touch(&d,.95,128./768,error));CHECK(d.history_count==31&&d.unread==31);
    CHECK(desk_ui_action(&d,"inbox-read",error)&&!d.unread&&d.history_count==31);
    CHECK(desk_ui_action(&d,"inbox-clear",error)&&d.history_count==31);
    CHECK(desk_ui_action(&d,"inbox-clear",error)&&!d.history_count&&!d.scroll.live);
    /* Confirming a batch may not erase items that arrived after it was armed.
     * A repeated notification has the same id but represents new activity. */
    desk_notify_from(&d,DSC_MSG_PC,"sync","saved",0);
    desk_notify_from(&d,DSC_MSG_PRINTER,"work","printed",0);
    CHECK(desk_render(&d,error)&&desk_ui_action(&d,"inbox-clear",error));
    desk_notify_from(&d,DSC_MSG_PRINTER,"work","printed",0);
    desk_notify_from(&d,DSC_MSG_PC,"download","done",0);
    CHECK(desk_render(&d,error)&&desk_ui_action(&d,"inbox-clear",error));
    CHECK(d.history_count==2&&d.unread==2&&has_text(&d,"inbox-count","2 条  ·  2 未读"));
    desk_notify_from(&d,DSC_MSG_PC,"file","arrived before redraw",0);
    CHECK(desk_ui_action(&d,"inbox-read",error)&&d.unread==1);
    CHECK(desk_ui_action(&d,"inbox-clear",error)&&desk_ui_action(&d,"inbox-clear",error)&&!d.history_count&&!d.unread);
    desk_notify_from(&d,DSC_MSG_PC,"热床冷却","abc",0);desk_notify_from(&d,DSC_MSG_PRINTER,"热床冷却","abc",0);
    CHECK(d.history_count==2&&d.unread==2);
    CHECK(desk_ui_action(&d,"inbox-filter-2",error)&&has_text(&d,"inbox-count","1 条  ·  1 未读"));
    CHECK(desk_ui_action(&d,"inbox-read",error)&&d.unread==1&&d.history_count==2);
    CHECK(desk_ui_action(&d,"inbox-clear",error)&&desk_ui_action(&d,"inbox-clear",error)&&d.history_count==1);
    CHECK(desk_ui_action(&d,"inbox-filter-1",error)&&has_text(&d,"inbox-count","1 条  ·  1 未读"));
    CHECK(desk_ui_action(&d,"inbox-read",error)&&!d.unread&&has_text(&d,"inbox-count","0 条  ·  0 未读"));
    CHECK(desk_ui_action(&d,"center-tab-0",error)&&desk_ui_action(&d,"settings-tab-0",error));
    CHECK(desk_ui_action(&d,"skin-open",error)&&has_text(&d,"settings-title","主页个性化"));
    CHECK(desk_ui_action(&d,"skin-palette-1",error)&&desk_ui_action(&d,"skin-motion-1",error));
    CHECK(desk_ui_action(&d,"skin-radius-0",error)&&desk_ui_action(&d,"skin-shade-plus",error));
    const cJSON *a=dj_get(d.settings,"appearance");CHECK(!strcmp(dj_str(a,"motion",""),"quick"));
    CHECK(!strcmp(dj_str(a,"accent",""),"#57b89d")&&dj_num(a,"radius",0)==10&&dj_num(a,"shade",0)==47);
    CHECK(desk_ui_action(&d,"skin-remove",error)&&desk_ui_action(&d,"back",error));
    CHECK(!strcmp(other,desk_wall_id(d.settings)));
    CHECK(desk_ui_action(&d,"settings-tab-1",error)&&desk_ui_action(&d,"zone-open",error));
    CHECK(desk_card_swipe_tab(&d,1,error)&&d.scroll.live&&dj_num(d.frame,"networkPage",-1)==1);
    CHECK(desk_ui_action(&d,"back",error)&&!d.scroll.live);
    desk_close(&d);memset(&d,0,sizeof(d));CHECK(desk_init(&d,argv[1],argv[2],error));
    res=desk_card_wall_exchange(&d,"clock",NULL,&status,error);
    CHECK(res&&!strcmp(other,dj_str(res,"id",""))&&*dj_str(res,"jpeg",""));cJSON_Delete(res);
    dj_set(options,"dscBackground",cJSON_CreateString(""));CHECK(desk_install(&d,"clock",package,error));cJSON_Delete(package);
    res=desk_card_wall_exchange(&d,"clock",NULL,&status,error);CHECK(res&&!*dj_str(res,"id","x")&&!dj_get(res,"jpeg"));cJSON_Delete(res);
    CHECK(!strcmp(other,desk_wall_id(d.settings)));dj_set(settings,"appearance",cJSON_CreateObject());
    dj_set(settings,"quietNotifications",cJSON_CreateTrue());CHECK(desk_save_settings(&d,settings,error));
    CHECK(desk_wall_slot(&d,other)<0);desk_notify(&d,"Silent","D",1);CHECK(d.unread==1&&!d.notice_count);
    cJSON_Delete(settings);desk_close(&d);return 0;
}
