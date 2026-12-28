#include "battery_guard.h"

/* Keep this policy independent of the board, cJSON and the renderer. Inputs are
 * sampled, not GPIO levels; the caller resolves which rail is actually live. */
enum { UNKNOWN, BATTERY, DATA, POWER, BOTH };
enum { SAFE_CAP=8, DATA_CAP=35, MAX_GAP=3500 };

static int lesser(int x, int y) { return x < y ? x : y; }

/* Approximate curve for the V2 single-cell 4.20 V option. This is intentionally
 * not a fuel gauge. Do not use this value for cell protection or cut-off. */
static int voltage_percent(int mv)
{
    static const struct { int mv, pct; } curve[]={
        {3300,0}, {3450,4}, {3550,9}, {3650,18}, {3730,33}, {3800,50},
        {3900,68}, {4000,80}, {4100,91}, {4200,99}
    };
    if (mv<=curve[0].mv) return 0;
    for (unsigned k=1;k<sizeof curve/sizeof curve[0];k++) {
        if (mv>curve[k].mv) continue;
        int span=curve[k].mv-curve[k-1].mv;
        int rise=curve[k].pct-curve[k-1].pct;
        return curve[k-1].pct+((mv-curve[k-1].mv)*rise+span/2)/span;
    }
    return 99;
}

static int estimate(BatGuard *g, uint64_t now, const BatGuardInput *in, int powered, int unsafe)
{
    int mv=in->vbat_mv;
    int charging=powered && in->charging;
    /* Conservative allowance for terminal rise under charge, capped at 90 mV.
     * No discharge current sensor: do not invent a backlight-to-current ratio. */
    if (charging) mv-=in->charge_ma<0 ? 40 : lesser(in->charge_ma,1500)*60/1000;
    int done=powered && !charging && in->full && in->vbat_mv>=4100 && !unsafe;
    if (!done || !g->terminating) g->full_ms=now;
    g->terminating=done;
    int confirmed=done && now-g->full_ms>=3000;
    if (!g->filtered_mv) {
        g->filtered_mv=mv;
        g->percent=voltage_percent(mv);
        g->soc_ms=now;
    } else {
        /* First-order smoothing plus a slew limit keeps a load transient or
         * a plug/unplug from being presented as an instant loss of capacity. */
        g->filtered_mv=(g->filtered_mv*7+mv+4)/8;
        int target=confirmed?100:voltage_percent(g->filtered_mv);
        if (!confirmed && g->percent==100) g->percent=99;
        int delta=target-g->percent;
        int rise=delta>0;
        unsigned interval=rise ? (confirmed?2000:charging?10000:60000)
                               : (in->vbat_mv<=3350?2000:10000);
        if (!delta || (!confirmed && delta==1 && !charging)) g->soc_ms=now;
        else if (now-g->soc_ms>=interval) {
            g->percent+=rise?1:-1;
            g->soc_ms=now;
        }
    }
    return g->percent;
}

/* Hysteresis on actual cell voltage, independent of the filtered gauge. */
static int low_state(int previous, int mv)
{
    if (mv<=3350 || (previous==2 && mv<3480)) return 2;
    if (mv<=3550 || (previous && mv<3650)) return 1;
    return 0;
}

/* These conservative V2 software thresholds only REDUCE power. The hardware
 * JEITA/NTC flags always apply, even if no cell thermistor was confirmed.
 * A charger die in thermal regulation is not a measured cell temperature. */
static int heat_state(int previous, const BatGuardInput *in)
{
    int t=in->temperature_dc, verified=in->temp_verified;
    if (in->ntc<0 || in->ntc>=BAT_GUARD_NTC_INVALID ||
        (verified && (t < -500 || t > 1250))) return BAT_GUARD_NTC_INVALID;
    if (in->thermal || in->ntc==BAT_GUARD_NTC_HOT ||
        (verified && (t>=450 || (previous==BAT_GUARD_NTC_HOT && t>420))))
        return BAT_GUARD_NTC_HOT;
    if (in->ntc==BAT_GUARD_NTC_COLD ||
        (verified && (t<=0 || (previous==BAT_GUARD_NTC_COLD && t<30))))
        return BAT_GUARD_NTC_COLD;
    if (in->ntc==BAT_GUARD_NTC_WARM ||
        (verified && (t>=400 || (previous==BAT_GUARD_NTC_WARM && t>380))))
        return BAT_GUARD_NTC_WARM;
    if (in->ntc==BAT_GUARD_NTC_COOL ||
        (verified && (t<=100 || (previous==BAT_GUARD_NTC_COOL && t<120))))
        return BAT_GUARD_NTC_COOL;
    return BAT_GUARD_NTC_NORMAL;
}

/* A slowly decaying local high-water mark catches both one-step and multi-
 * sample collapses. Never infer the DATA socket's voltage from U73 VBUS. */
static int sag_detected(BatGuard *g, const BatGuardInput *in, int powered, unsigned elapsed)
{
    int drop=g->peak_mv-in->vbat_mv;
    int brightening=in->brightness>=0 && in->brightness<=100 && g->last_brightness>=0 &&
        in->brightness>g->last_brightness && in->requested>=in->brightness;
    g->last_brightness=in->brightness;
    int decay=(int)((elapsed*4+500)/1000);
    g->peak_mv=drop>decay?g->peak_mv-decay:in->vbat_mv;
    if (in->rail_drop || drop>=80 || (brightening && drop>=55)) return 1;
    if (!powered) return 0;
    /* IINDPM is normal when the charger draws its allowed current. Only a
     * weak rail or coincident battery droop makes that a reason to dim. */
    return in->vdpm || in->vbus_mv<4800 ||
           (in->idpm && (in->vbus_mv<4900 || drop>=55));
}

