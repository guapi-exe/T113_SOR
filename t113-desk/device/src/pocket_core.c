/* Keep the emulator library private to this translation unit (also built by the ARM source collector). */
#include "../../vendor/binjgb/common.c"
#include "../../vendor/binjgb/emulator.c"
#include "pocket_backend.h"

static const char *check_cart(const uint8_t *rom, size_t bytes){
    if(!rom || bytes<MINIMUM_ROM_SIZE || bytes>MAXIMUM_ROM_SIZE || rom[0x148]>8 ||
       bytes!=(MINIMUM_ROM_SIZE<<rom[0x148]))return "卡带长度与文件头不符";
    uint8_t sum=0;
    for(unsigned i=0x134;i<=0x14c;i++)sum=(uint8_t)(sum-rom[i]-1);
    if(sum!=rom[0x14d])return "卡带文件头校验失败";
    if(rom[0x149]>5)return "不支持此存档容量";
    switch(rom[0x147]){
        case 0:case 8:case 9:case 1:case 2:case 3:case 5:case 6:
        case 0x0f:case 0x10:case 0x11:case 0x12:case 0x13:
        case 0x19:case 0x1a:case 0x1b:case 0x1c:case 0x1d:case 0x1e:break;
        default:return "暂不支持这种卡带芯片";
    }
    return NULL;
}
static Emulator *load_gb(uint8_t *rom, size_t bytes, const char **reason){
    *reason=check_cart(rom,bytes);
    if(*reason){free(rom);return NULL;}
    EmulatorInit init={0};init.rom.data=rom;init.rom.size=bytes;
    init.audio_frequency=POCKET_RATE;init.audio_frames=512;init.random_seed=0x445343;
    Emulator *e=emulator_new(&init);
    if(!e){*reason="游戏初始化失败";return NULL;}
    if(!IS_CGB){
        const PaletteRGBA ink={{MAKE_RGBA(234,242,212,255),MAKE_RGBA(157,190,151,255),
                                MAKE_RGBA(71,108,95,255),MAKE_RGBA(26,43,46,255)}};
        for(int i=0;i<PALETTE_TYPE_COUNT;i++)emulator_set_bw_palette(e,(PaletteType)i,&ink);
    }
    if(EXT_RAM.size)memset(EXT_RAM.data,0xff,EXT_RAM.size);
    return e;
}
typedef struct {
    EmulatorState state;
    FrameBuffer frame;
    unsigned used;
    u8 audio[(512+AUDIO_BUFFER_EXTRA_FRAMES)*SOUND_OUTPUT_COUNT];
} PocketGbSave;
static int gb_snapshot(PocketCore *c,void *bytes,int load){
    Emulator *e=c->state;PocketGbSave *b=bytes;AudioBuffer *a=&e->audio_buffer;
    FileData f={0};f.data=(u8 *)&b->state;f.size=sizeof b->state;
    if(load){
        if(b->state.cart_info_index>=e->cart_info_count||b->state.is_cgb!=IS_CGB||
           b->state.ext_ram.size!=EXT_RAM.size||b->used>sizeof b->audio||b->used%SOUND_OUTPUT_COUNT||
           !SUCCESS(emulator_read_state(e,&f)))return 0;
        memcpy(e->frame_buffer,b->frame,sizeof b->frame);memcpy(a->data,b->audio,b->used);a->position=a->data+b->used;
        c->lcd=*emulator_get_frame_buffer(e);
    }else{
        b->used=(unsigned)(a->position-a->data);
        if(b->used>sizeof b->audio||!SUCCESS(emulator_write_state(e,&f)))return 0;
        memcpy(b->audio,a->data,b->used);memcpy(b->frame,e->frame_buffer,sizeof b->frame);
    }
    return 1;
}
static int gb_patch(PocketCore *c,uint32_t addr,uint8_t value,int apply){
    Emulator *e=c->state;if(addr<0xc000||addr>=0xd000)return 0;
    if(apply)WRAM.data[addr-0xc000]=value;
    return 1;
}
size_t pocket_state_size(const PocketCore *c){return c?c->state_bytes:0;}
int pocket_state_io(PocketCore *c,void *buf,size_t bytes,int load){
    if(!buf||!c||!c->snapshot||bytes!=c->state_bytes)return 0;
    if(!load)memset(buf,0,bytes);
    return c->snapshot(c,buf,load);
}
int pocket_patch_byte(PocketCore *c,uint32_t a,uint8_t v,int apply){return c&&c->patch&&c->patch(c,a,v,apply);}
static void close_gb(void *state){emulator_delete(state);}
static int step_gb(PocketCore *core,unsigned b,PocketAudio audio,void *user){
    Emulator *e=core->state;
    JoypadButtons keys={!!(b&PK_DOWN),!!(b&PK_UP),!!(b&PK_LEFT),!!(b&PK_RIGHT),
                        !!(b&PK_START),!!(b&PK_SELECT),!!(b&PK_B),!!(b&PK_A)};
    emulator_set_joypad_buttons(e,&keys);
    /* Bound elapsed emulated time, including games that turn the LCD off. */
    Ticks stop=emulator_get_ticks(e)+PPU_FRAME_TICKS;
    for(int n=0;n<12;n++){
        EmulatorEvent result=emulator_run_until(e,stop);
        if(result&EMULATOR_EVENT_INVALID_OPCODE)return 0;
        if(audio && (result&EMULATOR_EVENT_AUDIO_BUFFER_FULL)){
            AudioBuffer *ab=emulator_get_audio_buffer(e);
            audio(user,ab->data,audio_buffer_get_frames(ab));
        }
        if(result&EMULATOR_EVENT_UNTIL_TICKS)return 1;
    }
    return 0;
}

