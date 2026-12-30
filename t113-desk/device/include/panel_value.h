#ifndef DSC_PANEL_VALUE_H
#define DSC_PANEL_VALUE_H
#include <fcntl.h>
#include <string.h>
#include <unistd.h>
static int exact_value(const char *path,const char *expected,size_t n){
    char data[96];int fd=open(path,O_RDONLY|O_CLOEXEC);
    if(fd<0)return 0;
    ssize_t size=read(fd,data,sizeof(data));close(fd);
    return size==(ssize_t)n&&!memcmp(data,expected,n);
}
#endif
