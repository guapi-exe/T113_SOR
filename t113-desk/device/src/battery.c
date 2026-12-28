#include "desk_battery.h"
#include "battery_control.h"

#if defined(__linux__) && defined(__arm__)
#include "panel_bus.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <pthread.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/types.h>

/* PB4/PB5 are dedicated on the battery assembly. A matching T113 alone
 * is not an indication that the option is populated. */
enum { BAT_SCL=36, BAT_SDA=37, U73=0x6b };
static const char fitted[]="DSC-T113S3-BATTERY-V2\n";
static struct {
    pthread_t thread;
    int stop[2], running;
    BatLimits limits;
    BatSample sample;
    uint64_t updated;
} svc;
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;

static int matches(const char *path,const char *expected)
{
    char buf[128];
    FILE *in=fopen(path,"rb");
    if (!in) return 0;
    size_t n=fread(buf,1,sizeof buf,in);
    fclose(in);
    return n==strlen(expected)+1 && !memcmp(buf,expected,n);
}

static int factory_data(const char *path,char *buf,size_t cap)
{
    struct stat st;
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if (fd<0) return 0;
    int good=fstat(fd,&st)==0 && S_ISREG(st.st_mode) && !st.st_uid &&
        !(st.st_mode&0022) && st.st_nlink==1 && st.st_size>0 && st.st_size<(off_t)cap;
    ssize_t n=good?read(fd,buf,cap):-1;
    close(fd);
    if (n<=0 || n!=st.st_size || memchr(buf,0,(size_t)n)) return 0;
    buf[n]=0;
    return 1;
}

static int chip_read(void *ctx,unsigned reg,uint8_t *val)
{
    return read_reg((GoodixBus*)ctx,U73,0,reg,val,1);
}
static int chip_write(void *ctx,unsigned reg,uint8_t val)
{
    if (reg!=0 && reg!=1 && reg!=2 && !(reg==0x11 && val==0xa0)) return 0;
    GoodixBus *bus=(GoodixBus*)ctx;
    int ok=bus_start(bus) && send_byte(bus,U73<<1) && send_byte(bus,reg) && send_byte(bus,val);
    return bus_stop(bus) && ok;
}
static void wait_ms(unsigned ms) { usleep(ms*1000); }

static int wires(GoodixBus *bus)
{
    struct gpiochip_info info={0};
    int fd=open("/dev/gpiochip0",O_RDONLY|O_CLOEXEC);
    if (fd<0) return 0;
    int ok=ioctl(fd,GPIO_GET_CHIPINFO_IOCTL,&info)==0 && info.lines>BAT_SDA &&
        !strcmp(info.label,"2000000.pinctrl") &&
        open_drain_pair(fd,bus,"dsc-battery-v2",BAT_SCL,BAT_SDA);
    close(fd);
    if (!ok) return 0;
    if (fcntl(bus->fd,F_SETFD,FD_CLOEXEC)<0 || bus_level(bus,0)!=1 || bus_level(bus,1)!=1) {
        bus_close(bus); bus->fd=-1; return 0;
    }
    return 1;
}

static void *worker(void *unused)
{
    (void)unused;
    BatControl ctrl={0};
    GoodixBus wire={.fd=-1};
    BatBus bus={&wire,chip_read,chip_write,wait_ms};
    struct pollfd wake={svc.stop[0],POLLIN,0};
    for (;;) {
        BatSample sample={0};
        uint64_t now=micros()/1000;
        if (wire.fd>=0 || wires(&wire)) bat_poll(&ctrl,&svc.limits,&bus,now,&sample);
        else sample.reason="gpio-unavailable";
        pthread_mutex_lock(&lock);
        svc.sample=sample; svc.updated=now;
        pthread_mutex_unlock(&lock);
        int rc;
        do { rc=poll(&wake,1,sample.present || ctrl.owns_input?1000:5000); }
        while (rc<0 && errno==EINTR);
        if (rc!=0) break;
    }
    if (wire.fd>=0) {
        for (int i=0;i<3 && ctrl.owns_input;i++) if (!bat_release(&ctrl,&bus)) wait_ms(10);
        if (ctrl.owns_input) fprintf(stderr,"Battery: could not confirm fallback input limit\n");
        bus_close(&wire);
    }
    return NULL;
}

int desk_battery_v2(void)
{
    char data[sizeof fitted];
    return factory_data("/etc/dsc-storage/battery-v2",data,sizeof data) && !strcmp(data,fitted);
}

void desk_battery_start(void)
{
    char data[512];
    if (svc.running || !desk_battery_v2()) return;
    svc.sample.reason="unsupported-board";
    if (!matches("/proc/device-tree/model","T113-S3 custom board, UART3 SPI NAND bring-up") ||
        !matches("/proc/device-tree/soc@3000000/twi@2502400/status","disabled")) return;
    const char *safe=getenv("DSC_SAFE_MODE");
    int allow=(!safe || !strcmp(safe,"0")) && factory_data("/etc/dsc/battery-supply.json",data,sizeof data);
    svc.limits=bat_parse_limits(allow?data:NULL);
    svc.sample.reason="service-error";
    if (pipe(svc.stop)) return;
    if (fcntl(svc.stop[0],F_SETFD,FD_CLOEXEC)==0 && fcntl(svc.stop[1],F_SETFD,FD_CLOEXEC)==0) {
        svc.sample.reason="starting";
        if (!pthread_create(&svc.thread,NULL,worker,NULL)) { svc.running=1; return; }
    }
    svc.sample.reason="service-error";
    close(svc.stop[0]); close(svc.stop[1]);
}

void desk_battery_stop(void)
{
    if (!svc.running) return;
    close(svc.stop[1]);
    pthread_join(svc.thread,NULL);
    close(svc.stop[0]); svc.running=0;
}

static BatSample latest_sample(uint64_t *age)
{
    pthread_mutex_lock(&lock);
    BatSample sample=svc.sample;
    *age=micros()/1000-svc.updated;
    pthread_mutex_unlock(&lock);
    return sample;
}

DeskBatteryView desk_battery_view(void)
{
    uint64_t age;
    BatSample sample=latest_sample(&age);
    return bat_view(&sample,age);
}

cJSON *desk_battery_status(void)
{
    uint64_t age;
    BatSample sample=latest_sample(&age);
    return bat_snapshot(&sample,age);
}
#else
int desk_battery_v2(void) {return 0;}
void desk_battery_start(void) {}
void desk_battery_stop(void) {}
DeskBatteryView desk_battery_view(void) { DeskBatteryView off={0}; return off; }
cJSON *desk_battery_status(void)
{
    const BatSample empty={0};
    return bat_snapshot(&empty,0);
}
#endif
