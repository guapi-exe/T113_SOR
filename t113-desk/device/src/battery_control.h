#ifndef DSC_BATTERY_CONTROL_H
#define DSC_BATTERY_CONTROL_H
#include <stdint.h>
#include "cJSON.h"
#include "desk_battery.h"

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
} BatSample;

typedef struct {
    unsigned stable;
    int applied_ma, session_limit, owns_input;
    uint64_t last_ms, step_ms, watchdog_ms, retry_ms;
} BatControl;

BatLimits bat_parse_limits(const char *text);
void bat_poll(BatControl *ctrl, const BatLimits *limits, BatBus *bus,
              uint64_t now_ms, BatSample *sample);
int bat_release(BatControl *ctrl, BatBus *bus);
DeskBatteryView bat_view(const BatSample *sample, uint64_t age_ms);
cJSON *bat_snapshot(const BatSample *sample, uint64_t age_ms);
#endif
