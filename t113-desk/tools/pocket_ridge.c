/* DSC Pocket - Ridge. Original freestanding ARM7TDMI demo, no asset files. */
__asm__(".section .text.boot,\"ax\"\n.arm\n.global _start\n_start:\nb game\n.org 160\n.ascii \"DSC RIDGE   DSCR01\"\n.byte 0x96\n.org 192\n.ascii \"SRAM_V113\"\n.align 2\n.text\n");
typedef unsigned short U16;
#define RGB(r,g,b) ((r)|((g)<<5)|((b)<<10))
#define IO(offset) (*(volatile U16*)(0x4000000+(offset)))
#define BEST (*(volatile unsigned char*)0xe000000)
static volatile U16 *const lcd=(volatile U16*)0x6000000;
static void box(int x,int y,int w,int h,U16 color){
    for(int j=0;j<h;j++)for(int i=0;i<w;i++)lcd[(y+j)*240+x+i]=color;
}
static void scene(void){
    static const U16 runs[]={
#include "ridge_backdrop.inc"
    };
    volatile U16 *dst=lcd;
    for(unsigned j=0;j<sizeof runs/sizeof runs[0];j+=2){
        int remaining=runs[j];U16 color=runs[j+1];
        while(remaining--)*dst++=color;
    }
    for(int i=0;i<33;i++)box((i*71)%238,2+i*19%36,1,1,RGB(30,29,25));
    for(int i=0;i<8;i++)box(162+i*8,146,6,4,BEST>i?RGB(31,25,13):RGB(8,10,14));
}
static void tone(int freq){
    IO(0x62)=0xa180;IO(0x64)=0x8000|freq;
}
void game(void){
    IO(0)=0x403;IO(0x84)=0x80;IO(0x80)=0x1177;IO(0x82)=2;
    if(BEST==255)BEST=0;
    scene();int x=208,y=122,jump=0,score=0,done=0,old=0;
    for(;;){
        while(IO(6)>=160){}while(IO(6)<160){}
        unsigned input=~IO(0x130)&0x3ff;
        int tap=input&~old&0x301;old=input;
        if(done&&!tap)continue;
        box(34,y,14,10,RGB(3,4,9));box(x,118,9,14,RGB(3,4,9));
        if(done){x=208;y=122;jump=score=done=tap=0;box(16,146,96,4,RGB(3,4,9));}
        if(!jump&&tap){jump=1;tone(1820);}
        if(jump){y=122-(jump*(32-jump))/8;if(++jump>32)jump=0;}
        x-=score>=4?4:3;
        if(x<=2){x=221;if(score<254)score++;
            if(BEST<score)BEST=score;
            box(16+((score-1)%12)*8,146,6,4,RGB(15,28,26));
            if(score<=8)box(162+(score-1)*8,146,6,4,RGB(31,25,13));}
        if(x<48&&x+9>34&&y+10>118){done=1;tone(1250);}
        box(x,118,9,14,RGB(31,11,7));box(x,118,9,3,RGB(31,23,13));
        box(34,y,14,10,done?RGB(31,5,7):RGB(15,28,26));
        box(43,y+2,3,3,RGB(2,3,7));box(33+1,y+8,6,2,RGB(4,10,15));
    }
}
