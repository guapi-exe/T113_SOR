#include "battery_guard.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr,"line %d: %s\n",__LINE__,#expr); exit(1); } } while (0)
#define WHY(r, text) (strcmp((r).limit_reason,(text))==0)

enum { UNKNOWN, BATTERY, DATA, POWER, BOTH };
typedef struct {
    BatGuard guard;
    BatGuardInput sample;
    uint64_t now;
} Fixture;

static Fixture setup(int source)
{
    Fixture f={0};
    f.sample=(BatGuardInput){.source=source,.fresh=1,.vbat_mv=3951,.temperature_dc=-1000,
        .vbus_mv=source>=POWER ? 5050 : -1, .charge_ma=-1};
    return f;
}

static BatGuardResult sample(Fixture *f)
{
    BatGuardResult r=bat_guard_update(&f->guard,f->now,&f->sample);
    CHECK(r.limit_reason && r.percent>=-1 && r.percent<=100);
    CHECK(r.brightness_cap>=1 && r.brightness_cap<=100);
    if (f->sample.source==DATA) CHECK(r.brightness_cap<=15);
    if (f->sample.source==UNKNOWN || !f->sample.fresh) CHECK(r.brightness_cap<=8);
    if (r.unsafe) CHECK(r.derate && r.brightness_cap<=8);
    if (r.percent==100) CHECK(f->sample.full && !f->sample.charging && f->sample.source>=POWER);
    if (f->sample.source==BATTERY) CHECK(r.brightness_cap<=70);
    f->now+=1000;
    return r;
}

static BatGuardResult run(Fixture *f, int n)
{
    BatGuardResult r=sample(f);
    for (int k=1;k<n;k++) r=sample(f);
    return r;
}

static void test_sources(void)
{
    Fixture f=setup(DATA);
    BatGuardResult r=sample(&f);
    CHECK(WHY(r,"data-only") && r.brightness_cap==15 && !r.unsafe);
    f.sample.source=UNKNOWN;
    r=run(&f,40);
    CHECK(r.brightness_cap==8 && WHY(r,"unknown") && r.derate);
    f.sample.source=BATTERY;
    r=sample(&f);
    CHECK(r.brightness_cap==70 && WHY(r,"battery-only") && !r.derate);
    CHECK(run(&f,30).brightness_cap==70);
    f.sample.source=DATA;
    CHECK(sample(&f).brightness_cap==15);
    f.sample.source=BOTH; f.sample.vbus_mv=5050;
    r=sample(&f);
    CHECK(r.brightness_cap==100 && !r.derate && WHY(r,"none"));
    f.sample.source=POWER;
    CHECK(sample(&f).brightness_cap==100);
    f.sample.source=DATA; f.sample.vbus_mv=-1; f.sample.vdpm=1;
    CHECK(run(&f,30).brightness_cap==15);
}

static void test_droop(void)
{
    Fixture f=setup(DATA);
    CHECK(run(&f,30).brightness_cap==15);
    /* A load change on the battery sense channel is not a DATA rail fault. */
    f.sample.vbat_mv=3863;
    BatGuardResult r=sample(&f);
    CHECK(WHY(r,"data-only") && r.brightness_cap==15 && !r.derate);
    f.sample.source=POWER; f.sample.vbus_mv=5050;
    CHECK(sample(&f).brightness_cap==100);
    f.sample.vdpm=1;
    r=sample(&f);
    CHECK(WHY(r,"sag") && r.derate && r.brightness_cap==8);
    f.sample.vdpm=0;
    for (int k=1;k<15;k++) CHECK(sample(&f).brightness_cap==8);
    CHECK(sample(&f).brightness_cap==100);
    f.sample.vbus_mv=4750;
    r=sample(&f);
    CHECK(r.brightness_cap==8 && WHY(r,"sag"));
    f.sample.vbus_mv=4850;
    CHECK(run(&f,15).brightness_cap==100);
    f.sample.vbus_mv=-1;
    r=sample(&f);
    CHECK(r.unsafe && WHY(r,"sensor-fault"));
    f=setup(BATTERY);
    run(&f,30);
    for (int k=1;k<=4;k++) {
        f.sample.vbat_mv-=25;
        r=sample(&f);
        CHECK(WHY(r,"battery-only") && r.brightness_cap==70);
    }
}

