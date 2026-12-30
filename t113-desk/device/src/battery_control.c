#include "battery_control.h"
#include <string.h>
#include <math.h>

/* SGM41542S, July 2025, register tables 00, 01, 02, 08-0B and 11-19.
 * No write interface is exposed through HTTP. Never write VREG, ILIM,
 * JEITA, the charge enable bit, timer configuration or DP/DM controls. */
enum { INPUT=0x00, CTRL=0x01, ICHG=0x02, VREG=0x04, TIMER=0x05,
       ILIM=0x06, BATFET=0x07, STATUS=0x08, FAULT=0x09, DPM=0x0a, PART=0x0b,
       JEITA=0x0d, ADC=0x11, DETECT=0x12, VBAT=0x13, VSYS=0x14, TS=0x15, VBUS=0x16,
       IBAT=0x17, IBUS=0x18, DISABLE=0x19 };

static int min_i(int a,int b) { return a < b ? a : b; }
static int number(cJSON *root,const char *name,int low,int high)
{
    cJSON *v=cJSON_GetObjectItemCaseSensitive(root,name);
    if (!cJSON_IsNumber(v) || v->valuedouble!=v->valueint ||
        v->valueint<low || v->valueint>high) return 0;
    return v->valueint;
}

BatLimits bat_parse_limits(const char *text)
{
    BatLimits out={0};
    if (!text) return out;
    cJSON *root=cJSON_ParseWithOpts(text,NULL,1);
    if (cJSON_IsObject(root) && cJSON_GetArraySize(root)==6 &&
        cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root,"qualified1S4200")) &&
        cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root,"cellNtc10kB3950")) &&
        cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(root,"fixed5vSupply"))) {
        int pack=number(root,"packContinuousChargeMa",1650,10000);
        int source=number(root,"supplyMa",1000,3000);
        int peak=number(root,"systemPeakMa",1,3000);
        if (pack && source && peak && source>peak) {
            out.pack_ma=pack; out.source_ma=source; out.peak_ma=peak;
        }
    }
    cJSON_Delete(root);
    return out;
}

static int rd(BatBus *b,unsigned r,uint8_t *out) { return b->read(b->ctx,r,out); }
static int identified(BatBus *b)
{
    uint8_t a,z;
    return rd(b,PART,&a) && (a&0xfc)==0x54 && rd(b,PART,&z) && a==z;
}

/* Only touch the requested bits. A reduced limit from another owner must
 * never be raised by a stale read/modify/write or by the fallback path. */
static int limit(BatBus *b,unsigned r,uint8_t expected,int code)
{
    uint8_t before,check,mask=(r==INPUT?0x3f:0x7f);
    if (!rd(b,r,&before) || before!=expected) return 0;
    uint8_t value=(uint8_t)((before&~mask)|code);
    if (value==before) return 1;
    return b->write(b->ctx,r,value) && rd(b,r,&check) && check==value;
}

static int lower(BatBus *b,uint8_t *value)
{
    uint8_t current;
    if (!rd(b,INPUT,&current)) return 0;
    if ((current&63)>4) {
        if (!limit(b,INPUT,current,4)) return 0;
        current=(uint8_t)((current&0xc0)|4);
    }
    *value=current;
    return 1;
}

int bat_release(BatControl *c,BatBus *b)
{
    uint8_t input;
    if (c->owns_input && (!identified(b) || !lower(b,&input))) return 0;
    *c=(BatControl){0};
    return 1;
}

static int open_socket_signals(const BatSample *s)
{
    const uint8_t *r=s->reg;
    return s->power && s->phase==0 && !r[IBAT] && r[TS]==0x7f &&
        (r[FAULT]&7)==5 && r[VSYS]>=90 && r[VSYS]<=210;
}

static int quiet_socket(const BatSample *s)
{
    return open_socket_signals(s) && s->reg[FAULT]==5 && (s->history==5 || !s->history) &&
        !(s->reg[STATUS]&2) && !(s->reg[DPM]&0x44) && s->vbus_mv>=4800 &&
        s->vbus_mv<=5250 && s->vbat_mv<=4250;
}

