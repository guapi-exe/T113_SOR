/* Hardware-free interaction checks. Optional FONT OUTDIR adds native LVGL
 * captures of explicitly synthetic samples for layout review. */
#include "desk.h"
#include "desk_battery.h"
#include <string.h>
#include <stdio.h>
static DeskBatteryView sample;
DeskBatteryView fixture_battery_view(void){return sample;}
static char error[DESK_ERR];
#define REQUIRE(x) do{if(!(x)){fprintf(stderr,"power UI %d: %s (%s)\n",__LINE__,#x,error);return 1;}}while(0)
static cJSON *item(Desk *d,const char *group,const char *id){
    cJSON *it;cJSON_ArrayForEach(it,dj_get(d->frame,group))if(!strcmp(id,dj_str(it,"id","")))return it;
    return NULL;
}
static const char *text(Desk *d,const char *id){return dj_str(item(d,"nodes",id),"text","");}
static int tap(Desk *d,double x,double y){
    return desk_home_touch(d,"down",x/1024.,y/768.,error)&&desk_home_touch(d,"up",x/1024.,y/768.,error);
}
static int key(Desk *d,const char *type,int delta){
    cJSON *e=cJSON_CreateObject();cJSON_AddStringToObject(e,"type",type);cJSON_AddNumberToObject(e,"delta",delta);
    int ok=desk_event(d,e,error);cJSON_Delete(e);return ok;
}
static int capture(Desk *d,const char *dir,const char *name){
    if(!desk_scene_valid(d->frame,error))return 0;
    if(!dir)return 1;
    char path[DESK_PATH];snprintf(path,sizeof path,"%s/%s.ppm",dir,name);
    return desk_renderer_ppm(d,path,error);
}
int main(int argc,char **argv){
    if(argc!=3&&argc!=5)return 2;
    const char *out=argc==5?argv[4]:NULL;
    Desk d;REQUIRE(desk_init(&d,argv[1],argv[2],error));
    d.home.enabled=1;d.width=out?2048:1024;d.height=out?1536:768;
    cJSON *cfg=desk_default_settings();dj_set(cfg,"brightness",cJSON_CreateNumber(80));
    dj_set(cfg,"theme",cJSON_CreateString("dark"));REQUIRE(desk_save_settings(&d,cfg,error));cJSON_Delete(cfg);
    cJSON *angle=dj_parse("{\"automatic\":false,\"locked\":0}");
    REQUIRE(desk_orientation_action(&d,angle,error));
    if(out){snprintf(d.font_path,sizeof d.font_path,"%s",argv[3]);REQUIRE(desk_renderer_init(&d,NULL,error));}
    REQUIRE(desk_render(&d,error)&&!item(&d,"nodes","home-header-battery"));
    REQUIRE(capture(&d,out,"sample-standard-home"));
    REQUIRE(tap(&d,925,695)&&d.settings_ui&&!item(&d,"actions","battery"));
    REQUIRE(key(&d,"back",0)&&!d.settings_ui);
    sample=(DeskBatteryView){.state=DESK_BATTERY_EXTERNAL,.source=DESK_POWER_DATA,.cell_state=DESK_CELL_PRESENT,.percent=73,
        .battery_mv=3896,.temperature_dc=239,.temp_verified=0,.temp_estimated=1,.input_mv=-1,.charge_ma=-1,.charge_mw=0,
        .brightness_requested=80,.brightness_effective=15,.brightness_cap=15,.limit_reason="data-only"};
    REQUIRE(desk_render(&d,error)&&!strcmp(text(&d,"home-header-battery"),"73%"));
    REQUIRE(capture(&d,out,"sample-data-home"));
    REQUIRE(tap(&d,877,43)&&item(&d,"nodes","wifi-count"));
    REQUIRE(key(&d,"back",0)&&tap(&d,963,44)&&d.settings_ui);
    REQUIRE(strstr(text(&d,"battery-source"),"DATA")&&strstr(text(&d,"battery-note"),"POWER"));
    REQUIRE(strstr(text(&d,"battery-temperature"),"23.9")&&!strcmp(text(&d,"battery-current"),"--"));
    REQUIRE(!strcmp(text(&d,"battery-percent-label"),"电池电量"));
    REQUIRE(!strcmp(text(&d,"battery-temp-label"),"电池温度"));
    REQUIRE(strstr(text(&d,"battery-requested"),"15%")&&strstr(text(&d,"battery-effective"),"15%"));
    REQUIRE(!strcmp(text(&d,"battery-watts"),"--")&&item(&d,"nodes","home-battery-level"));
    REQUIRE(strstr(text(&d,"battery-note"),"15%")&&strstr(text(&d,"battery-limit"),"15%"));
    REQUIRE(capture(&d,out,"sample-data-detail"));
    REQUIRE(tap(&d,933,531)&&dj_num(d.settings,"brightness",0)==80);
    sample.brightness_cap=sample.brightness_effective=8;sample.limit_reason="sag";
    REQUIRE(desk_ui_refresh(&d,desk_millis()+1200)&&desk_render(&d,error));
    REQUIRE(strstr(text(&d,"battery-note"),"电压")&&strstr(text(&d,"battery-effective"),"8%"));
    REQUIRE(key(&d,"back",0)&&!d.settings_ui);
    REQUIRE(tap(&d,506,696)&&strstr(text(&d,"home-brightness-limit"),"8%"));
    REQUIRE(capture(&d,out,"sample-limited-slider"));
    REQUIRE(tap(&d,678,608)&&dj_num(d.settings,"brightness",0)==80);
    sample.brightness_cap=sample.brightness_effective=70;sample.source=DESK_POWER_BATTERY;sample.limit_reason="battery-only";
    REQUIRE(desk_home_sample(&d,desk_millis())&&desk_render(&d,error));
    REQUIRE(!strcmp(text(&d,"home-brightness-value"),"70%")&&item(&d,"nodes","home-brightness-disabled"));
    REQUIRE(desk_home_touch(&d,"down",480./1024,610./768,error)&&desk_home_dragging_slider(&d));
    sample.brightness_cap=sample.brightness_effective=15;sample.source=DESK_POWER_DATA;sample.limit_reason="data-only";
    REQUIRE(desk_home_sample(&d,desk_millis())&&desk_render(&d,error)&&!desk_home_dragging_slider(&d));
    REQUIRE(desk_home_touch(&d,"up",620./1024,613./768,error)&&dj_num(d.settings,"brightness",0)==80);
    REQUIRE(!strcmp(text(&d,"home-brightness-value"),"15%")&&strstr(text(&d,"home-brightness-limit"),"15%"));
    REQUIRE(capture(&d,out,"sample-data-slider"));
    REQUIRE(tap(&d,140,135)&&tap(&d,925,695)&&d.settings_ui);
    REQUIRE(capture(&d,out,"sample-limited-settings"));
    cJSON *actions=dj_get(d.frame,"actions"),*action;int index=0;
    cJSON_ArrayForEach(action,actions){if(!strcmp(dj_str(action,"id",""),"battery"))break;index++;}
    REQUIRE(action&&index>0&&key(&d,"rotate",index)&&key(&d,"click",0)&&item(&d,"nodes","battery-note"));
    sample.brightness_cap=sample.brightness_effective=15;sample.limit_reason="data-only";
    REQUIRE(desk_render(&d,error));
    REQUIRE(key(&d,"rotate",1)&&key(&d,"click",0)&&dj_num(d.settings,"brightness",0)==10);
    REQUIRE(key(&d,"back",0)&&d.settings_ui&&d.home.option==index&&item(&d,"actions","battery"));
    REQUIRE(key(&d,"back",0)&&!d.settings_ui);
    REQUIRE(tap(&d,725,45)&&item(&d,"nodes","center-light-disabled"));
    REQUIRE(tap(&d,403,204)&&dj_num(d.settings,"brightness",0)==15);
    REQUIRE(!strcmp(text(&d,"center-light-value"),"15%"));
    REQUIRE(tap(&d,280,128)&&item(&d,"nodes","battery-status"));
    REQUIRE(tap(&d,67,34)&&d.settings_ui&&item(&d,"actions","center-tab-0"));
    REQUIRE(key(&d,"back",0)&&!d.settings_ui);
    sample.state=DESK_BATTERY_ONLY;sample.source=DESK_POWER_BATTERY;
    sample.brightness_cap=70;sample.brightness_effective=15;sample.limit_reason="battery-only";
    REQUIRE(desk_render(&d,error)&&tap(&d,725,45)&&item(&d,"nodes","center-light-disabled"));
    REQUIRE(tap(&d,403,204)&&dj_num(d.settings,"brightness",0)==70);
    REQUIRE(tap(&d,280,128)&&strstr(text(&d,"battery-note"),"70%"));
    REQUIRE(key(&d,"back",0)&&key(&d,"back",0)&&!d.settings_ui);
    sample.cell_state=DESK_CELL_ABSENT;sample.state=DESK_BATTERY_EXTERNAL;sample.source=DESK_POWER_BOTH;
    sample.input_mv=5050;sample.limit_reason="none";sample.brightness_cap=100;sample.brightness_effective=70;
    REQUIRE(desk_render(&d,error)&&!strcmp(text(&d,"home-header-battery"),"外接"));
    REQUIRE(tap(&d,934,41)&&!strcmp(text(&d,"battery-status"),"外接供电"));
    REQUIRE(!strcmp(text(&d,"battery-pack"),"未安装电池")&&strstr(text(&d,"battery-input"),"5.05"));
    REQUIRE(!item(&d,"nodes","battery-watts")&&!item(&d,"nodes","battery-temperature"));
    REQUIRE(capture(&d,out,"sample-power-no-cell"));
    REQUIRE(key(&d,"back",0)&&!d.settings_ui);
    sample.cell_state=DESK_CELL_PRESENT;
    sample.state=DESK_BATTERY_CHARGING;sample.source=DESK_POWER_BOTH;sample.temp_verified=1;sample.temp_estimated=0;sample.charge_limit_ma=1500;sample.input_limit_ma=500;
    sample.charge_ma=426;sample.charge_mw=1660;sample.input_mv=5100;sample.limit_reason="none";
    sample.brightness_cap=100;sample.brightness_effective=75;
    cfg=dj_clone(d.settings);dj_set(cfg,"theme",cJSON_CreateString("light"));
    REQUIRE(desk_save_settings(&d,cfg,error));cJSON_Delete(cfg);
    REQUIRE(desk_render(&d,error)&&!strcmp(dj_str(item(&d,"nodes","home-battery-icon"),"icon",""),"battery-charging"));
    REQUIRE(capture(&d,out,"sample-charge-home"));
    REQUIRE(tap(&d,934,41)&&strstr(text(&d,"battery-current"),"426")&&strstr(text(&d,"battery-temperature"),"23.9"));
    REQUIRE(!strcmp(text(&d,"battery-percent-label"),"电池电量"));
    REQUIRE(!strcmp(text(&d,"battery-temp-label"),"电池温度"));
    REQUIRE(strstr(text(&d,"battery-note"),"1500 mA") && strstr(text(&d,"battery-note"),"500 mA"));
    REQUIRE(capture(&d,out,"sample-charge-detail"));
    REQUIRE(key(&d,"back",0));
    sample.state=DESK_BATTERY_FULL;sample.percent=100;
    REQUIRE(desk_render(&d,error)&&!strcmp(text(&d,"home-header-battery"),"100%"));
    REQUIRE(capture(&d,out,"sample-full-home"));
    sample.state=DESK_BATTERY_FAULT;sample.limit_reason="hot";sample.percent=0;
    REQUIRE(desk_render(&d,error)&&!strcmp(dj_str(item(&d,"nodes","home-battery-icon"),"icon",""),"battery-warning"));
    REQUIRE(!strcmp(text(&d,"home-header-battery"),"0%"));
    sample.cell_state=DESK_CELL_UNKNOWN;sample.state=DESK_BATTERY_UNKNOWN;sample.percent=-1;sample.limit_reason="sensor-fault";
    sample.brightness_effective=sample.brightness_cap=8;
    sample.source=DESK_POWER_UNKNOWN;sample.temperature_dc=DESK_BATTERY_TEMP_UNKNOWN;
    sample.input_mv=sample.battery_mv=sample.charge_ma=sample.charge_mw=-1;
    REQUIRE(desk_render(&d,error)&&!strcmp(text(&d,"home-header-battery"),"--"));
    dj_set(angle,"locked",cJSON_CreateNumber(90));REQUIRE(desk_orientation_action(&d,angle,error));
    REQUIRE(tap(&d,991,713)&&d.settings_ui&&item(&d,"nodes","battery-status"));
    REQUIRE(!strcmp(text(&d,"battery-temperature"),"--")&&!strcmp(text(&d,"battery-watts"),"--"));
    REQUIRE(capture(&d,out,"sample-missing-portrait"));
    cJSON_Delete(angle);desk_close(&d);return 0;
}
