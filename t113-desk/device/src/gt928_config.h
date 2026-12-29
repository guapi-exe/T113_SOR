/* GT928 0x8047..0x8100. The board shipped with five contacts enabled.
 * Do not substitute a vendor table from a different sensor or change the
 * timing/drive matrix. An unknown configuration remains read-only. */
#ifndef DSC_GT928_CONFIG_H
#define DSC_GT928_CONFIG_H
#include <stdint.h>
#include <string.h>

enum { GT928_PAYLOAD = 184, GT928_SIZE = 186 };
static inline uint8_t gt928_checksum(const uint8_t *p) {
    unsigned sum=0;
    for(unsigned i=0;i<GT928_PAYLOAD;++i)sum+=p[i];
    return (uint8_t)(0u-sum);
}
static inline int gt928_candidate(const uint8_t *id, const uint8_t *config, unsigned contacts) {
    static const uint8_t expected[]={'9','2','8',0,0x60,0x10};
    if(memcmp(id,expected,sizeof(expected)) || (contacts!=5 && contacts!=10) ||
       (config[5]!=5 && config[5]!=10) || config[5]==contacts) return 0;
    return config[0]==0x46 && config[1]==0 && config[2]==4 && config[3]==0 && config[4]==3;
}
static inline int gt928_prepare(const uint8_t *id,const uint8_t *original, const uint8_t *again,
                                unsigned contacts, uint8_t *next) {
    if(!gt928_candidate(id,original,contacts)||memcmp(original,again,GT928_SIZE)||
       original[185]||original[184]!=gt928_checksum(original))return 0;
    /* Identify the exact tested sensor tuning. Ignore the contact nibble so
     * that the five-contact setting can also be restored. */
    uint32_t tag=2166136261u;
    for(unsigned i=0;i<GT928_PAYLOAD;++i)
        tag=(tag^(i==5?(original[i]&0xf0u):original[i]))*16777619u;
    if(tag!=0x950e8f7bu)return 0;
    memcpy(next,original,GT928_SIZE);
    next[5]=(uint8_t)contacts;
    next[184]=gt928_checksum(next);
    next[185]=1;
    return 1;
}
#endif
