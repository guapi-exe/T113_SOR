#ifndef DSC_MEDIA_ORIGIN_H
#define DSC_MEDIA_ORIGIN_H
#include <arpa/inet.h>
static inline int lan_ip(uint32_t addr){
    unsigned a=ntohl(addr);
    return a>>24==10||a>>20==0xac1||a>>16==0xc0a8;
}
/* The only private HTTP origin is the controller serving its own media.
 * Also check the actual connected address for DNS answers and redirects. */
static inline int media_origin(uint32_t ip,int port,uint32_t sender){
    unsigned a=ntohl(ip);
    if(ip==sender&&lan_ip(ip))return port>=1024||port==80||port==443;
    if(lan_ip(ip)||!a||!(a>>24)||a>>24==127||a>>16==0xa9fe||a>>22==0x191||
       a>>24>=224||a>>17==0x6309||(a>>8)==0xc00000)return 0;
    return port==80||port==443;
}
#endif
