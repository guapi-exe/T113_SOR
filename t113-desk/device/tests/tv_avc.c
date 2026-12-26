/* Admission regression using SPS prefixes from the board's H.264 test clips.
 * cc -std=c99 -Wall -Wextra device/tests/tv_avc.c -o tv_avc && ./tv_avc */
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "../src/tv_avc.inc"

int main(void){
    static const uint8_t qhd[]={0,0,0,1,0x67,0x42,0xc0,0x32,0xda,0,0xa0,2,0xd6,0xc0};
    static const uint8_t panel[]={0x67,0x42,0xc0,0x32,0xda,0,0x80,3,6,0xc0};
    static const uint8_t high[]={1,0x64,0,0x28,0xff,0xe1,0,10,0x67,0x64,0,0x28,0xac,0xd9,0x40,0x78,2,0x27};
    assert(tv_avc_refs(qhd,sizeof qhd)==1);
    assert(tv_avc_refs(panel,sizeof panel)==1);
    assert(tv_avc_refs(high,sizeof high)==4);
    for(int i=0;i<(int)sizeof high;i++)assert(tv_avc_refs(high,i)==-1);
    assert(tv_avc_refs(NULL,16)==-1);
    /* Initial MemAvailable was 76472 KiB, yet raw 2048x1536 stalled
     * after 224 frames. 2048x1152 ran without a mid-stream restart. */
    assert(tv_avc_budget(2048,1536,1)>76472);
    assert(tv_avc_budget(2048,1152,1)<62648);
    assert(tv_avc_budget(2560,1440,1)>76472);
    assert(tv_avc_budget(2048,1536,-1)>76472);
    /* The failed 1080p attempt had 75784 KiB before Prepare, but
     * free:2274 pages / free_cma:2144 at the first kill. */
    assert(tv_avc_budget(1920,1080,4)>75784);
    assert(tv_avc_budget(1920,1080,-1)>75784);
    assert(!tv_surface_fits(2274*4,2144*4,1920*1088*3/2));
    assert(!tv_surface_fits(22868,14660,1920*1088*3/2));
    assert(tv_surface_fits(34432,14660,2048*1536*3/2));
    assert(!tv_surface_fits(0,0,1024));
    assert(tv_avc_budget(1280,720,4)<54000);
    puts("TV: AVC headers, malformed lengths and measured memory budgets OK");
    return 0;
}