static int acquire(BatBus *b,BatSample *s)
{
    uint8_t *r=s->reg, end, ctl;
    const uint8_t regs[]={STATUS,INPUT,CTRL,ICHG,VREG,TIMER,ILIM,BATFET,JEITA,DETECT,ADC,DISABLE};
    for (unsigned i=0;i<sizeof(regs);i++)
        if (!rd(b,regs[i],&r[regs[i]])) return 0;
    if (r[DISABLE]!=0 || r[ADC]!=0x80 || !b->write(b->ctx,ADC,0xa0)) return 0;
    for (int n=0;n<15;n++) {
        b->delay_ms(n?2:10);
        if (!rd(b,ADC,&ctl)) return 0;
        if (ctl==0x80) break;
        if (ctl!=0xa0 || n==14) return 0;
    }
    for (unsigned i=VBAT;i<=IBUS;i++) if (!rd(b,i,&r[i])) return 0;
    if (!rd(b,FAULT,&s->history) || !rd(b,FAULT,&r[FAULT]) ||
        !rd(b,DPM,&r[DPM]) || !rd(b,STATUS,&end) || end!=r[STATUS] ||
        !rd(b,PART,&r[PART]) || (r[PART]&0xfc)!=0x54) return 0;
    unsigned source=end>>5;
    s->power=(source && source!=4 && source!=7 && (end&4) && (r[DPM]&128));
    s->phase=(end>>3)&3;
    if (s->power && (!r[VBUS] || r[IBUS]>132)) return 0;
    /* V2 open socket signature captured on POWER. A TS fault or a low
     * battery reading alone must never be treated as a missing pack.
     * Require a live SYS rail and qualify on a second complete sample. */
    if (!r[VBAT] && open_socket_signals(s)) {
        s->cell_state=DESK_CELL_ABSENT;
    } else {
        if (!r[VBAT] || r[VBAT]>232) return 0;
        /* TS and VBAT are different channels. An unavailable TS conversion
         * still inhibits charge and brightness, but does not erase VBAT. */
        s->cell_state=DESK_CELL_PRESENT;
        s->vbat_mv=2304+(1098*r[VBAT]+50)/100;
    }
    if (s->power) {
        s->vbus_mv=2600+50*r[VBUS];
        s->input_ma=(251*r[IBUS]+5)/10;
        if (s->phase==1 || s->phase==2) s->charge_ma=(251*r[IBAT]+5)/10;
    }
    s->fresh=1;
    return 1;
}

/* A POWER unplug need not change PD13 if DATA is still attached. Poll
 * read-only REG08 between slow ADC samples, never clear latched REG09. */
int bat_power_good(BatBus *b)
{
    uint8_t value;
    if (!rd(b,STATUS,&value)) return 0;
    unsigned src=value>>5;
    return src && src!=4 && src!=7 && (value&4);
}

static void reset_ramp(BatControl *c)
{
    c->applied_ma=0; c->stable=0; c->step_ms=0; c->watchdog_ms=0;
}

static void backoff(BatControl *c,BatBus *b,BatSample *s,const char *reason)
{
    reset_ramp(c);
    s->reason=reason;
    if (!s->present) return;
    if (!c->owns_input && s->fresh && (!s->power || s->input_limit<=BAT_BASE_MA)) return;
    if (!identified(b) || !lower(b,&s->reg[INPUT])) {
        s->fresh=0; s->reason="input-limit-unconfirmed";
        c->owns_input=1;
        return;
    }
    c->owns_input=0;
    s->input_limit=100+100*(s->reg[INPUT]&63);
}

/* Keep a margin for the rest of the board, including backlight and amplifier.
 * REG02 is watchdog-resettable whereas REG00 may survive. Limit input even if
 * a stalled CPU loses the programmed battery-side cap. The second cap assumes
 * 5.25 V, 100% conversion and 100 mV battery headroom, not optimistic efficiency. */
static int budget(const BatLimits *l,int mv)
{
    if (l->pack_ma<1650 || l->source_ma<1000 || l->source_ma>3000 ||
        l->peak_ma<=0 || l->peak_ma>=l->source_ma) return 0;
    int available=l->source_ma-l->peak_ma-200;
    int battery=min_i(l->pack_ma-100,1800)*(mv-100)/5250;
    int cap=min_i(min_i(available,battery),BAT_INPUT_MAX_MA);
    return cap>0?cap/100*100:0;
}

