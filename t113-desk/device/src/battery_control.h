#ifndef DSC_BATTERY_CONTROL_H
#define DSC_BATTERY_CONTROL_H
#include <stdint.h>
#include "cJSON.h"
#include "desk_battery.h"
#include "battery_guard.h"

enum { BAT_TARGET_MA = 1500, BAT_BASE_MA = 500, BAT_INPUT_MAX_MA = 1400 };
/* The limits are installation data, not preferences sent by the paired app. */
typedef struct {
    int pack_ma, source_ma, peak_ma;
} BatLimits;

typedef struct {
    void *ctx;
    int (*read)(void *ctx, unsigned reg, uint8_t *value);
    int (*write)(void *ctx, unsigned reg, uint8_t value);
    void (*delay_ms)(unsigned ms);
} BatBus;

typedef struct {
    uint8_t reg[26], history;
    int present, fresh, power, phase, vbat_mv, vbus_mv, input_ma, charge_ma;
    int input_limit, charge_limit, budget_ma;
    const char *reason;
    DeskPowerSource source;
    DeskCellState cell_state;
    int pd13, usb, temp_verified, temperature_dc, ntc, rail_drop;
    BatGuardResult guard;
    int requested, actual;
} BatSample;

typedef struct {
    unsigned stable, empty_samples;
    int inhibit_ramp;
    int applied_ma, session_limit, owns_input;
    uint64_t last_ms, step_ms, watchdog_ms, retry_ms;
} BatControl;

BatLimits bat_parse_limits(const char *text);
void bat_poll(BatControl *ctrl, const BatLimits *limits, BatBus *bus,
              uint64_t now_ms, BatSample *sample);
int bat_release(BatControl *ctrl, BatBus *bus);
int bat_power_good(BatBus *bus);
int bat_cell_temperature(unsigned ts_code);
DeskPowerSource bat_source(int fresh,int power,int pd13,int configured);
const char *bat_source_name(DeskPowerSource source);
void bat_observe(BatSample *sample, BatGuard *guard, uint64_t now,
                 int pd13,int usb,int rail_drop,int verified,int requested,int actual);
int bat_derate(BatControl *ctrl, BatBus *bus, BatSample *sample, uint64_t now);
DeskBatteryView bat_view(const BatSample *sample, uint64_t age_ms);
cJSON *bat_snapshot(const BatSample *sample, uint64_t age_ms);
#endif
