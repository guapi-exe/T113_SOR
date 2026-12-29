#ifndef DSC_MOBILE_NALS_H
#define DSC_MOBILE_NALS_H
#include <stddef.h>
#include <stdint.h>
#include "../include/wfd_budget.h"
/* Reject oversize/malformed SPS before the decoder allocates surfaces.
 * Decode parameter changes only on self-contained random access units. */
typedef struct { unsigned width,height,refs; } MobileFormat;
static int mobile_size(MobileFormat *fmt,unsigned w,unsigned h,unsigned refs){
    if(!dsc_mobile_resolution(w,h)||refs>4)return 0;
    if(fmt->width&&(w!=fmt->width||h!=fmt->height||refs!=fmt->refs))return 0;
    *fmt=(MobileFormat){w,h,refs};return 1;
}
typedef struct {unsigned char b[96];unsigned n,pos;} AvcBits;
static unsigned avc_bits(AvcBits *s,unsigned n){
    if(s->pos+n>s->n){s->pos=s->n+1;return 0;}
    unsigned v=0;while(n--){v=(v<<1)|((s->b[s->pos/8]>>(7-s->pos%8))&1u);s->pos++;}return v;
}
static unsigned avc_ue(AvcBits *s){
    unsigned n=0;while(!avc_bits(s,1))if(++n>16){s->pos=s->n+1;return 0;}
    return (1u<<n)-1+avc_bits(s,n);
}
static void cast_rbsp(AvcBits *s,const unsigned char *p,size_t n){
    for(size_t i=0;i<n&&s->n<sizeof(s->b);i++){
        if(i>=2&&p[i]==3&&!p[i-1]&&!p[i-2])continue;
        s->b[s->n++]=p[i];
    }
    s->n*=8;
}
static int avc_sps(const unsigned char *p,size_t n,MobileFormat *fmt){
    AvcBits bits={0},*s=&bits;
    cast_rbsp(s,p,n);
    if(avc_bits(s,8)!=66)return 0;
    avc_bits(s,16);avc_ue(s);avc_ue(s);
    unsigned poc=avc_ue(s);
    if(poc==0)avc_ue(s);
    else if(poc==1){avc_bits(s,1);avc_ue(s);avc_ue(s);unsigned count=avc_ue(s);if(count>32)return 0;while(count--)avc_ue(s);}
    else if(poc!=2)return 0;
    unsigned refs=avc_ue(s);
    avc_bits(s,1);
    unsigned w=(avc_ue(s)+1)*16;
    unsigned h=(avc_ue(s)+1)*16;
    if(!avc_bits(s,1))return 0;
    avc_bits(s,1);
    return !avc_bits(s,1)&&s->pos<=s->n&&mobile_size(fmt,w,h,refs);
}
static int avc_packet(const unsigned char *p,size_t size,int *idr,MobileFormat *fmt){
    *fmt=(MobileFormat){0};
    int sps=0,pps=0,slice=0;*idr=0;
    if(size<5||p[0]||p[1]||(p[2]!=1&&(p[2]||p[3]!=1)))return 0;
    for(size_t i=2;i+1<size;i++){
        if(p[i]!=1||p[i-1]||p[i-2])continue;
        unsigned type=p[i+1]&31;
        if(p[i+1]&128)return 0;
        if(type==7){
            size_t end=i+2;while(end+2<size&&(p[end]||p[end+1]||p[end+2]!=1))end++;
            if(slice||!avc_sps(p+i+2,end-i-2,fmt))return 0;
            sps=1;
        }else if(type==8)pps=1;
        else if(type==5){if(!sps||!pps||(slice&&!*idr))return 0;*idr=slice=1;}
        else if(type==1){if(*idr)return 0;slice=1;}
        else if(type!=6&&type!=9&&type!=12)return 0;
    }
    return slice&&(*idr||(!sps&&!pps));
}

/* H.265 7.3.2.2.1 and 7.3.3. Reject
 * Main10, cropping and frame reordering before allocating Cedar buffers. */
static int hevc_sps(const unsigned char *p,size_t n,MobileFormat *fmt){
    AvcBits bits={0},*s=&bits;
    cast_rbsp(s,p,n);
    avc_bits(s,4);
    unsigned layers=avc_bits(s,3);
    if(layers>6)return 0;
    avc_bits(s,1); /* temporal_id_nesting_flag */
    avc_bits(s,3);
    unsigned profile=avc_bits(s,5),compatible=avc_bits(s,32);
    if(profile!=1&&!(compatible&(1u<<30)))return 0;
    avc_bits(s,32);avc_bits(s,24); /* constraints, level */
    unsigned flags[6];
    for(unsigned i=0;i<layers;i++)flags[i]=avc_bits(s,2);
    if(layers)avc_bits(s,2*(8-layers));
    for(unsigned i=0;i<layers;i++){
        if(flags[i]&2){avc_bits(s,32);avc_bits(s,32);avc_bits(s,24);}
        if(flags[i]&1)avc_bits(s,8);
    }
    if(avc_ue(s)>15||avc_ue(s)!=1)return 0;
    unsigned w=avc_ue(s);
    unsigned h=avc_ue(s),refs=0;
    if(avc_bits(s,1))return 0;
    if(avc_ue(s)||avc_ue(s)||avc_ue(s)>12)return 0;
    unsigned first=avc_bits(s,1)?0:layers;
    for(unsigned i=first;i<=layers;i++){
        unsigned count=avc_ue(s);
        if(count>4||avc_ue(s)!=0)return 0;
        if(count>refs)refs=count;
        avc_ue(s);
    }
    return s->pos<=s->n&&mobile_size(fmt,w,h,refs);
}
/* Walk the same length-prefixed units that will be submitted to Cedar.
 * An IDR or CRA must carry its own VPS/SPS/PPS after any loss. */
static int hevc_packet(const unsigned char *p,size_t size,int *key,MobileFormat *fmt){
    *fmt=(MobileFormat){0};
    unsigned sets=0,count=0;int slice=0;*key=0;
    while(size){
        if(size<7||++count>128)return 0;
        size_t n=((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3];
        p+=4;size-=4;
        if(n<3||n>size||(p[0]&0x81)||(p[1]&0xf8)||!(p[1]&7))return 0;
        unsigned type=p[0]>>1;
        if(type>=32&&type<=34){
            if(slice||(type==33&&!hevc_sps(p+2,n-2,fmt)))return 0;
            sets|=1u<<(type-32);
        }else if(type<=9||(type>=19&&type<=21)){
            int random=type>=19;
            if((random&&sets!=7)||(slice&&*key!=random)||((p[2]>>7)!=!slice))return 0;
            *key=random;slice=1;
        }else if(type<35||type>40)return 0;
        p+=n;size-=n;
    }
    return slice&&(*key||!sets);
}
#endif