static int watchdog(BatBus *b)
{
    uint8_t ctl;
    if (!rd(b,CTRL,&ctl) || (ctl&0x30)!=0x10) return 0;
    return b->write(b->ctx,CTRL,(uint8_t)(ctl|0x40));
}

void bat_poll(BatControl *c,const BatLimits *l,BatBus *b,uint64_t now,BatSample *s)
{
    uint8_t *r=s->reg;
    *s=(BatSample){0};
    int gap=(!c->last_ms || now<=c->last_ms || now-c->last_ms>3500);
    c->last_ms=now;
    unsigned previous_empty=gap?0:c->empty_samples;
    c->empty_samples=0;
    if (!identified(b)) {
        reset_ramp(c);
        s->reason=c->owns_input?"input-limit-unconfirmed":"no-chip";
        return;
    }
    s->present=1;
    if (!acquire(b,s)) { backoff(c,b,s,"unstable-sample"); return; }
    /* A previously empty VBAT node can give a single nonzero conversion.
     * Resolve it here, before publishing a false pack or dimming the backlight.
     * Two NEW complete, clean empty readings are required. A persistent VBAT
     * or any independent fault still goes through the normal protection path. */
    if (previous_empty==2 && s->cell_state==DESK_CELL_PRESENT && quiet_socket(s)) {
        previous_empty=0;
        for (int i=0;i<2;i++) {
            BatSample retry={.present=1};
            b->delay_ms(20);
            if (!acquire(b,&retry)) {
                *s=retry;
                backoff(c,b,s,"unstable-sample");
                return;
            }
            *s=retry;
            if (s->cell_state!=DESK_CELL_ABSENT || !quiet_socket(s)) break;
            previous_empty++;
        }
        c->inhibit_ramp=1;
    }
    /* After POWER is unplugged REGN runs only during a conversion. Give a
     * saturated TS channel one more one-shot before latching a thermal fault.
     * Never discard a latched/live fault, VBUS transition or damaged sample. */
    if (!s->power && (!r[TS] || r[TS]>=111) && !s->history && !r[FAULT] &&
        !(r[STATUS]&2) && !(r[DPM]&4) && s->vbat_mv>3550 && s->vbat_mv<=4250) {
        BatSample retry={.present=1};
        b->delay_ms(20);
        if (acquire(b,&retry)) {
            *s=retry;
            if (s->power) c->inhibit_ramp=1;
        }
    }
    s->input_limit=100+100*min_i(32,r[INPUT]&63);
    s->charge_limit=60*min_i(85,r[ICHG]&127);
    if (s->cell_state==DESK_CELL_ABSENT) {
        c->empty_samples=previous_empty?2:1;
        if (!previous_empty) {
            s->cell_state=DESK_CELL_UNKNOWN;
            s->fresh=0;
        }
        backoff(c,b,s,previous_empty?"no-battery":"checking-battery");
        return;
    }
    s->budget_ma=budget(l,s->vbat_mv);
    if (!s->power) {
        c->retry_ms=0; c->session_limit=0;
        backoff(c,b,s,"no-power"); return;
    }
    if ((r[FAULT]&0x7f) || (s->history&0x7f) || (r[STATUS]&2) ||
        (r[DPM]&4) || r[TS]<32 || r[TS]>75 || s->charge_ma>1620) {
        c->retry_ms=now+30000;
        backoff(c,b,s,"thermal-or-fault"); return;
    }
    /* The dedicated V2 port has no DP/DM. A USB host or any other
     * unexpected detection result invalidates the fixed-supply premise. */
    if ((r[STATUS]>>5)!=5 || r[JEITA]!=1 || (r[BATFET]&0xa0) ||
        (r[CTRL]&0x30)!=0x10 || (r[ILIM]&0x80)==0 || (r[TIMER]&0xb8)!=0x98 ||
        (r[VREG]&0xfe)!=0x8c || (r[DETECT]&12)!=4 || s->input_limit<BAT_BASE_MA ||
        s->charge_limit<BAT_TARGET_MA) {
        backoff(c,b,s,"charger-settings"); return;
    }
    /* REG02 resets to 2.04 A at power-up or watchdog expiry. A downward
     * clamp is independent of permission to raise the REG00 input limit.
     * Recheck cable, part and register before writing; never raise a lower
     * limit. Any loss of a previously active clamp restarts qualification. */
    if (s->charge_limit>BAT_TARGET_MA) {
        uint8_t status;
        if (!identified(b) || !rd(b,STATUS,&status) || status!=r[STATUS] ||
            !limit(b,ICHG,r[ICHG],BAT_TARGET_MA/60)) {
            s->fresh=0; backoff(c,b,s,"charge-limit-io"); return;
        }
        r[ICHG]=(uint8_t)((r[ICHG]&0x80)|(BAT_TARGET_MA/60));
        s->charge_limit=BAT_TARGET_MA;
        if (c->applied_ma || c->owns_input) { backoff(c,b,s,"recheck"); return; }
    }
    if (c->inhibit_ramp) { backoff(c,b,s,"energy-guard"); return; }
    if (!l->pack_ma) { backoff(c,b,s,"unverified-pack-or-source"); return; }
    if (s->phase!=2 || s->vbat_mv<3300 || s->vbat_mv>4240) {
        backoff(c,b,s,"not-fast-charge"); return;
    }
    if (!s->input_ma || !s->charge_ma || s->input_ma>s->input_limit+100) {
        backoff(c,b,s,"current-mismatch"); return;
    }
    if (s->vbus_mv<4850 || s->vbus_mv>5250 || (r[DPM]&64)) {
        /* A weak source never sees the same failing step twice per session. */
        c->session_limit=s->input_limit>700?s->input_limit-200:BAT_BASE_MA;
        c->retry_ms=now+15000;
        backoff(c,b,s,"supply-voltage"); return;
    }
    if (c->session_limit) s->budget_ma=min_i(c->session_limit,s->budget_ma);
    if (s->budget_ma<=BAT_BASE_MA) { backoff(c,b,s,"power-budget"); return; }
    if (now<c->retry_ms) { backoff(c,b,s,"cooldown"); return; }
    if (gap || ((s->history|r[FAULT])&0x80) || s->input_limit>s->budget_ma ||
        (c->applied_ma && (s->input_limit!=c->applied_ma || s->charge_limit!=BAT_TARGET_MA)) ||
        (!c->applied_ma && s->input_limit>BAT_BASE_MA)) {
        backoff(c,b,s,"recheck"); return;
    }
    if (c->stable<3) ++c->stable;
    if (c->stable<3) { s->reason="stabilizing"; return; }
    if (!c->watchdog_ms || now-c->watchdog_ms>=10000) {
        if (!watchdog(b)) { backoff(c,b,s,"watchdog-io"); return; }
        c->watchdog_ms=now;
    }
    if (!c->applied_ma) { c->applied_ma=s->input_limit; c->step_ms=now; }
    if ((r[DPM]&16) || s->vbat_mv>=4150) { s->reason="taper"; return; }
    if (s->charge_ma>=BAT_TARGET_MA-50 || s->input_limit>=s->budget_ma) {
        s->reason=s->charge_ma>=BAT_TARGET_MA-50?"at-target":"power-budget"; return;
    }
    if (!(r[DPM]&32)) { s->reason="below-limit"; return; }
    if (now-c->step_ms<2000) { s->reason="ramping"; return; }
    uint8_t check;
    if (!identified(b) || !rd(b,STATUS,&check) || check!=r[STATUS] ||
        !rd(b,ICHG,&check) || (check&127)!=BAT_TARGET_MA/60 ||
        !rd(b,FAULT,&check) || check || !rd(b,DPM,&check) || (check&0xf4)!=0xa0) {
        backoff(c,b,s,"recheck"); return;
    }
    int next=s->input_limit+100;
    c->owns_input=1;
    if (!limit(b,INPUT,r[INPUT],next/100-1)) {
        backoff(c,b,s,"input-limit-io"); return;
    }
    c->applied_ma=s->input_limit=next;
    c->step_ms=now; s->reason="ramping";
}

