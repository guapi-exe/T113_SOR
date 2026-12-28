#include "battery_control.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(p) do { if(!(p)){ fprintf(stderr,"Failed line %d: %s\n",__LINE__,#p);exit(1); } } while(0)

/* Register fixture from V2, 2026-12-28, 17:01:36 UTC+9. Simulated writes
 * are recorded here; this program does not link the real bus driver. */
typedef struct {
    uint8_t r[26];
    unsigned writes, rises, adc, wd, stuck, brownout, fail_at, reads;
    int no_ack,drop_ichg,deny_input;
} Chip;
static Chip connected(void)
{
    Chip chip={{4,0x1a,0x22,0x22,0x8c,0x9f,0xa6,0x4c,0xb4,0,0xa0,0x54,
        0x75,1,0,0x20,0xda,0x80,4,0x99,0x9a,0x39,0x31,0x17,0x13,0}};
    return chip;
}
static int rd(void *ctx,unsigned reg,uint8_t *v)
{
    Chip *z=ctx;
    CHECK(reg<26);
    if (z->no_ack || ++z->reads==z->fail_at) return 0;
    *v=z->r[reg];
    if (reg==8 && z->brownout && z->adc) *v=0;
    return 1;
}
static int wr(void *ctx,unsigned reg,uint8_t val)
{
    Chip *z=ctx;
    CHECK(!z->no_ack);
    z->writes++;
    if (reg==0x11) { CHECK(val==0xa0); z->adc++; if (z->stuck) z->r[reg]=val; return 1; }
    if (reg==1) { CHECK((val&0xbf)==z->r[reg]); z->wd++; return 1; }
    if (reg==2) { CHECK((val&127)==25); if (z->drop_ichg) return 1; }
    else {
        CHECK(reg==0 && (val&0xc0)==(z->r[0]&0xc0));
        if (z->deny_input) return 0;
        if (val>z->r[0]) {
            CHECK(val==z->r[0]+1 && z->r[2]==25 && z->wd && (val&63)<=13);
            z->rises++;
        }
    }
    z->r[reg]=val;
    return 1;
}
static void pause_mock(unsigned ignored) { (void)ignored; }
static BatSample simulate(Chip *z,BatControl *ctrl,BatLimits limits,int start,int end)
{
    BatBus bus={z,rd,wr,pause_mock};
    BatSample s={0};
    for(int i=start;i<=end;i++) bat_poll(ctrl,&limits,&bus,1000ull*i,&s);
    return s;
}

static void check_report(BatSample *s)
{
    cJSON *j=bat_snapshot(s,100);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(j,"charging")));
    CHECK(!strcmp(cJSON_GetObjectItem(j,"mode")->valuestring,"high-power"));
    CHECK(cJSON_GetObjectItem(j,"targetChargeMa")->valueint==1500);
    CHECK(cJSON_GetObjectItem(j,"batteryMv")->valueint==3984);
    CHECK(cJSON_GetObjectItem(j,"chargeMa")->valueint==577);
    CHECK(cJSON_GetObjectItem(j,"chargeMw")->valueint==2300);
    CHECK(cJSON_GetObjectItem(j,"inputMw")->valueint==2408);
    cJSON_Delete(j);
    j=bat_snapshot(s,5000);
    CHECK(!cJSON_GetObjectItem(j,"chargeMa") && !cJSON_GetObjectItem(j,"chargeMw"));
    CHECK(cJSON_IsFalse(cJSON_GetObjectItem(j,"fresh")));
    cJSON_Delete(j);
}

