#ifndef DESK_ASSET_BASE64_H
#define DESK_ASSET_BASE64_H
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
static inline int base64_digit(unsigned char c){if(c>='A'&&c<='Z')return c-'A';if(c>='a'&&c<='z')return c-'a'+26;if(c>='0'&&c<='9')return c-'0'+52;return c=='+'?62:c=='/'?63:-1;}
static inline unsigned char *desk_decode64(const char *encoded,size_t *size,size_t min_len,size_t max_len){size_t n=encoded?strlen(encoded):0,padding=0,out=0;unsigned char *bytes;if(!n||n%4||n>((max_len+2)/3)*4)return NULL;if(encoded[n-1]=='=')padding++;if(encoded[n-2]=='=')padding++;*size=n/4*3-padding;if(*size>max_len||*size<min_len)return NULL;bytes=malloc(*size);if(!bytes)return NULL;for(size_t i=0;i<n;i+=4){int a=base64_digit(encoded[i]),b=base64_digit(encoded[i+1]),c=encoded[i+2]=='='?0:base64_digit(encoded[i+2]),d=encoded[i+3]=='='?0:base64_digit(encoded[i+3]);int last=i+4==n;if(a<0||b<0||c<0||d<0||(!last&&(encoded[i+2]=='='||encoded[i+3]=='='))||(encoded[i+2]=='='&&encoded[i+3]!='=')||(last&&padding==2&&(b&15))||(last&&padding==1&&(c&3))){free(bytes);return NULL;}uint32_t value=((unsigned)a<<18)|((unsigned)b<<12)|((unsigned)c<<6)|(unsigned)d;bytes[out++]=(unsigned char)(value>>16);if(out<*size)bytes[out++]=(unsigned char)(value>>8);if(out<*size)bytes[out++]=(unsigned char)value;}return bytes;}
static inline char *desk_encode64(const unsigned char *bytes,size_t count){
    static const char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";char *out=malloc((count+2)/3*4+1);if(!out)return NULL;size_t used=0;
    for(size_t i=0;i<count;i+=3){unsigned a=bytes[i],b=i+1<count?bytes[i+1]:0,c=i+2<count?bytes[i+2]:0;out[used++]=alphabet[a>>2];out[used++]=alphabet[((a&3)<<4)|(b>>4)];out[used++]=i+1<count?alphabet[((b&15)<<2)|(c>>6)]:'=';out[used++]=i+2<count?alphabet[c&63]:'=';}out[used]=0;return out;
}
#endif