static int is_fresh(const BatSample *s,uint64_t age)
{
    return s->fresh && age<=3500;
}

static int charging(const BatSample *s)
{
    return s->power && (s->phase==1 || s->phase==2);
}

static int charge_mw(const BatSample *s)
{
    return (s->vbat_mv*251*s->reg[IBAT]+5000)/10000;
}

/* V2 R74=9.1k to REGN, R75=220k parallel to the pack thermistor.
 * Conversion estimates the probe, not its contact with the cell. The
 * saturated ends of the TS ADC are not temperatures. */
int bat_cell_temperature(unsigned code)
{
    if (!code || code>=111) return DESK_BATTERY_TEMP_UNKNOWN;
    double t=(21000.0+543.0*code)/100000.0;
    double conductance=(1.0-t)/(9100.0*t)-1.0/220000.0;
    if (conductance<=0) return DESK_BATTERY_TEMP_UNKNOWN;
    double celsius=1.0/(1.0/298.15+log(1.0/(10000.0*conductance))/3950.0)-273.15;
    if (!isfinite(celsius) || celsius < -50 || celsius>125) return DESK_BATTERY_TEMP_UNKNOWN;
    return (int)lround(celsius*10.0);
}

/* PD13 is U76 ST inverted by Q2; low means direct input was selected.
 * U73 sees POWER, not the raw DATA rail. A configured host is affirmative
 * evidence only: a charge-only cable has no USB enumeration. */
