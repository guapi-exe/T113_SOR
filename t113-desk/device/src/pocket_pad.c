/* One gamepad in the active Pocket window. Do not grab other system inputs. */
#include "pocket_internal.h"
#include "pocket_hid.h"
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <xinput.h>
#include <mmsystem.h>
static int win_joystick(PocketPad *p,unsigned *keys){
    UINT first=p->handle?(UINT)(p->handle-1):0,limit=p->handle?first+1:joyGetNumDevs();
    for(UINT i=first;i<limit&&i<16;i++){
        JOYINFOEX state={0};state.dwSize=sizeof state;
        state.dwFlags=JOY_RETURNX|JOY_RETURNY|JOY_RETURNPOV|JOY_RETURNBUTTONS;
        if(joyGetPosEx(i,&state)!=JOYERR_NOERROR)continue;
        if(!p->handle){
            JOYCAPSW caps;
            if(joyGetDevCapsW(i,&caps,sizeof caps)!=JOYERR_NOERROR||caps.wNumButtons<2||caps.wNumAxes<2)continue;
            p->handle=(int)i+1;p->kind=PK_WINMM;p->model=((unsigned)caps.wMid<<16)|caps.wPid;p->button_count=caps.wNumButtons;
            p->axis_min[0]=caps.wXmin;p->axis_min[1]=caps.wYmin;
            p->axis_max[0]=caps.wXmax;p->axis_max[1]=caps.wYmax;
            p->axes=caps.wCaps&JOYCAPS_HASPOV;
        }
        unsigned b=pocket_button_bits(state.dwButtons,p->button_count);
        b|=pocket_axis(state.dwXpos,p->axis_min[0],p->axis_max[0],0);
        b|=pocket_axis(state.dwYpos,p->axis_min[1],p->axis_max[1],1);
        if(p->axes&&state.dwPOV<36000)b|=pocket_hat(((state.dwPOV+2250)/4500)%8);
        *keys=b;return 1;
    }
    return 0;
}
static int sample(PocketPad *p,unsigned *keys){
    if(p->kind==PK_WINMM)return win_joystick(p,keys);
    XINPUT_STATE state;
    int first=p->handle?p->handle-1:0,last=p->handle?p->handle:4;
    for(int i=first;i<last;i++){
        if(XInputGetState(i,&state)!=ERROR_SUCCESS)continue;
        p->handle=i+1;p->kind=PK_XINPUT;p->model=(unsigned)i+1;XINPUT_GAMEPAD *g=&state.Gamepad;unsigned k=g->wButtons,b=0;
        if((k&XINPUT_GAMEPAD_DPAD_LEFT)||g->sThumbLX< -14000)b|=PK_LEFT;
        if((k&XINPUT_GAMEPAD_DPAD_RIGHT)||g->sThumbLX>14000)b|=PK_RIGHT;
        if((k&XINPUT_GAMEPAD_DPAD_UP)||g->sThumbLY>14000)b|=PK_UP;
        if((k&XINPUT_GAMEPAD_DPAD_DOWN)||g->sThumbLY< -14000)b|=PK_DOWN;
        if(k&XINPUT_GAMEPAD_A)b|=PK_A;
        if(k&XINPUT_GAMEPAD_B)b|=PK_B;
        if(k&XINPUT_GAMEPAD_Y)b|=PK_MENU;
        if(k&XINPUT_GAMEPAD_X)b|=PK_VIEW_KEY;
        if(k&XINPUT_GAMEPAD_LEFT_SHOULDER)b|=PK_L;
        if(k&XINPUT_GAMEPAD_RIGHT_SHOULDER)b|=PK_R;
        if(k&XINPUT_GAMEPAD_START)b|=PK_START;
        if(k&XINPUT_GAMEPAD_BACK)b|=PK_SELECT;
        *keys=b;return 1;
    }
    return !p->handle&&win_joystick(p,keys);
}
#elif defined(__linux__)
#include <linux/input.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <errno.h>
#include "pocket_usb.inc"
static int bit(const unsigned char *bits,int k){return bits[k>>3]&(1u<<(k&7));}
static const int axes[]={ABS_X,ABS_Y,ABS_HAT0X,ABS_HAT0Y};
static void discover(PocketPad *p){
    DIR *dir=opendir("/dev/input");if(!dir)return;
    struct dirent *e;
    while((e=readdir(dir))){
        if(strncmp(e->d_name,"event",5))continue;
        /* Don't activate the board's audio jack detector on every rescan. */
        char sys[384];snprintf(sys,sizeof sys,"/sys/class/input/%s/device",e->d_name);
        int dev=open(sys,O_DIRECTORY|O_RDONLY|O_CLOEXEC);
        if(dev>=0){
            int bus=pad_attr(dev,"id/bustype",16);close(dev);
            if(bus==BUS_HOST||bus==BUS_I2C||bus==BUS_SPI)continue;
        }
        int fd=openat(dirfd(dir),e->d_name,O_NOFOLLOW|O_NONBLOCK|O_RDONLY|O_CLOEXEC);
        if(fd<0)continue;
        unsigned char keys[(KEY_MAX+8)/8]={0},abs[(ABS_MAX+8)/8]={0};
        if(ioctl(fd,EVIOCGBIT(EV_KEY,sizeof keys),keys)<0||bit(keys,BTN_TOUCH)){
            close(fd);continue;
        }
        ioctl(fd,EVIOCGBIT(EV_ABS,sizeof abs),abs);
        if(!(bit(keys,BTN_DPAD_UP)&&bit(keys,BTN_DPAD_LEFT))&&
            !(bit(abs,ABS_HAT0X)&&bit(abs,ABS_HAT0Y))&&!(bit(abs,ABS_X)&&bit(abs,ABS_Y))){close(fd);continue;}
        unsigned base=bit(keys,BTN_GAMEPAD)?BTN_GAMEPAD:bit(keys,BTN_JOYSTICK)?BTN_JOYSTICK:BTN_0;
        if(!bit(keys,base)||!bit(keys,base+1)){close(fd);continue;}
        /* Generic USB encoders expose contiguous usage numbers; xpad and
         * gamepad-aware drivers expose named buttons with gaps. */
        if(base!=BTN_GAMEPAD||(bit(keys,BTN_C)&&!bit(keys,BTN_START))){
            p->button_base=base;
            for(int i=0;i<12;i++)if(bit(keys,base+i))p->button_count=i+1;
        }
        struct input_id id={0};ioctl(fd,EVIOCGID,&id);
        p->model=((unsigned)id.vendor<<16)|id.product;
        p->kind=id.bustype==BUS_USB?PK_EVDEV_USB:PK_EVDEV;
        p->axes=0;
        for(int i=0;i<4;i++)if(bit(abs,axes[i]))p->axes|=1u<<i;
        p->handle=fd+1;break;
    }
    closedir(dir);
}
static int sample(PocketPad *p,unsigned *keys){
    if(!p->handle)discover(p);
    if(!p->handle)discover_usb_pad(p);
    if(p->usb)return sample_usb_pad(p,keys);
    if(!p->handle)return 0;
    int fd=p->handle-1;struct input_event batch[32];
    /* Each open file has a separate queue. Snapshot after changes, including
       queue overflow. Avoid axis ioctls on every idle frame. */
    ssize_t n=read(fd,batch,sizeof batch);
    if(n==0||(n<0&&errno!=EAGAIN&&errno!=EINTR))return 0;
    if(n<0&&p->neutral){*keys=p->previous;return 1;}
    unsigned char pressed[(KEY_MAX+8)/8]={0};
    if(ioctl(fd,EVIOCGKEY(sizeof pressed),pressed)<0)return 0;
    static const struct {int code;unsigned key;} map[]={
        {BTN_SOUTH,PK_A},{BTN_EAST,PK_B},{BTN_X,PK_VIEW_KEY},{BTN_Y,PK_MENU},
        {BTN_TL,PK_L},{BTN_TR,PK_R},{BTN_START,PK_START},{BTN_SELECT,PK_SELECT},
        {BTN_DPAD_LEFT,PK_LEFT},{BTN_DPAD_RIGHT,PK_RIGHT},{BTN_DPAD_UP,PK_UP},{BTN_DPAD_DOWN,PK_DOWN}
    };
    unsigned b=0;
    if(p->button_base){
        unsigned bits=0;
        for(unsigned i=0;i<p->button_count;i++)if(bit(pressed,p->button_base+i))bits|=1u<<i;
        b=pocket_button_bits(bits,p->button_count);
    }
    for(unsigned i=0;i<sizeof map/sizeof map[0];i++){
        if(p->button_base&&map[i].code<BTN_DPAD_UP)continue;
        if(bit(pressed,map[i].code))b|=map[i].key;
    }
    for(int i=0;i<4;i++)if(p->axes&(1u<<i)){
        struct input_absinfo a;
        if(ioctl(fd,EVIOCGABS(axes[i]),&a)<0)return 0;
        b|=pocket_axis(a.value,a.minimum,a.maximum,i&1);
    }
    *keys=b;return 1;
}
#else
static int sample(PocketPad *p,unsigned *keys){(void)p;(void)keys;return 0;}
#endif
void pocket_pad_close(PocketPad *p){
#ifdef __linux__
    if(p->handle)close(p->handle-1);
    free(p->usb);
#endif
    memset(p,0,sizeof *p);
}
int pocket_pad_poll(Desk *d,uint64_t now){
    if(!d->pocket)return 0;
    PocketPad *p=&d->pocket->pad;
    if(now<p->again||(!p->handle&&now<p->scan_after))return 0;
    p->again=now+8;unsigned keys=0;
    int old=p->kind,rc=sample(p,&keys);
    /* USB HID may not send a report until a button is pressed. Change the
       layout on discovery, but never synthesise a neutral report. */
    if(!old&&p->kind&&rc)pocket_pad_attached(d);
    if(!rc){
        int detached=p->handle!=0;
        pocket_pad_close(p);p->scan_after=now+1000;
        if(!detached)return 0;
        if(pocket_pad_apply(d,0,0,now))return 1;
    }else if(rc==1&&pocket_pad_apply(d,1,pocket_directions(keys),now))return 1;
    if(old!=p->kind){char why[DESK_ERR];desk_render(d,why);return 1;}
    return 0;
}