static void test_cell(void)
{
    Fixture f=setup(BATTERY);
    f.sample.vbat_mv=3540;
    BatGuardResult r=run(&f,30);
    CHECK(r.brightness_cap==20 && WHY(r,"low-battery"));
    f.sample.vbat_mv=3610;
    CHECK(run(&f,30).brightness_cap==20);
    f.sample.vbat_mv=3660;
    CHECK(run(&f,11).brightness_cap==20);
    CHECK(run(&f,30).brightness_cap==70);
    f.sample.vbat_mv=3320;
    r=sample(&f);
    CHECK(r.brightness_cap==8 && WHY(r,"critical-battery"));
    f.sample.vbat_mv=3460;
    CHECK(run(&f,30).brightness_cap==8);
    f.sample.vbat_mv=3655;
    CHECK(run(&f,40).brightness_cap==70);
    f.sample.vbat_mv=4300;
    r=sample(&f);
    CHECK(r.unsafe && WHY(r,"charger-fault") && r.percent==-1);
}

static void test_heat(void)
{
    /* A 20% thermal ceiling must not raise DATA above 15%. */
    Fixture f=setup(DATA);
    f.sample.ntc=BAT_GUARD_NTC_WARM;
    CHECK(sample(&f).brightness_cap==15);
    f.sample.ntc=BAT_GUARD_NTC_HOT;
    CHECK(sample(&f).brightness_cap==8);
    f=setup(POWER);
    f.sample.temperature_dc=500;
    CHECK(run(&f,30).brightness_cap==100); /* unverified TS cannot become degrees */
    f.sample.temp_verified=1; f.sample.temperature_dc=405;
    BatGuardResult r=sample(&f);
    CHECK(r.brightness_cap==20 && r.derate && !r.unsafe && WHY(r,"warm"));
    f.sample.temperature_dc=390;
    CHECK(run(&f,20).brightness_cap==20);
    f.sample.temperature_dc=450;
    r=sample(&f);
    CHECK(r.unsafe && WHY(r,"hot"));
    f.sample.temperature_dc=435;
    CHECK(run(&f,45).unsafe);
    f.sample.temperature_dc=250;
    CHECK(run(&f,29).unsafe);
    CHECK(run(&f,30).brightness_cap==100);
    f.sample.temperature_dc=0;
    r=sample(&f);
    CHECK(r.unsafe && WHY(r,"cold"));
    f.sample.temperature_dc=-1000;
    r=sample(&f);
    CHECK(r.unsafe && WHY(r,"sensor-fault"));
    f=setup(POWER);
    run(&f,30);
    f.sample.ntc=BAT_GUARD_NTC_COOL;
    r=sample(&f);
    CHECK(r.derate && !r.unsafe && r.brightness_cap==20);
    f.sample.ntc=BAT_GUARD_NTC_HOT;
    CHECK(sample(&f).unsafe);
    f.sample.ntc=BAT_GUARD_NTC_COLD;
    CHECK(WHY(sample(&f),"cold"));
    f.sample.ntc=BAT_GUARD_NTC_NORMAL; f.sample.thermal=1;
    CHECK(WHY(sample(&f),"hot"));
    f.sample.thermal=0; f.sample.fault=1;
    CHECK(WHY(sample(&f),"charger-fault"));
}

static void test_estimate_and_gaps(void)
{
    Fixture f=setup(POWER);
    f.sample.vbat_mv=3984; f.sample.charging=1; f.sample.charge_ma=577;
    BatGuardResult r=run(&f,30);
    int prior=r.percent;
    CHECK(prior>50 && prior<90);
    f.sample.vbat_mv=4200;
    for (int k=0;k<420;k++) {
        r=sample(&f);
        CHECK(r.percent>=prior && r.percent<=prior+1 && r.percent<100);
        prior=r.percent;
    }
    f.sample.charging=0; f.sample.full=1;
    CHECK(run(&f,3).percent<100);
    CHECK(run(&f,30).percent==100);
    f.sample.source=BATTERY;
    CHECK(sample(&f).percent==99);
    f.sample.vbat_mv=3900;
    CHECK(sample(&f).percent>=98);
    f.sample.fresh=0;
    r=sample(&f);
    CHECK(r.percent==-1 && r.derate && WHY(r,"sensor-fault"));
    f.sample.fresh=1; f.sample.full=0;
    CHECK(sample(&f).brightness_cap==70);
    f.now+=5000;
    CHECK(sample(&f).brightness_cap==70);
    f.now=1;
    CHECK(sample(&f).brightness_cap==70);
    f.sample.vbat_mv=0;
    r=sample(&f);
    CHECK(r.percent==-1 && r.brightness_cap==8);
    f=setup(BATTERY);
    for (int mv=3000;mv<=4220;mv+=10) {
        f.sample.vbat_mv=mv;
        f.now+=65000;
        r=sample(&f);
        CHECK(r.percent>=0 && r.percent<=99);
        if (mv>3000) CHECK(r.percent>=prior);
        prior=r.percent;
    }
}

