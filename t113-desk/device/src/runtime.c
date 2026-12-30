#include "desk.h"
#include "desk_battery.h"
#include "desk_music.h"
#include "pocket.h"
#ifdef DSC_PHONE_VIDEO
#include "video.h"
#endif
#include "desk_clock.h"
#include "desk_weather.h"
#include "desk_links.h"
#include "desk_printers.h"
#include "desk_printer_editor.h"
#include "management.h"
#include "screen_terminal.h"
#include "update_sha256.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wifi_direct.inc"
#if defined(__linux__) && defined(DSC_PHONE_VIDEO) && defined(DESK_WITH_CURL) && defined(DESK_WITH_ALSA)
#include "wfd_link.inc"
#endif

static void free_card(DeskCard *c){free(c->source);free(c->chunk.bytes);cJSON_Delete(c->preview_cache);cJSON_Delete(c->manifest);cJSON_Delete(c->settings);cJSON_Delete(c->state);memset(c,0,sizeof(*c));}
DeskCard *desk_find(Desk *d,const char *id){size_t i;if(!id)return NULL;for(i=0;i<d->card_count;i++)if(!strcmp(d->cards[i].id,id))return d->cards+i;return NULL;}
static cJSON *read_json(const char *path){char *text=desk_read(path,DESK_MAX_BODY);cJSON *v=text?dj_parse(text):NULL;free(text);return v;}
static void defaults(DeskCard *c){cJSON *defs=dj_get(c->manifest,"settings"),*it;for(it=defs?defs->child:NULL;it;it=it->next){const char *key=dj_str(it,"key",NULL);cJSON *v=dj_get(it,"default");if(key&&v&&!dj_get(c->settings,key))dj_set(c->settings,key,dj_clone(v));}}
/* Card Kit field order is a permutation of the declared default, never an
 * expression supplied to a script. Keep this in sync with store.rs. */
static int metric_order(const char *value,const char *declared){
    unsigned mask[2]={0};const char *lists[2]={value,declared};
    if(!*value||strlen(value)>128||strlen(value)!=strlen(declared))return 0;
    for(int i=0;i<2;i++){
        const char *s=lists[i];
        for(;;){
            if(*s<'1'||*s>'9')return 0;
            unsigned n=(unsigned)(*s++-'0');
            if(*s>='0'&&*s<='9')n=n*10+(unsigned)(*s++-'0');
            if(n>=32||(mask[i]&(1u<<n)))return 0;
            mask[i]|=1u<<n;
            if(!*s)break;
            if(*s++!=',')return 0;
        }
    }
    return mask[0]==mask[1];
}
static int valid_card_settings(DeskCard *c,char *error){
    cJSON *defs=dj_get(c->manifest,"settings"),*def,*v,*option;const char *type,*key;int found;
    for(def=defs?defs->child:NULL;def;def=def->next){key=dj_str(def,"key","");type=dj_str(def,"type","");v=dj_get(c->settings,key);if(!v)continue;
        if(!strcmp(type,"string")&&dj_get(c->settings,"dscDensity")){
            if(!cJSON_IsString(v))goto invalid;
            if(!strcmp(key,"dscBackground")&&v->valuestring[0]&&(strlen(v->valuestring)!=64||strspn(v->valuestring,"0123456789abcdef")!=64))goto invalid;
            if(!strcmp(key,"dscOrder")&&!metric_order(v->valuestring,dj_str(def,"default","")))goto invalid;
        }
        if(!strcmp(type,"boolean")){if(!dj_type(v,cJSON_True)&&!dj_type(v,cJSON_False))goto invalid;}
        else if(!strcmp(type,"number")){if(!dj_type(v,cJSON_Number)||!isfinite(v->valuedouble)||v->valuedouble<dj_num(def,"min",-1e12)||v->valuedouble>dj_num(def,"max",1e12))goto invalid;}
        else{if(!dj_type(v,cJSON_String)||strlen(v->valuestring)>8192)goto invalid;if(!strcmp(type,"select")){cJSON *options=dj_get(def,"options");found=0;for(option=options?options->child:NULL;option;option=option->next)if(dj_type(option,cJSON_String)&&!strcmp(option->valuestring,v->valuestring))found=1;if(!found)goto invalid;}}
    }return 1;
invalid:snprintf(error,DESK_ERR,"Invalid card setting: %.80s",key);return 0;
}
/* Windows desktop bundles and the device release can use different line endings. */
static void normalize_lua_newlines(char *source){
    char *out=source;
    for(char *p=source;*p;p++){
        if(*p=='\r'&&p[1]=='\n')continue;
        *out++=*p;
    }
    *out=0;
}
static int card_from_package(DeskCard *c,const cJSON *package,char *error){
    const char *source=dj_str(package,"source",NULL);cJSON *manifest=dj_get(package,"manifest"),*settings=dj_get(package,"settings");size_t n;
    memset(c,0,sizeof(*c));if(!desk_manifest_valid(manifest,error))return 0;
    if(!source||(n=strlen(source))>DESK_MAX_SOURCE||!dj_type(settings,cJSON_Object)){snprintf(error,DESK_ERR,"Card source/settings invalid");return 0;}
    c->source=(char*)malloc(n+1);if(!c->source)return 0;memcpy(c->source,source,n+1);normalize_lua_newlines(c->source);
    c->manifest=dj_clone(manifest);c->settings=dj_clone(settings);c->state=cJSON_CreateObject();c->enabled=dj_bool(package,"enabled",1);snprintf(c->id,sizeof(c->id),"%s",dj_str(manifest,"id",""));defaults(c);if(!valid_card_settings(c,error)){free_card(c);return 0;}return 1;
}
static int test_card(Desk *d,DeskCard *c,char *error){cJSON *ctx=desk_context(d,c),*scene=desk_lua_call(c->source,"render",ctx,NULL,error);int ok=scene&&desk_scene_valid(scene,error);cJSON_Delete(ctx);cJSON_Delete(scene);return ok;}
/* Only declared, still valid settings survive an upgrade. Never load a device
 * service script from a user-writable package to recover its settings. */
static void restore_preferences(DeskCard *c,const cJSON *saved){
    const cJSON *def,*defs=dj_get(c->manifest,"settings");char ignored[DESK_ERR];
    for(def=defs?defs->child:NULL;def;def=def->next){
        const char *key=dj_str(def,"key","");const cJSON *old=dj_get(saved,key);
        if(!old)continue;
        cJSON *prior=dj_get(c->settings,key)?dj_clone(dj_get(c->settings,key)):NULL;
        dj_set(c->settings,key,dj_clone(old));
        if(!valid_card_settings(c,ignored)){
            if(prior)dj_set(c->settings,key,prior);else cJSON_DeleteItemFromObjectCaseSensitive(c->settings,key);
        }else cJSON_Delete(prior);
    }
}
static int matches_previous(const DeskCard *card,const char *hex){
    static const struct {const char *id,*sha,*json;} history[]={
#include "card_history.inc"
    };
    for(size_t i=0;i<sizeof history/sizeof *history;i++){
        if(strcmp(card->id,history[i].id)||strcmp(history[i].sha,hex))continue;
        cJSON *m=dj_parse(history[i].json);int same=m&&cJSON_Compare(m,card->manifest,1);
        cJSON_Delete(m);if(same)return 1;
    }
    return 0;
}
/* Older desktop managers sync a complete bundle even for an unmodified built-in.
 * Upgrade just these released sources. Edited Lua and custom manifests keep
 * their installed behavior and the original bundle is available for rollback. */
