#ifndef DSC_ORIENTATION_H
#define DSC_ORIENTATION_H
#include <stdint.h>
typedef struct { uint64_t at; int x,y,z; } DeskAccel; /* milli-g in sensor coordinates */
typedef struct {
    DeskAccel sample;
    uint64_t since, last;
    int samples, candidate, stable, valid;
    int initialized, secondary, enabled, locked, reference, sense, saved_base, applied;
    int landscape_only, last_horizontal;
} DeskOrientation;
struct Desk;
void desk_orientation_init(struct Desk *d);
int desk_orientation_poll(struct Desk *d,uint64_t now);
int desk_orientation_feed(DeskOrientation *o,DeskAccel a);
int desk_orientation_target(const DeskOrientation *o,int mirroring,uint64_t now);
int desk_rotation(const struct Desk *d);
void desk_rotation_inverse(int deg,double *x,double *y);
#endif
