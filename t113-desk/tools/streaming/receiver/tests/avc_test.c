/* Host test: build this file with a C11 compiler. No board dependencies. */
#include <assert.h>
#include "../avc_framing.h"

int main(void) {
    /* AUD, SPS, PPS and IDR. Escaped 00 00 03 01 and lone 01 stay intact. */
    const uint8_t src[] = {0,0,0,1,9,16, 0,0,0,1,103,1, 0,0,1,104,2,
                           0,0,1,101,0,0,3,1,128};
    const uint8_t expected[] = {0,0,0,2,9,16, 0,0,0,2,103,1, 0,0,0,2,104,2,
                                0,0,0,6,101,0,0,3,1,128};
    uint8_t out[sizeof(expected)+1];
    for (size_t n = 0; n < sizeof(expected); n++) {
        memset(out, 0xab, sizeof(out));
        assert(avc_lengths(src,sizeof(src),out,n)==0);
        for(size_t i=n;i<sizeof(out);i++)assert(out[i]==0xab);
    }
    assert(avc_lengths(src,sizeof(src),out,sizeof(expected))==sizeof(expected));
    assert(!memcmp(out,expected,sizeof(expected)) && out[sizeof(expected)]==0xab);
    const uint8_t empty[] = {0,0,1,0,0,1,65,128};
    const uint8_t bare[] = {0,0,1,9,16,0,0,0,1};
    assert(!avc_lengths(empty,sizeof(empty),out,sizeof(out)));
    assert(!avc_lengths(bare,sizeof(bare),out,sizeof(out)));
    assert(!avc_lengths(src+4,2,out,sizeof(out)));
    for (size_t n=0; n<=4; n++)assert(!avc_lengths(src,n,out,sizeof(out)));
    static uint8_t large[65537+3], sized[65537+4];
    memset(large+3,0x55,65537);large[2]=1;
    assert(avc_lengths(large,sizeof(large),sized,sizeof(sized))==sizeof(sized));
    assert(sized[0]==0&&sized[1]==1&&sized[2]==0&&sized[3]==1);
    assert(!memcmp(sized+4,large+3,65537));
    return 0;
}
