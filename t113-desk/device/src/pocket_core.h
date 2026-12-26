#ifndef DSC_POCKET_CORE_H
#define DSC_POCKET_CORE_H
#include <stdint.h>
#include <stddef.h>
#define POCKET_ROM_MAX (8u*1024*1024)
#define POCKET_GBA_MAX (32u*1024*1024)
#define POCKET_RATE 48000
#define PK_DEMOS 4
#define POCKET_WIDTH 160
#define POCKET_HEIGHT 144
#define POCKET_HZ 4194304u
#define POCKET_FRAME 70224u

enum PocketButton { PK_RIGHT=1, PK_LEFT=2, PK_UP=4, PK_DOWN=8, PK_A=16, PK_B=32, PK_SELECT=64, PK_START=128, PK_L=256, PK_R=512, PK_MENU=1024, PK_VIEW_KEY=2048 };
typedef enum { PK_GB, PK_GBC, PK_NES, PK_GBA, PK_UNKNOWN } PocketPlatform;
typedef struct PocketCore PocketCore;
typedef void (*PocketAudio)(void *user, const uint8_t *samples, size_t frames);
/* Owns bytes on success AND failure. No boot ROM or host commands. */
PocketCore *pocket_load(uint8_t *bytes, size_t size, const char **reason);
PocketCore *pocket_load_as(PocketPlatform kind,uint8_t *bytes,size_t size,const char **reason);
PocketPlatform pocket_platform(const PocketCore *core);
const char *pocket_label(PocketPlatform kind);
int pocket_width(const PocketCore *core);
int pocket_height(const PocketCore *core);
unsigned pocket_frame_us(const PocketCore *core,unsigned *remainder);
/* Snapshots are private to this core generation and ABI. */
size_t pocket_state_size(const PocketCore *core);
int pocket_state_io(PocketCore *core,void *data,size_t size,int load);
int pocket_patch_byte(PocketCore *core,uint32_t address,uint8_t value,int apply);
void pocket_free(PocketCore *core);
int pocket_step(PocketCore *core, unsigned buttons, PocketAudio audio, void *user);
const uint32_t *pocket_lcd(PocketCore *core);
uint8_t *pocket_battery(PocketCore *core, size_t *length);
int pocket_changed(PocketCore *core);
int pocket_color(PocketCore *core);
#endif
