/* libxnes is part of this unit on both the embedded and host builds. */
#include "pocket_backend.h"
#include <math.h>
#include "../../vendor/libxnes/src/cpu.c"
#include "../../vendor/libxnes/src/dma.c"
#include "../../vendor/libxnes/src/controller.c"
#include "../../vendor/libxnes/src/apu.c"
#include "../../vendor/libxnes/src/ppu.c"
#include "../../vendor/libxnes/src/cartridge.c"
#include "../../vendor/libxnes/src/xnes.c"
#include "../../vendor/libxnes/src/mapper/mapper0.c"
#include "../../vendor/libxnes/src/mapper/mapper1.c"
#include "../../vendor/libxnes/src/mapper/mapper2.c"
#include "../../vendor/libxnes/src/mapper/mapper3.c"
#include "../../vendor/libxnes/src/mapper/mapper4.c"
#include "../../vendor/libxnes/src/mapper/mapper7.c"
#include "../../vendor/libxnes/src/mapper/mapper15.c"
#include "../../vendor/libxnes/src/mapper/mapper66.c"
#include "../../vendor/libxnes/src/mapper/mapper79.c"
#include "../../vendor/libxnes/src/mapper/mapper87.c"
#include "../../vendor/libxnes/src/mapper/mapper113.c"
#include "../../vendor/libxnes/src/mapper/mapper140.c"
#include "../../vendor/libxnes/src/mapper/mapper177.c"
#include "../../vendor/libxnes/src/mapper/mapper225.c"
#include "../../vendor/libxnes/src/mapper/mapper241.c"

typedef struct {
    struct xnes_ctx_t *machine;
    uint32_t pixels[256*240];
    uint8_t samples[1024];
    int used;
    PocketAudio send;
    void *sink;
} NesState;

static void nes_sound(void *state,float sample){
    NesState *n=state;
    if(!n->send)return;
    float out=128.f+sample*190.f;
    uint8_t mono=out>255?255:out>0?(uint8_t)out:0;
    n->samples[n->used++]=mono;n->samples[n->used++]=mono;
    if(n->used==sizeof n->samples){n->send(n->sink,n->samples,n->used/2);n->used=0;}
}
static int nes_frame(PocketCore *core,unsigned keys,PocketAudio audio,void *user){
    NesState *n=core->state;struct xnes_ctx_t *x=n->machine;
    unsigned pad=(keys&PK_UP?XNES_JOYSTICK_UP:0)|(keys&PK_DOWN?XNES_JOYSTICK_DOWN:0)|
      (keys&PK_LEFT?XNES_JOYSTICK_LEFT:0)|(keys&PK_RIGHT?XNES_JOYSTICK_RIGHT:0)|
      (keys&PK_A?XNES_JOYSTICK_A:0)|(keys&PK_B?XNES_JOYSTICK_B:0)|
      (keys&PK_START?XNES_JOYSTICK_START:0)|(keys&PK_SELECT?XNES_JOYSTICK_SELECT:0);
    xnes_controller_joystick_p1(&x->ctl,(uint8_t)pad,(uint8_t)~pad);
    n->send=audio;n->sink=user;if(!audio)n->used=0;
    if(!xnes_step_frame(x))return 0;
    for(unsigned i=0;i<256*240;i++)n->pixels[i]=x->palette[x->ppu.front[i]&63];
    return 1;
}
typedef struct {
    struct xnes_ctx_t machine;
    uint8_t banks[sizeof(((struct xnes_cartridge_t *)0)->mapper.m)];
    uint8_t sram[8192],swap,mirror;
    uint8_t samples[1024];unsigned used;
} PocketNesSave;
static int nes_snapshot(PocketCore *core,void *bytes,int load){
    NesState *n=core->state;struct xnes_ctx_t *x=n->machine;struct xnes_cartridge_t *cart=x->cartridge;
    PocketNesSave *b=bytes;struct xnes_ctx_t *r=&b->machine;
    if(!load){*r=*x;b->swap=x->ppu.front==x->ppu.back_buf;}
    else if(b->swap>1||b->mirror>4||b->used>=sizeof n->samples||b->used%2)return 0;
    /* Never deserialize callbacks, process pointers or the cartridge descriptor. */
    r->cpu.ctx=r->dma.ctx=r->ppu.ctx=r->apu.ctx=r->apu.dmc.ctx=r->ctl.ctx=load?x:NULL;
    r->cpu.debugger=NULL;r->apu.audio_callback=load?nes_sound:NULL;r->apu.audio_data=load?n:NULL;
    r->ppu.front=load?(b->swap?x->ppu.back_buf:x->ppu.front_buf):NULL;
    r->ppu.back=load?(b->swap?x->ppu.front_buf:x->ppu.back_buf):NULL;r->cartridge=load?cart:NULL;
    if(load){
        *x=*r;cart->mirror=b->mirror;memcpy(&cart->mapper.m,b->banks,sizeof b->banks);
        memcpy(cart->sram,b->sram,sizeof b->sram);memcpy(cart->chr_rom,b+1,cart->chr_rom_size);
        n->used=b->used;memcpy(n->samples,b->samples,b->used);
        for(unsigned i=0;i<256*240;i++)n->pixels[i]=x->palette[x->ppu.front[i]&63];
    }else{
        b->mirror=cart->mirror;memcpy(b->banks,&cart->mapper.m,sizeof b->banks);
        memcpy(b->sram,cart->sram,sizeof b->sram);memcpy(b+1,cart->chr_rom,cart->chr_rom_size);
        b->used=n->used;memcpy(b->samples,n->samples,b->used);
    }
    return 1;
}
static int nes_patch(PocketCore *c,uint32_t addr,uint8_t value,int apply){
    NesState *n=c->state;if(addr>=sizeof n->machine->cpu.ram)return 0;
    if(apply)n->machine->cpu.ram[addr]=value;
    return 1;
}
static void nes_destroy(void *state){NesState *n=state;xnes_ctx_free(n->machine);free(n);}
int pocket_nes_open(PocketCore *core,uint8_t *rom,size_t size,const char **why){
    if(size<16||memcmp(rom,"NES\x1a",4)||!rom[4]||size!=16u+rom[4]*16384u+rom[5]*8192u){
        *why="FC 文件头或卡带长度错误";return 0;
    }
    if((rom[6]&12)||(rom[7]&15)||(rom[9]&1)||rom[8]>1){*why="仅支持标准 NTSC iNES 卡带";return 0;}
    NesState *n=calloc(1,sizeof *n);if(!n)return 0;
    n->machine=xnes_ctx_alloc(rom,size);
    if(!n->machine){free(n);*why="FC 卡带映射不支持或内存不足";return 0;}
    struct xnes_ctx_t *x=n->machine;
    xnes_reset(x);xnes_set_audio(x,n,nes_sound,POCKET_RATE);
    for(int i=0;i<64;i++){
        uint32_t q=x->palette[i];x->palette[i]=(q&0xff00ff00)|((q&255)<<16)|((q>>16)&255);
    }
    if(rom[6]&2){core->ram=x->cartridge->sram; core->length=sizeof x->cartridge->sram;}
    core->lcd=n->pixels;core->state=n;core->step=nes_frame;core->destroy=nes_destroy;
    core->snapshot=nes_snapshot;core->state_bytes=sizeof(PocketNesSave)+x->cartridge->chr_rom_size;core->patch=nes_patch;
    core->width=256;core->height=240;core->cycles=178683;core->hz=6*1789773;
    free(rom);return 1;
}
