/* Run from tmpfs on T113 with the screen receiver idle. Same Cedar path,
 * no show, clocks, interrupts or panel writes. Input from native_clip.py. */
#include "video.h"
#include "avc_framing.h"
#include <stdlib.h>
#include <stdio.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>

static unsigned word(const uint8_t *p){uint32_t n;memcpy(&n,p,4);return n;} /* ARM LE */
static int64_t us(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1000000LL+t.tv_nsec/1000;}
static int cmp(const void *a,const void *b){int x=*(const int*)a,y=*(const int*)b;return (x>y)-(x<y);}
int main(int argc,char **argv){
    if(argc!=2){fprintf(stderr,"usage: ve_bench clip.bin\n");return 2;}
    int fd=open(argv[1],O_RDONLY);struct stat st;
    if(fd<0||fstat(fd,&st)||st.st_size<16||st.st_size>12*1024*1024)return 2;
    const uint8_t *b=mmap(NULL,st.st_size,PROT_READ,MAP_PRIVATE,fd,0);close(fd);
    if(b==MAP_FAILED)return 2;
    int hevc=!memcmp(b,"DSCH",4);
    if(!hevc&&memcmp(b,"DSC1",4))return 2;
    video_set_hevc(hevc);
    unsigned count=word(b+4),ref12=word(b+8),ref21=word(b+12);
    if(count<60||count>240)return 2;
    const uint8_t *packet[240];unsigned size[240];int times[240];
    size_t pos=16;
    for(unsigned i=0;i<count;i++){
        if(pos+4>(size_t)st.st_size)return 2;
        unsigned n=word(b+pos);pos+=4;
        if(!n||n>1048576||pos+n>(size_t)st.st_size)return 2;
        packet[i]=b+pos;size[i]=n;pos+=n;
    }
    if(pos!=(size_t)st.st_size)return 2;
    uint8_t *unit=malloc(1048576);if(!unit)return 2;
    video_set_mode(3,-1,1);
    unsigned seq=0;int rc=1;
    for(int pass=0;pass<4;pass++){
        int64_t start=us(),prev=start;unsigned slow=0;
        for(unsigned i=0;i<count;i++){
            size_t n=avc_lengths(packet[i],size[i],unit,1048576);
            ++seq;
            if(!n||video_decode(unit,n,seq)!=1||video_sequence()!=seq){
                fprintf(stderr,"decode error at %u\n",seq);goto done;
            }
            int64_t now=us();times[i]=(int)(now-prev);prev=now;
            slow+=times[i]>16667;
        }
        unsigned crc=video_crc();
        qsort(times,count,sizeof(int),cmp);
        printf("pass=%d frames=%u fps=%.3f p95_us=%d worst_us=%d over_budget=%u crc=%08x match=%d\n",
            pass,count,1e6*count/(prev-start),times[(count*95-1)/100],times[count-1],slow,crc,crc==ref12||crc==ref21);
        fflush(stdout);
        if(crc!=ref12&&crc!=ref21)goto done;
    }
    rc=0;
done:
    video_close();free(unit);munmap((void*)b,st.st_size);return rc;
}
