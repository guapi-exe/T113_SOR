/* A small, private lease shared with the separate USB/Wi-Fi receiver.
 * Both clocks are CLOCK_MONOTONIC. Never persist counters or ADC samples
 * on NAND. A missing/stopped worker cannot grant a bright screen. */
#ifndef DSC_POWER_LEASE_H
#define DSC_POWER_LEASE_H
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#define DSC_ENERGY_FILE "/tmp/dsc-battery-limit"
#define DSC_ENERGY_SAFE 8
static inline int dsc_energy_write(const char *path,const char *tmp,uint64_t ms,int cap)
{
    char data[64];
    int n=snprintf(data,sizeof data,"V1 %llu %d\n",(unsigned long long)ms,cap);
    if (cap<1 || cap>100 || n<=0 || (size_t)n>=sizeof data) return 0;
    int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if (fd<0) return 0;
    int ok=write(fd,data,n)==n;
    if (close(fd) || !ok || rename(tmp,path)) { unlink(tmp); return 0; }
    return 1;
}
static inline int dsc_energy_read(const char *path,uint64_t now)
{
    char data[64],extra;
    struct stat st;
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
    if (fd<0) return DSC_ENERGY_SAFE;
    int valid=!fstat(fd,&st) && S_ISREG(st.st_mode) && !st.st_uid &&
        st.st_nlink==1 && !(st.st_mode&0077) && st.st_size>0 && st.st_size<(off_t)sizeof data;
    ssize_t n=valid ? read(fd,data,sizeof data-1) : -1;
    close(fd);
    if (n<=0 || n!=st.st_size) return DSC_ENERGY_SAFE;
    data[n]=0;
    unsigned long long then;
    int cap;
    if (sscanf(data,"V1 %llu %d %c",&then,&cap,&extra)!=2 || then>now || now-then>3500 ||
        cap<1 || cap>100) return DSC_ENERGY_SAFE;
    return cap;
}
#endif
