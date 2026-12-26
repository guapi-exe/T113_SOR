#ifndef DSC_UPDATE_SHA256_H
#define DSC_UPDATE_SHA256_H
/* Independent SHA-256 implementation of FIPS 180-4 section 6.2. No external
 * crypto library, dynamic allocation, unaligned loads or host-endian casts.
 * Reference: https://csrc.nist.gov/pubs/fips/180-4/upd1/final */
#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef struct { uint32_t h[8]; uint64_t bytes; size_t used; unsigned char block[64]; } DscSha256;
static uint32_t dsc_sha_rotr(uint32_t x,unsigned n){return (x>>n)|(x<<(32-n));}
static void dsc_sha_block(DscSha256 *s,const unsigned char p[64]){
    static const uint32_t k[64]={
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t w[64],a=s->h[0],b=s->h[1],c=s->h[2],d=s->h[3],e=s->h[4],f=s->h[5],g=s->h[6],h=s->h[7];unsigned i;
    for(i=0;i<16;i++)w[i]=(uint32_t)p[i*4]<<24|(uint32_t)p[i*4+1]<<16|(uint32_t)p[i*4+2]<<8|p[i*4+3];
    for(i=16;i<64;i++){uint32_t x=w[i-15],y=w[i-2];w[i]=w[i-16]+(dsc_sha_rotr(x,7)^dsc_sha_rotr(x,18)^(x>>3))+w[i-7]+(dsc_sha_rotr(y,17)^dsc_sha_rotr(y,19)^(y>>10));}
    for(i=0;i<64;i++){uint32_t t1=h+(dsc_sha_rotr(e,6)^dsc_sha_rotr(e,11)^dsc_sha_rotr(e,25))+((e&f)^(~e&g))+k[i]+w[i];uint32_t t2=(dsc_sha_rotr(a,2)^dsc_sha_rotr(a,13)^dsc_sha_rotr(a,22))+((a&b)^(a&c)^(b&c));h=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;}
    s->h[0]+=a;s->h[1]+=b;s->h[2]+=c;s->h[3]+=d;s->h[4]+=e;s->h[5]+=f;s->h[6]+=g;s->h[7]+=h;
}
static void dsc_sha_init(DscSha256 *s){static const uint32_t initial[8]={0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};memcpy(s->h,initial,sizeof(initial));s->bytes=0;s->used=0;}
static void dsc_sha_update(DscSha256 *s,const void *data,size_t bytes){const unsigned char *p=(const unsigned char*)data;s->bytes+=(uint64_t)bytes;while(bytes){size_t n=64-s->used;if(n>bytes)n=bytes;memcpy(s->block+s->used,p,n);s->used+=n;p+=n;bytes-=n;if(s->used==64){dsc_sha_block(s,s->block);s->used=0;}}}
static void dsc_sha_final(DscSha256 *s,unsigned char digest[32]){uint64_t bits=s->bytes*8;unsigned i;s->block[s->used++]=0x80;if(s->used>56){memset(s->block+s->used,0,64-s->used);dsc_sha_block(s,s->block);s->used=0;}memset(s->block+s->used,0,56-s->used);for(i=0;i<8;i++)s->block[63-i]=(unsigned char)(bits>>(8*i));dsc_sha_block(s,s->block);for(i=0;i<32;i++)digest[i]=(unsigned char)(s->h[i/4]>>(24-8*(i%4)));memset(s,0,sizeof(*s));}
static void dsc_sha_hex(const unsigned char digest[32],char hex[65]){static const char digits[]="0123456789abcdef";unsigned i;for(i=0;i<32;i++){hex[i*2]=digits[digest[i]>>4];hex[i*2+1]=digits[digest[i]&15];}hex[64]=0;}
static int dsc_sha256_selftest(void){
    static const char *messages[]={"","abc","abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"};
    static const char *expected[]={"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855","ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad","248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"};
    DscSha256 state;unsigned char digest[32],block[1000];char hex[65];unsigned i,j;
    for(i=0;i<3;i++){dsc_sha_init(&state);for(j=0;j<strlen(messages[i]);j++)dsc_sha_update(&state,messages[i]+j,1);dsc_sha_final(&state,digest);dsc_sha_hex(digest,hex);if(strcmp(hex,expected[i]))return 0;}
    memset(block,'a',sizeof(block));dsc_sha_init(&state);for(i=0;i<1000;i++)dsc_sha_update(&state,block,sizeof(block));dsc_sha_final(&state,digest);dsc_sha_hex(digest,hex);return !strcmp(hex,"cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}
#endif
