/* The compact DSC kernel has USB host and usbfs but no usbhid. Only take
 * unbound non-boot HID pads and known wired XUSB pads. Never detach a kernel driver, reconfigure a
 * USB device, or change the USB0 gadget role. One outstanding interrupt URB. */
#include <linux/usbdevice_fs.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <stdio.h>

typedef struct {
    PocketHid layout;
    uint8_t data[128];
    unsigned keys,received;
    struct usbdevfs_urb urb;
} PocketUsb;

static int pad_attr(int dir,const char *file,int base){
    int fd=openat(dir,file,O_RDONLY|O_CLOEXEC);if(fd<0)return -1;
    char buf[32];ssize_t n=read(fd,buf,sizeof buf-1);close(fd);
    if(n<1)return -1;
    buf[n]=0;char *end;long num=strtol(buf,&end,base);
    return end==buf||num<0||num>0xffff?-1:(int)num;
}
static int usb_input_ep(int dir,unsigned *length){
    int copy=dup(dir);if(copy<0)return 0;
    DIR *entries=fdopendir(copy);if(!entries){close(copy);return 0;}
    struct dirent *ent;int endpoint=0;
    while((ent=readdir(entries))){
        if(strncmp(ent->d_name,"ep_8",4))continue;
        int ep=openat(dir,ent->d_name,O_DIRECTORY|O_RDONLY|O_CLOEXEC);if(ep<0)continue;
        int code=pad_attr(ep,"bEndpointAddress",16),attr=pad_attr(ep,"bmAttributes",16);
        int packet=pad_attr(ep,"wMaxPacketSize",16);close(ep);
        if(code>=0x81&&code<=0x8f&&attr>=0&&(attr&3)==3&&packet>0&&packet<=128){
            *length=(unsigned)packet;endpoint=code;break;
        }
    }
    closedir(entries);return endpoint;
}
static int try_usb_pad(PocketPad *p,int dir){
    struct stat driver;
    if(fstatat(dir,"driver",&driver,AT_SYMLINK_NOFOLLOW)==0||errno!=ENOENT)return 0;
    int cls=pad_attr(dir,"bInterfaceClass",16),sub=pad_attr(dir,"bInterfaceSubClass",16);
    int proto=pad_attr(dir,"bInterfaceProtocol",16);
    int wired=cls==0xff&&sub==0x5d&&proto==1&&
              pocket_wired_360(pad_attr(dir,"../idVendor",16),pad_attr(dir,"../idProduct",16));
    if(!wired&&(cls!=3||sub!=0||proto!=0))return 0;
    int num=pad_attr(dir,"bInterfaceNumber",16),bus=pad_attr(dir,"../busnum",10),dev=pad_attr(dir,"../devnum",10);
    if(num<0||num>255||bus<=0||bus>999||dev<=0||dev>127)return 0;
    unsigned length=0;int ep=usb_input_ep(dir,&length);if(!ep||(wired&&length<20))return 0;
    char path[64];snprintf(path,sizeof path,"/dev/bus/usb/%03d/%03d",bus,dev);
    int fd=open(path,O_RDWR|O_CLOEXEC|O_NOFOLLOW);if(fd<0)return 0;
    /* No DISCONNECT_CLAIM: a concurrent bind belongs to the system. Closing
     * the fd releases the interface, including early descriptor failures. */
    unsigned interface=(unsigned)num;
    if(ioctl(fd,USBDEVFS_CLAIMINTERFACE,&interface)<0){close(fd);return 0;}
    uint8_t desc[1024];
    struct usbdevfs_ctrltransfer get={.bRequestType=0x81,.bRequest=6,.wValue=0x2200,
        .wIndex=(unsigned short)num,.wLength=sizeof desc,.timeout=40,.data=desc};
    int n=wired?1:ioctl(fd,USBDEVFS_CONTROL,&get);
    PocketUsb *usb=n>0?calloc(1,sizeof *usb):NULL;
    if(!usb||(!wired&&(!pocket_hid_parse(&usb->layout,desc,(size_t)n)||
       (usb->layout.bits+7)/8+(usb->layout.id?1:0)>length))){free(usb);close(fd);return 0;}
    usb->urb.type=USBDEVFS_URB_TYPE_INTERRUPT;usb->urb.endpoint=(uint8_t)ep;
    usb->urb.buffer=usb->data;usb->urb.buffer_length=(int)length;
    if(ioctl(fd,USBDEVFS_SUBMITURB,&usb->urb)<0){close(fd);free(usb);return 0;}
    p->model=((unsigned)pad_attr(dir,"../idVendor",16)<<16)|(pad_attr(dir,"../idProduct",16)&65535u);
    p->handle=fd+1;p->kind=wired?PK_USB_360:PK_USB_HID;p->usb=usb;return 1;
}
static void discover_usb_pad(PocketPad *p){
    DIR *dir=opendir("/sys/bus/usb/devices");if(!dir)return;
    struct dirent *e;
    while(!p->handle&&(e=readdir(dir))){
        if(!strchr(e->d_name,':')||!strchr(e->d_name,'-'))continue;
        int fd=openat(dirfd(dir),e->d_name,O_DIRECTORY|O_RDONLY|O_CLOEXEC);if(fd<0)continue;
        try_usb_pad(p,fd);close(fd);
    }
    closedir(dir);
}
static int sample_usb_pad(PocketPad *p,unsigned *keys){
    PocketUsb *usb=p->usb;int fd=p->handle-1;
    struct usbdevfs_urb *done=NULL;
    if(ioctl(fd,USBDEVFS_REAPURBNDELAY,&done)<0){
        if(errno!=EAGAIN&&errno!=EINTR)return 0;
    }else{
        if(done!=&usb->urb||done->status||done->actual_length<0||done->actual_length>done->buffer_length)return 0;
        int r=p->kind==PK_USB_360?pocket_360_report(usb->data,(size_t)done->actual_length,&usb->keys):
               pocket_hid_report(&usb->layout,usb->data,(size_t)done->actual_length,&usb->keys);
        if(r<0)return 0;
        if(r>0)usb->received=1;
        if(ioctl(fd,USBDEVFS_SUBMITURB,&usb->urb)<0)return 0;
    }
    *keys=usb->keys;return usb->received?1:2;
}