DeskPowerSource bat_source(int fresh,int power,int pd13,int configured)
{
    if (!fresh || (pd13!=0 && pd13!=1)) return DESK_POWER_UNKNOWN;
    if (power) return configured==1?DESK_POWER_BOTH:DESK_POWER_POWER;
    if (!pd13) return DESK_POWER_DATA;
    /* The UDC may still report configured after the host was disconnected.
     * When POWER is gone, the live mux takes precedence over enumeration. */
    return DESK_POWER_BATTERY;
}

const char *bat_source_name(DeskPowerSource source)
{
    static const char *const names[]={"unknown","battery","data","power","both"};
    return (unsigned)source<sizeof names/sizeof *names?names[source]:names[0];
}

static int ntc_state(int code)
{
    static const int states[]={BAT_GUARD_NTC_NORMAL,BAT_GUARD_NTC_INVALID,
        BAT_GUARD_NTC_WARM,BAT_GUARD_NTC_COOL,BAT_GUARD_NTC_INVALID,
        BAT_GUARD_NTC_COLD,BAT_GUARD_NTC_HOT,BAT_GUARD_NTC_INVALID};
    return states[code&7];
}

void bat_observe(BatSample *s,BatGuard *g,uint64_t now,int pd13,int usb,int rail_drop,
                 int verified,int requested,int actual)
{
    s->pd13=pd13; s->usb=usb; s->rail_drop=rail_drop;
    s->requested=requested; s->actual=actual;
    s->source=bat_source(s->fresh,s->power,pd13,usb);
    int absent=s->cell_state==DESK_CELL_ABSENT;
    s->ntc=absent?BAT_GUARD_NTC_NORMAL:ntc_state(s->reg[FAULT]);
    s->temperature_dc=s->fresh && !absent && s->ntc!=BAT_GUARD_NTC_INVALID ?
        bat_cell_temperature(s->reg[TS]) : DESK_BATTERY_TEMP_UNKNOWN;
    s->temp_verified=verified && s->temperature_dc!=DESK_BATTERY_TEMP_UNKNOWN;
    /* Read latched and live fault codes separately: ORing two different
     * NTC codes would create a third, unrelated status. */
    int ntc=s->ntc,previous=ntc_state(s->history);
    /* Only the open-socket COLD indication is expected without a cell.
     * Retain independent latched faults, thermal regulation and VBUS checks. */
    if (absent && previous==BAT_GUARD_NTC_COLD) previous=BAT_GUARD_NTC_NORMAL;
    if (!ntc || (ntc<BAT_GUARD_NTC_COLD && previous>=BAT_GUARD_NTC_COLD)) ntc=previous;
    if (s->fresh && !absent && (!s->reg[TS] || s->reg[TS]>=111)) {
        s->ntc=BAT_GUARD_NTC_INVALID;
        if (ntc<BAT_GUARD_NTC_COLD) ntc=BAT_GUARD_NTC_INVALID;
    }
    BatGuardInput in={
        .source=s->source,.fresh=s->fresh,.vbat_mv=s->vbat_mv,
        .vbus_mv=s->power?s->vbus_mv:-1,.charging=charging(s),
        .full=s->power && s->phase==3,.charge_ma=charging(s)?s->charge_ma:-1,
        .temperature_dc=s->temp_verified?s->temperature_dc:DESK_BATTERY_TEMP_UNKNOWN,
        .temp_verified=s->temp_verified,
        .thermal=!!(s->reg[STATUS]&2),.vdpm=s->power && (s->reg[DPM]&64),
        .no_cell=absent,.ntc=ntc,
        .fault=!!(((s->reg[FAULT]|s->history)&0x78) || (s->reg[DPM]&4) || s->charge_ma>1620),
        .rail_drop=rail_drop || (s->power && pd13==1)
    };
    s->guard=bat_guard_update(g,now,&in);
}

