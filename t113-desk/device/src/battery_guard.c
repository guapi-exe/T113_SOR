#include "battery_guard.h"

/* Keep this policy independent of the board, cJSON and the renderer. Inputs are
 * sampled, not GPIO levels; the caller resolves which rail is actually live. */
enum { UNKNOWN, BATTERY, DATA, POWER, BOTH };
enum { SAFE_CAP=8, DATA_CAP=15, CELL_CAP=70, MAX_GAP=3500 };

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
    int t=in->temperature_dc, verified=!in->no_cell && in->temp_verified;
    if (in->ntc<0 || in->ntc>=BAT_GUARD_NTC_INVALID ||
        (verified && (t < -500 || t > 1250))) return BAT_GUARD_NTC_INVALID;
    if (in->thermal || in->ntc==BAT_GUARD_NTC_HOT ||
        (verified && (t>=450 || (previous==BAT_GUARD_NTC_HOT && t>420))))
        return BAT_GUARD_NTC_HOT;
    if ((!in->no_cell && in->ntc==BAT_GUARD_NTC_COLD) ||
        (verified && (t<=0 || (previous==BAT_GUARD_NTC_COLD && t<30))))
        return BAT_GUARD_NTC_COLD;
    if (in->ntc==BAT_GUARD_NTC_WARM ||
        (verified && (t>=400 || (previous==BAT_GUARD_NTC_WARM && t>380))))
        return BAT_GUARD_NTC_WARM;
    if ((!in->no_cell && in->ntc==BAT_GUARD_NTC_COOL) ||
        (verified && (t<=100 || (previous==BAT_GUARD_NTC_COOL && t<120))))
        return BAT_GUARD_NTC_COOL;
    return BAT_GUARD_NTC_NORMAL;
}

/* Keep independent recovery windows. A voltage dip on the last second of a
 * thermal lockout must still get its full hold, without extending a cleared
 * sensor fault forever just because the battery is also low. */
enum { REDUCED, URGENT, UNSAFE };
static void protect(BatGuardHold *holds, uint64_t now, int level, const char *reason)
{
    holds[level]=(BatGuardHold){now,reason};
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
    int absent=in->no_cell && (powered || source==DATA);
    if (!g->started || now<g->last_ms || now-g->last_ms>60000) *g=(BatGuard){0};
    if (now-g->last_ms>MAX_GAP || !in->fresh || source!=g->source)
        g->terminating=0;
    g->started=1;
    g->source=source;
    g->last_ms=now;
    for (int level=REDUCED;level<=UNSAFE;level++) {
        uint64_t duration=level==UNSAFE?30000u:15000u;
        if (now-g->hold[level].since>=duration) g->hold[level].reason=0;
        if (now-g->cell_hold[level].since>=duration) g->cell_hold[level].reason=0;
    }
    /* A missing conversion invalidates this result immediately. Do not latch
     * an unplug transient as a 30-second thermal fault. Real fault windows
     * survive missing samples and cable changes. */
    if (!in->fresh || (in->no_cell && !absent) ||
        (!absent && (in->vbat_mv<=2304 || in->vbat_mv>4851))) return out;
    if (absent) {
        /* A newly fitted pack must not inherit the previous pack's gauge. */
        g->filtered_mv=0;
        g->terminating=0;
    }
    g->low=absent?0:low_state(g->low,in->vbat_mv);
    g->warm=heat_state(g->warm,in);
    if (g->warm==BAT_GUARD_NTC_INVALID || (powered && in->vbus_mv<=0))
        protect(g->hold,now,UNSAFE,"sensor-fault");
    else if (g->warm==BAT_GUARD_NTC_HOT) protect(g->hold,now,UNSAFE,"hot");
    else if (in->fault || (!absent && in->vbat_mv>4250) || (powered && in->vbus_mv>5250))
        protect(g->hold,now,UNSAFE,"charger-fault");
    /* A change of load, normal battery discharge, or hitting the allowed
     * charging current is not evidence that the selected rail has failed. */
    if (in->rail_drop || (powered && (in->vdpm || in->vbus_mv<4800)))
        protect(g->hold,now,URGENT,"sag");
    if (g->warm==BAT_GUARD_NTC_WARM) protect(g->hold,now,REDUCED,"warm");
    if (source==BATTERY && g->low==2) protect(g->cell_hold,now,URGENT,"critical-battery");
    if (g->warm==BAT_GUARD_NTC_COLD) protect(g->cell_hold,now,UNSAFE,"cold");
    if (g->warm==BAT_GUARD_NTC_COOL) protect(g->cell_hold,now,REDUCED,"cold");
    else if (source==BATTERY && g->low) protect(g->cell_hold,now,REDUCED,"low-battery");

    /* The source is a fixed slider ceiling. No gradual increase at boot,
     * high-water mark, brightness feedback or learned per-cable ceiling. */
    int target=!known?SAFE_CAP:source==DATA?DATA_CAP:source==BATTERY?CELL_CAP:100;
    const char *reason=!known?"unknown":source==DATA?"data-only":source==BATTERY?"battery-only":"none";
    int held=0;
    for (int level=REDUCED;level<=UNSAFE;level++) {
        /* A confirmed open socket also reports COLD. Ignore only pack-bound
         * holds during absence; a quick reinsert still observes their timers.
         * Prefer independent supply faults when both were sampled together. */
        const BatGuardHold *active=&g->hold[level], *cell=&g->cell_hold[level];
        if (!absent && cell->reason && (!active->reason || cell->since>active->since)) active=cell;
        if (!active->reason) continue;
        held=1;
        int ceiling=level==REDUCED ? 20 : SAFE_CAP;
        if (ceiling<=target) { target=ceiling; reason=active->reason; }
    }
    out.brightness_cap=target;
    out.limit_reason=reason;
    out.unsafe=g->hold[UNSAFE].reason || (!absent && g->cell_hold[UNSAFE].reason);
    out.derate=!known || held || absent || g->low;
    if (!absent && in->vbat_mv<=4250) out.percent=estimate(g,now,in,powered,out.unsafe);
    else g->terminating=0;
    return out;
}
