#include "desk_battery.h"
#include "battery_control.h"

#if defined(__linux__) && defined(__arm__)
#include "panel_bus.h"
#include "power_lease.h"
#include <dirent.h>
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
    int stop[2], running, verified, requested;
    BatLimits limits;
    BatSample sample;
    uint64_t updated;
} svc={.requested=-1};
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

/* PD13 is not the charger's interrupt (PD12). Request only an input,
 * without bias or drive: the board's pull-ups and Q2 set the level. */
static int supply_line(void)
{
    struct gpiochip_info chip={0};
    struct gpiohandle_request r={0};
    int fd=open("/dev/gpiochip0",O_RDONLY|O_CLOEXEC);
    if (fd<0) return -1;
    r.lineoffsets[0]=109; r.lines=1; r.flags=GPIOHANDLE_REQUEST_INPUT;
    strcpy(r.consumer_label,"dsc-v2-source");
    int ok=ioctl(fd,GPIO_GET_CHIPINFO_IOCTL,&chip)==0 && chip.lines>109 &&
        !strcmp(chip.label,"2000000.pinctrl") && !ioctl(fd,GPIO_GET_LINEHANDLE_IOCTL,&r);
    close(fd);
    if (!ok) return -1;
    if (fcntl(r.fd,F_SETFD,FD_CLOEXEC)<0) { close(r.fd); return -1; }
    return r.fd;
}

static int read_source(int fd)
{
    struct gpiohandle_data d={0};
    if (fd<0 || ioctl(fd,GPIOHANDLE_GET_LINE_VALUES_IOCTL,&d)) return -1;
    return !!d.values[0];
}

static int usb_host(void)
{
    int state=-1;
    DIR *dir=opendir("/sys/class/udc");
    if (!dir) return state;
    struct dirent *entry;
    while ((entry=readdir(dir))) {
        if (*entry->d_name=='.') continue;
        char p[320],value[48];
        snprintf(p,sizeof p,"/sys/class/udc/%s/state",entry->d_name);
        FILE *f=fopen(p,"r");
        if (!f) continue;
        if (fgets(value,sizeof value,f)) state=!strncmp(value,"configured",10);
        fclose(f);
        if (state==1) break;
    }
    closedir(dir);
    return state;
}

static int current_pwm(void)
{
    FILE *f=fopen("/sys/class/pwm/pwmchip0/pwm7/duty_cycle","r");
    unsigned duty=0;
    if (!f) return -1;
    int ok=fscanf(f,"%u",&duty)==1 && duty<=50000;
    fclose(f);
    return ok?(int)((duty+250)/500):-1;
}

static void publish(int cap,uint64_t now)
{
    dsc_energy_write(DSC_ENERGY_FILE,DSC_ENERGY_FILE ".tmp",now,cap);
}

