#ifndef DSC_LCD_WATCH_H
#define DSC_LCD_WATCH_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* The mgr0 err[] counter tracks missed safe periods. Only sample the
 * err:/irq: pair for the live LCD output, never an HDMI or disabled head. */
typedef struct { unsigned long long irq; unsigned err; } LcdSample;
typedef enum { LCD_OK, LCD_STALLED, LCD_INTERMITTENT } LcdAction;
typedef struct {
    LcdSample last;
    uint64_t at, retry_after;
    unsigned bad, stuck, attempts, clean;
    int valid, latched;
    uint8_t recent[60];
    unsigned records, affected, intermittent, quiet_run;
    int intermittent_latched;
} LcdWatch;
static inline int lcd_read_sample(const char *lcd,LcdSample *out){
    if(!lcd)return 0;
    const char *line=strchr(lcd,'\n');
    if(!line)return 0;
    return sscanf(line+1," err:%u skip:%*u irq:%llu",&out->err,&out->irq)==2;
}
/* Same four-lane RGB565 input as start-panel.sh. Three copies of a
 * single good read are not three independent LT8911 samples. */
static inline int lcd_bridge_verified(const char *log){
    static const char trained[]="LINK_VERIFIED=1 RBR=06 lanes=4 lane01=77 lane23=77 align=01";
    unsigned seen=0;int linked=0;
    for(const char *p=log;p&&*p;){
        size_t n=strcspn(p,"\r\n");
        if(n==sizeof(trained)-1&&!memcmp(p,trained,n))linked=1;
        if(!strncmp(p,"MIPI sample=",12)){
            unsigned index,khz,vt;int offset=0;
            if(sscanf(p,"MIPI sample=%1u byteclock_st=03 measured_kHz=%8u word_bytes=4096 "
                       "dtype=47 active_lines=1536 vtotal=%5u pcr=%n",&index,&khz,&vt,&offset)!=3||
               index<1||index>3||(seen&(1u<<index))||!khz||khz>0xffffff||vt<1547||vt>1551||
               !offset||(size_t)offset+2!=n||!strchr("13579bBdDfF",p[offset])||
               !strchr("0123456789abcdefABCDEF",p[offset+1]))return 0;
            seen|=1u<<index;
        }
        p+=n;p+=strspn(p,"\r\n");
    }
    return linked&&seen==0x0e;
}
static inline int lcd_stuck(LcdSample a,LcdSample b){
    return b.irq>a.irq && b.err>=a.err && b.irq-a.irq>=30 && b.irq-a.irq<=180 &&
           b.irq-a.irq==b.err-a.err;
}
/* The caller already confirmed distributed errors while real pages were
 * updating. Once the renderer is parked the bus is quiet; that interval
 * only proves the same LCD is still scanning, not the original fault.
 * A full stall still needs independent all-bad windows before switching. */
static inline int lcd_recheck(LcdAction reason,LcdSample a,LcdSample b){
    if(reason==LCD_STALLED)return lcd_stuck(a,b);
    return reason==LCD_INTERMITTENT && b.irq>a.irq && b.irq-a.irq>=30 &&
        b.irq-a.irq<=120 && b.err>=a.err && b.err-a.err<=b.irq-a.irq;
}
/* A marginal output can fail once per clock update, work on a static
 * page and fail again on the next transition. Require distributed
 * evidence, not just a large delta on one transition. One sample/sec. */
static inline void lcd_history(LcdWatch *w, unsigned total, unsigned errors, int eligible){
    w->affected=w->intermittent=0;
    if(!eligible || total<30 || total>120 || errors>total){
        w->records=w->quiet_run=0;
        return;
    }
    if(!errors){
        if(w->quiet_run<300)w->quiet_run++;
        if(w->quiet_run>=300)w->intermittent_latched=0;
    }else w->quiet_run=0;
    if(w->records<sizeof(w->recent))w->records++;
    memmove(w->recent+1,w->recent,w->records-1);
    /* Keep the normal 0..4 score; reserve 5 for >=10% bad IRQs with
     * at least six faults. Near-total stalls have a separate confirmation. */
    enum { DENSE=5 };
    w->recent[0]=(uint8_t)(errors>=total-total/10 ? 0 :
        errors>=6 && errors*10>=total ? DENSE : errors>4 ? 4 : errors);
    unsigned score=0,early=0,latest=0,dense=0;
    for(unsigned i=0;i<w->records;i++)if(w->recent[i]){
        w->affected++;
        score+=w->recent[i]>4?4:w->recent[i];
        if(i>=30)early++;
        if(i<5)latest++;
        if(i<10 && w->recent[i]==DENSE)dense++;
    }
    /* Repeated whole-screen corruption: require ten valid windows and
     * a still-active incident. Page changes alone must not trigger this. */
    int severe=w->records>=10 && dense>=8 && w->recent[0]==DENSE && w->recent[1]==DENSE;
    w->intermittent=severe || (early>=3 && latest>=3 && w->affected>=12 && score>=24);
}
/* One attempt per incident. Share a ten-minute cooldown; intermittent
 * faults also require five clean minutes before another idle check. */
static inline LcdAction lcd_watch_tick(LcdWatch *w, LcdSample now, uint64_t ms, int valid,
                                 int eligible, int idle, unsigned *total, unsigned *errors){
    int adjacent=valid && w->valid && ms>w->at && ms-w->at<=3000 &&
                 now.irq>=w->last.irq && now.irq-w->last.irq<=180 && now.err>=w->last.err;
    *total=adjacent?(unsigned)(now.irq-w->last.irq):0;
    *errors=adjacent?now.err-w->last.err:0;
    if(*errors>*total){*total=0;*errors=0;}
    lcd_history(w,*total,*errors,eligible);
    if(*total>=30 && *errors>=*total-*total/10){if(w->bad<2)w->bad++;}else w->bad=0;
    if(*total>=30 && !*errors){if(w->clean<30)w->clean++;}else w->clean=0;
    if(w->clean>=30)w->latched=0;
    if(eligible && adjacent && lcd_stuck(w->last,now)){
        if(w->stuck<6)w->stuck++;
    }else w->stuck=0;
    w->at=ms;w->last=now;w->valid=valid;
    if(w->latched || ms<w->retry_after)return LCD_OK;
    LcdAction action=LCD_STALLED;
    if(w->stuck<6){
        if(!idle || !w->recent[0] || !w->intermittent || w->intermittent_latched)return LCD_OK;
        w->intermittent_latched=1;
        action=LCD_INTERMITTENT;
    }
    /* A failed intermittent check must not permanently mask a later
     * full stall just because the signal never became completely clean. */
    w->attempts++;w->latched=(action==LCD_STALLED);w->retry_after=ms+600000;
    w->stuck=w->records=0;w->valid=0;
    return action;
}
#endif
