#ifndef DSC_TIME_ZONES_H
#define DSC_TIME_ZONES_H
#include <stdint.h>

typedef struct {const char *id,*city,*country;unsigned rule;} DeskZone;
const DeskZone *desk_zone_find(const char *id);
int desk_zone_offset(const DeskZone *zone,int64_t utc_seconds);
void desk_zone_suffix(int offset,char result[8]);
/* Resolve local civil seconds to the first real future occurrence. */
int64_t desk_zone_future(const DeskZone *zone,int64_t local_seconds,int64_t after);
/* Boundaries surrounding current time, for localizing optional usage-card timestamps. */
int desk_zone_window(const DeskZone *zone,int64_t utc_seconds,int *pairs,int capacity);
int desk_zone_group_count(void);
const char *desk_zone_group(int group);
int desk_zone_count(int group);
const DeskZone *desk_zone_item(int group,int index);
#endif
