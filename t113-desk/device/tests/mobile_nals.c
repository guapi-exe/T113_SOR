/* SPS samples from 1280x960 AVC Baseline / HEVC Main and 2048x1536 HEVC.
 * Only the header and synthetic slice prefixes are needed for admission. */
#include "../src/mobile_nals.h"
#include "../../tools/streaming/receiver/avc_framing.h"
#define REQUIRE(x) do { if(!(x)) return __LINE__; } while(0)
#define SPS "\x42\x01\x01\x01\x60\x00\x00\x03\x00\x90\x00\x00\x03\x00\x00\x03\x00\x7b\xa0\x02\x80\x80\x3c\x16\x5a\xd2\x90\x84\x64\xb8\xc0\x5a\x80\x80\x80\x82\x00\x00\x03\x00\x02\x00\x00\x03\x00\x78\xc0\x0b\xbc\xa2\x00\x01\xe8\x48\x00\x04\x85\x62"
#define IDR "\x00\x00\x01\x26\x01\x80"
#include <stdio.h>
#include <stdlib.h>
/* Optional single Annex-B access unit fixture for MediaCodec/FFmpeg checks. */
static int check_file(char **args){
    static unsigned char raw[512*1024],framed[sizeof raw+512];
    FILE *f=fopen(args[1],"rb");REQUIRE(f);
    size_t used=fread(raw,1,sizeof raw,f);int extra=fgetc(f);fclose(f);
    REQUIRE(used&&extra==EOF);
    int key=0,accepted;MobileFormat format={0};
    if(atoi(args[2])){
        size_t n=avc_lengths(raw,used,framed,sizeof framed);
        accepted=n&&hevc_packet(framed,n,&key,&format);
    }else accepted=avc_packet(raw,used,&key,&format);
    printf("accepted=%d key=%d width=%u height=%u refs=%u\n",accepted,key,format.width,format.height,format.refs);
    if(!atoi(args[3])){REQUIRE(!accepted);return 0;}
    REQUIRE(accepted&&key&&format.width==(unsigned)atoi(args[3])&&format.height==(unsigned)atoi(args[4]));
    return 0;
}
int main(int argc,char **argv){
    if(argc==5)return check_file(argv);
    REQUIRE(argc==1);
    const unsigned char key[]="\x00\x00\x00\x01\x40\x01\x80" "\x00\x00\x01" SPS
                              "\x00\x00\x01\x44\x01\x80" IDR;
    const unsigned char desktop[]="\x42\x01\x01\x21\x60\x00\x00\x03\x00\x90\x00\x00\x03\x00\x00\x03\x00\x96\xa0\x01\x00\x20\x06\x01\x65\xad\x29\x08\x46\x4b\x8c\x05\xa8\x08\x08\x08\x20\x00\x00\x03\x00\x20\x00\x00\x07\x8c\x00\xbb\xca\x20\x00\x02\xdc\x6c\x00\x00\x6b\x6c\x08";
    const unsigned char legacy[]="\x00\x00\x00\x01\x67\x42\xc0\x2a\xda\x01\x40\x1e\x6c\x04\x40\x00\x00\x03\x00"
                                 "\x00\x00\x01\x68\x80\x00\x00\x01\x65\x80";
    unsigned char buf[512]; int sync=0;MobileFormat fmt={0};
    size_t n=avc_lengths(key,sizeof(key)-1,buf,sizeof(buf));
    REQUIRE(n>0 && hevc_packet(buf,n,&sync,&fmt) && sync);
    REQUIRE(!avc_packet(key,sizeof(key)-1,&sync,&fmt));
    REQUIRE(!hevc_packet(buf,n-1,&sync,&fmt));
    REQUIRE(!hevc_packet(buf+7,n-7,&sync,&fmt)); /* missing VPS */
    fmt=(MobileFormat){0};
    REQUIRE(hevc_sps(desktop+2,sizeof(desktop)-3,&fmt));
    REQUIRE(fmt.width==2048&&fmt.height==1536);
    REQUIRE(avc_packet(legacy,sizeof(legacy)-1,&sync,&fmt) && sync);
    REQUIRE(fmt.width==1280&&fmt.height==960);
    n=avc_lengths(legacy,sizeof(legacy)-1,buf,sizeof(buf));
    REQUIRE(n>0 && !hevc_packet(buf,n,&sync,&fmt));
    return 0;
}
