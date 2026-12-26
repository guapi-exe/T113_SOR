/* Independently sample the kernel GPIO debug view. No pins are requested or driven. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
static long long ms(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (long long)t.tv_sec*1000+t.tv_nsec/1000000;}
int main(int argc,char **argv){
 int fd=open("/sys/kernel/debug/gpio",O_RDONLY);if(fd<0)return 1;
 long long start=ms();int window=argc==2?atoi(argv[1]):180,previous=-1;unsigned polls=0;
 setvbuf(stdout,NULL,_IOLBF,0);
 while(ms()-start<1000LL*window){
  char buf[8192],*line,*end;int n;int v=0,seen=0;int pins[]={138,130,139};
  lseek(fd,0,SEEK_SET);n=read(fd,buf,sizeof(buf)-1);if(n<=0)return 2;buf[n]=0;line=buf;
  while((end=strchr(line,'\n'))){*end=0;int num;if(sscanf(line," gpio-%d",&num)==1)for(int i=0;i<3;i++)if(num==pins[i]){seen|=1<<i;if(strstr(line," hi"))v|=1<<i;}line=end+1;}
  if(seen==7&&v!=previous){printf("%lld ms  PE10_A=%d PE2_B=%d PE11_SW=%d\n",ms()-start,v&1,(v>>1)&1,(v>>2)&1);previous=v;}
  polls++;usleep(3000);
 }
 printf("END polls=%u duration_ms=%lld\n",polls,ms()-start);close(fd);return 0;
}

