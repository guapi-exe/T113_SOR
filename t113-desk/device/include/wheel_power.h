#ifndef DSC_WHEEL_POWER_H
#define DSC_WHEEL_POWER_H
#include <stdint.h>
/* Active-low switch. Decide Back on release, so a 3s hold never performs
 * two actions. An already-held switch on ownership transfer must go up first. */
enum { WHEEL_NONE, WHEEL_CLICK, WHEEL_BACK, WHEEL_STANDBY };
typedef struct { int raw,stable,armed; uint64_t changed,down; } WheelSwitch;
static inline int wheel_sample(WheelSwitch *s,int high,uint64_t now){
    if(high!=s->raw){s->raw=high;s->changed=now;}
    if(now-s->changed<25)return WHEEL_NONE;
    if(high!=s->stable){
        s->stable=high;
        if(!high){s->down=now;return WHEEL_NONE;}
        if(!s->armed){s->armed=1;return WHEEL_NONE;}
        uint64_t held=now-s->down;
        return held>=3000?WHEEL_STANDBY:held>=700?WHEEL_BACK:WHEEL_CLICK;
    }
    if(!high&&s->armed&&now-s->down>=3000){s->armed=0;return WHEEL_STANDBY;}
    return WHEEL_NONE;
}
#endif
