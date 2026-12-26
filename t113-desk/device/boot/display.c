/* DSC T113-S3, 128 MiB, U-Boot 2018.05 standalone ABI. No U4 writes.
 * Display-only bring-up for the fixed iPad34 panel. No DRAM/CPU changes.
 * Register layout: Tina 5.4.61 sun8iw20, lowlevel_v2x, DSI_VERSION_40.
 * Fallback: on any error reload the unmodified aud_select boot image. */
#include <stdint.h>
#include <stddef.h>
#include "payload.h"
#define N(a) (sizeof(a)/sizeof((a)[0]))
#define MMIO(p) (*(volatile uint32_t *)(uintptr_t)(p))
#define BIT(n) (1u<<(n))
enum { PIO=0x02000000, CCU=0x02001000, PWM=0x02000c00, DE=0x05000000,
       MIX=0x05100000, BLD=MIX+0x1000, UI=MIX+0x3000, TOP=0x05460000,
       TCON=0x05461000, DSI=0x05450000, PHY=DSI+0x1000, UART=0x02500c00,
       IMG=0x45000000, IMAGE_SIZE=0x3c4800, FRAME=2048*1536*2 };
static void bits(uint32_t a,uint32_t clear,uint32_t set){MMIO(a)=(MMIO(a)&~clear)|set;}
static inline void barrier(void){__asm__ volatile("dsb sy":::"memory");}
static inline uint32_t ticks(void){
    uint32_t l,h; __asm__ volatile("isb; mrrc p15, 0, %0, %1, c14":"=r"(l),"=r"(h));return l;
}
static void delay(uint32_t us){
    uint32_t t=ticks();while((uint32_t)(ticks()-t)<24*us){}
}
static void clean(uint32_t addr,uint32_t size){
    for(uint32_t i=addr&~31u;i<addr+size;i+=32)
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1"::"r"(i):"memory");
    barrier();
}
static void putc3(char v){
    for(unsigned i=0;i<100000;i++)if(MMIO(UART+0x14)&32){MMIO(UART)=(unsigned char)v;return;}
}
static void note(const char *s,uint32_t val){
    const char *p="DSC: ";while(*p)putc3(*p++);while(*s)putc3(*s++);putc3(' ');
    for(int i=28;i>=0;i-=4)putc3("0123456789abcdef"[(val>>i)&15]);putc3('\r');putc3('\n');
}
static uint32_t crc(const uint8_t *p,unsigned count){
    uint32_t table[256];
    for(unsigned i=0;i<256;i++){
        unsigned c=i;for(int j=0;j<8;j++)c=(c>>1)^((0u-(c&1))&0xedb88320);table[i]=c;
    }
    unsigned c=~0u;while(count--)c=table[(c^*p++)&255]^(c>>8);return ~c;
}
static int render(void){
    uint16_t *scan=(uint16_t*)SCAN;uint32_t *fb=(uint32_t*)COPY;
    unsigned pos=0;
    for(unsigned i=0;i<N(runs);i++){
        unsigned n=runs[i][0];if(pos+n>256*200)return 0;
        for(unsigned j=0;j<n;j++)scan[pos++]=runs[i][1];
    }
    if(pos!=256*200||crc((void*)scan,102400)!=TILE_CRC)return 0;
    for(unsigned i=0;i<FRAME/4;i++)fb[i]=0x18c318c3;
    for(int y=0;y<200;y++)for(int x=0;x<128;x++)
        fb[(668+y)*1024+448+x]=((uint32_t*)SCAN)[y*128+x];
    clean(SCAN,102400);clean(COPY,FRAME);return 1;
}
static int attach_tree(void){
    uint8_t *img=(uint8_t*)IMG;
    for(unsigned i=0;i<sizeof(warm_dtb);i++)img[DT_OFF+i]=warm_dtb[i];
    for(unsigned i=0;i<20;i++)img[576+i]=boot_id[i];
    MMIO(IMG+8)=KSIZE;clean(IMG,2048);clean(IMG+DT_OFF,sizeof(warm_dtb));
    return crc(img,IMAGE_SIZE)==NEW_CRC;
}

