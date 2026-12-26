/* SkyEmu GBA only. No external file loading, UI or network. */
#include "pocket_backend.h"
#define SE_AUDIO_SAMPLE_RATE POCKET_RATE
#include "../../vendor/skyemu/src/gba.h"

typedef struct {
    sb_emu_state_t ctx;
    gba_t machine;
    gba_scratch_t scratch;
} GbaState;
/* Only emulated state and pixels. The current process owns all callbacks,
 * firmware, ROM and display pointers, even after a cold restart. */
typedef struct {gba_t machine;uint8_t pixels[GBA_LCD_W*GBA_LCD_H*4];} PocketGbaSave;
static int gba_snapshot(PocketCore *c,void *bytes,int load){
    GbaState *g=c->state;PocketGbaSave *b=bytes;gba_t *m=&g->machine,*r=&b->machine;
    size_t bindings=offsetof(arm7_t,wait_for_interrupt)-offsetof(arm7_t,user_data);
    if(load){
        if(r->cart.rom_size!=m->cart.rom_size||r->cart.backup_type!=m->cart.backup_type||r->cart.flash_bank>1)return 0;
        memcpy(&r->cpu.user_data,&m->cpu.user_data,bindings);
        r->framebuffer=g->scratch.framebuffer;r->mem.bios=g->scratch.bios;r->mem.cart_rom=g->ctx.rom_data;
        *m=*r;memcpy(g->scratch.framebuffer,b->pixels,sizeof b->pixels);
        g->ctx.run_mode=SB_MODE_RUN;g->ctx.audio_ring_buff.read_ptr=g->ctx.audio_ring_buff.write_ptr=0;
    }else{
        *r=*m;memset(&r->cpu.user_data,0,bindings);r->mem.cart_rom=r->mem.bios=r->framebuffer=NULL;
        memcpy(b->pixels,g->scratch.framebuffer,sizeof b->pixels);
    }
    return 1;
}
static int gba_patch(PocketCore *c,uint32_t a,uint8_t v,int apply){
    GbaState *g=c->state;gba_mem_t *m=&g->machine.mem;uint8_t *dst;
    if(a-0x02000000u<sizeof m->wram0)dst=&m->wram0[a-0x02000000u];
    else if(a-0x03000000u<sizeof m->wram1)dst=&m->wram1[a-0x03000000u];
    else return 0;
    if(apply)*dst=v;
    return 1;
}
static void gba_close(void *state){
    GbaState *g=state;free(g->ctx.rom_data);free(g);
}
static int gba_frame(PocketCore *core,unsigned keys,PocketAudio audio,void *user){
    GbaState *g=core->state;
    static const int map[]={SE_KEY_RIGHT,SE_KEY_LEFT,SE_KEY_UP,SE_KEY_DOWN,SE_KEY_A,SE_KEY_B,SE_KEY_SELECT,SE_KEY_START,SE_KEY_L,SE_KEY_R};
    for(int i=0;i<10;i++)g->ctx.joy.inputs[map[i]]=(float)((keys>>i)&1);
    gba_tick(&g->ctx,&g->machine,&g->scratch);
    sb_ring_buffer_t *r=&g->ctx.audio_ring_buff;
    unsigned left=sb_ring_buffer_size(r);
    while(audio&&left>=2){
        uint8_t buffer[1024];unsigned count=left>sizeof buffer?sizeof buffer:left&~1u;
        for(unsigned i=0;i<count;i++)buffer[i]=(uint8_t)(((int)r->data[(r->read_ptr++)%SB_AUDIO_RING_BUFFER_SIZE]+32768)>>8);
        audio(user,buffer,count/2);left-=count;
    }
    r->read_ptr=r->write_ptr=0;return g->ctx.run_mode==SB_MODE_RUN;
}
int pocket_gba_open(PocketCore *core,uint8_t *rom,size_t size,const char **why){
    if(size<0xc8||size>POCKET_GBA_MAX||rom[0xb2]!=0x96||(size&3)){
        *why="GBA 卡带长度或文件头错误";return 0;
    }
    unsigned sum=0x19;for(int i=0xa0;i<=0xbd;i++)sum+=rom[i];
    if(sum&255){*why="GBA 文件头校验失败";return 0;}
    GbaState *g=calloc(1,sizeof *g);if(!g)return 0;
    g->ctx.rom_data=rom;g->ctx.rom_size=size;strcpy(g->ctx.rom_path,"cart.gba");
    g->ctx.render_frame=true;g->ctx.run_mode=SB_MODE_RUN;g->ctx.system=SYSTEM_GBA;
    if(!gba_load_rom(&g->ctx,&g->machine,&g->scratch)){free(g);return 0;}
    switch(g->machine.cart.backup_type){
        case GBA_BACKUP_SRAM:core->length=32768;break;
        case GBA_BACKUP_EEPROM:core->length=8192;break;
        case GBA_BACKUP_FLASH_64K:core->length=65536;break;
        case GBA_BACKUP_FLASH_128K:core->length=131072;break;
    }
    if(core->length)core->ram=g->machine.mem.cart_backup;
    core->state=g;core->step=gba_frame;core->destroy=gba_close;
    core->snapshot=gba_snapshot;core->state_bytes=sizeof(PocketGbaSave);core->patch=gba_patch;
    core->lcd=(const uint32_t *)(const void *)g->scratch.framebuffer;
    core->width=GBA_LCD_W;core->height=GBA_LCD_H;
    core->cycles=280896;core->hz=16777216;
    return 1;
}