static void check_energy(BatLimits ok)
{
    CHECK(bat_source(0,0,0,1)==DESK_POWER_UNKNOWN);
    CHECK(bat_source(1,1,-1,0)==DESK_POWER_UNKNOWN);
    CHECK(bat_source(1,0,1,0)==DESK_POWER_BATTERY);
    CHECK(bat_source(1,0,1,1)==DESK_POWER_UNKNOWN);
    CHECK(bat_source(1,0,0,-1)==DESK_POWER_DATA);
    CHECK(bat_source(1,0,0,1)==DESK_POWER_DATA);
    CHECK(bat_source(1,1,0,0)==DESK_POWER_POWER);
    CHECK(bat_source(1,1,0,1)==DESK_POWER_BOTH);
    CHECK(bat_cell_temperature(57)>=241 && bat_cell_temperature(57)<=245);
    CHECK(bat_cell_temperature(62)>=216 && bat_cell_temperature(62)<=220);
    CHECK(bat_cell_temperature(0)==DESK_BATTERY_TEMP_UNKNOWN);
    CHECK(bat_cell_temperature(111)==DESK_BATTERY_TEMP_UNKNOWN);
    Chip z=connected(); BatControl ctrl={0}; BatGuard g={0};
    BatSample s=simulate(&z,&ctrl,ok,1,25); BatBus bus={&z,rd,wr,pause_mock};
    CHECK(s.input_limit>500 && ctrl.owns_input);
    unsigned before=z.writes;
    CHECK(bat_power_good(&bus));
    z.r[8]=0xb0;CHECK(!bat_power_good(&bus));
    z.r[8]=0;CHECK(!bat_power_good(&bus));
    z.r[8]=0xb4;z.no_ack=1;CHECK(!bat_power_good(&bus));z.no_ack=0;
    CHECK(z.writes==before);
    bat_observe(&s,&g,25000,0,1,0,0,80,8);
    cJSON *j=bat_snapshot(&s,0);
    CHECK(!strcmp(cJSON_GetObjectItem(j,"source")->valuestring,"both"));
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(j,"powerConnected")));
    CHECK(cJSON_IsFalse(cJSON_GetObjectItem(j,"temperatureVerified")));
    CHECK(!cJSON_GetObjectItem(j,"batteryTemperatureC"));
    CHECK(cJSON_GetObjectItem(j,"ntcEstimatedC") && cJSON_GetObjectItem(j,"ntcEstimatedC")->valuedouble==24.3);
    CHECK(bat_view(&s,0).temp_estimated && !bat_view(&s,3501).temp_estimated);
    CHECK(bat_cell_temperature(59)==233);
    CHECK(cJSON_GetObjectItem(j,"batteryPercent")->valueint>50);
    CHECK(cJSON_GetObjectItem(j,"chargeMw")->valueint==2300);cJSON_Delete(j);
    bat_observe(&s,&g,26000,0,1,0,1,80,13);
    j=bat_snapshot(&s,100);
    CHECK(cJSON_IsTrue(cJSON_GetObjectItem(j,"temperatureVerified")));
    CHECK(!cJSON_GetObjectItem(j,"ntcEstimatedC"));
    CHECK(cJSON_GetObjectItem(j,"batteryTemperatureC")->valueint==24);cJSON_Delete(j);
    j=bat_snapshot(&s,3501);
    CHECK(!cJSON_GetObjectItem(j,"batteryTemperatureC") && !cJSON_GetObjectItem(j,"ntcEstimatedC") && !cJSON_GetObjectItem(j,"batteryPercent"));
    CHECK(!cJSON_GetObjectItem(j,"effectiveBrightness") && cJSON_GetObjectItem(j,"brightnessCap")->valueint==8);
    CHECK(cJSON_GetObjectItem(j,"requestedBrightness")->valueint==80);cJSON_Delete(j);
    /* The control side already granted an increase; a new thermal event
     * must revoke it even if the raw voltage alone looks good. */
    s.reg[9]=6;bat_observe(&s,&g,27000,0,1,0,0,80,18);
    CHECK(s.guard.unsafe && !strcmp(s.guard.limit_reason,"hot"));
    CHECK(bat_derate(&ctrl,&bus,&s,27000) && ctrl.inhibit_ramp && z.r[0]==4 && !ctrl.owns_input);
    z.r[0]=2;s.input_limit=300;
    unsigned writes=z.writes;
    CHECK(bat_derate(&ctrl,&bus,&s,28000) && z.r[0]==2 && z.writes==writes);
    const int faults[]={2,3,5,6};const char *names[]={"warm","cool","cold","hot"};
    for(int i=0;i<4;i++){
        g=(BatGuard){0};s.reg[9]=(uint8_t)faults[i];bat_observe(&s,&g,29000,0,1,0,0,80,8);
        j=bat_snapshot(&s,0);CHECK(!strcmp(cJSON_GetObjectItem(j,"ntcStatus")->valuestring,names[i]));
        CHECK(s.guard.derate && !!s.guard.unsafe==(i>=2));cJSON_Delete(j);
    }
    g=(BatGuard){0};s.reg[9]=0;
    for(int i=1;i<=45;i++)bat_observe(&s,&g,1000ull*i,1,1,0,0,80,8);
    CHECK(s.guard.derate && s.guard.brightness_cap==8 && !strcmp(s.guard.limit_reason,"sag"));
    g=(BatGuard){0};s.reg[0x15]=0;
    bat_observe(&s,&g,30000,0,1,0,1,80,8);
    CHECK(s.guard.unsafe && !bat_view(&s,0).temp_verified && s.ntc==BAT_GUARD_NTC_INVALID);
    CHECK(!bat_view(&s,0).temp_estimated);
    g=(BatGuard){0};s.reg[0x15]=59;s.reg[9]=4;
    bat_observe(&s,&g,31000,0,1,0,0,80,8);
    CHECK(!bat_view(&s,0).temp_estimated && bat_view(&s,0).temperature_dc==DESK_BATTERY_TEMP_UNKNOWN);
    s.reg[9]=0;
    g=(BatGuard){0};s.reg[0x15]=62;s.power=0;s.phase=0;s.charge_ma=0;
    for(int i=1;i<=40;i++)bat_observe(&s,&g,1000ull*i,0,0,0,0,80,35);
    j=bat_snapshot(&s,0);
    CHECK(!strcmp(cJSON_GetObjectItem(j,"source")->valuestring,"data"));
    CHECK(cJSON_GetObjectItem(j,"brightnessCap")->valueint==35);
    CHECK(cJSON_IsFalse(cJSON_GetObjectItem(j,"powerConnected")) && !cJSON_GetObjectItem(j,"inputMw"));
    CHECK(!cJSON_GetObjectItem(j,"chargeMw") && !cJSON_GetObjectItem(j,"chargeMa"));
    cJSON_Delete(j);
}