static void upgrade_touch_card(const Desk *d,DeskCard *card){
    static const struct {const char *id,*sha256;} previous[]={
        {"clock","65257bdcbfc1a06fcbb20a118b73c71bec8e716cd1e685f3ce3ce1244aa30222"},
        {"ai-usage","87e2432910c6d6b4bb0749cb44385a3379e7864e022b5389082d0b945117650f"},
        {"ai-usage","01b733943db841e03bed61b57126795b040c6cf5154559c08644351007b78391"},
        {"ai-usage","ef874ba8f6f0217a6e7bc25a33bab7be9cd3b30a22a9065361537a02a59f4189"},
        {"ai-usage","943133e83bb7c865da33b19673e9002e2aa9405f11ab078e8bc4056215bc3b76"},
        {"ai-usage","6dcf7d73cc4883ebc19d569a748004ef2a98d607c38b8af9fbe526ae0337f89b"},
        {"clock","e1d470755bf7e68d14e922fc4118d34f2bbc9332e191d8bd83c1be58b7063ba0"},
        {"notes","9c6fa34b226915a949c2efb7d7b962b72a9fcdd2ca0bff13f4f3360e9b5a4563"},
        {"system","62a44f501b609dd4795dbfd83d85200f4695e4bf8828576592c6f8dc7c3bb067"},
        {"ai-usage","569e6a6bab855f3b456c4c928220bba0469a9699c9cf9a25f7867b9134cd79a7"},
        {"clock","9e537e9d168bd5f438c27afdfdae31860b9f968efe9050a748d4755991129629"},
        {"notes","194c7902d363a1c82df100601f971e3745791904038c734181d6ebe9480407fb"},
        {"system","308fa225f16ed82770ff6fed4d084a92e4de231c3f7b8003ad710a8b7550251a"},
        {"ai-usage","b5e3d49ad1cbc784e7d13b8e94f40b7f4b8ffae120224c5155ef96a176cefa9e"},
        {"clock","2a56af3000aee0e9e912241395f244570dff6cfa3212fe2edbe3f5985290dd7f"},
        {"clock","a57d77ee09d74e11adadea19ad80804a46b5d57498ecf8c645855d43653de0e9"},
        {"notes","5c950a0813cb686fb3678c7d5ca05a7b0055c82d2eef46365afbbc0a3b4b189d"},
        {"notes","813285f0e0bb2ed93fde979d9ea25093230bf31e8b5bdf99c1b49011783486f6"},
        {"printers","62b9588d243c2f8cb85b45a5b64ac874bc89875ce1c6a529fe20b169971b08e2"},
        {"system","3f46ce639918b2dc55aae10a4100907331e77c3776833b36061bfc3816d1f165"}
    };
    DscSha256 hash;unsigned char digest[32];char hex[65],path[DESK_PATH];
    dsc_sha_init(&hash);dsc_sha_update(&hash,card->source,strlen(card->source));
    dsc_sha_final(&hash,digest);dsc_sha_hex(digest,hex);
    int newer=matches_previous(card,hex),legacy=0;
    if(!newer)for(size_t i=0;i<sizeof previous/sizeof *previous;i++){
        if(!strcmp(card->id,previous[i].id)&&!strcmp(hex,previous[i].sha256)){legacy=1;break;}
    }
    if(!newer&&!legacy)return;
    snprintf(path,sizeof(path),"%s/%s/manifest.json",d->cards_dir,card->id);
    cJSON *manifest=read_json(path);char err[DESK_ERR];
    if(!manifest||!desk_manifest_valid(manifest,err)||strcmp(card->id,dj_str(manifest,"id",""))||
        (!newer&&!cJSON_Compare(manifest,card->manifest,1))){cJSON_Delete(manifest);return;}
    snprintf(path,sizeof(path),"%s/%s/card.lua",d->cards_dir,card->id);
    char *source=desk_read(path,DESK_MAX_SOURCE);
    if(!source){cJSON_Delete(manifest);return;}
    normalize_lua_newlines(source);free(card->source);card->source=source;
    cJSON_Delete(card->manifest);card->manifest=manifest;
    cJSON *prefs=card->settings;card->settings=cJSON_CreateObject();defaults(card);
    restore_preferences(card,prefs);cJSON_Delete(prefs);
}
static int load_builtin(const char *name,void *arg){
    /* Ignore the retired bundled waveform card in older extracted releases. */
    if(!strcmp(name,"audio")||!strcmp(name,"conversations")||!strcmp(name,"stocks")||!strcmp(name,"pocket"))return 1;
    Desk *d=(Desk*)arg;char path[DESK_PATH],error[DESK_ERR];cJSON *manifest,*p;char *source;DeskCard c;
    if(d->card_count==DESK_MAX_CARDS)return 0;
    snprintf(path,sizeof(path),"%s/%s/manifest.json",d->cards_dir,name);manifest=read_json(path);if(!manifest)return 1;
    snprintf(path,sizeof(path),"%s/%s/card.lua",d->cards_dir,name);source=desk_read(path,DESK_MAX_SOURCE);if(!source){cJSON_Delete(manifest);return 1;}
    p=cJSON_CreateObject();cJSON_AddItemToObject(p,"manifest",manifest);cJSON_AddStringToObject(p,"source",source);cJSON_AddItemToObject(p,"settings",cJSON_CreateObject());free(source);
    if(card_from_package(&c,p,error)&&!strcmp(c.id,name)){c.builtin=1;if(desk_links_card(name))c.enabled=0;d->cards[d->card_count++]=c;}else{fprintf(stderr,"Skipped invalid built-in card %s\n",name);free_card(&c);}cJSON_Delete(p);return 1;
}
static int load_installed(const char *name,void *arg){
    if(!strcmp(name,"audio")||!strcmp(name,"conversations")||!strcmp(name,"stocks")||!strcmp(name,"pocket"))return 1;
    Desk *d=(Desk*)arg;char path[DESK_PATH],error[DESK_ERR];cJSON *p;DeskCard c,*old;
    snprintf(path,sizeof(path),"%s/packages/%s/bundle.json",d->state_dir,name);p=read_json(path);if(!p)return 1;
    if(dj_bool(p,"deleted",0)){cJSON_Delete(p);return 1;}
    if(card_from_package(&c,p,error)&&!strcmp(c.id,name)){
        old=desk_find(d,name);
        if(!strcmp(name,"printers")||!strcmp(name,"ai-tasks")||!strcmp(name,"pc-monitor")||!strcmp(name,"weather")||!strcmp(name,"pocket")||!strcmp(name,"music")||desk_links_card(name)){
            /* Privileged inputs belong only to the shipped code. Preserve
             * enabled state and settings without reviving an untrusted source. */
            if(old&&old->builtin){old->enabled=c.enabled;restore_preferences(old,c.settings);}
            free_card(&c);
        }else if(old){c.builtin=old->builtin;if(c.builtin)upgrade_touch_card(d,&c);free_card(old);*old=c;}
        else if(d->card_count<DESK_MAX_CARDS)d->cards[d->card_count++]=c;else free_card(&c);
    }else free_card(&c);cJSON_Delete(p);return 1;
}
int desk_init(Desk *d,const char *cards,const char *state,char *error){
    char path[DESK_PATH];size_t i;cJSON *v,*snapshot,*secret;
    memset(d,0,sizeof(*d));d->display_lock=-1;d->backlight_last=-1;d->gpio_fd=-1;d->gpio_prev=-1;d->width=DESK_WIDTH;d->height=DESK_HEIGHT;d->port=17832;d->headless=1;snprintf(d->bind,sizeof(d->bind),"127.0.0.1");
    if(strlen(state)>DESK_PATH-100||strlen(cards)>DESK_PATH-100){snprintf(error,DESK_ERR,"State/cards path too long");return 0;}
    snprintf(d->state_dir,sizeof(d->state_dir),"%s",state);snprintf(d->cards_dir,sizeof(d->cards_dir),"%s",cards);
    if(!desk_mkdir(state)){snprintf(error,DESK_ERR,"Cannot create state directory");return 0;}
    snprintf(path,sizeof(path),"%s/packages",state);if(!desk_mkdir(path)){snprintf(error,DESK_ERR,"Cannot create package directory");return 0;}
    d->settings=desk_default_settings();d->data=desk_default_data();
    /* Start V2 gently on USB power. An existing user profile wins below. */
    if(desk_battery_v2())dj_set(d->settings,"brightness",cJSON_CreateNumber(8));
    snprintf(path,sizeof(path),"%s/settings.json",state);v=read_json(path);if(v){int migrated=desk_settings_migrate(v);if(desk_settings_valid(v,error)){cJSON_Delete(d->settings);d->settings=v;if(migrated&&!desk_write_json(path,v,error))fprintf(stderr,"Settings migration could not be persisted\n");}else cJSON_Delete(v);}
    snprintf(path,sizeof(path),"%s/snapshot.json",state);snapshot=read_json(path);if(snapshot&&desk_data_valid(dj_get(snapshot,"data"),error)){cJSON_Delete(d->data);d->data=dj_clone(dj_get(snapshot,"data"));d->data_received=(time_t)dj_num(snapshot,"savedAtEpoch",0);}cJSON_Delete(snapshot);
    {cJSON *empty=desk_default_data(),*usage=dj_get(d->data,"usage"),*stocks=dj_get(d->data,"stocks"),*quote;dj_set(d->data,"audio",dj_clone(dj_get(empty,"audio")));dj_set(d->data,"system",dj_clone(dj_get(empty,"system")));cJSON_Delete(empty);if(!strcmp(dj_str(usage,"freshness",""),"current"))dj_set(usage,"freshness",cJSON_CreateString("cached"));for(quote=stocks?stocks->child:NULL;quote;quote=quote->next)if(!strcmp(dj_str(quote,"freshness",""),"current"))dj_set(quote,"freshness",cJSON_CreateString("cached"));}
    desk_visit_dirs(cards,load_builtin,d);snprintf(path,sizeof(path),"%s/packages",state);desk_visit_dirs(path,load_installed,d);
    for(i=0;i<d->card_count;i++){snprintf(path,sizeof(path),"%s/state-%s.json",state,d->cards[i].id);v=read_json(path);if(dj_type(v,cJSON_Object)){cJSON_Delete(d->cards[i].state);d->cards[i].state=v;}else cJSON_Delete(v);}
    snprintf(path,sizeof(path),"%s/integrations-private.json",state);secret=read_json(path);if(secret){snprintf(d->stock_key,sizeof(d->stock_key),"%s",dj_str(secret,"apiKey",""));snprintf(d->stock_symbols,sizeof(d->stock_symbols),"%s",dj_str(secret,"symbolsCsv",""));}cJSON_Delete(secret);
    snprintf(path,sizeof(path),"%s/provider-stocks.json",state);v=read_json(path);if(*d->stock_key&&dj_type(v,cJSON_Array)){cJSON *q;for(q=v->child;q;q=q->next)dj_set(q,"freshness",cJSON_CreateString(dj_type(dj_get(q,"price"),cJSON_Number)?"cached":"unconfigured"));dj_set(d->data,"stocks",v);}else cJSON_Delete(v);
    desk_stock_budget_load(d);desk_audio_load(d);desk_companion_load(d);
    {const char *state_path=getenv("DSC_CLOCK_STATE"),*sound=getenv("DSC_CLOCK_SOUND");
     DeskClockOptions options={state_path&&*state_path?state_path:d->state_dir,dj_str(d->settings,"timeZone","UTC"),sound&&!strcmp(sound,"1"),NULL,NULL};
     d->clock=desk_clock_init(&options,desk_millis(),(int64_t)time(NULL),error);if(!d->clock){desk_close(d);return 0;}}
    desk_clock_audio_focus(d->clock,desk_music_focus,d);
    desk_orientation_init(d);
    if(desk_find(d,"weather"))desk_weather_init(d);
    desk_links_init(d);
    desk_notes_load(d);
    if(desk_find(d,"printers"))desk_printers_load(d);
    d->last_tick=desk_millis();d->next_carousel=d->last_tick+(uint64_t)dj_num(d->settings,"carouselSeconds",20)*1000;desk_display_init(d,d->last_tick,time(NULL));return 1;
}
cJSON *desk_card_order(Desk *d){
    cJSON *ids=cJSON_CreateArray(),*order=dj_get(d->settings,"cardOrder"),*it,*already;size_t i;DeskCard *c;int found;
    for(it=order?order->child:NULL;it;it=it->next)if(dj_type(it,cJSON_String)&&(c=desk_find(d,it->valuestring))&&c->enabled){found=0;for(already=ids->child;already;already=already->next)if(!strcmp(already->valuestring,c->id))found=1;if(!found)cJSON_AddItemToArray(ids,cJSON_CreateString(c->id));}
    for(i=0;i<d->card_count;i++)if(d->cards[i].enabled){found=0;for(it=ids->child;it;it=it->next)if(!strcmp(it->valuestring,d->cards[i].id))found=1;if(!found)cJSON_AddItemToArray(ids,cJSON_CreateString(d->cards[i].id));}return ids;
}
static DeskCard *active(Desk *d){DeskCard *c=desk_find(d,dj_str(d->settings,"activeCardId",""));cJSON *ids;if(c&&c->enabled)return c;ids=desk_card_order(d);c=ids->child?desk_find(d,ids->child->valuestring):NULL;if(c)dj_set(d->settings,"activeCardId",cJSON_CreateString(c->id));cJSON_Delete(ids);return c;}
static cJSON *error_scene(int w,int h,const char *title,const char *message){cJSON *scene=cJSON_CreateObject(),*nodes=cJSON_CreateArray(),*n;int i;const char *texts[]={title,message};cJSON_AddNumberToObject(scene,"width",w);cJSON_AddNumberToObject(scene,"height",h);cJSON_AddStringToObject(scene,"background","#111827");for(i=0;i<2;i++){n=cJSON_CreateObject();cJSON_AddStringToObject(n,"id",i?"message":"title");cJSON_AddStringToObject(n,"type","text");cJSON_AddNumberToObject(n,"x",48);cJSON_AddNumberToObject(n,"y",64+i*80);cJSON_AddNumberToObject(n,"width",w-96);cJSON_AddNumberToObject(n,"height",h/2);cJSON_AddNumberToObject(n,"fontSize",i?20:40);cJSON_AddStringToObject(n,"color",i?"#9CA3AF":"#F9FAFB");cJSON_AddStringToObject(n,"text",texts[i]);cJSON_AddItemToArray(nodes,n);}cJSON_AddItemToObject(scene,"nodes",nodes);return scene;}
#include "card_metrics.inc"
static int place_action_focus(cJSON *scene,const cJSON *target);
#include "cast_menu.inc"
void desk_cast_end(Desk *d){
    int shown=d->cast_sequence!=0;
    if(shown)desk_cast_menu_close(d);
    d->cast_turn=0;
#ifdef DSC_PHONE_VIDEO
    if(d->cast_avc){
        /* Reveal the retained RGB frame first. Reallocate the desktop
         * buffers only after VI and the decoder have released theirs. */
        if(shown)desk_renderer_phone(d,DESK_PHONE_PREPARE);
        video_close();
        if(shown){
            desk_printers_video(d,0);
            if(!d->tv_backend||desk_renderer_tv_park(d,0)){
                desk_renderer_tv(d,0);desk_renderer_phone(d,DESK_PHONE_RESTORE);
            }
        }
    }
#endif
    d->cast_usb_only=0;d->cast_avc=0;d->cast_presented=d->cast_recoveries=0;d->cast_first_at=0;
    if(d->cast_touch.connected)d->orientation_contact=0;
    memset(&d->cast_touch,0,sizeof(d->cast_touch));
    memset(d->cast_session,0,sizeof(d->cast_session));
    free(d->cast_jpeg);d->cast_jpeg=NULL;d->cast_jpeg_bytes=0;
    d->cast_deadline=d->cast_retry_at=0;d->cast_sequence=0;
    if(shown&&!d->tv_backend){
        char ignored[DESK_ERR];
        desk_renderer_interrupt(d);
        desk_render(d,ignored);
    }
}
static int render_with_focus(Desk *d,const char *focus_id,char *error);
#include "wallpaper.inc"
#include "scroll.inc"
static int compose_with_focus(Desk *d,const char *focus_id,char *error){
    if(d->scroll.live&&(d->cast_sequence||desk_tv_visual(d)||d->display.standby||
       d->display.state!=DESK_DISPLAY_ACTIVE||desk_clock_has_ring(d->clock)||desk_management_pairing_active()||
       strcmp(dj_str(d->settings,"mode","cards"),"cards"))){
        scroll_stop(&d->scroll);d->scroll.live=0;
    }
    if(d->cast_sequence||desk_tv_visual(d))return 1;
    if(d->display.standby){
        if(d->frame&&cJSON_GetArraySize(dj_get(d->frame,"nodes"))==0)return 1;
        desk_printer_media_sync(d);
        cJSON_Delete(d->frame);d->frame=desk_display_scene(d,d->width,d->height);
        return d->renderer?desk_renderer_scene(d,d->frame,error):1;
    }
    cJSON *scene,*ids,*part,*nodes,*n,*copy;DeskCard *card;int physical_w=d->width,physical_h=d->height,rotation=desk_rotation(d),i,count;
    desk_printer_media_sync(d);
    if(desk_management_pairing_active()){
        if(rotation==90||rotation==270){d->width=physical_h;d->height=physical_w;}
        scene=desk_management_pairing_scene(d);d->width=physical_w;d->height=physical_h;cJSON_Delete(d->frame);d->frame=scene;
        return d->renderer?desk_renderer_scene(d,scene,error):1;
    }
    if(strcmp(dj_str(d->settings,"mode","cards"),"cards"))return 1;
    if(rotation==90||rotation==270){d->width=physical_h;d->height=physical_w;}
    if(desk_clock_has_ring(d->clock)){
        scene=desk_clock_notice_scene(d);
        if(scene){d->width=physical_w;d->height=physical_h;cJSON_Delete(d->frame);d->frame=scene;return d->renderer?desk_renderer_scene(d,scene,error):1;}
    }
    if(d->display.state!=DESK_DISPLAY_ACTIVE){scene=desk_display_scene(d,d->width,d->height);d->width=physical_w;d->height=physical_h;cJSON_Delete(d->frame);d->frame=scene;return d->renderer?desk_renderer_scene(d,scene,error):1;}
    if(d->tv){scene=desk_tv_scene(d);}
    else if(d->pocket){scene=desk_pocket_scene(d);}
    else if(d->screen_terminal){scene=desk_screen_terminal_scene(d);}
    else if(d->settings_ui){
        scene=desk_ui_scene(d);
        if(focus_id){
            const cJSON *actions=dj_get(scene,"actions");int index=0;
            for(const cJSON *a=actions?actions->child:NULL;a;a=a->next,index++)if(!strcmp(dj_str(a,"id",""),focus_id)){
                d->home.option=index;place_action_focus(scene,a);break;
            }
        }
    }
    else if(d->printer_editor){scene=desk_printer_editor_scene(d);}
    else if(d->home.enabled&&!d->focused){scene=desk_home_scene(d);}
    else if(!d->focused&&!strcmp(dj_str(d->settings,"layout","single"),"grid")){
        int w=d->width,h=d->height,start=0,total;scene=error_scene(w,h,"","");dj_set(scene,"nodes",cJSON_CreateArray());nodes=dj_get(scene,"nodes");ids=desk_card_order(d);total=cJSON_GetArraySize(ids);card=active(d);for(i=0;i<total;i++)if(card&&!strcmp(cJSON_GetArrayItem(ids,i)->valuestring,card->id))start=(i/4)*4;count=total-start;if(count>4)count=4;
        for(i=0;i<count;i++){
            int x=(i%2)*w/2,y=(i/2)*h/2,copied=0;double sx,sy;char node_id[128];const char *geometry[]={"width","height","fontSize","radius","strokeWidth"};size_t g;
            d->width=w/2;d->height=h/2;card=desk_find(d,cJSON_GetArrayItem(ids,start+i)->valuestring);part=desk_card_scene(d,card);sx=d->width/dj_num(part,"width",d->width);sy=d->height/dj_num(part,"height",d->height);
            copy=cJSON_CreateObject();snprintf(node_id,sizeof(node_id),"%s.background",card->id);cJSON_AddStringToObject(copy,"id",node_id);cJSON_AddStringToObject(copy,"type","rect");cJSON_AddNumberToObject(copy,"x",x);cJSON_AddNumberToObject(copy,"y",y);cJSON_AddNumberToObject(copy,"width",d->width);cJSON_AddNumberToObject(copy,"height",d->height);cJSON_AddStringToObject(copy,"color",dj_str(part,"background","#111827"));desk_card_decorate(card,copy);cJSON_AddItemToArray(nodes,copy);
            for(n=dj_get(part,"nodes")->child;n;n=n->next){if(copied++>=63||cJSON_GetArraySize(nodes)>=256)break;copy=dj_clone(n);snprintf(node_id,sizeof(node_id),"%s.%.64s",card->id,dj_str(n,"id","node"));dj_set(copy,"id",cJSON_CreateString(node_id));dj_set(copy,"x",cJSON_CreateNumber(dj_num(n,"x",0)*sx+x));dj_set(copy,"y",cJSON_CreateNumber(dj_num(n,"y",0)*sy+y));for(g=0;g<5;g++)if(dj_get(n,geometry[g]))dj_set(copy,geometry[g],cJSON_CreateNumber(dj_num(n,geometry[g],0)*(g==0?sx:g==1?sy:fmin(sx,sy))));cJSON_AddItemToArray(nodes,copy);}cJSON_Delete(part);
        }d->width=w;d->height=h;cJSON_Delete(ids);
    }else{
        card=active(d);
        if(focus_id)d->home.option=0;
        scene=desk_card_scene(d,card);
        if(focus_id){
            const cJSON *actions=dj_get(scene,"actions");int index=0;
            for(const cJSON *a=actions?actions->child:NULL;a;a=a->next,index++){
                if(strcmp(dj_str(a,"id",""),focus_id))continue;
                d->home.option=index;
                /* Built-ins opt into a single movable focus marker. Custom Lua
                 * may also use actionFocus for its content. */
                if(index&&(!card||!card->builtin||!place_action_focus(scene,a))){
                    cJSON_Delete(scene);scene=desk_card_scene(d,card);
                }
                break;
            }
        }
        desk_card_decorate(card,scene);
    }
    d->width=physical_w;d->height=physical_h;cJSON_Delete(d->frame);d->frame=scene;
    scroll_bind(d);
    if(d->renderer)return desk_renderer_scene(d,scene,error);return 1;
}
static int render_with_focus(Desk *d,const char *focus_id,char *error){
    uint64_t started=desk_micros(),outer=d->frame_cards;d->frame_cards=0;
    int ok=compose_with_focus(d,focus_id,error);
    if(ok&&d->renderer&&d->frame_cards)card_frame(d,d->frame_cards,desk_micros()-started);
    d->frame_cards=outer;return ok;
}
int desk_render(Desk *d,char *error){return render_with_focus(d,NULL,error);}
/* Indices in a held tile are valid only for the layout at press time. */
static int grid_contact(const Desk *d){
    const DeskHome *h=&d->home;
    return h->pressed&&!d->focused&&!d->settings_ui&&!h->panel&&
           (h->gesture==9||h->gesture==0)&&dj_bool(d->frame,"grid",0);
}
static void cancel_grid_contact(Desk *d){
    if(!grid_contact(d))return;
    d->home.pressed=d->home.gesture=0;d->home.drop_target=-1;
}
int desk_install(Desk *d,const char *id,const cJSON *package,char *error){
    DeskCard candidate,*old;char dir[DESK_PATH],path[DESK_PATH];cJSON *bundle;
    if(!desk_id_valid(id)||!card_from_package(&candidate,package,error))return 0;
    if(strcmp(candidate.id,id)){free_card(&candidate);snprintf(error,DESK_ERR,"Manifest id does not match URL");return 0;}
    old=desk_find(d,id);if(!old&&d->card_count>=DESK_MAX_CARDS){free_card(&candidate);snprintf(error,DESK_ERR,"Card count limit reached");return 0;}
    if(old&&old->builtin)upgrade_touch_card(d,&candidate);
    if(!strcmp(id,"printers")||!strcmp(id,"ai-tasks")||!strcmp(id,"pc-monitor")||!strcmp(id,"weather")||!strcmp(id,"pocket")||!strcmp(id,"music")||desk_links_card(id)){
        if(!old||!old->builtin||strcmp(old->source,candidate.source)||!cJSON_Compare(old->manifest,candidate.manifest,1)){
            free_card(&candidate);
            snprintf(error,DESK_ERR,"Update this built-in card with the device software");
            return 0;
        }
        if(!candidate.enabled&&!strcmp(id,"printers"))desk_printer_editor_close(d);
    }
    if(old){candidate.builtin=old->builtin;cJSON_Delete(candidate.state);candidate.state=dj_clone(old->state);}
    int photo_changed=old&&old->builtin&&strcmp(photo_digest(old),photo_digest(&candidate)),photo_slot=-1;
    if(photo_changed&&*photo_digest(&candidate)&&(photo_slot=owner_slot(d,old,photo_digest(&candidate)))<0){
        free_card(&candidate);snprintf(error,DESK_ERR,"请先上传卡片背景图片");return 0;
    }
    if(!test_card(d,&candidate,error)){free_card(&candidate);return 0;}
    snprintf(dir,sizeof(dir),"%s/packages/%s",d->state_dir,id);if(!desk_mkdir(dir)){free_card(&candidate);snprintf(error,DESK_ERR,"Cannot create package directory");return 0;}
    snprintf(path,sizeof(path),"%s/bundle.json",dir);bundle=dj_clone(package);dj_set(bundle,"settings",dj_clone(candidate.settings));
    if(!desk_write_json(path,bundle,error)){cJSON_Delete(bundle);free_card(&candidate);return 0;}cJSON_Delete(bundle);
    if((old?old->enabled:0)!=candidate.enabled)cancel_grid_contact(d);
    if(old){free_card(old);*old=candidate;}else d->cards[d->card_count++]=candidate;
    if(photo_changed)owner_prune(d,old,photo_slot);
    desk_renderer_forget_pages(d);
    return desk_render(d,error);
}
int desk_remove(Desk *d,const char *id,char *error){DeskCard *c=desk_find(d,id);char path[DESK_PATH];cJSON *tomb;size_t index;if(!c){snprintf(error,DESK_ERR,"Card not found");return 0;}if(c->builtin){snprintf(error,DESK_ERR,"Built-in cards cannot be deleted");return 0;}snprintf(path,sizeof(path),"%s/packages/%s/bundle.json",d->state_dir,id);tomb=dj_parse("{\"deleted\":true}");if(!desk_write_json(path,tomb,error)){cJSON_Delete(tomb);return 0;}cJSON_Delete(tomb);if(c->enabled)cancel_grid_contact(d);index=(size_t)(c-d->cards);free_card(c);memmove(c,c+1,(d->card_count-index-1)*sizeof(*c));d->card_count--;active(d);desk_renderer_forget_pages(d);return desk_render(d,error);}
static void checkpoint_selection(Desk *d,uint64_t now){
    if(!d->selection_due||!d->settings)return;
    if(strcmp(dj_str(d->settings,"mode","cards"),"cards")||!desk_find(d,d->selection_id)){d->selection_due=0;return;}
    char path[DESK_PATH],why[DESK_ERR]={0};snprintf(path,sizeof(path),"%s/settings.json",d->state_dir);
    cJSON *copy=dj_clone(d->settings);
    if(copy)dj_set(copy,"activeCardId",cJSON_CreateString(d->selection_id));
    if(copy&&desk_write_json(path,copy,why)){d->selection_due=0;d->selection_saves++;}
    else{
        d->selection_due=now+5000;
        if(!d->selection_failures++)desk_notify(d,"设置未保存","卡片选择将在空闲时重试，请检查存储空间",0);
    }
    cJSON_Delete(copy);
}
int desk_save_settings(Desk *d,const cJSON *settings,char *error){
    char path[DESK_PATH],old_mode[16],ignored[DESK_ERR];cJSON *next=dj_clone(settings);const char *mode;
    const char *optional[]={"cardSpans","gridLayout","quietNotifications","idlePolicy","appearance"};
    for(size_t i=0;i<sizeof(optional)/sizeof(optional[0]);i++)if(!dj_get(next,optional[i])&&dj_get(d->settings,optional[i]))dj_set(next,optional[i],dj_clone(dj_get(d->settings,optional[i])));
    const cJSON *previous_volume=dj_get(d->settings,"speakerVolume");
    if(previous_volume&&!dj_get(next,"speakerVolume"))dj_set(next,"speakerVolume",dj_clone(previous_volume));
    desk_settings_migrate(next);if(!desk_settings_valid(next,error)){cJSON_Delete(next);return 0;}mode=dj_str(next,"mode","cards");snprintf(old_mode,sizeof(old_mode),"%s",dj_str(d->settings,"mode","cards"));
    int volume=(int)dj_num(next,"speakerVolume",-1),last_volume=(int)dj_num(d->settings,"speakerVolume",-1),level;
    int wall_changed=strcmp(desk_wall_id(next),desk_wall_id(d->settings))!=0,wall_slot=-1;
    if(wall_changed&&*desk_wall_id(next)&&(wall_slot=desk_wall_slot(d,desk_wall_id(next)))<0){
        cJSON_Delete(next);snprintf(error,DESK_ERR,"背景图片不存在，请重新选择图片");return 0;
    }
    int apply_volume=volume>=0&&volume!=last_volume;
    if(d->display.standby&&strcmp(mode,"cards")){cJSON_Delete(next);snprintf(error,DESK_ERR,"请先唤醒屏幕");return 0;}
    if(strcmp(mode,"cards"))dj_set(dj_get(next,"secondaryDisplay"),"mode",cJSON_CreateString(mode));
    int leaving_game=strcmp(mode,"cards")&&d->pocket;
    if(leaving_game&&!desk_pocket_prepare_switch(d,error)){cJSON_Delete(next);desk_render(d,ignored);return 0;}
    if(strcmp(mode,"cards")&&d->tv){
        desk_tv_close(d);
        if(d->tv){snprintf(error,DESK_ERR,"正在结束投屏，请稍后再次切换");cJSON_Delete(next);return 0;}
    }
    if(strcmp(mode,"cards")&&*d->cast_session)desk_cast_end(d);
    if(strcmp(mode,"cards"))desk_music_pause(d);
    if(!desk_set_mode_config(d,mode,next,error)){cJSON_Delete(next);if(leaving_game)desk_render(d,ignored);return 0;}
    snprintf(path,sizeof(path),"%s/settings.json",d->state_dir);
    /* A cast owns a temporary stereo DAC level. Its next tick follows a
     * committed master change; never blast the unattenuated system value. */
    int write_volume=apply_volume&&!desk_tv_owns_volume(d);
    int volume_ok=!write_volume||desk_speaker_level(volume,&level,error);
    /* An automatic desktop session is a lease, never a boot preference. */
    int leased=d->hub_deadline&&strcmp(mode,"cards");
    cJSON *saved_settings=leased?dj_clone(next):next;
    if(leased&&saved_settings)dj_set(saved_settings,"mode",cJSON_CreateString("cards"));
    int persisted=volume_ok&&saved_settings&&desk_write_json(path,saved_settings,error);
    if(leased)cJSON_Delete(saved_settings);
    if(!persisted){
        if(write_volume&&last_volume>=0)desk_speaker_level(last_volume,&level,ignored);
        /* Roll back the receiver even for a profile-only update in video mode. */
        if(strcmp(old_mode,mode)||strcmp(mode,"cards")){
            cJSON *saved=d->settings;d->settings=next;
            desk_set_mode_config(d,old_mode,saved,ignored);d->settings=saved;
        }
        cJSON_Delete(next);if(leaving_game)desk_render(d,ignored);return 0;
    }
    d->selection_due=0;
    if(wall_changed)desk_wall_prune(d,wall_slot);
    if(dj_bool(next,"quietNotifications",0))desk_toasts_clear(d);
    if(!strcmp(mode,"cards")){d->hub_deadline=0;d->hub_owner[0]=0;d->hub_confirmed=0;}
    if(strcmp(old_mode,mode))d->hub_resume_owner[0]=0;
    if(leaving_game)desk_pocket_close(d,0,ignored);
    desk_home_slider_sync(d,next);
    if(apply_volume)d->home.volume=volume;
    if(grid_contact(d)){
        const char *keys[]={"mode","layout","rotation","activeCardId","cardOrder","cardSpans","gridLayout"};
        for(size_t i=0;i<sizeof(keys)/sizeof(keys[0]);i++){
            const cJSON *a=dj_get(d->settings,keys[i]),*b=dj_get(next,keys[i]);
            if(!strcmp(keys[i],"gridLayout")){
                const char *axis=dj_num(d->frame,"height",768)>dj_num(d->frame,"width",1024)?"portrait":"landscape";
                a=dj_get(a,axis);b=dj_get(b,axis);
                if((!a||!a->child)&&(!b||!b->child))continue;
            }
            if((a||b)&&!cJSON_Compare(a,b,1)){cancel_grid_contact(d);break;}
        }
    }
    const char *visual[]={"theme","layout","rotation","timeZone","locale","cardOrder","cardSpans","gridLayout","appearance"};
    for(size_t i=0;i<sizeof(visual)/sizeof(visual[0]);i++){
        const cJSON *a=dj_get(d->settings,visual[i]),*b=dj_get(next,visual[i]);
        if((a||b)&&!cJSON_Compare(a,b,1)){desk_renderer_forget_pages(d);break;}
    }
    /* Changing brightness, selecting another tile or dismissing a sheet
     * cannot invalidate every visible Lua context. Geometry is checked on hit. */
    if(strcmp(dj_str(d->settings,"timeZone",""),dj_str(next,"timeZone",""))||
       strcmp(dj_str(d->settings,"locale",""),dj_str(next,"locale",""))||
       strcmp(dj_str(d->settings,"theme",""),dj_str(next,"theme","")))
        for(size_t j=0;j<d->card_count;j++)clear_preview(&d->cards[j]);
    cJSON_Delete(d->settings);d->settings=next;desk_orientation_poll(d,desk_millis());
    if(d->settings_ui&&strcmp(mode,"cards"))desk_ui_close(d);
    if(d->screen_terminal&&strcmp(mode,"cards"))desk_screen_terminal_close(d);
    if(d->printer_editor&&(strcmp(mode,"cards")||strcmp(dj_str(next,"activeCardId",""),"printers")))
        desk_printer_editor_close(d);
    d->next_carousel=desk_millis()+(uint64_t)dj_num(next,"carouselSeconds",20)*1000;desk_display_poll(d);return desk_render(d,error);
}
int desk_save_data(Desk *d,const cJSON *data,char *error){cJSON *copy,*wrapper;char path[DESK_PATH],stamp[32];time_t now=time(NULL);if(!desk_data_valid(data,error))return 0;copy=dj_clone(data);desk_iso(now,stamp);dj_set(copy,"receivedAt",cJSON_CreateString(stamp));if(*d->stock_key||(!dj_bool(d->data,"demo",0)&&cJSON_GetArraySize(dj_get(data,"stocks"))==0&&cJSON_GetArraySize(dj_get(d->data,"stocks"))>0))dj_set(copy,"stocks",dj_clone(dj_get(d->data,"stocks")));dj_set(copy,"audio",dj_clone(dj_get(d->data,"audio")));dj_set(copy,"system",dj_clone(dj_get(d->data,"system")));wrapper=cJSON_CreateObject();cJSON_AddNumberToObject(wrapper,"savedAtEpoch",(double)now);cJSON_AddItemToObject(wrapper,"data",copy);snprintf(path,sizeof(path),"%s/snapshot.json",d->state_dir);if(!desk_write_json(path,wrapper,error)){cJSON_Delete(wrapper);return 0;}
    const cJSON *before=dj_get(d->data,"cardStatus"),*after=dj_get(copy,"cardStatus");
    if((before||after)&&!cJSON_Compare(before,after,1)){
        for(size_t i=0;i<d->card_count;i++){
            DeskCard *card=&d->cards[i];
            if(strcmp(dj_str(before,card->id,""),dj_str(after,card->id,"")))clear_preview(card);
        }
    }
    DeskCard *usage=desk_find(d,"ai-usage");
    if((usage&&usage->preview_cache&&!strcmp(dj_str(usage->settings,"dscEvery","auto"),"auto")&&
        !cJSON_Compare(dj_get(d->data,"usage"),dj_get(copy,"usage"),1))||
       strcmp(dj_str(dj_get(copy,"usage"),"freshness",""),dj_str(dj_get(d->data,"usage"),"freshness","")))
        desk_card_invalidate(d,"ai-usage");
    cJSON_Delete(d->data);d->data=dj_clone(copy);d->data_received=now;cJSON_Delete(wrapper);if(desk_renderer_defer_data(d))return 1;desk_renderer_forget_pages(d);return desk_render(d,error);}
