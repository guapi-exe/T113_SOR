#ifndef DSC_TV_FILE_H
#define DSC_TV_FILE_H
#include <stdint.h>
#include <string.h>

/* Browser files are addressed by 64-bit byte offsets, never by a path. */
enum { TV_FILE_BLOCK=96*1024 };
#define TV_FILE_LIMIT (16LL*1024*1024*1024)
typedef struct {int64_t start;int32_t length,reserved;} TVFileRead;
static inline int64_t tv_file_number(const char *s,size_t len){
    int64_t n=0;
    if(!len||len>11)return -1;
    for(size_t i=0;i<len;i++){
        if(s[i]<'0'||s[i]>'9')return -1;
        n=10*n+(s[i]-'0');if(n>TV_FILE_LIMIT)return -1;
    }
    return n;
}
static inline int tv_file_range(const char *s,int64_t total,int64_t *start,int64_t *stop){
    if(total<16||total>TV_FILE_LIMIT)return 0;
    *start=0;*stop=total;
    if(!s||!*s)return 1;
    const char *dash=strchr(s,'-');if(!dash)return 0;
    int64_t end=tv_file_number(dash+1,strlen(dash+1));
    if(dash==s){
        if(end<=0)return 0;
        if(end<total)*start=total-end;
    }else{
        *start=tv_file_number(s,(size_t)(dash-s));
        if(dash[1]){
            if(end<0)return 0;
            if(end<total)*stop=end+1;
        }
    }
    return *start>=0&&*start<*stop;
}
static inline int tv_file_valid(TVFileRead block,int64_t total){
    return total<=TV_FILE_LIMIT&&block.start>=0&&block.length>0&&block.length<=TV_FILE_BLOCK&&
        block.start<=total-block.length;
}
#endif