int main(void)
{
    BatLimits unknown=bat_parse_limits(NULL);
    BatLimits ok=bat_parse_limits("{\"qualified1S4200\":true,\"cellNtc10kB3950\":true,"
        "\"fixed5vSupply\":true,\"packContinuousChargeMa\":2000,\"supplyMa\":3000,\"systemPeakMa\":1300}");
    CHECK(ok.source_ma==3000 && ok.pack_ma==2000);
    check_energy(ok);
    CHECK(!bat_parse_limits("{}").source_ma);
    CHECK(!bat_parse_limits("{\"fixed5vSupply\":true,\"packContinuousChargeMa\":2000}").source_ma);
    Chip z=connected(); BatControl ctrl={0};
    BatSample s=simulate(&z,&ctrl,unknown,1,60);
    CHECK(s.input_limit==500 && z.writes==z.adc+1 && !z.rises && !z.wd);
    CHECK(s.charge_limit==1500 && z.r[2]==25 && s.reg[2]==25);
    z.r[2]=0xa2;z.r[9]=0x80;
    s=simulate(&z,&ctrl,unknown,61,61);
    CHECK(z.r[2]==0x99 && s.charge_limit==1500 && z.r[0]==4 && !z.rises && !z.wd);
    z.r[9]=0;z.r[2]=0x8a;
    s=simulate(&z,&ctrl,unknown,62,65);
    CHECK(z.r[2]==0x8a && s.charge_limit==600 && !z.rises);
    check_report(&s);
    /* A previous charged session must not carry an allowance into an
     * unqualified installation. Do not lift a stricter hardware limit. */
    z=connected();ctrl=(BatControl){0};z.r[0]=12;
    s=simulate(&z,&ctrl,unknown,1,60);
    CHECK(!z.rises && !z.wd && z.r[0]==4 && !strcmp(s.reason,"unverified-pack-or-source"));
    z=connected();ctrl=(BatControl){0};z.r[2]=10;
    s=simulate(&z,&ctrl,ok,1,30);CHECK(!z.rises && z.r[2]==10 && !z.wd);
    z=connected();ctrl=(BatControl){0};z.r[0]=23;z.r[8]=0;z.r[10]=0;
    s=simulate(&z,&ctrl,unknown,1,30);CHECK(!s.power && z.writes==z.adc && z.r[0]==23);
    z=connected();ctrl=(BatControl){0};
    s=simulate(&z,&ctrl,ok,1,4);
    CHECK(z.r[2]==25 && z.r[0]==4 && z.wd==1);
    s=simulate(&z,&ctrl,ok,5,6);
    CHECK(s.input_limit==600 && z.rises==1);
    s=simulate(&z,&ctrl,ok,7,45);
    CHECK(z.wd>=4 && z.rises==8 && s.input_limit==1300 && s.charge_limit==1500);
    z.r[0x17]=60; s=simulate(&z,&ctrl,ok,46,47);
    CHECK(!strcmp(s.reason,"at-target") && s.charge_ma==1506);
    BatBus bus={&z,rd,wr,pause_mock}; CHECK(bat_release(&ctrl,&bus)); CHECK(z.r[0]==4);
    for (int fail=0;fail<21;fail++) {
        z=connected(); ctrl=(BatControl){0};
        simulate(&z,&ctrl,ok,1,20);
        switch(fail) {
            case 0:z.r[0x08]=0; break;                 /* cable removed */
            case 1:z.r[0x15]=30; break;               /* hot NTC */
            case 2:z.r[0x15]=80; break;               /* cold NTC */
            case 3:z.r[9]=0x80; z.r[2]=0x22; break;  /* WD lost ICHG only */
            case 4:z.r[0x0a]|=64; break;             /* VINDPM */
            case 5:z.r[0x16]=42; break;               /* 4.70 V */
            case 6:z.r[6]&=127; break;                /* no hardware clamp */
            case 7:z.r[0x17]=68; break;               /* measured overcurrent */
            case 8:z.stuck=1; break;
            case 9:z.brownout=1;z.adc=0; break;
            case 10:z.r[4]=0x90; break;
            case 11:z.r[8]=0xbc; break;
            case 12:z.r[0x18]=200; break;
            case 13:z.r[0x19]=128; break;
            case 14:z.r[0x0d]=0; break;             /* JEITA disabled */
            case 15:z.r[0x17]=0; break;
            case 16:z.r[0x18]=0; break;
            case 17:z.r[0x18]=70; break;
            case 18:z.r[8]=0x34; break;             /* USB host, not fixed POWER */
            case 19:z.r[7]|=0x20; break;            /* BATFET disabled */
            case 20:z.fail_at=z.reads+7; break;     /* partial I2C read */
        }
        s=simulate(&z,&ctrl,ok,21,21);
        CHECK(z.r[0]==4 && s.input_limit==500 && !ctrl.owns_input);
    }
    z=connected();ctrl=(BatControl){0};z.r[10]=0x80;
    s=simulate(&z,&ctrl,ok,1,30);CHECK(!z.rises && !strcmp(s.reason,"below-limit"));
    z.r[10]=0x90;s=simulate(&z,&ctrl,ok,31,34);CHECK(!z.rises && !strcmp(s.reason,"taper"));
    z.r[10]=0xa0;simulate(&z,&ctrl,ok,35,56);CHECK(z.r[0]==12);
    z.no_ack=1;s=simulate(&z,&ctrl,ok,57,58);
    CHECK(!s.fresh && ctrl.owns_input && !strcmp(s.reason,"input-limit-unconfirmed"));
    z.no_ack=0;s=simulate(&z,&ctrl,ok,59,59);CHECK(z.r[0]==4 && !ctrl.owns_input);
    z=connected();ctrl=(BatControl){0};z.r[11]=0x50;
    s=simulate(&z,&ctrl,ok,1,12); CHECK(!s.present && z.writes==0);
    z=connected();ctrl=(BatControl){0};z.drop_ichg=1;
    s=simulate(&z,&ctrl,ok,1,4); CHECK(!s.fresh && !strcmp(s.reason,"charge-limit-io"));
    s=simulate(&z,&ctrl,ok,5,12); CHECK(!z.rises && z.r[0]==4 && s.charge_limit==2040);
    z=connected();ctrl=(BatControl){0};z.r[0]=0xc3;
    s=simulate(&z,&ctrl,ok,1,16); CHECK(z.r[0]==0xc3 && !z.rises);
    z=connected();ctrl=(BatControl){0};z.r[0]=0xc4;
    s=simulate(&z,&ctrl,ok,1,24); CHECK(z.r[0]==0xcc);
    z.deny_input=1; CHECK(!bat_release(&ctrl,&bus) && ctrl.owns_input);
    z.deny_input=0; CHECK(bat_release(&ctrl,&bus) && z.r[0]==0xc4);
    z=connected();ctrl=(BatControl){0};z.r[0]=13;z.r[9]=0x80;
    s=simulate(&z,&ctrl,ok,1,1);CHECK(s.input_limit==500);
    z.r[9]=0; simulate(&z,&ctrl,ok,2,24);
    z.r[0x16]=44;simulate(&z,&ctrl,ok,25,25);CHECK(z.r[0]==4);
    z.r[0x16]=49;s=simulate(&z,&ctrl,ok,26,75);CHECK(s.input_limit==1100);
    z.r[8]=0;s=simulate(&z,&ctrl,ok,76,76);CHECK(s.input_limit==500 && !s.power);
    z.r[8]=0xb4;s=simulate(&z,&ctrl,ok,77,120);CHECK(s.input_limit==1300);
    s=simulate(&z,&ctrl,ok,140,140);CHECK(s.input_limit==500);
    ok.peak_ma=2400;s=simulate(&z,&ctrl,ok,141,168);CHECK(s.input_limit==500);
    BatSample sample={0};
    CHECK(bat_view(&sample,0).state==DESK_BATTERY_NONE);
    sample.reason="no-device";
    CHECK(bat_view(&sample,0).state==DESK_BATTERY_UNKNOWN);
    sample.present=sample.fresh=1;sample.vbat_mv=3984;
    CHECK(bat_view(&sample,0).state==DESK_BATTERY_ONLY);
    sample.power=1;
    CHECK(bat_view(&sample,0).state==DESK_BATTERY_EXTERNAL);
    sample.phase=2;sample.reg[0x17]=23;
    DeskBatteryView view=bat_view(&sample,3500);
    CHECK(view.state==DESK_BATTERY_CHARGING && view.charge_mw==2300);
    CHECK(bat_view(&sample,3501).state==DESK_BATTERY_UNKNOWN && bat_view(&sample,3501).charge_mw==-1);
    sample.phase=3;
    CHECK(bat_view(&sample,0).state==DESK_BATTERY_FULL && bat_view(&sample,0).charge_mw==-1);
    sample.reg[9]=0x10;
    CHECK(bat_view(&sample,0).state==DESK_BATTERY_FAULT);
    sample.reg[9]=0;sample.power=0;sample.phase=2;
    CHECK(bat_view(&sample,0).state==DESK_BATTERY_ONLY && bat_view(&sample,0).charge_mw==-1);
    puts("PASS: DSC V2 charge policy, telemetry, faults, replug, derating and shutdown");
    return 0;
}
