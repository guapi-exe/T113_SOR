/* No bridge reset, AUX traffic, timing writes or PWM changes here. The only
 * write to the LT8911EXB selects its register page (FF). GPIO line ownership
 * and the native display lock prevent races with touch, IMU or a running UI. */
#ifndef DSC_BOOT_INHERIT_H
#define DSC_BOOT_INHERIT_H
#include "panel_bus.h"
#define DISP_NODE "/proc/device-tree/soc@3000000/disp@5000000/"
static int exact_value(const char *path,const char *expected,size_t n){
    char data[96];int fd=open(path,O_RDONLY|O_CLOEXEC);
    if(fd<0)return 0;
    ssize_t size=read(fd,data,sizeof(data));close(fd);
    return size==(ssize_t)n&&!memcmp(data,expected,n);
}
static int bridge_page(GoodixBus *bus,unsigned page){
    int ok=bus_start(bus)&&send_byte(bus,0x52)&&send_byte(bus,0xff)&&send_byte(bus,page);
    int ended=bus_stop(bus);usleep(20);return ok&&ended;
}
static int bridge_byte(GoodixBus *bus,unsigned address,unsigned mask,unsigned expect){
    unsigned char v;
    int ok=read_reg(bus,0x29,0,address,&v,1);usleep(20);
    return ok&&(v&mask)==expect;
}
static int video_stable(GoodixBus *bus){
    return bridge_page(bus,0x87)&&bridge_byte(bus,0x37,2,2)&&
        bridge_page(bus,0xac)&&bridge_byte(bus,0x82,63,62)&&
        bridge_byte(bus,0x83,255,6)&&bridge_byte(bus,0x84,31,4)&&
        bridge_page(bus,0xa8)&&bridge_byte(bus,0x27,255,16)&&
        bridge_page(bus,0x85)&&bridge_byte(bus,0x50,255,3)&&
        bridge_byte(bus,0x76,255,6)&&bridge_byte(bus,0x77,255,13)&&
        bridge_page(bus,0xd0)&&bridge_byte(bus,0x82,255,16)&&
        bridge_byte(bus,0x83,255,0)&&bridge_byte(bus,0x85,255,6)&&
        bridge_byte(bus,0x86,255,0)&&bridge_byte(bus,0x87,16,16);
}
static int inherited_panel(void){
    static const char model[]="T113-S3 custom board, UART3 SPI NAND bring-up";
    static const char fb[]="43800000,800,600,10,1000,0,0,0,0";
    if(!exact_value(DISP_NODE "dsc,logo-v1","\0\0\0\1",4)||
       !exact_value(DISP_NODE "boot_disp","\0\0\1\0",4)||
       !exact_value(DISP_NODE "boot_fb0",fb,sizeof(fb))||
       !exact_value("/proc/device-tree/model",model,sizeof(model))||
       !exact_value("/proc/device-tree/soc@3000000/twi@2502800/status","disabled",9))return 0;
    int lock=open("/tmp/lv-native-display.lock",O_CREAT|O_RDWR|O_CLOEXEC,0600);
    if(lock<0||flock(lock,LOCK_EX|LOCK_NB)||!access(PWM "pwm7",F_OK))return 0;
    int fd=open("/dev/gpiochip0",O_RDONLY|O_CLOEXEC);
    struct gpiochip_info chip={0};GoodixBus bus;
    if(fd<0||ioctl(fd,GPIO_GET_CHIPINFO_IOCTL,&chip)<0||strcmp(chip.label,"2000000.pinctrl")||
       chip.lines<=GOODIX_SDA||!panel_bus_open(fd,&bus,"dsc-boot-check"))return 0;
    int ok=bridge_page(&bus,0x81)&&bridge_byte(&bus,0,255,0x17)&&
        bridge_byte(&bus,1,255,5)&&bridge_byte(&bus,2,255,0xe0)&&video_stable(&bus);
    if(ok){usleep(24000);ok=video_stable(&bus);}
    bus_close(&bus);close(fd);close(lock);
    if(ok)puts("DSC_UBOOT_V1 LINK_VERIFIED=1 RBR=06 lanes=4\nMIPI word_bytes=4096 active_lines=1536 pcr=stable");
    return ok;
}
#endif
