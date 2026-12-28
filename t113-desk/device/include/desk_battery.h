#ifndef DSC_DESK_BATTERY_H
#define DSC_DESK_BATTERY_H
#include "cJSON.h"

typedef enum {
    DESK_BATTERY_NONE, DESK_BATTERY_UNKNOWN, DESK_BATTERY_ONLY,
    DESK_BATTERY_EXTERNAL, DESK_BATTERY_CHARGING, DESK_BATTERY_FULL,
    DESK_BATTERY_FAULT
} DeskBatteryState;
typedef struct {
    DeskBatteryState state;
    int battery_mv, charge_mw;
} DeskBatteryView;
/* No bus access or allocations on the rendering thread. */
DeskBatteryView desk_battery_view(void);

/* One local board worker. A headless process never claims GPIOs. */
int desk_battery_v2(void);
void desk_battery_start(void);
void desk_battery_stop(void);
cJSON *desk_battery_status(void);
#endif