static void mux(unsigned bank,unsigned pin,unsigned fn){
    unsigned shift=(pin%8)*4;bits(PIO+bank*0x30+pin/8*4,15u<<shift,fn<<shift);
}
static void gate(unsigned off){bits(CCU+off,0,0x10001);barrier();delay(5);}
static int clocks(void){
    /* 24 MHz * 34 = 816 MHz, DCLK / 4. Do not retune the shared PERIPH PLL. */
    if(!(MMIO(CCU+0x20)&BIT(28)))return 0;
    MMIO(CCU+0x40)=0xe0002100;barrier();delay(12);
    unsigned i=0;while(!(MMIO(CCU+0x40)&BIT(28))){if(++i==2000)return 0;delay(5);}
    bits(CCU+0x40,0,BIT(27));delay(20);
    MMIO(CCU+0x600)=0x80000003; /* DE0 300 MHz */
    MMIO(CCU+0xb24)=0x81000003; /* MIPI 150 MHz */
    MMIO(CCU+0xb60)=0x81000000;
    gate(0x60c);gate(0xabc);gate(0xb7c);gate(0xb4c);
    for(i=0;i<10;i++)mux(3,i,4);
    return 1;
}
static void mixer(void){
    /* One unscaled 256x200 RGB565 plane on the same channel as Linux fb0.
     * The full-screen blender background matches the 565 tile edges. */
    bits(DE+8,0,1);bits(DE,0,1);bits(DE+4,0,1);barrier();delay(12);
    MMIO(MIX)=0x1001;MMIO(MIX+12)=0x05ff07ff;
    for(unsigned i=0;i<4;i++){MMIO(MIX+0x2000+i*0x30)=0;MMIO(UI+i*0x20)=0;}
    MMIO(UI+4)=0x00c700ff;MMIO(UI+8)=0;MMIO(UI+12)=512;MMIO(UI+16)=SCAN;
    MMIO(UI+0x80)=0;MMIO(UI+0x88)=0x00c700ff;MMIO(UI)=0xff000a03;
    MMIO(BLD)=0x101;MMIO(BLD+4)=0xff000000;MMIO(BLD+8)=0x00c700ff;
    MMIO(BLD+12)=(668u<<16)|896;MMIO(BLD+0x80)=1;MMIO(BLD+0x84)=0;
    MMIO(BLD+0x88)=0xff181818;MMIO(BLD+0x8c)=0x05ff07ff;MMIO(BLD+0x90)=0x03010301;
    barrier();MMIO(MIX+8)=1;barrier();
}
static void tcon(void){
    /* LCD0 + DSI 4.0 trigger FIFO. generated horizontal timing, no RGB parallel pins. */
    MMIO(TOP+4)=0;MMIO(TOP+0x1c)=0x20;bits(TOP+0x20,0,BIT(16));
    MMIO(TCON+4)=0;MMIO(TCON)=0x80000002;MMIO(TCON+0x44)=4;
    MMIO(TCON+0x40)=0x01000000;MMIO(TCON+0x48)=0x07ff05ff;
    MMIO(TCON+0x160)=DSC_TCON_TRI0;MMIO(TCON+0x164)=0x5ff;
    MMIO(TCON+0x168)=DSC_TCON_TRI2;MMIO(TCON+0x16c)=0;
    MMIO(TCON+0x1f0)=0x0c030003;MMIO(TCON+0x60)=0x10000005;
#ifdef DSC_DITHER_RGB565
    /* Match Tina lowlevel_v2x tcon0_frm(LCD_FRM_RGB565). This acts on
     * the mixed image before DSI packing, without touching backlight PWM. */
    static const uint32_t frm[]={1,3,5,7,11,13,0x01010000,0x15151111,0x57575555,0x7f7f7777};
    MMIO(TCON+0x10)=0;
    for(unsigned i=0;i<N(frm);i++)MMIO(TCON+0x14+4*i)=frm[i];
    barrier();MMIO(TCON+0x10)=BIT(31)|BIT(6)|BIT(4);
#endif
    MMIO(TCON+0x88)=0;MMIO(TCON+0x8c)=0;MMIO(TCON+0x40)=0x81000000;
}
static int mipi(void){
    /* Fixed four-lane RGB565 video packets, ECC and blanking CRCs from this
     * board's working Linux mode. No interrupt/status or FIFO data replay. */
    static const struct {unsigned offset,value;} program[]={
        {0x0c,0},{0x10,0x30000},{0x14,0x60b7},{0x18,0x90001},{0x1c,0x060d0600},
        {0x20,0x1f},{0x24,0x10000001},{0x28,0x20000010},{0x2c,0x2000000f},
        {0x30,0x30100001},{0x34,0x40000010},{0x38,0x0f},{0x3c,0x5000001f},
        {0x40,0x30000002},{0x44,0x310031},{0x4c,0x560001},{0x54,0x310031},
        {0x60,10},{0x78,0},{0x7c,DSC_DSI_DRQ},{0x80,0x1000b},
        {0x90,0x1710000e},{0x98,65535},{0x9c,0xffffffff},
        {0xb0,0x12000021},{0xb4,0x01000031},{0xb8,0x07000001},{0xbc,0x14000011},
        {0xc0,0x1a000019},{0xc4,0xffff0000},{0xc8,0x39000419},{0xcc,0x03210000},
        {0xd0,DSC_DSI_HFP},{0xd4,DSC_DSI_HFP_CRC},{0xe0,DSC_DSI_HBLK},{0xe4,DSC_DSI_HBLK_CRC},
        {0xe8,DSC_DSI_VBLK},{0xec,DSC_DSI_VBLK_CRC}
    };
    MMIO(DSI+4)=0;MMIO(DSI)=0;
    for(unsigned i=0;i<N(program);i++)MMIO(DSI+program[i].offset)=program[i].value;
    MMIO(DSI)=1;
    MMIO(PHY)=0x30;MMIO(PHY+4)=0x10000000;
    MMIO(PHY+0x10)=0x0a06000e;MMIO(PHY+0x14)=0x0a033207;
    MMIO(PHY+0x18)=30;MMIO(PHY+0x1c)=0;MMIO(PHY+0x20)=0x303;
    MMIO(PHY+0x5c)=0x0446352e;MMIO(PHY+0x54)=0x12;
    MMIO(PHY+0x58)=0x03040000;MMIO(PHY+0x4c)=0x44;
    MMIO(PHY+0x110)=1;MMIO(PHY+0x104)=0xf38882;MMIO(PHY+0x10c)=0;
    MMIO(PHY+0x5c)=0x844635ee;MMIO(PHY+0x110)=11;MMIO(PHY+0x118)=20;delay(5);
    MMIO(PHY+0x58)=0xff040000;MMIO(PHY+0x50)=0x80000000;
    MMIO(PHY+0x54)=0x0f000012;MMIO(PHY)=0x31;barrier();delay(1000);
    MMIO(DSI+0x48)=0xf02;MMIO(DSI+0x10)=0x30001;MMIO(DSI+0x20)=15;delay(1000);
    MMIO(TCON+0x44)=0xf0000004;MMIO(TCON+0x40)=0x81000000;
    MMIO(DSI+0x48)=0x63f07006;MMIO(DSI+0x10)=0x30000;MMIO(DSI+0x10)=0x30001;
    barrier();delay(40000);
    unsigned line=MMIO(DSI+0x2e0)&8191;delay(1000);
    note("line",(line<<16)|(MMIO(DSI+0x2e0)&8191));
    return line!=(MMIO(DSI+0x2e0)&8191);
}