/* The guard can veto a ramp and reduce the current, never grant a ramp.
 * REG01 CHG_CONFIG, JEITA and all hardware cutoffs remain hardware owned. */
int bat_derate(BatControl *c,BatBus *bus,BatSample *s,uint64_t now)
{
    c->inhibit_ramp=s->guard.derate || s->guard.unsafe;
    if (!c->inhibit_ramp || !s->fresh || !s->power) return 1;
    if (c->retry_ms<now+3000) c->retry_ms=now+3000;
    if (s->input_limit<=BAT_BASE_MA && !c->owns_input) return 1;
    backoff(c,bus,s,"energy-guard");
    return s->fresh;
}

DeskBatteryView bat_view(const BatSample *s,uint64_t age)
{
    DeskBatteryView v={.charge_mw=-1,.percent=-1,.temperature_dc=DESK_BATTERY_TEMP_UNKNOWN,.charge_ma=-1,
        .input_mv=-1,.brightness_cap=8,.brightness_effective=-1,.brightness_requested=-1,
        .limit_reason="startup"};
    if (s->guard.limit_reason) {
        v.brightness_requested=s->requested;
        v.limit_reason="sensor-fault";
    }
    if (!is_fresh(s,age)) {
        if (s->reason || s->present) v.state=DESK_BATTERY_UNKNOWN;
        return v;
    }
    v.cell_state=s->cell_state;
    v.battery_mv=s->vbat_mv;
    v.source=s->source;
    if (s->guard.limit_reason) {
        v.brightness_effective=s->actual;
        v.brightness_cap=s->guard.brightness_cap;
        v.limit_reason=s->guard.limit_reason;
        v.temp_verified=s->temp_verified && s->temperature_dc!=DESK_BATTERY_TEMP_UNKNOWN;
        v.temperature_dc=s->temperature_dc;
        v.temp_estimated=!v.temp_verified && s->temperature_dc!=DESK_BATTERY_TEMP_UNKNOWN;
        if (s->power) { v.input_limit_ma=s->input_limit; v.charge_limit_ma=s->charge_limit; }
        v.percent=s->guard.percent;
    }
    if (s->power) v.input_mv=s->vbus_mv;
    if (s->cell_state==DESK_CELL_ABSENT)
        v.state=(s->reg[FAULT]&0x78) || s->guard.unsafe ? DESK_BATTERY_FAULT : DESK_BATTERY_EXTERNAL;
    else if (s->reg[FAULT]&0x7f) v.state=DESK_BATTERY_FAULT;
    else if (!s->power) v.state=s->source==DESK_POWER_DATA?DESK_BATTERY_EXTERNAL:
        (s->guard.limit_reason && s->source==DESK_POWER_UNKNOWN?DESK_BATTERY_UNKNOWN:DESK_BATTERY_ONLY);
    else if (charging(s)) {
        v.state=DESK_BATTERY_CHARGING;
        v.charge_ma=s->charge_ma;
        v.charge_mw=charge_mw(s);
    } else v.state=s->phase==3?DESK_BATTERY_FULL:DESK_BATTERY_EXTERNAL;
    return v;
}