/* Keep independent recovery windows. A voltage dip on the last second of a
 * thermal lockout must still get its full hold, without extending a cleared
 * sensor fault forever just because the battery is also low. */
enum { REDUCED, URGENT, UNSAFE };
static void protect(BatGuard *g, uint64_t now, int level, const char *reason)
{
    g->hold[level].since=now;
    g->hold[level].reason=reason;
}

BatGuardResult bat_guard_update(BatGuard *g, uint64_t now, const BatGuardInput *in)
{
    BatGuardResult out={-1,SAFE_CAP,1,1,"sensor-fault"};
    if (!g) return out;
    if (!in) {
        *g=(BatGuard){0};
        return out;
    }
    int source=in->source;
    int powered=source==POWER || source==BOTH;
    int known=source>=BATTERY && source<=BOTH;
    int valid=in->fresh && in->vbat_mv>2304 && in->vbat_mv<=4851;
    int gap=g->started && (now<g->last_ms || now-g->last_ms>MAX_GAP);
    int was_data=g->source==DATA;
    if (!g->started || now<g->last_ms || now-g->last_ms>60000) *g=(BatGuard){0};
    unsigned elapsed=g->started && !gap ? (unsigned)(now-g->last_ms) : 0;
    if (!g->started || gap || !valid || source!=g->source) {
        /* A cable change must not carry a bright POWER setting straight onto
         * DATA, or let a weak DATA rail flicker into full-power battery mode. */
        g->cap=SAFE_CAP;
        g->rise_ms=now;
        g->peak_mv=0;
        g->last_brightness=-1;
        g->terminating=0;
    }
    g->started=1;
    g->source=source;
    g->last_ms=now;
    for (int level=REDUCED;level<=UNSAFE;level++) {
        if (now-g->hold[level].since>=(level==UNSAFE?30000u:15000u))
            g->hold[level].reason=0;
    }
    if (gap) protect(g,now,URGENT,"sensor-fault");
    if (in->rail_drop) protect(g,now,URGENT,"sag");
    if (!valid) {
        /* Missing samples never re-open the ramp or leave a stale percentage. */
        protect(g,now,UNSAFE,"sensor-fault");
        return out;
    }

    g->low=low_state(g->low,in->vbat_mv);
    g->warm=heat_state(g->warm,in);
    int sag=sag_detected(g,in,powered,elapsed);
    if (sag) {
        /* Once DATA has sagged, do not probe the same load repeatedly. Keep
         * the current cable session below the failed level after recovery. */
        if (source==DATA || (in->rail_drop && was_data)) {
            int ceiling=in->brightness>=12 ? lesser(20,in->brightness-4) : SAFE_CAP;
            if (!g->sag_cap || ceiling<g->sag_cap) g->sag_cap=ceiling;
        }
        g->peak_mv=in->vbat_mv;
    }
    if (g->warm==BAT_GUARD_NTC_INVALID || (powered && in->vbus_mv<=0))
        protect(g,now,UNSAFE,"sensor-fault");
    else if (g->warm==BAT_GUARD_NTC_COLD || g->warm==BAT_GUARD_NTC_HOT)
        protect(g,now,UNSAFE,g->warm==BAT_GUARD_NTC_HOT?"hot":"cold");
    else if (in->fault || in->vbat_mv>4250 || (powered && in->vbus_mv>5250))
        protect(g,now,UNSAFE,"charger-fault");
    if (g->low==2) protect(g,now,URGENT,"critical-battery");
    else if (sag) protect(g,now,URGENT,"sag");
    if (g->warm) protect(g,now,REDUCED,g->warm==BAT_GUARD_NTC_WARM?"warm":"cold");
    else if (g->low) protect(g,now,REDUCED,"low-battery");

    int target=!known ? SAFE_CAP : source==DATA ? DATA_CAP : 100;
    const char *reason=!known ? "unknown" : source==DATA ? "data-only" : "none";
    if (source!=DATA && known && !g->hold[URGENT].reason) g->sag_cap=0;
    int weak_data=source==DATA && g->sag_cap;
    if (weak_data) { target=g->sag_cap; reason="sag"; }
    int held=0;
    for (int level=REDUCED;level<=UNSAFE;level++) {
        if (!g->hold[level].reason) continue;
        held=1;
        int ceiling=level==REDUCED ? 20 : SAFE_CAP;
        if (ceiling<=target) { target=ceiling; reason=g->hold[level].reason; }
    }
    if (g->cap>=target) {
        g->cap=target;
        g->rise_ms=now;
    } else if (now-g->rise_ms>=1000) {
        /* Never catch up several missed steps in one PWM write. */
        int step=held || weak_data ? 1 : source==DATA ? 2 : 5;
        g->cap=lesser(target,g->cap+step);
        g->rise_ms=now;
    }
    if (g->cap<target && !held && !weak_data) reason="startup";
    out.brightness_cap=g->cap;
    out.limit_reason=reason;
    out.unsafe=g->hold[UNSAFE].reason!=0;
    out.derate=!known || held || weak_data;
    if (in->vbat_mv<=4250) out.percent=estimate(g,now,in,powered,out.unsafe);
    else g->terminating=0;
    return out;
}
