#ifndef DSC_NATIVE_PACE_H
#define DSC_NATIVE_PACE_H
#include <stdint.h>

/* Monotonic microseconds. Keep submission a little past the scan boundary,
 * with the rest of that refresh available to absorb decode and IRQ jitter.
 * Picture lifetime is a separate fence, never derived from these estimates. */
enum { NATIVE_STEP_US=16667, NATIVE_PHASE_US=2200, NATIVE_FLOOR_US=13500 };
struct native_pace {
    int64_t last, due, edge;
    int period;
};

static inline int native_edge(struct native_pace *p,int64_t stamp,int64_t now){
    if(!p->period)p->period=NATIVE_STEP_US;
    if(stamp<=p->edge||stamp>now+1000||stamp<now-2*NATIVE_STEP_US)return 0;
    int64_t d=stamp-p->edge;
    if(p->edge&&d>=16000&&d<=17350)p->period=(p->period*7+(int)d+4)/8;
    p->edge=stamp;
    return 1;
}

static inline int64_t native_deadline(struct native_pace *p,int64_t now){
    if(!p->last||now-p->last>=2*NATIVE_STEP_US){p->due=0;return 0;}
    int64_t t=p->due;
    if(p->edge&&now-p->edge<2*NATIVE_STEP_US){
        /* The first scan boundary following the last successful commit.
         * A slow decoder may already have passed it: never wait a whole
         * extra refresh in that case. */
        int64_t offset=(p->edge-p->last)%p->period;
        if(offset<=0)offset+=p->period;
        t=p->last+offset+NATIVE_PHASE_US;
    }
    if(t<p->last+NATIVE_FLOOR_US)t=p->last+NATIVE_FLOOR_US;
    if(t>p->last+NATIVE_STEP_US+NATIVE_PHASE_US)t=p->last+NATIVE_STEP_US+NATIVE_PHASE_US;
    p->due=t;
    return t>now?t:0;
}
static inline void native_committed(struct native_pace *p,int64_t now){
    /* A timer wakeup overshoot must not shift the entire stream. Cap the
     * catch-up budget and re-anchor after idle, menu or a network pause. */
    if(!p->period)p->period=NATIVE_STEP_US;
    if(!p->due||now-p->due>NATIVE_STEP_US-NATIVE_FLOOR_US||now<p->due)p->due=now;
    p->due+=NATIVE_STEP_US;
    p->last=now;
}
#endif
