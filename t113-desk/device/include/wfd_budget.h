#ifndef DSC_WFD_BUDGET_H
#define DSC_WFD_BUDGET_H
/* KiB. Both raw phone protocols submit one access unit directly to CedarC.
 * The decoder pool and VI rotation slots must fit in ordinary pages;
 * MemAvailable may also count reserved CMA pages. */
static inline int dsc_wfd_room(int kb,int cma,int need){
    return need>0 && cma>=0 && kb>=cma && kb-need>=13312 && kb-cma-need>=8192;
}
/* A supported display geometry is not by itself a negotiated capability.
 * The sender must still negotiate the mode and supply a matching SPS. */
static inline int dsc_wfd_resolution(unsigned w,unsigned h){
    unsigned a=w>h?w:h,b=w>h?h:w;
    return (((a==640||a==720)&&b==480)||(a==1280&&b==720)||(a==1920&&(b==1080||b==1200))||
            (a==2048&&b==1536))?(int)b:0;
}
static inline int dsc_mobile_resolution(unsigned w,unsigned h){
    unsigned a=w>h?w:h,b=w>h?h:w;
    return !((a|b)&15)&&a>=640&&a<=2048&&b>=256&&b<=1536;
}
/* Match the native receiver's smaller Cedar display pool above 1080p.
 * The oldest of three retained pictures is released before the next decode;
 * no change to the display fence or to the proven 1080p stream. */
static inline int dsc_phone_holding(int w,int h){return w*h>1920*1080?3:4;}
static inline int dsc_phone_room(int kb,int cma,int w,int h,int refs,int reserve_rotation){
    if(w<=0||w>2048||h<=0||h>2048||refs<0||refs>4)return 0;
    /* Cedar pitch and coded height include padding (1080 becomes 1088
     * on either axis). Three rotation surfaces hold only visible pixels.
     * Reserve at least one reference, two work pictures, 1 MiB VBV and
     * 4 MiB of scratch, motion vectors and transport. Recheck actual large
     * allocations independently; a preflight is not a reservation. */
    int picture=(((w+31)&~31)*((h+15)&~15)*3+2047)/2048;
    int rotated=(w*h*3+2047)/2048;
    /* Keep the original conservative 1080p preflight on both axes. */
    if(w*h==1920*1080)rotated=picture;
    int slots=dsc_phone_holding(w,h)+2+(refs?refs:1);
    return dsc_wfd_room(kb,cma,picture*slots+(reserve_rotation?rotated*3:0)+5120);
}
static inline int dsc_phone_fits(int kb,int cma,int w,int h,int refs){
    return dsc_phone_room(kb,cma,w,h,refs,1);
}
/* The app supports a lower-resolution request in the same session. Budget
 * Cedar first. The actual rotated_fd path checks all remaining transform
 * slots after the decoder pool exists, then guards every allocation again.
 * A zero-degree frame has no transform pool. Miracast keeps its all-in
 * preflight because changing an M3 offer would require a new connection. */
static inline int dsc_mobile_decoder_fits(int kb,int cma,int w,int h,int refs){
    return dsc_mobile_resolution(w,h)&&dsc_phone_room(kb,cma,w,h,refs,0);
}
static inline int dsc_wfd_fits(int kb,int cma,int w,int h,int refs){
    return dsc_wfd_resolution(w,h)&&dsc_phone_fits(kb,cma,w,h,refs);
}
static inline int dsc_mobile_fits(int kb,int cma,int w,int h,int refs){
    return dsc_mobile_resolution(w,h)&&dsc_phone_fits(kb,cma,w,h,refs);
}
#endif
