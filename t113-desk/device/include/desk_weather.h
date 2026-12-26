#ifndef DSC_WEATHER_H
#define DSC_WEATHER_H
#include "desk.h"
void desk_weather_init(Desk *d);
void desk_weather_close(Desk *d);
int desk_weather_tick(Desk *d);
cJSON *desk_weather_snapshot(Desk *d, int full);
int desk_weather_request(Desk *d, const cJSON *request);
#endif