/* External pull-ups: GPIO output-low or input only, including 1.8 V RESET. */
static void od(unsigned pin,int released){
    unsigned bank=pin/32;pin%=32;
    if(!released)bits(PIO+bank*0x30+16,BIT(pin),0);
    mux(bank,pin,released?0:1);barrier();
}
enum { SCL=140,SDA=141,RST=117,BL=118 };
static unsigned level(unsigned pin){return !!(MMIO(PIO+pin/32*0x30+16)&BIT(pin%32));}
static int high(void){
    od(SCL,1);for(int i=0;i<400;i++){if(level(SCL))return 1;delay(5);}return 0;
}
static int start(void){
    od(SDA,1);if(!high())return 0;delay(5);if(!level(SDA))return 0;
    od(SDA,0);delay(5);od(SCL,0);return 1;
}
static void stop(void){od(SDA,0);delay(5);high();delay(5);od(SDA,1);delay(15);}
/* Linux can be reset between bits of a touch/IMU read. End the pending
 * transaction before the first bridge access, so DSI can be handed off. */
static int idle_bus(void){
    od(SDA,1);
    if(!high())return 0;
    delay(5);
    if(level(SDA))return 1;
    delay(1000);
    if(!level(SCL))return 0;
    if(level(SDA))return 1;
    for(unsigned n=1;n<=9;n++){
        od(SCL,0);delay(5);
        if(!high())return 0;
        delay(5);
        if(level(SDA)){
            od(SCL,0);delay(5);stop();
            if(!level(SCL)||!level(SDA))return 0;
            note("bus clocks",n);return 1;
        }
    }
    return 0;
}
static int cycle(int bit){
    od(SDA,bit);delay(5);if(!high())return -1;delay(5);int v=level(SDA);od(SCL,0);return v;
}
static int send(unsigned v){
    for(int i=7;i>=0;i--)if(cycle((v>>i)&1)<0)return 0;
    return cycle(1)==0;
}
static int wr(unsigned reg,unsigned v){
    int ok=start()&&send(0x52)&&send(reg)&&send(v);stop();return ok;
}
static int rd(unsigned reg){
    int ok=start()&&send(0x52)&&send(reg)&&start()&&send(0x53),v=0;
    for(int i=0;i<8&&ok;i++){int bit=cycle(1);if(bit<0)ok=0;else v=2*v+bit;}
    if(ok)ok=cycle(1)>=0;
    stop();return ok?v:-1;
}
#include "bridge.h"