cJSON *bat_snapshot(const BatSample *s,uint64_t age)
{
    cJSON *out=cJSON_CreateObject();
    if (!out) return NULL;
    int fresh=is_fresh(s,age);
    if (s->present || s->reason) {
        cJSON_AddStringToObject(out,"mode","high-power");
        cJSON_AddNumberToObject(out,"targetChargeMa",BAT_TARGET_MA);
    }
    DeskBatteryView v=bat_view(s,age);
    cJSON_AddStringToObject(out,"cellState",v.cell_state==DESK_CELL_PRESENT?"present":
        v.cell_state==DESK_CELL_ABSENT?"absent":"unknown");
    cJSON_AddBoolToObject(out,"present",s->present);
    cJSON_AddBoolToObject(out,"fresh",fresh);
    cJSON_AddStringToObject(out,"reason",s->fresh && !fresh?"stale":(s->reason?s->reason:"not-fitted"));
    if (s->present || s->reason) {
        cJSON_AddStringToObject(out,"source",bat_source_name(v.source));
        cJSON_AddNumberToObject(out,"brightnessCap",v.brightness_cap);
        cJSON_AddStringToObject(out,"limitReason",v.limit_reason);
        if (v.brightness_requested>=0) cJSON_AddNumberToObject(out,"requestedBrightness",v.brightness_requested);
        if (v.brightness_effective>=0) cJSON_AddNumberToObject(out,"effectiveBrightness",v.brightness_effective);
        if (v.percent>=0) {
            cJSON_AddNumberToObject(out,"batteryPercent",v.percent);
            cJSON_AddStringToObject(out,"estimateMethod","terminal-voltage");
        }
        cJSON_AddBoolToObject(out,"temperatureVerified",v.temp_verified);
        if (v.temp_verified) cJSON_AddNumberToObject(out,"batteryTemperatureC",v.temperature_dc/10.0);
        else if (v.temp_estimated) cJSON_AddNumberToObject(out,"ntcEstimatedC",v.temperature_dc/10.0);
        if (fresh && s->guard.limit_reason) {
            static const char *const ntc[]={"normal","cool","warm","cold","hot","invalid"};
            if (v.cell_state!=DESK_CELL_ABSENT) cJSON_AddStringToObject(out,"ntcStatus",ntc[s->ntc]);
            cJSON_AddBoolToObject(out,"thermalRegulation",s->reg[STATUS]&2);
            cJSON_AddBoolToObject(out,"voltageLimited",s->power && (s->reg[DPM]&64));
            cJSON_AddBoolToObject(out,"powerRestricted",s->guard.derate);
            cJSON_AddBoolToObject(out,"safetyAlert",s->guard.unsafe);
            if (s->pd13>=0) cJSON_AddBoolToObject(out,"directSupply",!s->pd13);
            if (s->usb>=0) cJSON_AddBoolToObject(out,"usbConfigured",s->usb);
        }
    }
    if (!fresh) return out;
    cJSON_AddNumberToObject(out,"ageMs",(double)age);
    cJSON_AddBoolToObject(out,"powerConnected",s->power);
    cJSON_AddBoolToObject(out,"charging",charging(s));
    cJSON_AddBoolToObject(out,"chargeComplete",s->power && s->phase==3);
    if (v.cell_state!=DESK_CELL_ABSENT) cJSON_AddNumberToObject(out,"batteryMv",s->vbat_mv);
    cJSON_AddNumberToObject(out,"tsCode",s->reg[TS]);
    cJSON_AddNumberToObject(out,"fault",s->reg[FAULT]);
    cJSON_AddNumberToObject(out,"latchedFault",s->history);
    cJSON_AddNumberToObject(out,"inputLimitMa",s->input_limit);
    cJSON_AddNumberToObject(out,"chargeLimitMa",s->charge_limit);
    cJSON_AddNumberToObject(out,"qualifiedInputBudgetMa",s->budget_ma);
    if (s->power) {
        cJSON_AddBoolToObject(out,"inputLimited",s->reg[DPM]&32);
        cJSON_AddNumberToObject(out,"inputMv",s->vbus_mv);
        cJSON_AddNumberToObject(out,"inputMa",s->input_ma);
        cJSON_AddNumberToObject(out,"inputMw",(s->vbus_mv*251*s->reg[IBUS]+5000)/10000);
        if (s->phase==1 || s->phase==2) {
            cJSON_AddNumberToObject(out,"chargeMa",s->charge_ma);
            cJSON_AddNumberToObject(out,"chargeMw",charge_mw(s));
        }
    }
    return out;
}