int desk_save_integration(Desk *d,const cJSON *settings,char *error){
    const char *key=dj_str(settings,"apiKey",NULL);cJSON *symbols=dj_get(settings,"symbols"),*it,*private;char csv[512]="",path[DESK_PATH];size_t used=0,j;
    if(!key||strlen(key)>200||!dj_type(symbols,cJSON_Array)||cJSON_GetArraySize(symbols)>20){snprintf(error,DESK_ERR,"Invalid provider settings");return 0;}
    for(it=symbols->child;it;it=it->next){const char *s=dj_type(it,cJSON_String)?it->valuestring:NULL;size_t n=s?strlen(s):0;if(!n||n>20||used+n+2>=sizeof(csv)){snprintf(error,DESK_ERR,"Invalid stock symbol");return 0;}for(j=0;j<n;j++)if(!((s[j]>='A'&&s[j]<='Z')||(s[j]>='0'&&s[j]<='9')||s[j]=='.'||s[j]=='-')){snprintf(error,DESK_ERR,"Symbols must use A-Z, 0-9, dot or dash");return 0;}if(used)csv[used++]=',';memcpy(csv+used,s,n);used+=n;csv[used]=0;}
    private=cJSON_CreateObject();cJSON_AddStringToObject(private,"apiKey",key);cJSON_AddStringToObject(private,"symbolsCsv",csv);snprintf(path,sizeof(path),"%s/integrations-private.json",d->state_dir);if(!desk_write_json(path,private,error)){cJSON_Delete(private);return 0;}cJSON_Delete(private);snprintf(d->stock_key,sizeof(d->stock_key),"%s",key);snprintf(d->stock_symbols,sizeof(d->stock_symbols),"%s",csv);d->next_provider=0;return 1;
}
int desk_store_card_state(Desk *d,DeskCard *card,cJSON *state,char *error){
    char path[DESK_PATH],*serialized;int ok;
    if(!dj_type(state,cJSON_Object)||!desk_permission(card,"storage.state")){cJSON_Delete(state);snprintf(error,DESK_ERR,"on_event state requires storage.state permission and a JSON object");return 0;}
    serialized=cJSON_PrintUnformatted(state);if(!serialized||strlen(serialized)>DESK_MAX_STATE){free(serialized);cJSON_Delete(state);snprintf(error,DESK_ERR,"Card state exceeds 64 KiB");return 0;}
    {char *previous=cJSON_PrintUnformatted(card->state);int same=previous&&!strcmp(previous,serialized);free(previous);if(same){free(serialized);cJSON_Delete(state);return 1;}}
    snprintf(path,sizeof(path),"%s/state-%s.json",d->state_dir,card->id);ok=desk_write_atomic(path,serialized,error);free(serialized);if(!ok){cJSON_Delete(state);return 0;}clear_preview(card);cJSON_Delete(card->state);card->state=state;return 1;
}
int desk_card_event(Desk *d,DeskCard *card,const cJSON *event,char *error){
    if(!card)return 1;
    if(strcmp(dj_str(event,"type",""),"tick"))clear_preview(card);
    cJSON *ctx=desk_context(d,card);
    /* Touch events arrive after render_with_focus restores physical dimensions. */
    if(dj_get(ctx,"noteDraft") && d->frame){
        dj_set(ctx,"width",cJSON_CreateNumber(dj_num(d->frame,"width",d->width)));
        dj_set(ctx,"height",cJSON_CreateNumber(dj_num(d->frame,"height",d->height)));
    }
    cJSON *state=desk_run_card(d,card,"on_event",ctx,event,error,NULL);
    cJSON_Delete(ctx);
    if(!state)return 0;
    if(cJSON_IsNull(state)){cJSON_Delete(state);return 1;}
    if(card->builtin&&desk_links_card(card->id)){
        /* Page selection is transient; navigating the fleet should not write NAND. */
        cJSON_Delete(card->state);card->state=state;return 1;
    }
    if(card->builtin&&!strcmp(card->id,"weather")){
        /* Navigation and unfinished city searches are session-only. */
        cJSON *request=cJSON_DetachItemFromObjectCaseSensitive(state,"_request");
        if(request){desk_weather_request(d,request);cJSON_Delete(request);}
        cJSON_Delete(card->state);card->state=state;return 1;
    }
    if(card->builtin&&!strcmp(card->id,"notes")&&dj_get(state,"_draft"))
        desk_notes_take_draft(d,cJSON_DetachItemFromObjectCaseSensitive(state,"_draft"));
    /* Confirmation prompts are transient; never restore a pending command on boot. */
    if(card->builtin&&!strcmp(card->id,"printers")){
        cJSON *confirm=cJSON_DetachItemFromObjectCaseSensitive(state,"confirm");
        cJSON *adjust=cJSON_DetachItemFromObjectCaseSensitive(state,"adjust");
        int ok=desk_store_card_state(d,card,state,error);
        if(ok&&confirm)dj_set(card->state,"confirm",confirm);else cJSON_Delete(confirm);
        if(ok&&adjust)dj_set(card->state,"adjust",adjust);else cJSON_Delete(adjust);
        return ok;
    }
    return desk_store_card_state(d,card,state,error);
}
static int card_action_at(Desk *d,const cJSON *action,int index,double fraction,char *error){
    char action_id[65];snprintf(action_id,sizeof(action_id),"%s",dj_str(action,"id",""));
    if(d->settings_ui){d->home.option=index;return desk_ui_action(d,action_id,error);}
    if(d->screen_terminal){d->home.option=index;return desk_screen_terminal_action(d,action_id,error);}
    if(d->printer_editor){
        d->home.option=index;
        return desk_printer_editor_action(d,action_id,error);
    }
    if(!strcmp(action_id,"back")||!strcmp(action_id,"close-edit"))d->clock_action_error[0]=0;
    DeskCard *owner=active(d);
    if(desk_links_action(d,owner,action_id)){
        d->home.detail_revision++;
        return render_with_focus(d,action_id,error);
    }
    if(d->focused&&owner&&owner->builtin&&!strcmp(owner->id,"music")&&!dj_get(action,"navigation")){
        desk_music_action(d,action_id,fraction);
        d->home.detail_revision++;
        return render_with_focus(d,action_id,error);
    }
    if(dj_get(action,"clock")){
        DeskCard *card=active(d);cJSON *reply=NULL;
        if(!card||!desk_permission(card,"clock.control")){snprintf(error,DESK_ERR,"Clock control permission is required");return 0;}
        int status=desk_clock_action(d->clock,dj_get(action,"clock"),desk_millis(),(int64_t)time(NULL),dj_str(d->settings,"timeZone","UTC"),&reply,error);
        cJSON_Delete(reply);if(status!=200){
            snprintf(d->clock_action_error,sizeof(d->clock_action_error),"%s",status==409?"设备计划已变化，请返回后重新编辑":status>=500?"未能保存到设备，请稍后重试":"操作未完成，请检查当前状态");
            char ignored[DESK_ERR];desk_render(d,ignored);return 0;
        }
        d->clock_action_error[0]=0;
    }
    d->home.option=index;
    if(dj_get(action,"notes")){
        DeskCard *card=active(d);if(!card||!desk_permission(card,"notes.local")){snprintf(error,DESK_ERR,"Notes permission is required");return 0;}
        if(desk_notes_action(d,dj_get(action,"notes"),error)!=200){
            if(card->builtin&&desk_notes_editor_error(d,error))return desk_render(d,error);
            return 0;
        }
        if(card->builtin&&!strcmp(dj_str(dj_get(action,"notes"),"type",""),"note.upsert"))
            desk_notify_from(d,DSC_MSG_NOTES,"便签已保存",dj_str(dj_get(dj_get(action,"notes"),"note"),"title",""),0);
    }
    const cJSON *printer=dj_get(action,"printer");
    if(printer){
        DeskCard *card=active(d);
        if(!card||!card->builtin||strcmp(card->id,"printers")||!desk_permission(card,"printer.local")){
            snprintf(error,DESK_ERR,"Printer actions require the built-in printer card");
            return 0;
        }
        const char *type=dj_str(printer,"type","");
        if(!strcmp(type,"cloud.open")||!strcmp(type,"pair.open")||!strcmp(type,"manual.open")||!strcmp(type,"edit.open"))
            return desk_printer_editor_open(d,printer,error);
        if(!strcmp(type,"pair")){
            snprintf(error,DESK_ERR,"Use the device connection form");
            return 0;
        }
        const char *printer_id=dj_str(printer,"printerId","");
        if(!strcmp(type,"camera.play")||!strcmp(type,"camera.stop")){
            if(!desk_printer_camera(d,printer_id,!strcmp(type,"camera.play"))){
                snprintf(error,DESK_ERR,"当前监控不可用");return 0;
            }
            return render_with_focus(d,action_id,error);
        }
        if(!strncmp(printer_id,"bc/",3)){
            if(strcmp(type,"refresh")&&strcmp(type,"lightOn")&&strcmp(type,"lightOff"))return 0;
            if(!desk_cloud_request(d,type,0,NULL,NULL,0,printer_id,error))return 0;
            return desk_render(d,error);
        }
        int status=desk_printers_action(d,printer,error);
        if(status!=200&&status!=202)return 0;
    }
    if(!strcmp(dj_str(action,"navigation",""),"home")){
        DeskCard *card=active(d);
        if(card&&!strcmp(card->id,"printers")){
            cJSON_DeleteItemFromObjectCaseSensitive(card->state,"confirm");
            cJSON_DeleteItemFromObjectCaseSensitive(card->state,"adjust");
        }
        d->focused=0;d->home.dock=d->home.panel=0;return desk_render(d,error);
    }
    cJSON *event=cJSON_CreateObject();cJSON_AddStringToObject(event,"type","action");
    cJSON_AddStringToObject(event,"id",dj_str(action,"id",""));
    if(fraction>=0)cJSON_AddNumberToObject(event,"fractionX",fraction);
    int ok=desk_card_event(d,active(d),event,error);cJSON_Delete(event);
    if(!ok)return 0;
    d->home.detail_revision++;
    return render_with_focus(d,d->focused?action_id:NULL,error);
}
static int card_action(Desk *d,const cJSON *action,int index,char *error){
    return card_action_at(d,action,index,-1,error);
}
int desk_card_swipe_tab(Desk *d,int direction,char *error){
    if(direction!=1&&direction!=-1)return 1;
    cJSON *actions=dj_get(d->frame,"actions");
    int count=cJSON_GetArraySize(actions);
    for(int i=0;i<count;i++){
        cJSON *action=cJSON_GetArrayItem(actions,i);
        if(!cJSON_IsTrue(dj_get(action,"tabSelected")))continue;
        for(int j=i+direction;j>=0&&j<count;j+=direction){
            cJSON *target=cJSON_GetArrayItem(actions,j);
            if(cJSON_IsBool(dj_get(target,"tabSelected")))return card_action(d,target,j,error);
        }
        break;
    }
    return 1;
}
cJSON *desk_card_target(Desk *d,double x,double y,int *index,double *hit_y){
    if(!d->frame||!isfinite(x)||!isfinite(y)||x<0||x>1||y<0||y>1)return 0;
    x*=dj_num(d->frame,"width",d->width);y*=dj_num(d->frame,"height",d->height);
    cJSON *actions=dj_get(d->frame,"actions");int i=0;
    for(cJSON *a=actions?actions->child:NULL;a;a=a->next,i++){
        double ax=dj_num(a,"x",0),ay=dj_num(a,"y",0);
        if(scroll_item(&d->scroll,i)&&dj_get(d->frame,"scroll")){
            if(y<d->scroll.top||y>=d->scroll.top+d->scroll.height){if(!hit_y)d->scroll.clipped++;continue;}
            ay+=d->scroll.base-d->scroll.visible;
        }
        if(x>=ax&&y>=ay&&x<ax+dj_num(a,"width",0)&&y<ay+dj_num(a,"height",0)){
            if(index)*index=i;
            if(hit_y)*hit_y=ay;
            return a;
        }
    }
    return 0;
}
int desk_card_touch(Desk *d,double x,double y,char *error){
    int i=0;cJSON *a=desk_card_target(d,x,y,&i,NULL);
    if(!a)return 0;
    double dx=x*dj_num(d->frame,"width",d->width)-dj_num(a,"x",0);
    return card_action_at(d,a,i,dx/dj_num(a,"width",1),error)?1:-1;
}
/* Cards can opt into the generic focus marker. Rotating only moves that marker;
 * no Lua VM, annual-data aggregation, or changed accounting state is involved. */
