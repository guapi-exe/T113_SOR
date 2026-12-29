/* T113-S3: DAC_VOL 0xa0 is unity (the mixer TLV is one step off).
 * Leave 6 dB of analogue attenuation on the V2 headphone-to-PA path.
 * The codec never needs positive digital gain, even with both sliders at 100. */
#ifndef DSC_TV_GAIN_H
#define DSC_TV_GAIN_H
#include <math.h>
#include <stdint.h>
enum { TV_DAC_MAX=159, TV_DAC_QUIET=75, TV_DAC_TICK_MS=10,
       TV_HP_LEVEL=6, TV_DIGITAL_LEVEL=63 };
static inline double tv_amplitude(int percent){
    if(percent<=0)return 0;
    if(percent>=100)return 1;
    /* Treat the two controls as a shared volume range. Each contributes
     * half the attenuation in dB, so identical settings don't attenuate
     * the programme twice. Keep a quiet tail for bedtime listening. */
    double tail=percent<30?percent/30.0:1.0;
    return sqrt(percent/100.0)*tail*tail;
}
static inline int tv_gain_target(int master,int remote){
    if(master<=0||remote<=0)return 0;
    double amplitude=tv_amplitude(master)*tv_amplitude(remote);
    int raw=TV_DAC_MAX+(int)lround((20.0/0.75)*log10(amplitude));
    return raw>0?raw:1;
}
static inline int tv_gain_step(int current,int target,uint64_t elapsed){
    if(!target||target==current)return target;
    if(elapsed<TV_DAC_TICK_MS)return current;
    /* A delayed UI pass must not turn into a large upward gain jump. */
    int step=(elapsed>=2*TV_DAC_TICK_MS?2:1)*(current<target?5:9);
    if(current<target)return current+step<target?current+step:target;
    return current-step>target?current-step:target;
}
#endif
