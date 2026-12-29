/* Real display policy, PWM boundary and /v1/display serializer. Only replace
 * the board's battery service. No filesystem, GPIO, timers or worker threads. */
#include "desk.h"
#include "desk_battery.h"
#include <stdio.h>
#include <string.h>

static DeskBatteryView sample={.brightness_requested=-1,.brightness_effective=-1,
    .brightness_cap=100,.limit_reason="none"};
static int fitted=1,over_limit;
int fixture_display_v2(void){return fitted;}
int fixture_display_cap(void){return fitted?sample.brightness_cap:100;}
DeskBatteryView fixture_display_view(void){return sample;}
void fixture_display_brightness(int requested,int actual){
    if(requested>=0)sample.brightness_requested=requested;
    if(actual>=0){
        if(actual>fixture_display_cap())over_limit=1;
        sample.brightness_effective=actual;
    }
}
static void limit(int cap,const char *why){sample.brightness_cap=cap;sample.limit_reason=why;}
static const time_t epoch=1767225600;
static void tick(Desk *d,uint64_t ms){desk_display_update_at(d,ms,epoch+(time_t)(ms/1000));}
static int output(const Desk *d,int requested,int level){
    return !over_limit&&d->backlight_last==level&&d->display.effective==level&&
           sample.brightness_requested==requested&&sample.brightness_effective==level;
}
/* measured=-1: cards use the local PWM. Non-card mode distinguishes a
 * receiver measurement from a capped estimate if the sample is unavailable. */
static int status(Desk *d,int requested,int target,int level,int measured){
    cJSON *v=desk_display_status(d);
    int ok=dj_num(v,"requestedBrightness",-1)==requested&&dj_num(v,"targetBrightness",-1)==target&&
        dj_num(v,"effectiveBrightness",-1)==level&&dj_num(v,"brightnessCap",-1)==sample.brightness_cap&&
        !strcmp(dj_str(v,"limitReason",""),sample.limit_reason)&&
        (measured<0||dj_bool(v,"brightnessMeasured",!measured)==measured);
    if(!ok)fprintf(stderr,"unexpected display state: %s, requested %.0f target %.0f effective %.0f cap %.0f\n",
        dj_str(v,"state","?"),dj_num(v,"requestedBrightness",-1),dj_num(v,"targetBrightness",-1),
        dj_num(v,"effectiveBrightness",-1),dj_num(v,"brightnessCap",-1));
    cJSON_Delete(v);return ok;
}
#define REQUIRE(x) do{if(!(x)){fprintf(stderr,"power display %d: %s\n",__LINE__,#x);return 1;}}while(0)
int main(void){
    Desk d={0};char error[DESK_ERR]={0};
    d.headless=1;d.gpio_fd=-1;d.backlight_last=-1;d.settings=desk_default_settings();
    cJSON *idle=dj_get(d.settings,"idleClock");
    dj_set(d.settings,"brightness",cJSON_CreateNumber(100));
    dj_set(idle,"fadeSeconds",cJSON_CreateNumber(2));
    tick(&d,1000);REQUIRE(output(&d,100,100));
    limit(15,"data-only");tick(&d,1010);
    REQUIRE(output(&d,100,15)&&status(&d,100,100,15,-1));
    limit(8,"sag");tick(&d,1020);
    REQUIRE(output(&d,100,8)&&status(&d,100,100,8,-1));
    unsigned writes=d.backlight_writes;
    tick(&d,1100);REQUIRE(d.backlight_writes==writes);
    limit(100,"none");tick(&d,1200);
    REQUIRE(output(&d,100,100)&&dj_num(d.settings,"brightness",0)==100);

    /* A 2s fade must never delay a protection event. Neither the cap nor a
     * slider drag may overwrite the lower saved preference. */
    dj_set(d.settings,"brightness",cJSON_CreateNumber(10));
    tick(&d,1300);limit(15,"data-only");tick(&d,1310);
    REQUIRE(output(&d,10,15));tick(&d,3300);
    REQUIRE(output(&d,10,10)&&status(&d,10,10,10,-1));
    d.home.brightness=88;tick(&d,3400);
    REQUIRE(output(&d,88,15)&&status(&d,88,88,15,-1));
    d.home.brightness=64;tick(&d,3410);
    REQUIRE(output(&d,64,15)&&status(&d,64,64,15,-1));
    REQUIRE(dj_num(d.settings,"brightness",0)==10);
    d.home.brightness=10;tick(&d,3420);d.home.brightness=0;tick(&d,3440);
    REQUIRE(output(&d,10,10));

    dj_set(d.settings,"brightness",cJSON_CreateNumber(100));tick(&d,3500);tick(&d,5500);
    REQUIRE(desk_display_action_at(&d,"sleep",5600,epoch,error));tick(&d,7600);
    REQUIRE(d.display.state==DESK_DISPLAY_CLOCK&&output(&d,100,8)&&status(&d,100,8,8,-1));
    REQUIRE(desk_display_action_at(&d,"off",7700,epoch,error));
    REQUIRE(d.display.state==DESK_DISPLAY_OFF&&output(&d,100,0)&&status(&d,100,0,0,-1));
    limit(8,"hot");tick(&d,7800);REQUIRE(output(&d,100,0));
    REQUIRE(desk_display_input_at(&d,7900,epoch));tick(&d,9900);
    REQUIRE(d.display.state==DESK_DISPLAY_ACTIVE&&output(&d,100,8));
    REQUIRE(desk_display_action_at(&d,"standby",10000,epoch,error)&&output(&d,100,0));
    limit(15,"data-only");REQUIRE(desk_display_action_at(&d,"wake",10100,epoch,error));
    REQUIRE(output(&d,100,15)&&status(&d,100,100,15,-1));
    /* Exercise the independent platform clamp without display.c filtering. */
    limit(8,"sag");REQUIRE(desk_backlight_level(&d,100,error));
    REQUIRE(!over_limit&&d.backlight_last==8&&sample.brightness_effective==8);

    /* The external receiver owns PWM. A stale local slider and the previous
     * card PWM must not override its measurement or cause local writes. */
    writes=d.backlight_writes;limit(15,"data-only");d.home.brightness=55;
    dj_set(d.settings,"mode",cJSON_CreateString("wired"));
    dj_set(d.settings,"brightness",cJSON_CreateNumber(70));
    sample.brightness_effective=13;tick(&d,10200);
    REQUIRE(status(&d,70,70,13,1)&&sample.brightness_requested==70);
    sample.brightness_effective=-1;tick(&d,10300);REQUIRE(status(&d,70,70,15,0));
    dj_set(d.settings,"mode",cJSON_CreateString("wireless"));
    dj_set(d.settings,"brightness",cJSON_CreateNumber(12));tick(&d,10400);
    REQUIRE(status(&d,12,12,12,0)&&d.backlight_writes==writes);
    sample.brightness_effective=0;tick(&d,10500);
    REQUIRE(status(&d,12,12,0,1)&&d.backlight_writes==writes);
    fitted=0;d.home.brightness=0;dj_set(d.settings,"mode",cJSON_CreateString("cards"));
    dj_set(d.settings,"brightness",cJSON_CreateNumber(100));tick(&d,13000);
    cJSON *v=desk_display_status(&d);
    REQUIRE(dj_num(v,"effectiveBrightness",0)==100&&!dj_get(v,"brightnessCap")&&!dj_get(v,"limitReason"));
    cJSON_Delete(v);cJSON_Delete(d.settings);return 0;
}
