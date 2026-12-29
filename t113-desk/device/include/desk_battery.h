#ifndef DSC_DESK_BATTERY_H
#define DSC_DESK_BATTERY_H
#include "cJSON.h"

typedef enum {
    DESK_BATTERY_NONE, DESK_BATTERY_UNKNOWN, DESK_BATTERY_ONLY,
    DESK_BATTERY_EXTERNAL, DESK_BATTERY_CHARGING, DESK_BATTERY_FULL,
    DESK_BATTERY_FAULT
} DeskBatteryState;
typedef enum {
    DESK_POWER_UNKNOWN, DESK_POWER_BATTERY, DESK_POWER_DATA, DESK_POWER_POWER, DESK_POWER_BOTH
} DeskPowerSource;
/* Charger identity and battery pack presence are independent on V2. */
typedef enum { DESK_CELL_UNKNOWN, DESK_CELL_PRESENT, DESK_CELL_ABSENT } DeskCellState;
#define DESK_BATTERY_TEMP_UNKNOWN (-1000)
typedef struct {
    DeskBatteryState state;
    int battery_mv, charge_mw;
    int percent, temperature_dc, charge_ma, brightness_cap;
    int brightness_effective, brightness_requested, input_mv, temp_verified;
    /* Unverified TS conversions are display-only; validity is explicit even at 0 C. */
    int temp_estimated, input_limit_ma, charge_limit_ma;
    DeskPowerSource source;
    const char *limit_reason;
    DeskCellState cell_state;
} DeskBatteryView;
/* No bus access or allocations on the rendering thread. */
DeskBatteryView desk_battery_view(void);

/* One local board worker. A headless process never claims GPIOs. */
int desk_battery_v2(void);
void desk_battery_start(void);
void desk_battery_stop(void);
cJSON *desk_battery_status(void);
/* Effective limit is independent of stored user, idle and preview levels. */
int desk_battery_cap(void);
void desk_battery_brightness(int requested, int actual);
#endif
