#ifndef DSC_MOTION_TIMING_H
#define DSC_MOTION_TIMING_H

#include <stdint.h>

/* Durations are wall-clock milliseconds. A higher refresh rate should add
 * samples along the same trajectory, never extend the gesture. */
enum { DSC_PANEL_HZ = 60, DSC_OPEN_MS = 210, DSC_CLOSE_MS = 180 };
static inline double motion_dt(uint64_t sample,uint64_t previous){
    uint64_t elapsed=sample>previous?sample-previous:0;
    return (elapsed>50?50:elapsed)/1000.;
}
/* Absolute fallback deadlines: a missed frame never causes a catch-up burst. */
static inline uint64_t motion_next(uint64_t start,uint64_t now){
    uint64_t tick=(now>start?now-start:0)*DSC_PANEL_HZ/1000+1;
    return start+(tick*1000+DSC_PANEL_HZ-1)/DSC_PANEL_HZ;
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
