#include "../native_pace.h"
#include <assert.h>
#include <stdio.h>

/* Deterministic timing model. No claims about actual LCD or decoder speed. */
static void drive(int pulse_us,int lose_events){
    struct native_pace p={0};
    int64_t start=100000000+NATIVE_PHASE_US, old=start, t=start;
    native_committed(&p,start);
    int missed=0;
    for(int i=1;i<=3600;i++){
        int64_t ready=t+11200+(i*59%2450);
        int64_t pulse=ready/pulse_us*pulse_us;
        if(pulse_us==16667)pulse=100000000+(ready-100000000)/pulse_us*pulse_us;
        if(!lose_events||i<=10||i>=3500)native_edge(&p,pulse,ready);
        int64_t due=native_deadline(&p,ready);
        int late=300+i*41%401;
        int64_t next=(due?due+late:ready);
        old+=16500+late;
        assert(next>=t+NATIVE_FLOOR_US&&next-t<20000);
        if((next-100000000)/pulse_us-(t-100000000)/pulse_us>1)missed++;
        native_committed(&p,next);t=next;
    }
    printf("T=%d loss=%d old=%.4f new=%.4f slots_missed=%d\n",pulse_us,lose_events,3600e6/(old-start),3600e6/(t-start),missed);
    if(!lose_events)assert(t-start<3600LL*pulse_us+20000&&t-start>3600LL*pulse_us-20000);
    if(pulse_us==16667)assert(!missed);
}
int main(void){
    drive(16667,0);drive(16667,1);drive(16611,0);
    struct native_pace p={0};
    assert(!native_edge(&p,1,1234567));assert(!native_edge(&p,5000000,1234567));
    assert(native_edge(&p,1000000,1001200));assert(!native_edge(&p,1000000,1001200));
    native_committed(&p,1002200);
    assert(!native_deadline(&p,1040000));native_committed(&p,1040000);
    assert(native_deadline(&p,1051000)==1056667);
    assert(!native_deadline(&p,1060000));native_committed(&p,1060000);
    assert(native_deadline(&p,1069000)==1076667);
    return 0;
}