PocketCore *pocket_load_as(PocketPlatform kind,uint8_t *rom,size_t size,const char **reason){
    *reason="游戏初始化失败";
    PocketCore *c=calloc(1,sizeof *c);
    if(!rom||!c){free(rom);free(c);return NULL;}
    c->kind=kind;c->cycles=POCKET_FRAME;c->hz=POCKET_HZ;
    if(kind==PK_GB||kind==PK_GBC){
        Emulator *e=load_gb(rom,size,reason);
        if(!e){free(c);return NULL;}
        c->kind=IS_CGB?PK_GBC:PK_GB;c->state=e;c->destroy=close_gb;c->step=step_gb;
        c->snapshot=gb_snapshot;c->state_bytes=sizeof(PocketGbSave);c->patch=gb_patch;
        c->width=POCKET_WIDTH;c->height=POCKET_HEIGHT;c->lcd=*emulator_get_frame_buffer(e);
        if(EXT_RAM.battery_type==BATTERY_TYPE_WITH_BATTERY && EXT_RAM.size){
            c->ram=EXT_RAM.data;c->length=EXT_RAM.size;
        }
    }else if(!(kind==PK_NES?pocket_nes_open(c,rom,size,reason):kind==PK_GBA&&pocket_gba_open(c,rom,size,reason))){
        free(rom);free(c);return NULL;
    }
    *reason=NULL;return c;
}
PocketCore *pocket_load(uint8_t *rom,size_t size,const char **why){return pocket_load_as(PK_GB,rom,size,why);}
void pocket_free(PocketCore *c){if(c){c->destroy(c->state);free(c);}}
int pocket_step(PocketCore *c,unsigned b,PocketAudio audio,void *user){
    int ok=c->step(c,b,audio,user);
    if(c->kind<=PK_GBC)c->lcd=*emulator_get_frame_buffer(c->state);
    return ok;
}
int pocket_color(PocketCore *c){return c->kind!=PK_GB;}
PocketPlatform pocket_platform(const PocketCore *c){return c->kind;}
const char *pocket_label(PocketPlatform kind){
    static const char *types[]={"GB","GBC","FC","GBA"};
    return (unsigned)kind<PK_UNKNOWN?types[kind]:"";
}
int pocket_width(const PocketCore *c){return c->width;}
int pocket_height(const PocketCore *c){return c->height;}
unsigned pocket_frame_us(const PocketCore *c,unsigned *remainder){
    uint64_t n=(uint64_t)c->cycles*1000000+*remainder;
    *remainder=(unsigned)(n%c->hz);return (unsigned)(n/c->hz);
}
const uint32_t *pocket_lcd(PocketCore *c){return c->lcd;}
uint8_t *pocket_battery(PocketCore *c,size_t *size){*size=c->length;return c->ram;}
/* Other cores expose plain SRAM. Compare it with the saved copy only at flush. */
int pocket_changed(PocketCore *c){return c->kind<=PK_GBC?emulator_was_ext_ram_updated(c->state):c->ram!=NULL;}