static int place_action_focus(cJSON *scene,const cJSON *target){
    cJSON *nodes=dj_get(scene,"nodes");int found=0;
    for(cJSON *n=nodes?nodes->child:NULL;n;n=n->next)if(!strcmp(dj_str(n,"motion",""),"action-focus")){
        double w=dj_num(target,"width",1),h=dj_num(target,"height",1);
        double inset=fmin(dj_num(n,"focusInset",0),fmax(0,(fmin(w,h)-1)/2));
        dj_set(n,"x",cJSON_CreateNumber(dj_num(target,"x",0)+inset));
        dj_set(n,"y",cJSON_CreateNumber(dj_num(target,"y",0)+inset));
        dj_set(n,"width",cJSON_CreateNumber(w-2*inset));dj_set(n,"height",cJSON_CreateNumber(h-2*inset));found=1;
    }
    return found;
}
static int update_action_focus(Desk *d,const cJSON *target,char *error){
    if(!place_action_focus(d->frame,target))return -1;
    return d->renderer?desk_renderer_scene(d,d->frame,error):1;
}
static int dispatch_event(Desk *d,const cJSON *event,int user_input,char *error){
    const char *type=dj_str(event,"type","");DeskCard *card=active(d);cJSON *ids,*next;int count,index=0,i,delta;
    if(strcmp(type,"rotate")&&strcmp(type,"click")&&strcmp(type,"back")&&strcmp(type,"tick")){snprintf(error,DESK_ERR,"Invalid input event");return 0;}
    if(!strcmp(type,"rotate")&&(!dj_num(event,"delta",0)||fabs(dj_num(event,"delta",0))>100||floor(dj_num(event,"delta",0))!=dj_num(event,"delta",0))){snprintf(error,DESK_ERR,"Rotate delta must be a nonzero integer in -100..100");return 0;}
    if(strcmp(dj_str(d->settings,"mode","cards"),"cards")){snprintf(error,DESK_ERR,"unsupported: card input requires cards mode");return 0;}
    if(user_input&&strcmp(type,"tick")){d->touch_navigation=0;desk_display_poll(d);if(desk_display_input_at(d,desk_millis(),time(NULL)))return desk_render(d,error);}
    else if(d->display.state!=DESK_DISPLAY_ACTIVE)return 1;
    if(user_input&&d->home.enabled&&!d->focused&&strcmp(type,"tick")){
        delta=(int)dj_num(event,"delta",0);
        return desk_home_key(d,type,dj_bool(d->settings,"encoderReversed",0)?-delta:delta,error);
    }
    if(user_input&&d->home.enabled&&d->focused&&d->home.pressed&&strcmp(type,"tick")&&
       !desk_home_touch(d,"cancel",0,0,error))return 0;
    if(!strcmp(type,"back")){
        if(d->settings_ui)return desk_ui_action(d,"back",error);
        if(d->screen_terminal)return desk_screen_terminal_action(d,"back",error);
        cJSON *back_actions=dj_get(d->frame,"actions"),*fallback=NULL;int index=0,fallback_index=0;
        for(cJSON *a=back_actions?back_actions->child:NULL;a;a=a->next,index++){
            const char *id=dj_str(a,"id","");
            if(!strcmp(id,"back")||(!index&&(!strcmp(id,"fleet")||!strcmp(id,"rooms")||!strcmp(id,"dismiss"))))return card_action(d,a,index,error);
            if(!fallback&&!strcmp(dj_str(a,"navigation",""),"home")){fallback=a;fallback_index=index;}
        }
        if(fallback)return card_action(d,fallback,fallback_index,error);
        d->focused=0;d->home.option=0;return desk_render(d,error);
    }
    cJSON *actions=dj_get(d->frame,"actions");int targets=cJSON_GetArraySize(actions);
    if(d->focused&&targets&&(!strcmp(type,"rotate")||!strcmp(type,"click"))){
        if(!strcmp(type,"click"))return card_action(d,cJSON_GetArrayItem(actions,((d->home.option%targets)+targets)%targets),d->home.option,error);
        delta=(int)dj_num(event,"delta",0);if(dj_bool(d->settings,"encoderReversed",0))delta=-delta;
        int handled=scroll_wheel(d,delta,error);if(handled>=0)return handled;
        d->home.option=((d->home.option+delta)%targets+targets)%targets;
        d->home.detail_revision++;
        int fast=update_action_focus(d,cJSON_GetArrayItem(actions,d->home.option),error);
        return fast>=0?fast:desk_render(d,error);
    }
    if(!strcmp(type,"click")&&!d->focused){desk_card_open(d,active(d));d->focused=1;}
    else if(!strcmp(type,"rotate")&&!d->focused){
        delta=(int)dj_num(event,"delta",0);if(!delta||abs(delta)>100){snprintf(error,DESK_ERR,"Rotate delta must be a nonzero integer in -100..100");return 0;}if(dj_bool(d->settings,"encoderReversed",0))delta=-delta;ids=desk_card_order(d);count=cJSON_GetArraySize(ids);for(i=0;i<count;i++)if(card&&!strcmp(cJSON_GetArrayItem(ids,i)->valuestring,card->id))index=i;
        /* Automatic paging always advances, independent of the most recent
         * wheel direction and the physical encoder reversal setting. */
        if(!user_input&&d->home.enabled)d->home.direction=delta=1;
        if(count){index=!user_input&&d->home.enabled&&!strcmp(dj_str(d->settings,"layout","single"),"grid")?desk_grid_step(d,ids,index,1):((index+delta)%count+count)%count;if(user_input){next=dj_clone(d->settings);dj_set(next,"activeCardId",cJSON_CreateString(cJSON_GetArrayItem(ids,index)->valuestring));i=desk_save_settings(d,next,error);cJSON_Delete(next);}else{dj_set(d->settings,"activeCardId",cJSON_CreateString(cJSON_GetArrayItem(ids,index)->valuestring));i=desk_render(d,error);}cJSON_Delete(ids);return i;}cJSON_Delete(ids);
    }else{cJSON *adjusted=dj_clone(event);int ok;if(!strcmp(type,"rotate")&&dj_bool(d->settings,"encoderReversed",0))dj_set(adjusted,"delta",cJSON_CreateNumber(-dj_num(event,"delta",0)));ok=desk_card_event(d,card,adjusted,error);cJSON_Delete(adjusted);if(!ok){if(card)snprintf(card->error,sizeof(card->error),"%s",error);return 0;}}
    if(user_input&&d->focused&&strcmp(type,"tick"))d->home.detail_revision++;
    return desk_render(d,error);
}
/* Only events from the hardware input drivers may arm maintenance. */
int desk_local_event(Desk *d,const cJSON *event,char *error){
    d->physical_input=1;
    int ok=desk_event(d,event,error);
    d->physical_input=0;
    return ok;
}
int desk_event(Desk *d,const cJSON *event,char *error){
    if(d->display.standby){
        if(d->physical_input&&!strcmp(dj_str(event,"type",""),"click"))return desk_display_action(d,"wake",error);
        return 1;
    }
    /* Touch return accepts only the physical reader's frames, never /v1/input. */
    if(d->cast_sequence&&*d->cast_touch.key&&!strcmp(dj_str(event,"type",""),"touch")&&
       !(d->cast_menu.rows&&d->physical_input))return 1;
    if(!strcmp(dj_str(event,"type",""),"touch")){const char *phase=dj_str(event,"phase","");
        if(!strcmp(phase,"up")||!strcmp(phase,"cancel"))d->orientation_contact=0;
        else if(!strcmp(phase,"down")&&dj_num(event,"x",-1)>=0&&dj_num(event,"x",2)<=1&&dj_num(event,"y",-1)>=0&&dj_num(event,"y",2)<=1)d->orientation_contact=1;
    }
    if(d->cast_sequence){
        if(desk_cast_menu_input(d,event,d->cast_avc?CAST_PHONE_ROWS:2,0)==CAST_EXIT)desk_cast_end(d);
        return 1;
    }
    if(desk_management_pairing_input(d,event))return 1;
    int notice=desk_clock_notice_event(d,event,error);if(notice)return notice>0;
    if(d->tv)return desk_tv_event(d,event,error);
    if(d->pocket)return desk_pocket_event(d,event,error);
    if(d->home.enabled&&!strcmp(dj_str(event,"type",""),"touch")){
        const cJSON *x=dj_get(event,"x"),*y=dj_get(event,"y");
        if(!cJSON_IsNumber(x)||!cJSON_IsNumber(y)){snprintf(error,DESK_ERR,"Touch requires normalized x and y");return 0;}
        return desk_home_touch(d,dj_str(event,"phase",""),x->valuedouble,y->valuedouble,error);
    }
    return dispatch_event(d,event,1,error);
}
void desk_tick(Desk *d){
#ifdef DSC_PHONE_VIDEO
    if(!d->tv&&!d->cast_avc&&d->tv_backend&&desk_millis()>=d->cast_retry_at){
        d->cast_retry_at=desk_millis()+400;
        if(desk_renderer_tv_park(d,0)){
            char ignored[DESK_ERR];desk_renderer_tv(d,0);desk_renderer_phone(d,DESK_PHONE_RESTORE);
            desk_render(d,ignored);
        }
    }
#endif
    desk_music_poll(d);
    desk_pocket_transfer_poll(desk_millis());
    uint64_t now=desk_millis();size_t i;int render=0;char error[DESK_ERR];cJSON *event,*usage;
    if(d->agent_tasks&&now-d->agent_tasks_at>=600000){
        cJSON_Delete(d->agent_tasks);d->agent_tasks=NULL;
        desk_card_invalidate_auto(d,"ai-tasks");
    }
    if(d->display.standby){
        if(d->direct.monitor)direct_close(&d->direct);
        if(d->pocket)desk_pocket_suspend(d);
        if(d->touch)desk_touch_close(d);
        if(d->settings_ui)desk_ui_close(d);
        if(d->printer_editor)desk_printer_editor_close(d);
        if(d->screen_terminal)desk_screen_terminal_close(d);
        desk_input_poll(d);
        if(!d->display.standby)return;
        if(d->tv)desk_tv_close(d);
        desk_clock_tick(d->clock,now,(int64_t)time(NULL),dj_str(d->settings,"timeZone","UTC"));
        if(desk_clock_has_ring(d->clock)){
            desk_clock_notice_poll(d);desk_display_action(d,"wake",error);
        }
        return;
    }
    render=desk_display_poll(d);
    DirectPhase before=d->direct.phase;
    if(direct_poll(&d->direct,now)){
        render=1;
        /* A failed direct session must not silently expose an open DLNA
         * receiver on the station network or leave a defunct Wi-Fi listener. */
        if(before==DIRECT_READY&&d->direct.phase!=DIRECT_READY){
            if(d->tv)desk_tv_close(d);
            if(*d->cast_session)desk_cast_end(d);
            if(!strcmp(dj_str(d->settings,"mode","cards"),"wireless")){
                cJSON *next=dj_clone(d->settings);dj_set(next,"mode",cJSON_CreateString("cards"));
                desk_save_settings(d,next,error);cJSON_Delete(next);
            }
        }
    }
    if(d->printer_editor&&d->display.state!=DESK_DISPLAY_ACTIVE){
        desk_printer_editor_close(d);
        render=1;
    }
    unsigned clock_changed=desk_clock_tick(d->clock,now,(int64_t)time(NULL),dj_str(d->settings,"timeZone","UTC"));
    if(clock_changed&DESK_CLOCK_CHANGED){desk_card_invalidate(d,"clock");render=1;}
    if(desk_clock_notice_poll(d))d->clock_notice_dirty=1;
    if(d->clock_notice_dirty)render=1;
    if((clock_changed&DESK_CLOCK_RING_STARTED)&&!strcmp(dj_str(d->settings,"mode","cards"),"cards"))desk_display_input_at(d,now,time(NULL));
    desk_touch_poll(d);if(d->display.standby)return;
    if(desk_orientation_poll(d,now))render=1;desk_legacy_watch_poll(d);desk_input_poll(d);
    if(d->display.standby)return;
    if(*d->cast_session&&(now>=d->cast_deadline||d->clock_notice_visible||desk_management_pairing_active()||
       (d->cast_sequence&&d->display.state!=DESK_DISPLAY_ACTIVE)))desk_cast_end(d);
    if(d->cast_sequence){
        desk_cast_menu_refresh(d,d->cast_avc?CAST_PHONE_ROWS:2,0,now);
        /* An idle sender can keep the stream alive without new picture data.
         * Re-present on a change, without counting a received or decoded frame. */
        int angle=desk_cast_rotation(d);
        if(d->cast_angle!=angle&&now>=d->cast_retry_at){
            d->cast_retry_at=now+300;
#ifdef DSC_PHONE_VIDEO
            if(d->cast_avc&&video_visible()){
                video_orientation(angle);
                if(video_show()==0){
                    d->cast_angle=angle;
                    video_wfd_projection(&d->cast_touch.viewport.shown);
                }
            }else
#endif
            if(d->cast_jpeg_bytes&&desk_cast_picture(d,d->cast_jpeg,d->cast_jpeg_bytes))d->cast_angle=angle;
        }
        /* Desktop data providers resume on the next desktop tick. */
        return;
    }
    if(d->pocket){
        desk_renderer_poll(d);
        if(d->display.state!=DESK_DISPLAY_ACTIVE||d->clock_notice_visible||desk_management_pairing_active()){
            if(desk_pocket_playing(d))render=1;
            desk_pocket_suspend(d);
        }else {
            desk_pocket_poll_pad(d,now);
            if(d->pocket&&desk_pocket_update(d,now))render=1;
        }
        if(render&&desk_render(d,error))d->clock_notice_dirty=0;
        d->last_tick=now;return;
    }
    if(d->tv){
        if(d->display.state!=DESK_DISPLAY_ACTIVE||d->clock_notice_visible||desk_management_pairing_active()){
            desk_tv_close(d);
            if(d->tv)return;
            render=1;
        }else{
            int changed=desk_tv_poll(d,now);
            if(!desk_tv_visual(d))desk_renderer_poll(d);
            /* TV owns the audio/display budget. Resume card sampling on exit. */
            if((render||changed)&&desk_render(d,error))d->clock_notice_dirty=0;
            d->last_tick=now;return;
        }
    }
    desk_renderer_poll(d);
    if(!d->renderer)desk_scroll_tick(d,now);
    desk_providers_tick(d);
    /* A 200 ms transition can defer card Lua ticks; input, backlight and
     * microphone capture still run on every pass of the event loop. */
    /* Defer background card work until the contact has an owner. A slow
     * start must get the same response as a flick. Keep the 500ms hold. */
    uint64_t touch_now=desk_millis();
    int pending_touch=d->home.enabled&&d->home.pressed&&!d->home.gesture&&!d->focused&&
        !d->home.panel&&!d->settings_ui&&!d->screen_terminal&&
        touch_now>=d->home.down_ms&&touch_now-d->home.down_ms<500;
    if((!render&&desk_renderer_animating(d))||(pending_touch&&!d->clock_notice_dirty&&
       d->display.state==DESK_DISPLAY_ACTIVE)){d->last_tick=now;return;}
    if(d->selection_due&&now>=d->selection_due&&!d->home.pressed&&!desk_renderer_animating(d)&&!d->clock_notice_visible)
        checkpoint_selection(d,now);
    /* Always deliver printer notices and weather events. Only their optional
     * scene rebuild may wait behind a moving chart, never an urgent redraw. */
    int urgent=render;
    if(!desk_renderer_animating(d)&&desk_printers_tick(d)){
        desk_card_invalidate(d,"printers");
        DeskCard *visible=active(d);
        if(visible&&!strcmp(visible->id,"printers")&&(!d->printer_editor||desk_printer_editor_cloud(d)))render=1;
        else if(!d->focused&&!strcmp(dj_str(d->settings,"layout","single"),"grid"))render=1;
    }
    if(!desk_renderer_animating(d)&&desk_weather_tick(d)){desk_card_invalidate(d,"weather");render=1;}
    if(!desk_renderer_animating(d)&&desk_links_tick(d))render=1;
    desk_companion_tick(d);
    /* A captured slider paints only its track and value. Fold background card
     * refreshes into the next frame after release. Keep sensor caps, display
     * changes and alarms live, and bound deferral for a lost remote UP. */
    int sliding=desk_home_dragging_slider(d)&&touch_now>=d->home.down_ms&&
        touch_now-d->home.down_ms<5000&&d->display.state==DESK_DISPLAY_ACTIVE;
    if(d->settings_ui){
        int changed=desk_ui_refresh(d,now);
        if((changed||(render&&(!sliding||urgent)))&&desk_render(d,error))d->clock_notice_dirty=0;
        d->last_tick=now;return;
    }
    if(d->screen_terminal){
        int changed=desk_screen_terminal_tick(d,now);
        if(d->display.state!=DESK_DISPLAY_ACTIVE){desk_screen_terminal_close(d);render=1;}
        if((render||changed)&&desk_render(d,error))d->clock_notice_dirty=0;
        d->last_tick=now;return;
    }
    usage=dj_get(d->data,"usage");if(d->data_received&&time(NULL)-d->data_received>120&&!strcmp(dj_str(usage,"freshness",""),"current")){dj_set(usage,"freshness",cJSON_CreateString("cached"));render=1;}
    if(!strcmp(dj_str(d->settings,"mode","cards"),"cards")){
        if(d->display.state!=DESK_DISPLAY_ACTIVE){if(render)desk_render(d,error);d->last_tick=now;return;}
        if(dj_bool(d->settings,"carouselEnabled",0)&&!d->focused&&!d->home.panel&&!d->home.dock&&!d->home.pressed&&now>=d->next_carousel){event=dj_parse("{\"type\":\"rotate\",\"delta\":1}");dispatch_event(d,event,0,error);cJSON_Delete(event);d->next_carousel=now+(uint64_t)dj_num(d->settings,"carouselSeconds",20)*1000;}
        if(sliding&&!urgent&&!d->clock_notice_visible){
            if(desk_home_sample(d,now))render=1;
            if(desk_home_dragging_slider(d)){
                if(render)d->card_redraw_pending=1;
                d->last_tick=now;return;
            }
        }
        /* Merge overlapping card timers after the current curve settles.
         * No deadline is consumed here: the next pass processes every due
         * card together. Input, sensors, alarms and auto-page run above. */
        if(!urgent&&!d->home.pressed&&!d->clock_notice_visible&&desk_renderer_plot_busy(d,desk_millis())){
            if(render)d->card_redraw_pending=1;
            d->last_tick=now;return;
        }
        if(d->home.enabled&&!d->focused&&!d->home.pressed&&!d->clock_notice_visible&&
           d->home.notice_revision!=d->notice_revision)render=1;
        monitor_pc_phase(d,now);
        if(d->card_redraw_pending&&!desk_renderer_animating(d)){render=1;d->card_redraw_pending=0;}
        for(i=0;i<d->card_count;i++){
            DeskCard *card=d->cards+i;
            int native_clock=card->builtin&&!strcmp(card->id,"clock")&&desk_permission(card,"clock.control");
            int live_watch=native_clock&&card==active(d)&&d->focused&&!dj_get(card->state,"editor")&&
                !strcmp(dj_str(card->state,"section",""),"stopwatch")&&desk_clock_stopwatch_running(d->clock)&&!d->clock_notice_visible;
            uint64_t interval=live_watch?17:card_period(card);
            if(card->builtin&&!strcmp(card->id,"music"))interval=desk_music_interval(d,card);
            uint64_t minimum=(uint64_t)(1000/dj_num(d->settings,"fpsLimit",30));if(interval<minimum)interval=minimum;
            if(live_watch&&card->next_refresh>now+interval)card->next_refresh=now;
            if(card->enabled&&now>=card->next_refresh){
                card->next_refresh=now+interval;
                if(live_watch&&!render&&desk_renderer_stopwatch(d,desk_clock_elapsed(d->clock)))continue;
                /* This built-in has no tick mutation: the service owns elapsed
                 * time. Hidden cards never compile a Lua VM at stopwatch rate. */
                if(!native_clock&&!desk_links_card(card->id)&&strcmp(card->id,"ai-tasks")&&strcmp(card->id,"pc-monitor")&&strcmp(card->id,"weather")&&strcmp(card->id,"pocket")&&strcmp(card->id,"music")){event=dj_parse("{\"type\":\"tick\"}");if(!desk_card_event(d,card,event,error))snprintf(card->error,sizeof(card->error),"%s",error);cJSON_Delete(event);}
                /* Timers still run in the background. Their grid tiles aren't
                 * visible while a detail page owns the display. */
                if(card==active(d)||(!d->focused&&!strcmp(dj_str(d->settings,"layout","single"),"grid")))render=1;
            }
        }
        if(d->home.enabled&&!d->focused&&desk_home_sample(d,now))render=1;
        if(render&&!(d->home.pressed&&d->home.gesture==4)&&!desk_renderer_animating(d))if(desk_render(d,error))d->clock_notice_dirty=0;
    }
    d->last_tick=now;
}
cJSON *desk_state(Desk *d){cJSON *v=cJSON_CreateObject(),*cards=cJSON_CreateArray();size_t i;for(i=0;i<d->card_count;i++)cJSON_AddItemToArray(cards,desk_card_json(d->cards+i));if(d->home.enabled){cJSON_AddStringToObject(v,"view",d->tv?"tv":d->screen_terminal?"terminal":d->settings_ui?"settings":d->focused?"card":"home");cJSON_AddNumberToObject(v,"homePanel",d->home.panel);cJSON_AddBoolToObject(v,"touchConnected",desk_touch_connected(d));cJSON_AddBoolToObject(v,"encoderBuffered",d->encoder_reader!=NULL);}
    cJSON_AddItemToObject(v,"settings",dj_clone(d->settings));cJSON_AddItemToObject(v,"data",dj_clone(d->data));cJSON_AddItemToObject(v,"cards",cards);cJSON_AddStringToObject(v,"activeCardId",dj_str(d->settings,"activeCardId",""));return v;}