static void test_recovery_overlap(void)
{
    Fixture f=setup(DATA);
    CHECK(run(&f,30).brightness_cap==15);
    f.sample.source=BATTERY; f.sample.rail_drop=1;
    BatGuardResult r=sample(&f);
    CHECK(r.brightness_cap==8 && WHY(r,"sag"));
    f.sample.rail_drop=0; f.sample.source=DATA;
    for (int k=1;k<15;k++) {
        r=sample(&f);
        CHECK(r.brightness_cap==8 && WHY(r,"sag"));
    }
    CHECK(sample(&f).brightness_cap==15);
    f.sample.source=POWER; f.sample.vbus_mv=5050;
    CHECK(run(&f,30).brightness_cap==100);
    f.sample.thermal=1;
    CHECK(sample(&f).unsafe);
    f.sample.thermal=0;
    CHECK(run(&f,28).unsafe);
    f.sample.source=BATTERY; f.sample.rail_drop=1;
    CHECK(sample(&f).unsafe);
    f.sample.source=BOTH; f.sample.rail_drop=0;
    for (int k=1;k<15;k++) {
        r=sample(&f);
        CHECK(!r.unsafe && r.brightness_cap==8 && WHY(r,"sag"));
    }
    CHECK(run(&f,30).brightness_cap==100);
    f.sample.vbat_mv=3300; f.sample.fault=1;
    CHECK(sample(&f).unsafe);
    f.sample.fault=0;
    r=run(&f,40);
    CHECK(!r.unsafe && r.brightness_cap==100 && r.derate);
    f.sample.source=BATTERY;
    r=sample(&f);
    CHECK(r.brightness_cap==8 && WHY(r,"critical-battery"));
    f.sample.vbat_mv=3951;
    CHECK(run(&f,40).brightness_cap==70);
    f.now+=7200000;
    CHECK(sample(&f).brightness_cap==70);
}

static void test_empty_socket_recovery(void)
{
    Fixture f=setup(BATTERY);
    f.sample.vbat_mv=3300;
    CHECK(WHY(sample(&f),"critical-battery"));
    f.sample.source=POWER; f.sample.vbus_mv=5000;
    f.sample.ntc=BAT_GUARD_NTC_COLD;
    CHECK(WHY(sample(&f),"cold"));
    f.sample.no_cell=1; f.sample.vbat_mv=0;
    BatGuardResult r=sample(&f);
    CHECK(r.brightness_cap==100 && !r.unsafe && r.derate && r.percent<0 && WHY(r,"none"));
    f.sample.source=DATA; f.sample.vbus_mv=-1;
    CHECK(WHY(sample(&f),"data-only"));
    f.sample.source=BOTH; f.sample.vbus_mv=5000;
    f.sample.temp_verified=1; f.sample.temperature_dc=-20;
    CHECK(WHY(sample(&f),"none"));
    f.sample.no_cell=0; f.sample.vbat_mv=3900;
    f.sample.ntc=BAT_GUARD_NTC_NORMAL; f.sample.temperature_dc=230;
    CHECK(WHY(sample(&f),"cold"));

    /* A later pack fault must not erase a prior chip or rail fault. */
    for (int which=0;which<3;which++) {
        f=setup(POWER);
        f.sample.thermal=which==0; f.sample.fault=which==1; f.sample.rail_drop=which==2;
        CHECK(sample(&f).brightness_cap==8);
        f.sample.thermal=f.sample.fault=f.sample.rail_drop=0;
        f.sample.ntc=BAT_GUARD_NTC_COLD;
        CHECK(WHY(sample(&f),"cold"));
        f.sample.no_cell=1; f.sample.vbat_mv=0;
        r=sample(&f);
        CHECK(r.brightness_cap==8 && WHY(r,which==0?"hot":which==1?"charger-fault":"sag"));
        CHECK(run(&f,which==2?12:27).brightness_cap==8);
        CHECK(sample(&f).brightness_cap==100);
    }
}

int main(void)
{
    test_empty_socket_recovery();
    test_sources();
    test_droop();
    test_cell();
    test_recovery_overlap();
    test_heat();
    test_estimate_and_gaps();
    puts("Battery guard: source, sag, thermal, SOC and stale-sample checks passed.");
    return 0;
}