static void *worker(void *unused)
{
    (void)unused;
    BatControl ctrl={0};
    BatGuard guard={0};
    GoodixBus wire={.fd=-1};
    BatBus bus={&wire,chip_read,chip_write,wait_ms};
    struct pollfd wake={svc.stop[0],POLLIN,0};
    int pin=-1,previous=-1,was_fresh=0;
    for (;;) {
        BatSample sample={0};
        uint64_t now=micros()/1000;
        if (pin<0) pin=supply_line();
        int line=read_source(pin);
        int usb=usb_host();
        if (line<0 || line!=previous || line==1) ctrl.inhibit_ramp=1;
        if (wire.fd>=0 || wires(&wire)) bat_poll(&ctrl,&svc.limits,&bus,now,&sample);
        else sample.reason="gpio-unavailable";
        int after=read_source(pin);
        /* A normal unplug also switches ST high. Only a still-live POWER
         * input with ST high proves the direct rail failed. If ST moved in
         * the middle of this sample, re-sample before deciding. */
        int transitioning=line!=after || (line==1 && previous==0 && sample.power);
        if (transitioning) line=-1;
        if (after<0 && pin>=0) { close(pin);pin=-1; }
        int actual=current_pwm();
        pthread_mutex_lock(&lock);
        int requested=svc.requested;
        pthread_mutex_unlock(&lock);
        bat_observe(&sample,&guard,now,line,usb,0,svc.verified,requested,actual);
        if (!bat_derate(&ctrl,&bus,&sample,now)) {
            sample.guard.brightness_cap=DSC_ENERGY_SAFE;
            sample.guard.limit_reason="sensor-fault";
        }
        pthread_mutex_lock(&lock);
        /* A slider or sleep transition could have arrived while sampling. */
        sample.requested=svc.requested;
        svc.sample=sample; svc.updated=now;
        pthread_mutex_unlock(&lock);
        publish(sample.guard.brightness_cap,now);
        /* Confirm an empty socket promptly and recheck the first lost
         * conversion in 50 ms. A persistent NACK stays at the 1 Hz rate. */
        int recheck=transitioning || (!sample.fresh && (was_fresh || ctrl.empty_samples==1));
        previous=after;
        was_fresh=sample.fresh;
        int rc;
        /* Check the mux more often than the ADC. Break immediately on a rail
         * change, including a bouncing line; no slow I2C on the render path. */
        do {
            do { rc=poll(&wake,1,pin<0?1000:50); } while (rc<0 && errno==EINTR);
            if (rc!=0 || recheck) break;
            int changed=pin>=0 && read_source(pin)!=previous;
            int lost=!changed && sample.fresh && sample.power &&
                sample.guard.brightness_cap>DSC_ENERGY_SAFE && !bat_power_good(&bus);
            if (changed || lost) {
                /* Revoke even a transient POWER loss before sampling again.
                 * Normal unplug onto a healthy DATA rail is not brownout. */
                ctrl.inhibit_ramp=1;
                pthread_mutex_lock(&lock);
                svc.sample.guard.brightness_cap=DSC_ENERGY_SAFE;
                svc.sample.guard.limit_reason="startup";
                pthread_mutex_unlock(&lock);
                publish(DSC_ENERGY_SAFE,micros()/1000);
                break;
            }
        } while (micros()/1000-now<1000);
        if (rc!=0) break;
    }
    if (pin>=0) close(pin);
    publish(DSC_ENERGY_SAFE,micros()/1000);
    if (wire.fd>=0) {
        for (int i=0;i<3 && ctrl.owns_input;i++) if (!bat_release(&ctrl,&bus)) wait_ms(10);
        if (ctrl.owns_input) fprintf(stderr,"Battery: could not confirm fallback input limit\n");
        bus_close(&wire);
    }
    return NULL;
}

static pthread_once_t board_once=PTHREAD_ONCE_INIT;
static int fitted_v2;
static void check_board(void)
{
    char data[sizeof fitted];
    fitted_v2=factory_data("/etc/dsc-storage/battery-v2",data,sizeof data) && !strcmp(data,fitted);
}
int desk_battery_v2(void)
{
    pthread_once(&board_once,check_board);
    return fitted_v2;
}

int desk_battery_cap(void)
{
    if (!desk_battery_v2()) return 100;
    pthread_mutex_lock(&lock);
    int cap=svc.sample.guard.brightness_cap;
    uint64_t updated=svc.updated;
    pthread_mutex_unlock(&lock);
    return cap>=1 && cap<=100 && micros()/1000-updated<=3500?cap:DSC_ENERGY_SAFE;
}

void desk_battery_brightness(int requested,int actual)
{
    if (!desk_battery_v2()) return;
    pthread_mutex_lock(&lock);
    if (requested>=0) svc.sample.requested=svc.requested=requested;
    if (actual>=0) svc.sample.actual=actual;
    pthread_mutex_unlock(&lock);
}


void desk_battery_start(void)
{
    char data[512];
    if (svc.running || !desk_battery_v2()) return;
    unlink(DSC_ENERGY_FILE ".tmp");
    publish(DSC_ENERGY_SAFE,micros()/1000);
    svc.sample.reason="unsupported-board";
    if (!matches("/proc/device-tree/model","T113-S3 custom board, UART3 SPI NAND bring-up") ||
        !matches("/proc/device-tree/soc@3000000/twi@2502400/status","disabled")) return;
    const char *safe=getenv("DSC_SAFE_MODE");
    int allow=(!safe || !strcmp(safe,"0")) && factory_data("/etc/dsc/battery-supply.json",data,sizeof data);
    svc.limits=bat_parse_limits(allow?data:NULL);
    /* Temperature qualification does not grant higher charge current. */
    svc.verified=svc.limits.pack_ma || (factory_data("/etc/dsc/battery-ntc",data,sizeof data) &&
        !strcmp(data,"DSC-V2-CELL-10K-B3950\n"));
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
int desk_battery_cap(void) {return 100;}
void desk_battery_brightness(int requested,int actual) { (void)requested; (void)actual; }
void desk_battery_start(void) {}
void desk_battery_stop(void) {}
DeskBatteryView desk_battery_view(void) { DeskBatteryView off={0}; return off; }
cJSON *desk_battery_status(void)
{
    const BatSample empty={0};
    return bat_snapshot(&empty,0);
}
#endif