static void backlight(void){
    /* PD22, PWM7. 24 MHz / 1200 = 20 kHz, 60/1200 = 5%. */
    gate(0x7ac);bits(PWM+0x2c,0x18f,0);bits(PWM+0x40,BIT(23),BIT(7));
    MMIO(PWM+0x1e0)=0x100;MMIO(PWM+0x1e4)=0x04af003c;
    bits(PWM+0x80,0,BIT(7));barrier();delay(100);mux(3,22,5);barrier();
}
static int dark(int code){
    note("fallback",code);od(BL,0);od(RST,1);od(SCL,1);od(SDA,1);return code;
}
__attribute__((section(".entry"))) int boot_logo(int argc,char **argv){
    (void)argc;(void)argv;
    /* bootm calls the standalone callback in PREP and GO and ignores its
     * return code. The preceding crc32 always primes this scratch word. */
    if(MMIO(0x42700000)==0x44534331||MMIO(0x42700000)==0x44534330)return 0;
    MMIO(0x42700000)=0x44534330;
    unsigned t=ticks();note("start",t);
    if(ticks()==t||crc((void*)IMG,IMAGE_SIZE)!=OLD_CRC){note("image mismatch",0);return 1;}
    if(!render())return 2;
    if(!clocks())return 3;
    od(BL,0);od(RST,0);od(116,1);od(SCL,1);od(SDA,1);
    mixer();tcon();if(!mipi())return dark(4);
    delay(85000);od(RST,1);delay(140000);
    if(!idle_bus())return dark(36);
    int err=bridge_init();if(err)return dark(err);
    if(!attach_tree())return dark(5);
    backlight();MMIO(0x42700000)=0x44534331;barrier();
    note("lit ms",(ticks()-t)/24000);return 0;
}
