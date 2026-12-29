#ifndef DSC_WIFI_NAME_H
#define DSC_WIFI_NAME_H
#include <ctype.h>
/* The station monitor and configuration UI must compare the same UTF-8 SSID. */
static inline int wifi_digit(char v){return v<='9'?v-'0':tolower((unsigned char)v)-'a'+10;}
static inline int wifi_name(char *dst,const char *src){
    int n=0;dst[0]=0;
    while(*src){
        unsigned char c=*src++;
        if(c=='\\'&&*src){c=*src++;
            if(c=='x'&&isxdigit((unsigned char)src[0])&&isxdigit((unsigned char)src[1])){c=wifi_digit(src[0])*16+wifi_digit(src[1]);src+=2;}
            else if(c!='\\'&&c!='"')return 0;
        }
        if(n>=32||c<32||c==127)return 0;
        dst[n++]=(char)c;dst[n]=0;
    }
    /* Never pass malformed UTF-8 through the frame API. */
    for(const unsigned char *q=(const unsigned char*)dst;*q;){
        int a=*q++;if(a<128)continue;
        if(a<194||a>244||(a==224&&*q<160)||(a==237&&*q>=160)||(a==240&&*q<144)||(a==244&&*q>=144))return 0;
        for(int j=a<224?1:a<240?2:3;j;j--)if((*q++&192)!=128)return 0;
    }
    return n>0;
}
#endif
