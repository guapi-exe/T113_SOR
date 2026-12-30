#ifndef DSC_BATTERY_GUARD_H
#define DSC_BATTERY_GUARD_H

#include <stdint.h>

/* No I/O or global state. One zero-initialized guard per battery assembly.
 * These are normalized inputs, NOT the SGM41542S register encodings. */
enum {
    BAT_GUARD_NTC_NORMAL, BAT_GUARD_NTC_COOL, BAT_GUARD_NTC_WARM,
    BAT_GUARD_NTC_COLD, BAT_GUARD_NTC_HOT, BAT_GUARD_NTC_INVALID
};

typedef struct {
    int source;                   /* DeskPowerSource: unknown/battery/DATA/POWER/both */
    int fresh;                    /* current, coherent register and ADC snapshot */
    int vbat_mv, vbus_mv;         /* VBUS only measures the POWER path; -1 unavailable */
    int charging, full, charge_ma; /* full means hardware termination, not high voltage */
    int temperature_dc, temp_verified; /* tenths C; -1000 unknown, verified cell NTC only */
    int thermal, vdpm, fault, ntc;
    int no_cell;                  /* confirmed empty pack socket with direct supply */
    int rail_drop;                /* failed direct supply, not a normal unplug */
} BatGuardInput;

typedef struct {
    int percent;                  /* estimated from terminal voltage, -1 unavailable */
    int brightness_cap;           /* ceiling only; never a request to raise brightness */
    int derate;                   /* inhibit fast-charge ramp, ask for conservative input */
    int unsafe;                   /* serious fault; not a claim that charging stopped */
    const char *limit_reason;
} BatGuardResult;

typedef struct {
    uint64_t since;
    const char *reason;
} BatGuardHold;

typedef struct {
    uint64_t last_ms, soc_ms, full_ms;
    int started, source;
    int low, warm;
    int filtered_mv, percent, terminating;
    /* A missing pack cannot lift a rail or charger protection window. */
    BatGuardHold hold[3], cell_hold[3];
} BatGuard;

/* Call from the sampling worker at ~1 s intervals with monotonic milliseconds.
 * Apply min(requested, brightness_cap) at every output, and default to 8%
 * if the worker's result is missing or older than 3.5 seconds. */
BatGuardResult bat_guard_update(BatGuard *guard, uint64_t now_ms, const BatGuardInput *input);

#endif
