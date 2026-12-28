#ifndef DSC_MOTION_TIMING_H
#define DSC_MOTION_TIMING_H

#include <stdint.h>

/* Durations are wall-clock milliseconds. A higher refresh rate should add
 * samples along the same trajectory, never extend the gesture. */
enum { DSC_PANEL_HZ = 60, DSC_OPEN_MS = 210, DSC_CLOSE_MS = 180, DSC_TOUCH_IN_MS = 64, DSC_TOUCH_OUT_MS = 105 };
typedef enum {STILL, PAGE, SHEET, SELECTION, DETAIL, AMBIENT, RESUME, SNAP, CONTENT} MotionKind;
/* One schedule for user navigation. Repeated actions shorten travel; a released
 * finger already on a compositor trajectory must never be retimed. */
static inline int motion_base_ms(MotionKind kind,int repeat,int opening){
    switch(kind){
    case STILL:return 0;
    case SELECTION:return 115;
    case CONTENT:return repeat?150:195;
    case SHEET:return opening?182:146;
    case PAGE:return repeat?164:211;
    case DETAIL:return opening?DSC_OPEN_MS:DSC_CLOSE_MS;
    default:return 200;
    }
}
static inline int motion_system_ms(int tab,int repeat,int opening){
    return tab?(repeat?130:170):(opening?192:157);
}
static inline int motion_adjust_ms(int duration,int style,int committed){
    if(committed||!style||duration<=90)return duration;
    return style==2?80:duration*3/4;
}
static inline double motion_dt(uint64_t sample,uint64_t previous){
    uint64_t elapsed=sample>previous?sample-previous:0;
    return (elapsed>50?50:elapsed)/1000.;
}
/* Absolute fallback deadlines: a missed frame never causes a catch-up burst. */
static inline uint64_t motion_next(uint64_t start,uint64_t now){
    uint64_t tick=(now>start?now-start:0)*DSC_PANEL_HZ/1000+1;
    return start+(tick*1000+DSC_PANEL_HZ-1)/DSC_PANEL_HZ;
}

/* Give both readouts and charts the same absolute deadlines.  When a
 * real vblank can arrive 2 ms early, count this allowance in both the
 * phase and the deadline (otherwise an early tick can be counted twice). */
static inline uint64_t motion_data_next(uint64_t start,uint64_t sample,int hz,int synced){
    if(hz<1||hz>DSC_PANEL_HZ)hz=DSC_PANEL_HZ;
    if(synced&&hz==DSC_PANEL_HZ)return sample+3;
    uint64_t slack=synced?2:0;
    uint64_t frame=((sample>start?sample-start:0)+slack)*hz/1000+1;
    return start+(frame*1000+hz-1)/hz-slack;
}

/* Unit-distance, C1 velocity envelope. Keep more of the flight at a
 * readable speed, instead of concentrating travel in two middle refreshes.
 * launch is initial speed in units of the mean speed for this flight. */
static inline double motion_glide(double t,double launch){
    if(t<=0)return 0;
    if(t>=1)return 1;
    if(launch<0)launch=0;
    if(launch>1.25)launch=1.25;
    const double rise=.22,brake=.26;
    double cruise=(1-.5*rise*launch)/(1-.5*(rise+brake));
    if(t<rise)return t*(launch+.5*(cruise-launch)*t/rise);
    if(t>1-brake)return 1-.5*cruise*(1-t)*(1-t)/brake;
    return cruise*(t-.5*rise)+.5*rise*launch;
}
/* Reversible: the small card and its detail reach both endpoints at rest. */
static inline double motion_expand(double p,int opening){
    return motion_glide(opening?p:1.0-p,0);
}

/* A short press of the existing tile while a cold page is rasterized.
 * Return to the exact anchor by the fourth refresh. */
static inline double motion_press(double p){
    double a=4*p*(1-p);
    return a*a;
}

/* Use more of the flight for blending, rather than hiding the early small
 * scales and then changing opacity by nearly a third in a single refresh. */
static inline double motion_detail_alpha(double amount){
    double u=amount/.68;
    return u>=1?1:u*(2-u);
}
#endif
