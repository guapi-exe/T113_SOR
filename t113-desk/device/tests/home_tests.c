#include "desk.h"
#include "desk_clock.h"
#include "screen_terminal.h"
#include "home_layout.h"
#include "../src/touch_motion.h"
#include "../src/expand_motion.h"
#include "../src/touch_shortcut.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int failures;
#define CHECK(expr,why) do {if(!(expr)){fprintf(stderr,"FAIL %s (line %d)\n",why,__LINE__);failures++;}} while(0)
static cJSON *named(Desk *d,const char *key){
    cJSON *it,*nodes=dj_get(d->frame,"nodes");
    for(it=nodes?nodes->child:NULL;it;it=it->next)if(!strcmp(dj_str(it,"id",""),key))return it;
    return NULL;
}
static int touch(Desk *d,const char *phase,double x,double y){
    char error[DESK_ERR]={0};return desk_home_touch(d,phase,x/1024.,y/768.,error);
}
static int tap(Desk *d,double x,double y){return touch(d,"down",x,y)&&touch(d,"up",x,y);}
static int tap_home_period(Desk *d,const char *id){
    const cJSON *actions=dj_get(d->frame,"actions");
    double sx=dj_num(d->frame,"width",0)/HOME_W,sy=dj_num(d->frame,"height",0)/HOME_H;
    if(sx<=0||sy<=0)return 0;
    for(const cJSON *a=actions?actions->child:NULL;a;a=a->next){
        if(strcmp(dj_str(a,"id",""),id))continue;
        char key[64];snprintf(key,sizeof(key),"home-ai-%s-label",id);
        const cJSON *label=named(d,key);
        double w=dj_num(a,"width",0),h=dj_num(a,"height",0);
        double x=dj_num(a,"x",-1)+w/2,y=dj_num(a,"y",-1)+h/2;
        if(!label||w<44*sx||h<44*sy)return 0;
        CHECK(fabs(x-dj_num(label,"x",-1)-dj_num(label,"width",0)/2)<sx&&
              fabs(y-dj_num(label,"y",-1)-dj_num(label,"height",0)/2)<2*sy,"period hit area centers on its visible label");
        return tap(d,x/sx,y/sy);
    }
    return 0;
}
static double plot_sample(const cJSON *plot,const char *field,int index){
    const cJSON *sample=cJSON_GetArrayItem(dj_get(plot,field),index);
    return cJSON_IsNumber(sample)?sample->valuedouble:NAN;
}
static uint32_t pixel_hash(Desk *d,const char *file,char *error){
    unsigned char block[4096];uint32_t h=2166136261u;size_t n;
    if(!desk_renderer_ppm(d,file,error))return 0;
    FILE *f=fopen(file,"rb");if(!f)return 0;
    while((n=fread(block,1,sizeof(block),f))>0)for(size_t i=0;i<n;i++)h=(h^block[i])*16777619u;
    fclose(f);remove(file);return h;
}
static int key(Desk *d,const char *type,int delta){
    char error[DESK_ERR]={0};cJSON *v=cJSON_CreateObject();int ok;
    cJSON_AddStringToObject(v,"type",type);cJSON_AddNumberToObject(v,"delta",delta);
    ok=desk_event(d,v,error);cJSON_Delete(v);return ok;
}
static double node_mid_y(const cJSON *n){return dj_num(n,"y",-100)+dj_num(n,"height",0)/2;}
static void mode_menu_tests(Desk *d){
    int tv=!!desk_tv_supported(),n=4+tv;
    CHECK(tap(d,100,695)&&d->home.panel==1&&d->home.option==0,"mode sheet opens on cards");
    const cJSON *nodes=dj_get(d->frame,"nodes"),*focus=named(d,"home-mode-focus");
    int start=(int)dj_num(d->frame,"sheetStart",-1),seen=0;
    for(const cJSON *it=cJSON_GetArrayItem(nodes,start);it;it=it->next){
        const char *text=dj_str(it,"text","");
        CHECK(strcmp(text,"掌机游戏")&&strcmp(text,"控制中心")&&strcmp(text,"通知中心"),"mode sheet contains only display modes and terminal");
        const char *id=dj_str(it,"id","");
        if(*text&&strcmp(id,"home-mode-hint")&&strcmp(id,"home-panel-title")&&strcmp(id,"home-mode-lan"))seen++;
    }
    CHECK(seen==n&&named(d,"home-mode-wired")&&named(d,"home-mode-wireless")&&!!named(d,"home-mode-cast")==tv,
          "USB, Wi-Fi and optional DLNA share one compact sheet");
    const cJSON *radio=named(d,"home-mode-wireless"),*lan=named(d,"home-mode-lan");
    CHECK(radio&&lan&&*dj_str(lan,"text","")&&fabs(node_mid_y(radio)-node_mid_y(lan))<3&&
          dj_num(radio,"x",0)+dj_num(radio,"width",0)<=dj_num(lan,"x",0),
          "desktop reachability sits beside Wi-Fi without overlapping the mode selector");
    double first=node_mid_y(named(d,"home-mode-cards")),last=node_mid_y(named(d,"home-mode-terminal"));
    CHECK(first>0&&last>first&&!strcmp(dj_str(focus,"motion",""),"selection")&&fabs(first-node_mid_y(focus))<1,
          "animated mode highlight is centered on the first label");
    CHECK(key(d,"rotate",-1)&&d->home.option==n-1&&fabs(last-node_mid_y(named(d,"home-mode-focus")))<1,
          "wheel wraps directly from cards to terminal");
#ifdef _WIN32
    CHECK(!key(d,"click",0)&&d->home.panel==1&&!d->pocket&&!d->settings_ui&&strstr(d->home.notice,"Linux PTY"),
          "terminal unavailable on Windows keeps the menu open and never launches games");
#endif
    CHECK(key(d,"rotate",1)&&d->home.option==0&&tap(d,181,first)&&!d->home.panel&&!d->home.dock&&!d->focused&&
          !strcmp(dj_str(d->settings,"mode",""),"cards"),"tapping the first visible row returns to the card desktop");
    CHECK(tap(d,612,45)&&d->settings_ui&&!strcmp(dj_str(named(d,"settings-title"),"text",""),"通知中心")&&key(d,"back",0)&&!d->settings_ui,
          "notifications stay accessible from the home header");
    CHECK(tap(d,725,45)&&d->settings_ui&&!strcmp(dj_str(named(d,"settings-title"),"text",""),"控制中心")&&key(d,"back",0)&&!d->settings_ui,
          "control center stays accessible from the home header");
}
static const cJSON *scene_node(const cJSON *scene,const char *id){
    const cJSON *nodes=dj_get(scene,"nodes");
    for(const cJSON *n=nodes?nodes->child:NULL;n;n=n->next)if(!strcmp(dj_str(n,"id",""),id))return n;
    return NULL;
}
static void usage_window_tests(Desk *d){
    DeskCard *c=desk_find(d,"ai-usage");if(!c)return;
    cJSON *save=d->data;d->data=desk_default_data();
    cJSON *usage=dj_parse("{\"collectedAt\":\"2025-01-02T12:00:00Z\",\"timeZone\":\"UTC\",\"period\":\"365d\",\"freshness\":\"current\",\"history\":{\"from\":\"2024-01-04\",\"to\":\"2025-01-02\",\"daily\":[]}}");
    cJSON *days=dj_get(dj_get(usage,"history"),"daily");
    /* Out-of-order records and two counts for the same day are intentional. */
    const char *dates[]={"2024-02-29","2025-01-01","2025-01-01","2025-01-02","2023-12-31","2024-12-26","2024-12-31","2025-01-03"};
    for(int i=0;i<80;i++){
        cJSON *row=cJSON_CreateObject();cJSON_AddStringToObject(row,"date",i<8?dates[i]:"2024-03-01");
        cJSON_AddNumberToObject(row,"totalTokens",100+i);cJSON_AddItemToArray(days,row);
    }
    dj_set(d->data,"usage",usage);cJSON *original=dj_clone(usage);
    cJSON *ctx=desk_context(d,c);char error[DESK_ERR]={0};
    dj_set(ctx,"now",cJSON_CreateString("2025-01-02T13:00:00Z"));
    int periods[]={1,7,30,90,365};
    for(int mode=0;mode<3;mode++)for(int i=0;i<5;i++){
        dj_set(ctx,"surface",cJSON_CreateString(mode?"detail":"preview"));
        dj_set(ctx,"focused",cJSON_CreateBool(mode!=0));
        dj_set(dj_get(ctx,"state"),"section",cJSON_CreateString(mode==2?"trends":"overview"));
        dj_set(dj_get(ctx,"state"),"periodDays",cJSON_CreateNumber(periods[i]));
        cJSON *whole=desk_lua_call(c->source,"render",ctx,NULL,error);
        cJSON *slice=desk_run_card(d,c,"render",ctx,NULL,error,NULL);
        CHECK(whole&&slice&&cJSON_Compare(whole,slice,1),"selective history matches the full input");
        cJSON_Delete(whole);cJSON_Delete(slice);
    }
    cJSON_Delete(ctx);CHECK(cJSON_Compare(usage,original,1),"render leaves the original annual snapshot unchanged");
    cJSON_Delete(original);cJSON_Delete(d->data);d->data=save;
}
static void usage_tests(Desk *d){
    DeskCard *card=desk_find(d,"ai-usage");char error[DESK_ERR]={0};cJSON *scene;
    CHECK(card!=NULL,"AI card exists");if(!card)return;
    cJSON *ctx=desk_context(d,card);
    dj_set(ctx,"width",cJSON_CreateNumber(1096));dj_set(ctx,"height",cJSON_CreateNumber(644));
    dj_set(ctx,"now",cJSON_CreateString("2026-12-05T00:30:00+09:00"));
    dj_set(ctx,"timeZone",cJSON_CreateString("Asia/Tokyo"));
    cJSON *usage=dj_parse("{\"collectedAt\":\"2026-12-04T15:10:00Z\",\"timeZone\":\"Asia/Tokyo\",\"period\":\"30d\",\"freshness\":\"current\",\"daily\":[{\"date\":\"2026-12-05\",\"totalTokens\":2480000},{\"date\":\"2026-11-06\",\"tokens\":1000000},{\"date\":\"2026-12-01\",\"totalTokens\":720000},{\"date\":\"2026-12-01\",\"totalTokens\":280000},{\"date\":\"2026-11-05\",\"totalTokens\":999000000},{\"date\":\"2026-12-06\",\"totalTokens\":999000000}]}");
    dj_set(dj_get(ctx,"data"),"usage",usage);
    dj_set(dj_get(ctx,"state"),"periodDays",cJSON_CreateNumber(30));
    scene=desk_lua_call(card->source,"render",ctx,NULL,error);
    if(!scene)fprintf(stderr,"Trend render error: %s\n",error);
    CHECK(scene&&desk_scene_valid(scene,error),"valid trend scene");
    CHECK(!strcmp(dj_str(scene_node(scene,"usage-total"),"text",""),"4.48M"),"30 days exclude old/future dates and combine duplicate days");
    CHECK(!strcmp(dj_str(scene_node(scene,"usage-today"),"text",""),"2.48M"),"today follows source timezone across UTC midnight");
    CHECK(!strcmp(dj_str(scene_node(scene,"usage-average"),"text",""),"149.3k"),"daily average includes zero-use days");
    CHECK(cJSON_GetArraySize(dj_get(scene_node(scene,"usage-series"),"values"))==30,"30 daily bins");
    CHECK(!strcmp(dj_str(scene_node(scene,"usage-active-days"),"text",""),"活跃 3 天"),"default detail density counts dates rather than records");
    CHECK(!strcmp(dj_str(scene_node(scene,"usage-date-first"),"text",""),"11.06")&&
          !strcmp(dj_str(scene_node(scene,"usage-date-last"),"text",""),"12.05"),"default preview shows both ends of the 30-day window");
    cJSON_Delete(scene);
    cJSON *standard=dj_clone(ctx);
    dj_set(dj_get(standard,"settings"),"dscDensity",cJSON_CreateString("standard"));
    scene=desk_lua_call(card->source,"render",standard,NULL,error);
    CHECK(!strcmp(dj_str(scene_node(scene,"usage-active-days"),"text",""),"活跃 3 天"),"standard active days count dates rather than records");
    cJSON_Delete(scene);cJSON_Delete(standard);
    dj_set(dj_get(ctx,"state"),"periodDays",cJSON_CreateNumber(7));
    scene=desk_lua_call(card->source,"render",ctx,NULL,error);
    CHECK(!strcmp(dj_str(scene_node(scene,"usage-total"),"text",""),"3.48M")&&cJSON_GetArraySize(dj_get(scene_node(scene,"usage-series"),"values"))==7,"7-day filter");cJSON_Delete(scene);
    dj_set(dj_get(ctx,"state"),"periodDays",cJSON_CreateNumber(30));dj_set(usage,"period",cJSON_CreateString("7d"));
    scene=desk_lua_call(card->source,"render",ctx,NULL,error);
    CHECK(!strcmp(dj_str(scene_node(scene,"usage-average"),"text",""),"—")&&strstr(dj_str(scene_node(scene,"usage-coverage"),"text",""),"7 天"),"partial history has an explicit coverage label");cJSON_Delete(scene);
    /* A fresh rate may arrive between two full history uploads. */
    cJSON *detail=dj_clone(ctx),*sample=dj_get(dj_get(detail,"data"),"usage");
    dj_set(detail,"surface",cJSON_CreateString("detail"));
    dj_set(detail,"focused",cJSON_CreateBool(1));
    dj_set(detail,"epochSeconds",cJSON_CreateNumber(1000));
    dj_set(sample,"freshness",cJSON_CreateString("cached"));
    dj_set(sample,"rate",dj_parse("{\"windowSeconds\":60,\"updatedAtEpoch\":995,\"tokensPerMinute\":80123,\"outputTokensPerMinute\":780,\"samples\":[[940,80000,700,1],[991,123,80,1]]}"));
    scene=desk_lua_call(card->source,"render",detail,NULL,error);
    CHECK(strstr(dj_str(scene_node(scene,"rate-value"),"text","")," 80 TPM"),"fresh output only, even with cached history; old seconds roll off");cJSON_Delete(scene);
    dj_set(detail,"epochSeconds",cJSON_CreateNumber(1055));
    scene=desk_lua_call(card->source,"render",detail,NULL,error);
    CHECK(strstr(dj_str(scene_node(scene,"rate-value"),"text",""),"— TPM"),"expired sample is not a measured zero");cJSON_Delete(scene);cJSON_Delete(detail);
    dj_set(usage,"collectedAt",cJSON_CreateNull());
    scene=desk_lua_call(card->source,"render",ctx,NULL,error);
    CHECK(!strcmp(dj_str(scene_node(scene,"usage-total"),"text",""),"—"),"unconfigured usage does not invent totals");cJSON_Delete(scene);
    dj_set(ctx,"now",cJSON_CreateString("2024-03-01T12:00:00+09:00"));dj_set(dj_get(ctx,"state"),"periodDays",cJSON_CreateNumber(7));
    scene=desk_lua_call(card->source,"render",ctx,NULL,error);
    CHECK(!strcmp(dj_str(scene_node(scene,"usage-date-first"),"text",""),"02.24")&&
          !strcmp(dj_str(scene_node(scene,"usage-date-last"),"text",""),"03.01"),"default date window includes leap day");cJSON_Delete(scene);
    dj_set(dj_get(ctx,"settings"),"dscDensity",cJSON_CreateString("standard"));
    scene=desk_lua_call(card->source,"render",ctx,NULL,error);
    CHECK(!strcmp(dj_str(scene_node(scene,"usage-date-first"),"text",""),"02.24"),"standard date window includes leap day");cJSON_Delete(scene);cJSON_Delete(ctx);
}
static void pan_seam_tests(void){
    for(int size=1536;size<=2048;size+=512){
        for(int travel=-size;travel<=size;travel+=2){
            DeskPanSlices s=desk_pan_slices(size,travel);
            CHECK((!s.span||s.span>=8)&&(!s.neighbor_span||s.neighbor_span>=8),"no narrow scanout slices");
            CHECK(!(s.source%2||s.neighbor_source%2)&&s.source>=0&&s.neighbor_source>=0&&
                  s.source+s.span<=size&&s.neighbor_source+s.neighbor_span<=size,"aligned bounded DMA sources");
            CHECK(s.span+s.neighbor_span==size&&
                  ((s.dest==0&&s.neighbor_dest==s.span)||(s.neighbor_dest==0&&s.dest==s.neighbor_span)),"exactly one layer at each pixel");
            if(s.span)CHECK(s.dest-s.source==travel,"no jump through origin");
        }
    }
    for(int sign=-1;sign<=1;sign+=2){
        DeskPanTrack track={0};int shown=0;
        for(int x=12;x<106;x+=2){
            shown=desk_pan_visual(&track,sign*x,shown,1,2048);
            CHECK(shown==sign*x,"small steady moves reach the finger");
            CHECK(desk_pan_visual(&track,sign*(x-2),shown,1,2048)==shown,"noise cannot reverse a slow swipe");
        }
        CHECK(desk_pan_visual(&track,sign*100,shown,1,2048)==sign*100,"real reversal is immediate");
        CHECK(!desk_pan_visual(&track,0,2*sign,1,2048),"exact origin after returning");
        CHECK(!desk_pan_visual(&track,-2*sign,0,1,2048),"no two-pixel bounce across origin");
    }
}
static void touch_pacing_tests(void){
    pan_seam_tests();
    /* Replay a steady 100 Hz swipe in both landscape orientations against
     * independent 60 Hz display ticks, then reverse direction and pause. */
    for(int sign=-1;sign<=1;sign+=2){
        DeskPanSample p={0};int sent=-10,shown=0,previous=0;
        double raw_error=0,pan_error=0;
        for(int f=0;f<48;f++){
            int now=(f*1000+30)/60;
            while(sent+10<=now){sent+=10;desk_pan_sample(&p,sign*sent,1000+sent);}
            int x=desk_pan_position(&p,1000+now,shown,2048);
            CHECK(sign*(x-shown)>=0&&abs(x-p.x)<=5,"bounded monotone follow");
            if(f>2){raw_error+=fabs(sign*(p.x-previous)-1000./60);pan_error+=fabs(sign*(x-shown)-1000./60);}
            previous=p.x;shown=x;
        }
        CHECK(pan_error<raw_error*.2,"steady 100 Hz input follows a uniform 60 Hz step in both directions");
        DeskPanSample slow={0};int last=0,report=0;
        for(int f=0;f<48;f++){
            int now=(f*1000+30)/60;
            while(report<=now){desk_pan_sample(&slow,sign*3*(report/10),1000+report);report+=10;}
            int pos=desk_pan_position(&slow,1000+now,last,2048);
            if(f>3)CHECK(sign*(pos-last)==5,"steady 300 px/s does not dither on half-pixel ties");
            last=pos;
        }
        double launch=desk_pan_launch(&p,1008+sent,sign*1200,220);
        CHECK(launch>.1&&launch<.2,"slide keeps measured finger speed, not a fixed high launch");
        CHECK(!desk_pan_launch(&p,1008+sent,-sign*1200,220)&&!desk_pan_launch(&p,1100+sent,sign*1200,220),
              "no stale or opposite impulse on release");
        desk_pan_sample(&p,previous-20*sign,1010+sent);
        CHECK(desk_pan_position(&p,1016+sent,shown,2048)==p.x,"reverse cancels prediction immediately");
        desk_pan_sample(&p,p.x-4*sign,1020+sent);
        CHECK(desk_pan_position(&p,1090+sent,shown,2048)==p.x,"no extrapolation after a stalled report");
        desk_pan_sample(&p,0,0);
        CHECK(desk_pan_position(&p,1091+sent,shown,2048)==0,"untimed input uses exact coordinates");
    }
}
static void expand_tests(Desk *d){
    char error[DESK_ERR]={0};
    for(int opening=0;opening<=1;opening++){
        int ms=opening?DSC_OPEN_MS:DSC_CLOSE_MS;
        double p=motion_expand_step(0,80,ms,opening,0,0);
        double back=motion_expand_step(p,16,ms,opening,1,0);
        double again=motion_expand_step(back,16,ms,opening,0,0);
        CHECK(back<p&&back>0&&again>back&&again<1&&fabs(again-p)<.02,
              "two reversals walk from the last submitted pose, without an endpoint jump");
        CHECK(motion_expand_step(again,100,ms,opening,1,0)==0,
              "interrupted flight returns in the remaining distance budget");
    }
    cJSON *saved=dj_clone(d->settings),*pose=dj_parse("{\"automatic\":false}");
    for(int grid=0;grid<=1;grid++){
        dj_set(d->settings,"layout",cJSON_CreateString(grid?"grid":"single"));
        for(int angle=270;angle>=0;angle-=90){
            dj_set(pose,"locked",cJSON_CreateNumber(angle));
            CHECK(desk_orientation_action(d,pose,error)&&desk_rotation(d)==angle,"rotate expansion fixture");
            DeskLayerRect a=home_detail_anchor(0,angle,d->width,d->height);
            if(grid)CHECK(desk_grid_anchor(d,"clock",0,angle,&a),"grid anchors the actual clock");
            for(int opening=0;opening<=1;opening++){
                int copied=0;
                for(int i=1;i<=13;i++){
                    DeskLayerRect outer,inner;
                    motion_expand_band(a,d->width,d->height,(i-1)/13.,i/13.,opening,&outer,&inner);
                    CHECK(outer.x>=0&&outer.y>=0&&outer.x+outer.width<=d->width&&outer.y+outer.height<=d->height,
                          "all exposed bands remain in physical scanout");
                    CHECK(!inner.width||(inner.x>=outer.x&&inner.y>=outer.y&&inner.x+inner.width<=outer.x+outer.width&&
                          inner.y+inner.height<=outer.y+outer.height),"software transition never overlaps a retired band");
                    copied+=outer.width*outer.height-inner.width*inner.height;
                }
                CHECK(copied==d->width*d->height,"software flight copies exactly one frame");
            }
            double x=a.x+a.width*.5,y=a.y+a.height*.5;
            CHECK(tap(d,x,y)&&d->focused&&named(d,"time"),"physical anchor opens clock in all four orientations");
            CHECK(key(d,"back",0)&&!d->focused&&named(d,"home-clock-time"),"return to the source card");
            CHECK(tap(d,x,y)&&d->focused&&key(d,"back",0)&&!d->focused,"rapid reopen and return retain target");
        }
    }
    cJSON_Delete(pose);cJSON_Delete(d->settings);d->settings=saved;
    CHECK(desk_render(d,error),"restore original home");
}
int main(int argc,char **argv){
    Desk d;char error[DESK_ERR]={0};cJSON *defaults,*bar;double x,y,w;size_t i;
    if(argc<3||!desk_init(&d,argv[1],argv[2],error))return 2;
    {
        cJSON *old=dj_parse("{\"cardOrder\":[\"pocket\",\"custom\",\"clock\",\"pocket\"],\"activeCardId\":\"pocket\",\"cardSpans\":{\"pocket\":2,\"clock\":4},\"gridLayout\":{\"landscape\":{\"pocket\":{},\"custom\":{}},\"portrait\":{\"pocket\":{}}}}");
        CHECK(desk_settings_migrate(old)&&!desk_settings_migrate(old),"retiring a launcher is idempotent");
        cJSON *grids=dj_get(old,"gridLayout");
        CHECK(!strcmp(dj_str(old,"activeCardId",""),"custom")&&cJSON_GetArraySize(dj_get(old,"cardOrder"))==2&&
              !dj_get(dj_get(old,"cardSpans"),"pocket")&&dj_num(dj_get(old,"cardSpans"),"clock",0)==4&&
              dj_get(dj_get(grids,"landscape"),"custom")&&!dj_get(dj_get(grids,"landscape"),"pocket")&&
              !dj_get(dj_get(grids,"portrait"),"pocket"),"keep custom tiles while removing old game placements");
        cJSON_Delete(old);
    }
    touch_pacing_tests();
    d.home.enabled=1;d.width=1024;d.height=768;
    defaults=desk_default_settings();
#ifdef DESK_TEST_MIXER
    /* Absent volume fields preserve the previous run's final slider value. */
    dj_set(defaults,"speakerVolume",cJSON_CreateNumber(48));
#endif
    CHECK(desk_save_settings(&d,defaults,error),"fresh settings");
    cJSON_Delete(defaults);
    CHECK(!desk_find(&d,"audio"),"retired waveform card is absent");
    usage_tests(&d);usage_window_tests(&d);
    if(argc==5)snprintf(d.font_path,sizeof(d.font_path),"%s",argv[3]);
    if(!desk_renderer_init(&d,NULL,error)){fprintf(stderr,"renderer: %s\n",error);return 2;}
    CHECK(desk_render(&d,error)&&desk_scene_valid(d.frame,error),"valid native home");
    CHECK(named(&d,"home-header-date")&&named(&d,"home-header-time"),"home header keeps time available on every card");
    mode_menu_tests(&d);
    {
        DeskChord g={0};
        DeskTouchPoint start[]={{10,.2,.2},{12,.5,.2},{5,.7,.22}};
        DeskTouchPoint moved[]={{12,.51,.42},{5,.7,.44},{10,.22,.25}};
        CHECK(!desk_chord_feed(&g,start,2,100)&&!desk_chord_feed(&g,start,3,118)&&
              !desk_chord_feed(&g,moved,3,185),"wait for all three fingers");
        moved[2].y=.37;
        CHECK(desk_chord_feed(&g,moved,3,205)&&!desk_chord_feed(&g,moved,3,216),"reordered slots fire once");
        desk_chord_feed(&g,NULL,0,220);desk_chord_feed(&g,start,3,230);
        moved[1].id=22;
        CHECK(!desk_chord_feed(&g,moved,3,250),"no replacement fingers");
        desk_chord_feed(&g,NULL,0,270);desk_chord_feed(&g,start,3,280);moved[1].id=5;
        CHECK(!desk_chord_feed(&g,moved,3,1400),"no stale chords");
        d.physical_input=1;
        CHECK(tap(&d,200,45)&&d.display.state==DESK_DISPLAY_ACTIVE&&tap(&d,202,45)&&
              d.display.state==DESK_DISPLAY_OFF,"double tap date sleeps");
        CHECK(tap(&d,200,45)&&d.display.state==DESK_DISPLAY_ACTIVE&&!d.focused,"wake consumes tap");
        CHECK(desk_home_control(&d,error)&&d.focused,"control center from touch");
        CHECK(touch(&d,"down",8,300)&&touch(&d,"move",120,302)&&touch(&d,"up",125,302)&&!d.focused,"edge swipe returns home");
        d.physical_input=0;
    }
    {
        cJSON *action=dj_parse("{\"type\":\"timer.start\",\"durationSeconds\":120,\"sound\":\"silent\"}");
        cJSON *reply=NULL;
        CHECK(desk_clock_action((DeskClock *)d.clock,action,desk_millis(),(int64_t)time(NULL),"UTC",&reply,error)==200,
              "start isolated timer for home activity icon check");
        cJSON_Delete(action);cJSON_Delete(reply);
        CHECK(desk_render(&d,error),"render active timer on home");
        const cJSON *timer_icon=named(&d,"home-glance-icon");
        CHECK(timer_icon&&!strcmp(dj_str(timer_icon,"icon",""),"timer")&&
              fabs(dj_num(timer_icon,"width",0)-dj_num(timer_icon,"height",-1))<.01,
              "active timer uses the standard square timer SVG icon");
        action=dj_parse("{\"type\":\"timer.cancel\"}");reply=NULL;
        CHECK(desk_clock_action((DeskClock *)d.clock,action,desk_millis(),(int64_t)time(NULL),"UTC",&reply,error)==200,
              "clear isolated timer after icon check");
        cJSON_Delete(action);cJSON_Delete(reply);CHECK(desk_render(&d,error),"restore normal home activity");
    }
    {
        double scale=dj_num(d.frame,"width",1024)/1024.;
        int found_face=0;
        const cJSON *nodes=dj_get(d.frame,"nodes");
        for(const cJSON *n=nodes?nodes->child:NULL;n;n=n->next){
            if(!strcmp(dj_str(n,"type",""),"rect")&&fabs(dj_num(n,"x",-1)-228*scale)<.01&&
               fabs(dj_num(n,"y",-1)-166*scale)<.01&&fabs(dj_num(n,"width",0)-568*scale)<.01&&
               fabs(dj_num(n,"height",0)-338*scale)<.01){found_face=1;break;}
        }
        const cJSON *clock_time=named(&d,"home-clock-time");
        double tx=dj_num(clock_time,"x",-1)/scale,ty=dj_num(clock_time,"y",-1)/scale;
        double tw=dj_num(clock_time,"width",0)/scale,th=dj_num(clock_time,"height",0)/scale;
        CHECK(fabs(dj_num(named(&d,"home-header-date"),"x",-1)-112*scale)<.01,"date sits close to the brand at the left of the header");
        CHECK(found_face,"home card is centered at the lower 568 x 338 position");
        CHECK(fabs(tx+tw/2-512)<1&&tw>=500&&tw<=568&&th>=80&&ty>=166&&ty+th<=504&&
              !strcmp(dj_str(clock_time,"align",""),"center"),"clock time stays large and centered within the home card");
        CHECK(fabs(dj_num(named(&d,"home-600"),"y",-1)-623*scale)<.01,"page indicators move down toward the fixed dock");
    }
    {
        const cJSON *notes=desk_notes_readonly(&d);const cJSON *items=dj_get(notes,"notes");
        int count=cJSON_GetArraySize(items);
        cJSON *action=dj_parse("{\"type\":\"note.upsert\",\"note\":{\"id\":\"home-glance-qa\",\"title\":\"主页测试便签\",\"body\":\"保持真实活动信息\",\"kind\":\"note\",\"color\":\"gray\",\"pinned\":true,\"archived\":false,\"tasks\":[]}}");
        CHECK(desk_notes_action(&d,action,error)==200,"create isolated glance note");cJSON_Delete(action);
        CHECK(desk_render(&d,error)&&desk_scene_valid(d.frame,error)&&named(&d,"home-glance-title"),"glance is a valid standard-icon scene");
        double deck_x=dj_num(named(&d,"home-clock-time"),"x",-1);
        double deck_y=dj_num(named(&d,"home-clock-time"),"y",-1);
        CHECK(tap(&d,512,695)&&named(&d,"home-glance-title"),"activity remains beneath the brightness sheet");
        CHECK(dj_num(named(&d,"home-clock-time"),"x",-2)==deck_x&&dj_num(named(&d,"home-clock-time"),"y",-2)==deck_y,"activity and sheet do not move the card");
        CHECK(tap(&d,180,100)&&!d.home.panel,"close sheet after activity check");
        action=dj_parse("{\"type\":\"note.remove\",\"noteId\":\"home-glance-qa\"}");
        CHECK(desk_notes_action(&d,action,error)==200,"remove isolated glance note");cJSON_Delete(action);
        CHECK(cJSON_GetArraySize(dj_get(desk_notes_readonly(&d),"notes"))==count,"glance rendering does not mutate stored notes");
        CHECK(desk_render(&d,error),"restore original home after glance verification");
    }
    CHECK(named(&d,"home-clock-time")&&named(&d,"home-clock-date")&&named(&d,"home-brand"),"clock preview shows time and date on the default center page");
    CHECK(!strcmp(dj_str(d.frame,"background",""),"#1A1A1D"),"matches reference canvas");
    expand_tests(&d);
    CHECK(touch(&d,"down",500,300)&&key(&d,"click",0)&&d.focused&&!d.home.pressed&&
          touch(&d,"up",500,300)&&key(&d,"back",0)&&!d.focused,"wheel takes ownership from a held preview");
    CHECK(touch(&d,"down",500,300)&&touch(&d,"move",524,324)&&touch(&d,"up",500,300)&&!d.focused,
          "a diagonal drag back to the press point must not launch detail");
    CHECK(tap(&d,890,300)&&!strcmp(dj_str(d.settings,"activeCardId",""),"ai-usage"),"tap neighbor selects AI usage");
    CHECK(named(&d,"home-ai-usage-series")!=NULL,"home uses the full trend card");
    CHECK(tap_home_period(&d,"period-7")&&!d.focused&&dj_num(desk_find(&d,"ai-usage")->state,"periodDays",0)==7,"home period selector chooses 7 days");
    CHECK(tap_home_period(&d,"period-30")&&!d.focused&&dj_num(desk_find(&d,"ai-usage")->state,"periodDays",0)==30,"home period selector chooses 30 days");
    CHECK(tap_home_period(&d,"period-1")&&!d.focused&&dj_num(desk_find(&d,"ai-usage")->state,"periodDays",0)==1,"today remains tappable after 7/30 days");
    CHECK(tap_home_period(&d,"period-30")&&!d.focused,"period control remains stable after returning to today");
    CHECK(touch(&d,"down",730,300)&&touch(&d,"move",810,300)&&touch(&d,"up",880,300)&&named(&d,"home-clock-time"),"horizontal swipe returns to clock");
    {
        cJSON *ids=desk_card_order(&d);int count=cJSON_GetArraySize(ids);
        CHECK(count>=3&&count<=9,"built-in home has selectable page indicators");
        if(count>=3&&count<=9){
            int left=(1024-count*44)/2,initial=(int)dj_num(d.frame,"pagerIndex",0);
            const char *last=cJSON_GetArrayItem(ids,count-1)->valuestring;
            CHECK(tap(&d,left+(count-1)*44+1,604)&&!strcmp(dj_str(d.settings,"activeCardId",""),last)&&!d.focused,"outer edge of the last indicator selects that page directly");
            CHECK(tap(&d,left+initial*44+22,648)&&!strcmp(dj_str(d.settings,"activeCardId",""),last),"touch below the indicator row keeps the current page");
            CHECK(tap(&d,left+initial*44+22,626)&&named(&d,"home-clock-time"),"tapping the previous indicator returns to that card");
        }
        cJSON_Delete(ids);
    }
    CHECK(tap(&d,500,300)&&d.focused&&named(&d,"time")&&!named(&d,"home-brand"),"center opens the clock detail");
    CHECK(touch(&d,"down",47,46)&&touch(&d,"move",130,48)&&touch(&d,"up",47,46)&&d.focused,"dragging away from Back and returning does not click it");
    CHECK(tap(&d,960,48)&&!named(&d,"tab-selection"),"clock settings opens without page tabs");
    int editor_focus=d.home.option;
    CHECK(touch(&d,"down",830,360)&&touch(&d,"up",450,362)&&d.home.option==editor_focus&&!named(&d,"tab-selection"),"swiping the settings editor leaves controls untouched");
    CHECK(tap(&d,47,46)&&d.focused&&named(&d,"time"),"close clock settings");
    CHECK(tap(&d,47,46)&&!d.focused&&named(&d,"home-clock-time")&&named(&d,"home-brand"),"touching the clock header back action returns home");
    {
        dj_set(d.settings,"activeCardId",cJSON_CreateString("ai-usage"));
        DeskCard *usage=desk_find(&d,"ai-usage");
        dj_set(usage->state,"section",cJSON_CreateString("overview"));
        CHECK(desk_render(&d,error)&&named(&d,"home-ai-usage-split-4"),"home preview shows all four token buckets");
        CHECK(tap(&d,500,300)&&d.focused&&named(&d,"quota-empty"),"detail has its own dashboard rather than enlarged preview");
        CHECK(cJSON_GetArraySize(dj_get(d.frame,"actions"))>=8,"detail exposes reusable touch actions");
        CHECK(tap(&d,760,34)&&dj_num(usage->state,"periodDays",0)==7,"detail touch chooses a range");
        CHECK(touch(&d,"down",760,360)&&touch(&d,"move",600,359)&&touch(&d,"up",420,360)&&!strcmp(dj_str(usage->state,"section",""),"trends"),"swipe left selects the next actual tab");
        CHECK(touch(&d,"down",270,734)&&touch(&d,"up",600,728)&&!strcmp(dj_str(usage->state,"section",""),"overview"),"swipe right on the tab strip selects the previous tab");
        int first_tab_focus=d.home.option;
        CHECK(touch(&d,"down",270,360)&&touch(&d,"up",630,360)&&d.home.option==first_tab_focus&&!strcmp(dj_str(usage->state,"section",""),"overview"),"swiping past the first tab leaves it selected");
        CHECK(tap(&d,855,736)&&!strcmp(dj_str(usage->state,"section",""),"sources"),"detail touch opens source breakdown");
        CHECK(touch(&d,"down",800,365)&&touch(&d,"up",410,365)&&!strcmp(dj_str(usage->state,"section",""),"sources")&&dj_num(usage->state,"periodDays",0)==7,"swiping past the last tab keeps the range and section");
        CHECK(!strcmp(dj_str(cJSON_GetArrayItem(dj_get(d.frame,"actions"),d.home.option),"id",""),"section-sources"),"focus follows action ID after switching to a longer action list");
        CHECK(tap(&d,310,736)&&!strcmp(dj_str(usage->state,"section",""),"overview"),"return to shorter overview action list");
        CHECK(!strcmp(dj_str(cJSON_GetArrayItem(dj_get(d.frame,"actions"),d.home.option),"id",""),"section-overview"),"focus stays on the same action rather than wrapping to home");
        int focus=d.home.option;
        cJSON *kept_frame=d.frame;
        CHECK(key(&d,"rotate",1)&&d.home.option!=focus&&d.focused,"encoder moves through generic detail actions");
        CHECK(d.frame==kept_frame,"declared focus marker bypasses full Lua card rendering");
        cJSON *focused_action=cJSON_GetArrayItem(dj_get(d.frame,"actions"),d.home.option),*marker=named(&d,"usage-encoder-focus");
        CHECK(marker&&fabs(dj_num(marker,"x",0)-dj_num(focused_action,"x",0)-dj_num(marker,"focusInset",0))<.01,"fast focus uses current target geometry");
        CHECK(tap(&d,60,34)&&!d.focused&&named(&d,"home-ai-usage-total"),"detail header action returns to home");
        cJSON *invalid=dj_clone(d.frame),*a=cJSON_GetArrayItem(dj_get(invalid,"actions"),0);
        if(a){dj_set(a,"x",cJSON_CreateNumber(-1));CHECK(!desk_scene_valid(invalid,error),"out-of-bounds action is rejected");}
        cJSON_Delete(invalid);
        dj_set(usage->state,"section",cJSON_CreateString("overview"));
        dj_set(d.settings,"activeCardId",cJSON_CreateString("clock"));CHECK(desk_render(&d,error),"restore clock after generic action tests");
    }
    {
        cJSON *original=dj_clone(d.settings);
        dj_set(d.settings,"layout",cJSON_CreateString("grid"));
        CHECK(desk_render(&d,error)&&dj_bool(d.frame,"grid",0),"test direct manipulation on grid");
        cJSON *grid=dj_clone(d.settings);
        dj_set(d.settings,"cardOrder",dj_parse("[\"clock\",\"pc-monitor\",\"system\",\"ai-usage\",\"notes\",\"printers\",\"weather\"]"));
        /* This fixture covers exactly seven tiles. Newly shipped built-ins
         * (e.g. Music) are appended by desk_card_order even if omitted. */
        int enabled[DESK_MAX_CARDS];
        for(size_t k=0;k<d.card_count;k++){
            enabled[k]=d.cards[k].enabled;d.cards[k].enabled=0;
            for(cJSON *id=dj_get(d.settings,"cardOrder")->child;id;id=id->next)
                if(!strcmp(id->valuestring,d.cards[k].id))d.cards[k].enabled=1;
        }
        dj_set(d.settings,"cardSpans",dj_parse("{\"notes\":2,\"printers\":2,\"weather\":4}"));
        dj_set(d.settings,"carouselEnabled",cJSON_CreateTrue());
        CHECK(desk_render(&d,error)&&dj_num(d.frame,"pagerCount",0)==3,"four small, two wide and one full tile form three pages");
        const cJSON *first_ring=scene_node(d.frame,"home-grid-ring-1");
        double left=dj_num(first_ring,"x",-1),top=dj_num(first_ring,"y",-1),small=dj_num(first_ring,"width",0);
        CHECK(left>=0&&top>=0&&small>0,"first card has an outline anchor");
        CHECK(key(&d,"rotate",1)&&dj_num(d.frame,"pagerIndex",-1)==0&&dj_num(d.frame,"gridFocus",0)==2,
              "same-page wheel input moves focus without switching pages");
        const cJSON *second_ring=scene_node(d.frame,"home-grid-ring-2");
        const char *page=dj_str(d.frame,"background","");
        CHECK(dj_num(second_ring,"x",0)>left+small&&dj_num(second_ring,"y",-1)==top&&
              !strcmp(dj_str(scene_node(d.frame,"home-grid-ring-1"),"color",""),page)&&strcmp(dj_str(second_ring,"color",""),page),
              "wheel moves the visible preview outline across one gutter");
        CHECK(key(&d,"rotate",3)&&dj_num(d.frame,"pagerIndex",-1)==1&&dj_num(d.frame,"gridFocus",0)==1,
              "wheel crosses to the first wide tile");
        const cJSON *wide_ring=scene_node(d.frame,"home-grid-ring-1");
        CHECK(dj_num(wide_ring,"x",-1)==left&&dj_num(wide_ring,"width",0)>2*small&&
              dj_num(scene_node(d.frame,"home-grid-ring-3"),"y",0)>top,"wide cards stack on the same focus track");
        CHECK(key(&d,"rotate",-1)&&d.home.direction==-1&&dj_num(d.frame,"pagerIndex",-1)==0&&dj_num(d.frame,"gridFocus",0)==4,
              "backward wheel input restores the last tile of the previous page");
        dj_set(d.settings,"encoderReversed",cJSON_CreateTrue());
        for(int pass=1;pass<=3;pass++){
            d.next_carousel=0;desk_tick(&d);
            CHECK(d.home.direction==1&&dj_num(d.frame,"pagerIndex",-1)==pass%3&&dj_num(d.frame,"gridFocus",0)==1,
                  "timer always slides forward by a page, including wrap after reverse wheel input");
        }
        CHECK(touch(&d,"down",706,284)&&touch(&d,"move",524,284)&&touch(&d,"up",412,284)&&
              dj_num(d.frame,"pagerIndex",-1)==1&&!dj_get(d.frame,"gridFocus")&&dj_num(d.frame,"gridCursor",0)==1,
              "touch hides the ring and retains the first wide card as the next encoder origin");
        for(size_t k=0;k<d.card_count;k++)d.cards[k].enabled=enabled[k];
        /* The settings API keeps absent optional fields for older clients. */
        if(!dj_get(grid,"cardSpans"))cJSON_DeleteItemFromObjectCaseSensitive(d.settings,"cardSpans");
        CHECK(desk_save_settings(&d,grid,error),"restore initial grid after carousel test");cJSON_Delete(grid);
        CHECK(touch(&d,"down",210,200)&&touch(&d,"move",214,202)&&!d.home.gesture,
              "contact jitter does not steal a press");
        CHECK(touch(&d,"move",218,201)&&d.home.gesture&&touch(&d,"move",200,201)&&
              touch(&d,"up",210,200)&&!d.focused&&!d.home.pressed,
              "a short reversing drag follows immediately but never opens a tile");
        CHECK(touch(&d,"down",210,200)&&touch(&d,"move",213,202),"press within tile");
        desk_home_sample(&d,d.home.down_ms+520);
        CHECK(d.home.gesture&&d.home.drop_target>=0&&touch(&d,"cancel",213,202)&&
              !d.home.pressed&&!d.focused,"stationary hold still enters the editor and cancels");
        dj_set(d.settings,"layout",dj_clone(dj_get(original,"layout")));
        CHECK(cJSON_Compare(original,d.settings,1)&&desk_render(&d,error),"short gestures preserve card order and sizes");
        cJSON_Delete(original);
    }
    CHECK(tap(&d,512,695)&&named(&d,"home-brightness-slider"),"bottom brightness opens");
    CHECK(touch(&d,"down",620,300)&&touch(&d,"move",615,304)&&d.home.panel==3,"jitter stays on the open sheet");
    CHECK(touch(&d,"move",562,300)&&!d.home.panel&&!d.home.dock&&!d.focused,
          "a horizontal deck drag dismisses the sheet before release");
    CHECK(touch(&d,"up",377,302)&&named(&d,"home-ai-usage-series")&&!d.focused,
          "the same gesture advances one card without opening detail");
    CHECK(tap(&d,646,695)&&touch(&d,"down",480,300)&&touch(&d,"up",660,302)&&named(&d,"home-clock-time")&&!d.home.panel&&!d.home.dock,
          "a coalesced flick over the deck also dismisses volume and moves back");
    CHECK(tap(&d,100,695)&&touch(&d,"down",280,420)&&touch(&d,"move",485,420)&&touch(&d,"up",485,420)&&d.home.panel==1&&named(&d,"home-clock-time"),
          "drag starting on a panel overlapping the card never navigates");
    CHECK(touch(&d,"down",530,305)&&touch(&d,"move",565,305)&&touch(&d,"up",530,305)&&!d.home.panel&&!d.focused&&named(&d,"home-clock-time"),
          "reversing the drag returns to the card without activating it");
    CHECK(tap(&d,512,695)&&named(&d,"home-brightness-slider"),"brightness reopens after a swipe");
    bar=named(&d,"home-brightness-slider");if(!bar){desk_close(&d);return 2;}
    x=dj_num(bar,"x",0);y=dj_num(bar,"y",0)+3;w=dj_num(bar,"width",0);
    CHECK(touch(&d,"down",x,y)&&touch(&d,"move",x+w,y),"drag captured");
    CHECK(d.home.brightness==100&&d.display.effective==100&&dj_num(d.settings,"brightness",0)==35,"live PWM preview without persisting moves");
    CHECK(touch(&d,"cancel",0,0)&&!d.home.brightness&&dj_num(d.settings,"brightness",0)==35&&d.display.effective==35,"cancel restores saved brightness immediately");
    CHECK(touch(&d,"down",x+w*.3,y-29)&&touch(&d,"move",x+w*.8,y+42)&&d.home.brightness==81,"brightness captures a near-track press and follows a finger outside the row");
    CHECK(touch(&d,"up",x+w*.2,y+45)&&d.display.effective==24&&dj_num(d.settings,"brightness",0)==24,"release applies a reversed drag's final position to the PWM immediately");
    CHECK(tap(&d,x+w,y)&&dj_num(d.settings,"brightness",0)==100,"right endpoint accepts a tap");
    CHECK(touch(&d,"down",x+w+5,y)&&touch(&d,"move",x+w*.58,y)&&touch(&d,"up",x+w*.58,y)&&dj_num(d.settings,"brightness",0)==60,"dragging the thumb inward from the outer half at maximum brightness commits the new value");
    desk_display_poll(&d);CHECK(d.display.effective==60,"release must not replay a fade from the previous brightness");
    if(argc==5)CHECK(desk_renderer_ppm(&d,argv[4],error),"actual slider frame export");
    double bright_title_gap=y-node_mid_y(named(&d,"home-panel-title"));
    CHECK(tap(&d,646,695)&&d.home.panel==4&&named(&d,"home-volume-slider")&&named(&d,"home-sound-microphone"),"sound panel uses a volume slider and a separate microphone control");
    CHECK(fabs(node_mid_y(named(&d,"home-volume-slider"))-y)<1&&
          node_mid_y(named(&d,"home-sound-microphone"))<y-29&&
          fabs(node_mid_y(named(&d,"home-volume-slider"))-node_mid_y(named(&d,"home-panel-title"))-bright_title_gap)<1&&
          fabs(node_mid_y(named(&d,"home-volume-value"))-node_mid_y(named(&d,"home-panel-title")))<=1&&
          dj_num(named(&d,"home-volume-slider"),"width",0)==w,"sound and brightness have one shared title, value and track geometry");
    int mic_before_click=d.audio_enabled;
    CHECK(key(&d,"click",0)&&!d.home.panel&&d.audio_enabled==mic_before_click&&key(&d,"click",0)&&d.home.panel==4,"speaker wheel click closes the sheet without changing microphone capture");
#ifdef DESK_TEST_MIXER
    CHECK(d.home.volume==48,"test build must exercise the sound slider");
#endif
    if(d.home.volume>=0){
        int original_volume=d.home.volume,actual=-1;
        cJSON *volume=named(&d,"home-volume-slider");double sx=dj_num(volume,"x",0),sy=dj_num(volume,"y",0)+3,sw=dj_num(volume,"width",0);
        int original_mic=d.audio_enabled;
#ifdef DESK_TEST_MIXER
        CHECK(touch(&d,"down",sx-7,sy-29)&&d.home.volume==0&&
              touch(&d,"move",sx+sw+55,sy+65)&&d.home.volume==100&&
              !strcmp(dj_str(named(&d,"home-volume-value"),"text",""),"100%")&&
              touch(&d,"move",sx+sw*.44,sy-50)&&d.home.volume==44&&
              desk_speaker_level(-1,&actual,error)&&actual==44&&d.audio_enabled==original_mic,
              "speaker drag captures a near press, clamps overshoot and follows a reverse move over the microphone row");
        CHECK(touch(&d,"down",sx,sy)&&touch(&d,"cancel",sx,sy)&&d.home.volume==original_volume,"a missed up never changes the next drag's cancellation baseline");
        CHECK(desk_speaker_level(-1,&actual,error)&&actual==original_volume,"cancel also restores the mixer");
        CHECK(touch(&d,"down",sx,sy),"start drag during desktop edit");
        cJSON *sync=dj_clone(d.settings);dj_set(sync,"speakerVolume",cJSON_CreateNumber(67));
        CHECK(desk_save_settings(&d,sync,error),"apply sound from desktop");cJSON_Delete(sync);
        CHECK(!d.home.pressed&&touch(&d,"up",sx+sw,sy)&&d.home.volume==67&&dj_num(d.settings,"speakerVolume",0)==67,"stale pointer up must not override new volume");
#endif
        CHECK(touch(&d,"down",sx,sy)&&d.home.volume==0&&touch(&d,"move",sx+sw,sy)&&d.home.volume==100,"touch dragging reaches both ends of the speaker volume slider");
        CHECK(touch(&d,"move",sx+sw*.6,sy-50)&&d.home.volume==60&&d.audio_enabled==original_mic,"volume stays captured when crossing the microphone row");
        CHECK(touch(&d,"up",sx+sw*.33,sy-48)&&d.home.volume==33&&dj_num(d.settings,"speakerVolume",-1)==33&&
              d.audio_enabled==original_mic,"release over the microphone commits only the final speaker value, even without another move");
        CHECK(key(&d,"rotate",-1)&&d.home.volume==28&&d.audio_enabled==original_mic,"one encoder detent lowers playback by five points independently of the microphone");
        CHECK(touch(&d,"down",sx+sw*.81,sy)&&key(&d,"rotate",1)&&touch(&d,"up",sx,sy)&&
              d.home.volume==33&&dj_num(d.settings,"speakerVolume",-1)==33&&d.audio_enabled==original_mic,
              "wheel takeover restores the starting speaker level and ignores the stale release");
#ifdef DESK_TEST_MIXER
        CHECK(tap(&d,180,100)&&desk_home_control(&d,error),"enter upper volume control");
        cJSON *track=named(&d,"center-volume-slider");
        double left=dj_num(track,"x",0),width=dj_num(track,"width",0),cy=node_mid_y(track);
        CHECK(track&&width>0&&desk_speaker_level(56,&actual,error),"simulate a temporary player DAC override");
        CHECK(touch(&d,"down",left+width*.56,cy-38)&&!strcmp(dj_str(named(&d,"center-volume-value"),"text",""),"56%")&&
              dj_num(d.settings,"speakerVolume",-1)==33&&touch(&d,"up",left+width*.56,cy+62)&&
              dj_num(d.settings,"speakerVolume",-1)==56,"touching the DAC level still updates and commits the displayed master volume");
        CHECK(touch(&d,"down",left+width+17,cy)&&touch(&d,"move",left-22,cy+65)&&d.home.volume==0&&
              touch(&d,"move",left+width*.35,cy-69)&&d.home.volume==35&&touch(&d,"cancel",0,0)&&
              desk_speaker_level(-1,&actual,error)&&actual==56&&d.home.volume==56,"upper slider clamps, reverses and cancels across tile boundaries");
        CHECK(key(&d,"back",0)&&desk_speaker_level(24,&actual,error)&&tap(&d,646,695)&&
              d.home.volume==56&&tap(&d,sx+sw*.24,sy)&&dj_num(d.settings,"speakerVolume",-1)==24,
              "home popup shares the displayed master value even when physical DAC differs");
#endif
        CHECK(desk_speaker_level(original_volume,&actual,error),"restore speaker volume after slider test");
        if(actual>=0)d.home.volume=actual;
    }
    {
        char scratch[DESK_PATH];snprintf(scratch,sizeof(scratch),"%s/home-pixels.ppm",argv[2]);
        uint32_t before=pixel_hash(&d,scratch,error);
        cJSON *before_scene=dj_clone(d.frame);
        /* Compare identical input: regenerating Lua here can advance a clock
         * second between the two renders and is not a pixel-cache regression. */
        CHECK(desk_renderer_activate(&d,0,error)&&desk_renderer_activate(&d,1,error)&&desk_renderer_scene(&d,before_scene,error),"fresh reference render of the same scene");
        uint32_t after=pixel_hash(&d,scratch,error);
        if(before!=after){
            char path[DESK_PATH];snprintf(path,sizeof(path),"%s/home-before-scene.json",argv[2]);desk_write_json(path,before_scene,error);
            fprintf(stderr,"pixel comparison of identical scene failed\n");
        }
        cJSON_Delete(before_scene);
        CHECK(before&&before==after,"incremental sheet and carousel match a fresh full frame");
    }
    CHECK(tap(&d,180,100)&&!d.home.panel,"outside tap dismisses");
    CHECK(tap(&d,239,695)&&d.home.panel==7&&named(&d,"home-stream-option-9"),"dedicated secondary display panel");
    CHECK(tap(&d,120,565)&&tap(&d,411,555)&&!strcmp(dj_str(dj_get(d.settings,"secondaryDisplay"),"profile",""),"original"),"USB original profile");
    CHECK(tap(&d,261,565)&&!strcmp(dj_str(dj_get(d.settings,"secondaryDisplay"),"mode",""),"wireless"),"select wireless without leaving card mode");
    CHECK(!strcmp(dj_str(d.settings,"mode",""),"cards"),"selection alone never acquires the video display");
    {
        cJSON *sys=dj_get(d.data,"system"),*prev=dj_clone(dj_get(sys,"ipAddress"));
        dj_set(sys,"ipAddress",cJSON_CreateString("192.168.1.137"));
        desk_lan_observe(&d.lan,"Studio","192.168.1.137");
        desk_lan_contact(&d.lan,"192.168.1.137",desk_millis());
        CHECK(desk_render(&d,error)&&!strcmp(dj_str(named(&d,"home-stream-status"),"text",""),"电脑已连接"),"recent desktop is reachable");
        dj_set(sys,"ipAddress",cJSON_CreateString("10.54.48.157"));
        desk_lan_observe(&d.lan,"Phone","10.54.48.157");
        CHECK(desk_render(&d,error)&&strstr(dj_str(named(&d,"home-stream-status"),"text",""),"同网")&&
            !strcmp(dj_str(named(&d,"home-stream-hint"),"text",""),"Phone"),"changed SSID no longer shows connected PC");
        memset(&d.lan,0,sizeof d.lan);dj_set(sys,"ipAddress",prev?prev:cJSON_CreateNull());
    }
    CHECK(!strcmp(dj_str(dj_get(d.settings,"secondaryDisplay"),"profile",""),"original"),"wireless keeps original");
    CHECK(tap(&d,480,556)&&!strcmp(dj_str(dj_get(d.settings,"secondaryDisplay"),"profile",""),"quality"),"wireless clear is a separate target");
    CHECK(key(&d,"rotate",-1)&&key(&d,"click",0)&&!strcmp(dj_str(dj_get(d.settings,"secondaryDisplay"),"profile",""),"original"),"wireless wheel reaches original");
    CHECK(tap(&d,605,556)&&!strcmp(dj_str(dj_get(d.settings,"secondaryDisplay"),"profile",""),"fast"),"touch selects fast profile");
    CHECK(tap(&d,560,598)&&dj_num(dj_get(d.settings,"secondaryDisplay"),"fpsLimit",0)==45,"touch selects independent stream FPS");
    CHECK(tap(&d,965,511)&&!d.home.panel,"close popover button");
    CHECK(tap(&d,239,695)&&key(&d,"rotate",-1)&&key(&d,"click",0)&&dj_num(dj_get(d.settings,"secondaryDisplay"),"fpsLimit",0)==60,"encoder reaches and changes stream cap");
    CHECK(key(&d,"rotate",1)&&!key(&d,"click",0)&&d.home.panel==7&&!strcmp(dj_str(d.settings,"mode",""),"cards"),"failed receiver startup keeps the desktop and settings accessible");
    CHECK(tap(&d,180,100)&&!d.home.panel,"dismiss failed stream setup");
    {
        cJSON *settings=dj_clone(d.settings);dj_set(dj_get(settings,"secondaryDisplay"),"fpsLimit",cJSON_CreateNumber(59));
        CHECK(!desk_save_settings(&d,settings,error)&&dj_num(dj_get(d.settings,"secondaryDisplay"),"fpsLimit",0)==60,"reject unsupported cap without changing saved settings");cJSON_Delete(settings);
        int previous_panel=d.home.panel;const char *previous=dj_str(d.settings,"activeCardId","clock");char active[64];snprintf(active,sizeof(active),"%s",previous);
        for(size_t k=0;k<d.card_count;k++)for(int panel=0;panel<=7;panel++){
            dj_set(d.settings,"activeCardId",cJSON_CreateString(d.cards[k].id));d.home.panel=panel;
            cJSON *scene=desk_home_scene(&d);int valid=desk_scene_valid(scene,error);
            if(!valid)fprintf(stderr,"scene %s panel %d nodes %d: %s\n",d.cards[k].id,panel,cJSON_GetArraySize(dj_get(scene,"nodes")),error);
            CHECK(valid,"all card/popover combinations fit the scene budget");cJSON_Delete(scene);
        }
        dj_set(d.settings,"activeCardId",cJSON_CreateString("system"));d.home.panel=0;
        cJSON *sys=dj_get(d.data,"system");
        dj_set(sys,"cpuHistory",cJSON_CreateArray());
        /* Direct fixture writes bypass the provider's refresh boundary. */
        desk_card_invalidate_auto(&d,"system");
        CHECK(desk_render(&d,error)&&named(&d,"home-system-value-cpu")&&named(&d,"home-system-value-memory")&&named(&d,"home-system-value-temperature")&&named(&d,"home-system-uptime"),"home system preview exposes CPU, memory, temperature and uptime");
        CHECK(!named(&d,"home-system-plot-1")&&!strcmp(dj_str(named(&d,"home-system-plot-empty"),"text",""),"等待采样"),"empty CPU history shows its waiting state");
        dj_set(sys,"cpuHistory",dj_parse("[{\"ageSeconds\":61,\"percent\":99},{\"ageSeconds\":62,\"percent\":100},"
            "{\"ageSeconds\":0,\"percent\":7},{\"ageSeconds\":19,\"percent\":6},{\"ageSeconds\":1,\"percent\":0},"
            "{\"ageSeconds\":20,\"percent\":5},{\"ageSeconds\":18,\"percent\":null},{\"ageSeconds\":-1,\"percent\":50}]"));
        desk_card_invalidate_auto(&d,"system");
        CHECK(desk_render(&d,error),"live CPU plot updates from an empty history");
        cJSON *plot=named(&d,"home-system-plot-1"),*recent=named(&d,"home-system-plot-2");
        CHECK(dj_num(plot,"rangeMin",-1)==0&&dj_num(plot,"rangeMax",-1)==100&&dj_num(recent,"rangeMin",-1)==0&&dj_num(recent,"rangeMax",-1)==100,"CPU graph retains a fixed percentage scale across gaps");
        CHECK(!named(&d,"home-system-plot-3")&&cJSON_GetArraySize(dj_get(plot,"values"))==2&&plot_sample(plot,"values",0)==5&&plot_sample(plot,"values",1)==6&&cJSON_GetArraySize(dj_get(recent,"values"))==2&&plot_sample(recent,"values",0)==0&&plot_sample(recent,"values",1)==7,"CPU history sorts actual times, keeps zero, and excludes unknown, stale and future samples");
        CHECK(fabs(plot_sample(plot,"xValues",0)-2./3)<.0001&&fabs(plot_sample(plot,"xValues",1)-41./60)<.0001&&fabs(plot_sample(recent,"xValues",0)-59./60)<.0001&&plot_sample(recent,"xValues",1)==1,"missing history stays blank between segments on the sixty-second time axis");
        cJSON_AddItemToArray(dj_get(sys,"cpuHistory"),dj_parse("{\"ageSeconds\":2,\"percent\":8}"));
        desk_card_invalidate_auto(&d,"system");
        CHECK(desk_render(&d,error)&&cJSON_GetArraySize(dj_get(named(&d,"home-system-plot-2"),"values"))==3,"CPU sample-count growth supports incremental rendering");
        char graph_file[DESK_PATH];snprintf(graph_file,sizeof(graph_file),"%s/plot-pixels.ppm",argv[2]);
        uint32_t plotted=pixel_hash(&d,graph_file,error);
        CHECK(desk_renderer_activate(&d,0,error)&&desk_renderer_activate(&d,1,error)&&desk_render(&d,error),"fresh plot reference");
        CHECK(plotted&&plotted==pixel_hash(&d,graph_file,error),"updated chart and SVG masks match a fresh raster frame");
        cJSON_DeleteItemFromObject(sys,"cpuHistory");
        dj_set(d.settings,"activeCardId",cJSON_CreateString(active));d.home.panel=previous_panel;desk_render(&d,error);
    }

    CHECK(key(&d,"back",0)&&d.home.dock==1&&key(&d,"rotate",3)&&d.home.dock==3,"wheel reaches device controls");
    CHECK(key(&d,"click",0)&&key(&d,"rotate",1)&&dj_num(d.settings,"brightness",0)==65,"wheel adjusts brightness");
    CHECK(key(&d,"back",0)&&!d.home.panel&&key(&d,"back",0)&&!d.home.dock,"wheel backs out to pages");
    CHECK(tap(&d,785,695)&&tap(&d,750,608)&&d.display.state==DESK_DISPLAY_CLOCK,"open screensaver by touch");
    CHECK(tap(&d,500,300)&&!d.focused&&d.display.state==DESK_DISPLAY_ACTIVE,"entire waking touch consumed");
    cJSON *pose=dj_parse("{\"automatic\":false,\"locked\":90}");
    CHECK(desk_orientation_action(&d,pose,error)&&desk_rotation(&d)==90,"rotate the actual home canvas before hit testing");
    HomeUpright side=home_upright(d.height,d.width);
    CHECK(tap(&d,(1-(side.footer+695.)/side.height)*1024,384)&&d.home.panel==3,"physical coordinates map correctly at 90 degrees");
    CHECK(!desk_home_touch(&d,"down",NAN,.5,error)&&!desk_home_touch(&d,"unknown",.2,.3,error),"reject invalid touch");
    dj_set(pose,"locked",cJSON_CreateNumber(0));
    CHECK(desk_orientation_action(&d,pose,error)&&desk_rotation(&d)==0,"restore landscape");cJSON_Delete(pose);
    d.home.panel=d.home.dock=0;
    for(i=0;i<d.card_count;i++)d.cards[i].enabled=0;
    CHECK(desk_render(&d,error)&&tap(&d,500,300)&&!d.focused,"empty home remains navigable");
    CHECK(tap(&d,925,695)&&d.settings_ui&&tap(&d,628,733)&&named(&d,"sleep-mode-2"),"open screensaver settings from the dock");
    CHECK(tap(&d,892,134)&&named(&d,"sleep-range")&&tap(&d,449,537)&&tap(&d,62,35)&&!dj_bool(dj_get(d.settings,"idleClock"),"enabled",0),"canceling a preset leaves the original policy unchanged");
    CHECK(tap(&d,892,134)&&tap(&d,449,537)&&tap(&d,928,335)&&tap(&d,880,35),"apply a preset with a custom minute");
    CHECK(dj_bool(dj_get(d.settings,"idleClock"),"enabled",0)&&dj_bool(dj_get(d.settings,"idlePolicy"),"scheduled",0)&&dj_num(dj_get(d.settings,"idlePolicy"),"startMinute",0)==1321,"touch saves a single overnight interval");
    CHECK(tap(&d,888,434)&&!strcmp(dj_str(dj_get(d.settings,"idlePolicy"),"action",""),"off"),"change scheduled action to backlight off");
    CHECK(tap(&d,860,236)&&key(&d,"rotate",1)&&key(&d,"click",0)&&named(&d,"sleep-mode-2"),"rotary selector can apply the schedule");
    CHECK(key(&d,"back",0)&&!d.settings_ui,"exit screensaver settings");
    CHECK(tap(&d,375,695)&&d.settings_ui&&named(&d,"wifi-count")&&dj_get(d.frame,"networkPage"),"empty home keeps network page accessible");
    CHECK(named(&d,"direct")&&desk_ui_action(&d,"direct",error)&&named(&d,"direct-start"),"open Wi-Fi Direct from Network");
    d.direct.phase=DIRECT_READY;strcpy(d.direct.key,"fake#Pass");strcpy(d.direct.ssid,"DIRECT-AB");
    memset(d.direct.matrix,'1',33*33);
    CHECK(desk_render(&d,error)&&named(&d,"direct-desktop")&&named(&d,"direct-mobile")&&named(&d,"direct-qr"),"ready group offers direct streaming");
    CHECK(strcmp(dj_str(named(&d,"direct-password"),"text",""),"fake#Pass")&&named(&d,"direct-reveal"),"key is private by default");
    CHECK(desk_ui_action(&d,"direct-desktop",error)&&d.settings_ui&&!strcmp(dj_str(d.settings,"mode",""),"cards")&&strstr(dj_str(named(&d,"direct-next"),"text",""),"DSC"),"early desktop action leaves pairing available");
    d.direct.leases[0].bound=1;d.direct.leases[0].until=desk_millis()+60000;
    CHECK(desk_ui_refresh(&d,desk_millis())&&desk_render(&d,error)&&strstr(dj_str(named(&d,"direct-status"),"text",""),"地址"),"lease is not proof of pairing");
    d.direct.app_verified=1;
    CHECK(desk_ui_refresh(&d,desk_millis())&&desk_render(&d,error)&&!desk_ui_refresh(&d,desk_millis())&&strstr(dj_str(named(&d,"direct-status"),"text",""),"DSC"),"update only on app handshake");
    CHECK(desk_ui_action(&d,"direct-reveal",error),"reveal temporary key on physical screen");
    cJSON *redacted=desk_frame_snapshot(&d);char *preview=cJSON_PrintUnformatted(redacted);
    CHECK(preview&&!strstr(preview,"fake#Pass")&&!strstr(preview,"\"modules\"")&&
        !strcmp(dj_str(named(&d,"direct-password"),"text",""),"fake#Pass"),"join code and key stay on screen only");
    free(preview);cJSON_Delete(redacted);
    CHECK(desk_ui_refresh(&d,desk_millis()+21000)&&desk_render(&d,error)&&strcmp(dj_str(named(&d,"direct-password"),"text",""),"fake#Pass"),"key automatically hides");
    strcpy(d.direct.key,"01234567890123456789012345678901TEST_SECRET_SUFFIX");
    CHECK(desk_ui_action(&d,"direct-reveal",error)&&named(&d,"direct-password-tail"),"long join key can be read in full");
    redacted=desk_frame_snapshot(&d);preview=cJSON_PrintUnformatted(redacted);
    CHECK(preview&&!strstr(preview,"TEST_SECRET_SUFFIX")&&!strstr(preview,"0123456789012"),"both halves hidden from remote preview");
    free(preview);cJSON_Delete(redacted);
    CHECK(desk_ui_action(&d,"direct-mobile",error)&&!d.settings_ui&&d.direct.phase==DIRECT_READY,"mobile casting returns home without disconnecting");
    desk_direct_stop(&d.direct);
    desk_close(&d);
    CHECK(desk_init(&d,argv[1],argv[2],error)&&dj_num(d.settings,"brightness",0)==65&&dj_num(dj_get(d.settings,"secondaryDisplay"),"fpsLimit",0)==60&&!strcmp(dj_str(dj_get(d.settings,"secondaryDisplay"),"profile",""),"fast"),"brightness and secondary-display preferences survive restart");
    CHECK(dj_num(dj_get(d.settings,"idlePolicy"),"startMinute",0)==1321&&dj_num(dj_get(d.settings,"idlePolicy"),"endMinute",0)==360&&dj_bool(dj_get(d.settings,"idlePolicy"),"scheduled",0),"daily sleep window survives restart");
    desk_close(&d);return failures?1:0;
}
