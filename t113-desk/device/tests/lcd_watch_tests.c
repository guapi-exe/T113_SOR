#include "lcd_watch.h"
#include <stdlib.h>
#define CHECK(x) do { if(!(x)){fprintf(stderr,"lcd-watch:%d: %s\n",__LINE__,#x);return 1;} }while(0)
static LcdAction sample(LcdWatch *w, LcdSample *s, uint64_t *t, int bad, int eligible, int idle){
    unsigned total,errors;
    s->irq+=60; s->err+=(unsigned)bad;*t+=1000;
    return lcd_watch_tick(w,*s,*t,1,eligible,idle,&total,&errors);
}
static LcdAction tick(LcdWatch *w,LcdSample *s,uint64_t *t,int bad,int eligible){
    return sample(w,s,t,bad,eligible,1);
}
static int link_checks(void){
    const char *capture="LINK_VERIFIED=1 RBR=06 lanes=4 lane01=77 lane23=77 align=01\n"
        "MIPI sample=1 byteclock_st=03 measured_kHz=101998 word_bytes=4096 dtype=47 active_lines=1536 vtotal=1549 pcr=52\n"
        "MIPI sample=2 byteclock_st=03 measured_kHz=101998 word_bytes=4096 dtype=47 active_lines=1536 vtotal=1549 pcr=52\n"
        "MIPI sample=3 byteclock_st=03 measured_kHz=101998 word_bytes=4096 dtype=47 active_lines=1536 vtotal=1549 pcr=52\n";
    char text[640];
    CHECK(lcd_bridge_verified(capture));
    CHECK(!lcd_bridge_verified(NULL)&&!lcd_bridge_verified(strchr(capture,'\n')+1));
    const char *invalid[][2]={{"lanes=4","lanes=2"},{"sample=3","sample=2"},{"pcr=52","pcr=42"},
        {"st=03","st=00"},{"101998","000000"},{"1536","1535"},{"4096","6144"},{"1549","0001"}};
    for(unsigned i=0;i<sizeof(invalid)/sizeof(*invalid);i++){
        strcpy(text,capture);char *part=strstr(text,invalid[i][0]);CHECK(part);
        memcpy(part,invalid[i][1],strlen(invalid[i][1]));CHECK(!lcd_bridge_verified(text));
    }
    strcpy(text,capture);*strstr(text,"MIPI sample=3")=0;CHECK(!lcd_bridge_verified(text));
    return 0;
}
int main(void){
    CHECK(link_checks()==0);
    LcdWatch w={0}; LcdSample s={0},end={0};uint64_t t=0;
    const char *display="mgr0: err[104226]\n lcd output backlight(  0) fps:58.8 2048x1536\n\terr:49572\tskip:3257\tirq:897997\tvsync:130898\tvsync_skip:0\n";
    CHECK(lcd_read_sample(strstr(display,"lcd output"),&s));
    CHECK(s.err==49572 && s.irq==897997);
    CHECK(!lcd_read_sample("lcd output\n BUF enable\n err:42 skip:20 irq:89",&end));
    CHECK(!lcd_stuck((LcdSample){916822,67244},(LcdSample){916900,67244}));
    CHECK(lcd_stuck((LcdSample){915416,66991},(LcdSample){915482,67057}));
    CHECK(!lcd_stuck((LcdSample){915416,66991},(LcdSample){915482,67056}));
    /* On the v2 board: 64 errors in 2315 IRQs. A quiet fbdev during the
     * handoff does not rule out that incident. A stopped or reset LCD does. */
    LcdSample parked={382494,945},quiet={382531,945},partial={382531,947};
    CHECK(lcd_recheck(LCD_INTERMITTENT,parked,quiet));
    CHECK(lcd_recheck(LCD_INTERMITTENT,parked,partial));
    CHECK(!lcd_recheck(LCD_STALLED,parked,partial));
    CHECK(lcd_recheck(LCD_STALLED,parked,(LcdSample){382531,982}));
    CHECK(!lcd_recheck(LCD_INTERMITTENT,parked,parked));
    CHECK(!lcd_recheck(LCD_INTERMITTENT,parked,(LcdSample){382531,944}));
    CHECK(!lcd_recheck(LCD_INTERMITTENT,parked,(LcdSample){382531,984}));
    CHECK(!lcd_recheck(LCD_OK,parked,quiet));
    /* Battery v2 printer grid: real 65 s trace (46 faults in 3,900 IRQs).
     * Only an idle desktop may request a retrain. Neither a video owner nor
     * the same trace while the user is dragging may blank the display. */
    const unsigned char printer_grid[]={
        0,0,3,0,4,1,4,0,0,0,0,0,0,0,1,0,0,0,4,0,0,4,
        0,1,0,0,0,0,0,0,0,0,1,0,0,1,0,0,0,3,0,4,0,3,
        0,1,0,0,0,0,1,0,0,1,0,0,0,0,0,0,3,3,0,3,0
    };
    for(int context=0;context<3;context++){
        LcdWatch replay={0};LcdSample scan={0};uint64_t ms=0;
        CHECK(!sample(&replay,&scan,&ms,0,context!=0,context==2));
        for(unsigned i=0;i<sizeof(printer_grid);i++){
            LcdAction action=sample(&replay,&scan,&ms,printer_grid[i],context!=0,context==2);
            if(action)CHECK(context==2 && action==LCD_INTERMITTENT && printer_grid[i]);
        }
        CHECK(replay.attempts==(unsigned)(context==2));
    }
    /* Live v2 four-card page: (IRQ, LCD errors, elapsed ms). A desktop
     * restart alone did not cure this burst. Only idle cards may rebind. */
    const unsigned short grid_scan[][3]={
        {61,0,1010},{58,0,980},{60,7,1010},{60,10,1000},{61,10,1020},{57,13,970},
        {60,12,1000},{60,24,1010},{60,2,1010},{60,12,1000},{59,12,990},{62,14,1040},
        {58,11,980},{60,23,1000},{60,2,1000},{58,11,980},{61,12,1010},{59,24,1000},
        {60,0,1010},{58,24,980},{61,3,1010},{59,26,1000},{60,5,1000},{60,0,1000}
    };
    for(int context=0;context<3;context++){
        LcdWatch replay={0};LcdSample scan={0};uint64_t ms=0;unsigned total,errors;
        CHECK(!sample(&replay,&scan,&ms,0,context!=0,context==2));
        for(unsigned i=0;i<sizeof(grid_scan)/sizeof(*grid_scan);i++){
            scan.irq+=grid_scan[i][0];scan.err+=grid_scan[i][1];ms+=grid_scan[i][2];
            LcdAction action=lcd_watch_tick(&replay,scan,ms,1,context!=0,context==2,&total,&errors);
            if(action)CHECK(context==2 && action==LCD_INTERMITTENT && i>=9 && i<=12);
        }
        CHECK(replay.attempts==(unsigned)(context==2));
    }
    /* Enough high counts, but they finish before the desk becomes idle. */
    LcdWatch transient={0};LcdSample page={0};uint64_t at=0;
    CHECK(!tick(&transient,&page,&at,0,1));
    for(int i=0;i<9;i++)CHECK(!tick(&transient,&page,&at,15,1));
    CHECK(!tick(&transient,&page,&at,0,1));
    CHECK(!tick(&transient,&page,&at,12,1));
    for(int i=0;i<60;i++)CHECK(!tick(&transient,&page,&at,0,1));
    for(int i=0;i<40;i++)CHECK(!tick(&w,&s,&t,59,1));
    CHECK(w.bad==2);
    for(int i=0;i<10;i++)CHECK(!tick(&w,&s,&t,60,0));
    for(int i=0;i<5;i++)CHECK(!tick(&w,&s,&t,60,1));
    t+=6000;CHECK(!tick(&w,&s,&t,60,1));
    for(int i=0;i<5;i++)CHECK(!tick(&w,&s,&t,60,1));
    CHECK(tick(&w,&s,&t,60,1));
    for(int i=0;i<601;i++)CHECK(!tick(&w,&s,&t,60,1));
    CHECK(w.attempts==1);
    for(int i=0;i<30;i++)CHECK(!tick(&w,&s,&t,0,1));
    for(int i=0;i<5;i++)CHECK(!tick(&w,&s,&t,60,1));
    CHECK(tick(&w,&s,&t,60,1));
    for(int i=0;i<40;i++)CHECK(!tick(&w,&s,&t,0,1));
    for(int i=0;i<20;i++)CHECK(!tick(&w,&s,&t,60,1));
    CHECK(w.attempts==2);
    s.irq=0;s.err=0;CHECK(!tick(&w,&s,&t,60,1));
    CHECK(!w.stuck&&!w.bad);
    /* Actual one-second deltas: clock -> weather -> grid -> clock.
     * Despite healthy pages, returning to a ticking clock exposed the fault. */
    const unsigned char observed[]={
        1,7,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,5,
        0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,3,4,1,1,1,
        1,1,1,1,1,2,1,1,1,1,2,1,1,1,1,9,0,0,0,0,0,0
    };
    w=(LcdWatch){0};CHECK(!tick(&w,&s,&t,0,1));
    for(unsigned i=0;i<sizeof(observed);i++){
        LcdAction action=tick(&w,&s,&t,observed[i],1);
        if(action)CHECK(action==LCD_INTERMITTENT && i>=40 && i<60 && observed[i]);
    }
    CHECK(w.attempts==1);
    /* No periodic re-blanking on an unresolved fault, even after cooldown. */
    for(int i=0;i<800;i++)CHECK(!tick(&w,&s,&t,i%60<25?1:0,1));
    LcdWatch degraded=w;
    LcdSample still=s;
    uint64_t later=t;
    for(int i=0;i<5;i++)CHECK(!tick(&degraded,&still,&later,60,1));
    CHECK(tick(&degraded,&still,&later,60,1)==LCD_STALLED);
    for(int i=0;i<310;i++)CHECK(!tick(&w,&s,&t,0,1));
    for(int i=0;i<65;i++)CHECK(!sample(&w,&s,&t,1,1,0));
    CHECK(w.intermittent && tick(&w,&s,&t,1,1)==LCD_INTERMITTENT);
    w=(LcdWatch){0};
    /* A burst on page boundaries or during a handoff should never park a screen. */
    for(int i=0;i<180;i++)CHECK(!tick(&w,&s,&t,i%20==0?35:0,1));
    for(int i=0;i<90;i++)CHECK(!tick(&w,&s,&t,4,0));
    for(int i=0;i<25;i++)CHECK(!tick(&w,&s,&t,4,1));
    t+=5000;
    for(int i=0;i<25;i++)CHECK(!tick(&w,&s,&t,4,1));
    s=(LcdSample){0};
    for(int i=0;i<25;i++)CHECK(!tick(&w,&s,&t,4,1));
    for(int i=0;i<60;i++)CHECK(!tick(&w,&s,&t,0,1));
    CHECK(!w.intermittent && !w.affected && !w.attempts);
    puts("LCD: stalled + intermittent replay, isolated bursts, navigation, owner switch, cooldown, gap and reset passed");
    return 0;
}