cJSON *desk_health(Desk *d){cJSON *v=dj_parse("{\"ok\":true,\"deviceId\":\"t113-desk\",\"capabilities\":[\"cards.lua54\",\"cards.dual-surface\",\"cards.actions\",\"scene.v1\",\"frame.debug\",\"local.clock\",\"persistent.state\",\"http.v1\",\"display.idle-clock\",\"display.idle-policy\",\"brightness.idle-dim\"]}");cJSON *caps=dj_get(v,"capabilities");if(desk_tv_supported())cJSON_AddItemToArray(caps,cJSON_CreateString("cast.dlna"));dj_set(v,"deviceId",cJSON_CreateString(desk_management_id()));cJSON_AddStringToObject(v,"model","t113-s3");cJSON_AddItemToArray(caps,cJSON_CreateString("pairing.code6"));cJSON_AddItemToArray(caps,cJSON_CreateString("discovery.udp1"));cJSON_AddItemToArray(caps,cJSON_CreateString("terminal.tmux"));cJSON_AddStringToObject(v,"runtimeVersion",DESK_VERSION);cJSON_AddNumberToObject(v,"width",d->width);cJSON_AddNumberToObject(v,"height",d->height);if(d->home.enabled){cJSON_AddItemToArray(caps,cJSON_CreateString("home.touch"));}if(*d->legacy){cJSON_AddItemToArray(caps,cJSON_CreateString("mode.wired"));cJSON_AddItemToArray(caps,cJSON_CreateString("mode.wireless"));}if(d->headless)cJSON_AddItemToArray(caps,cJSON_CreateString("simulator.headless"));
    if(d->home.enabled){cJSON_AddItemToArray(caps,cJSON_CreateString("terminal.screen"));cJSON_AddItemToArray(caps,cJSON_CreateString("display.orientation"));cJSON_AddItemToArray(caps,cJSON_CreateString("display.appearance"));}
    cJSON_AddItemToArray(caps,cJSON_CreateString("clock.service.v1"));
    cJSON_AddItemToArray(caps,cJSON_CreateString("clock.zones.v1"));
    cJSON_AddItemToArray(caps,cJSON_CreateString("system.history.v1"));
    if(d->home.enabled)cJSON_AddItemToArray(caps,cJSON_CreateString("home.grid.v1"));
    if(d->home.enabled)cJSON_AddItemToArray(caps,cJSON_CreateString("cast.jpeg.v1"));
    if(d->home.enabled)cJSON_AddItemToArray(caps,cJSON_CreateString("cast.touch.v1"));
    if(d->home.enabled&&!d->headless)cJSON_AddItemToArray(caps,cJSON_CreateString("cast.usb.guest.v1"));
#ifdef DSC_PHONE_VIDEO
    if(d->home.enabled&&!d->headless){
        cJSON_AddItemToArray(caps,cJSON_CreateString("cast.h264.v1"));
        if(video_hevc_available())cJSON_AddItemToArray(caps,cJSON_CreateString("cast.h265.v1"));
    }
#endif
    if(d->links)cJSON_AddItemToArray(caps,cJSON_CreateString("links.v1"));
    if(d->weather)cJSON_AddItemToArray(caps,cJSON_CreateString("weather.v1"));
    if(desk_find(d,"music"))cJSON_AddItemToArray(caps,cJSON_CreateString("music.v1"));
    if(desk_find(d,"ai-tasks"))cJSON_AddItemToArray(caps,cJSON_CreateString("agent.tasks.v1"));
    if(desk_find(d,"pc-monitor")){
        cJSON_AddItemToArray(caps,cJSON_CreateString("computer.metrics.v1"));
        cJSON_AddItemToArray(caps,cJSON_CreateString("computer.metrics.v2"));
        cJSON_AddItemToArray(caps,cJSON_CreateString("computer.sensors.v1"));
    }
    if(d->printers){
        cJSON *printers=desk_printers_snapshot(d);
        if(dj_bool(printers,"available",0)){
            cJSON_AddItemToArray(caps,cJSON_CreateString("printers.local.v1"));
            cJSON_AddItemToArray(caps,cJSON_CreateString("printers.shared.v1"));
        }
        cJSON_Delete(printers);
    }
#ifdef DESK_WITH_CURL
    if(desk_https_available()){
        cJSON_AddItemToArray(caps,cJSON_CreateString("stocks.alphavantage"));
        cJSON_AddItemToArray(caps,cJSON_CreateString("stocks.direct"));
    }
#endif
#ifdef DESK_WITH_ALSA
    cJSON_AddItemToArray(caps,cJSON_CreateString("audio.alsa"));
#endif
    cJSON_AddItemToArray(caps,cJSON_CreateString("audio.capture-config"));cJSON_AddItemToArray(caps,cJSON_CreateString("companion.overlay"));cJSON_AddItemToArray(caps,cJSON_CreateString("companion.agent.cortico-native"));cJSON_AddItemToArray(caps,cJSON_CreateString("companion.memory"));{cJSON *pet=desk_companion_status(d);if(dj_bool(dj_get(pet,"status"),"available",0))cJSON_AddItemToArray(caps,cJSON_CreateString("companion.chat"));cJSON_Delete(pet);}
    return v;}
void desk_close(Desk *d){size_t i;checkpoint_selection(d,desk_millis());direct_close(&d->direct);desk_links_close(d);desk_music_close(d);desk_pocket_close(d,1,NULL);if(d->tv)desk_tv_close(d);if(d->cast_avc)desk_cast_end(d);desk_weather_close(d);cJSON_Delete(d->computer);cJSON_Delete(d->agent_tasks);desk_backlight_close(d);desk_ui_close(d);desk_screen_terminal_close(d);desk_printer_editor_close(d);desk_printers_close(d);desk_notes_close(d);desk_clock_free(d->clock);d->clock=NULL;desk_companion_close(d);desk_providers_close(d);desk_renderer_close(d);desk_legacy_watch_close(d);desk_touch_close(d);desk_input_close(d);desk_display_release(d);free(d->kit_chunk.bytes);for(i=0;i<d->card_count;i++)free_card(d->cards+i);cJSON_Delete(d->settings);cJSON_Delete(d->data);cJSON_Delete(d->frame);memset(d,0,sizeof(*d));}
