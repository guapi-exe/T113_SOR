#ifndef DSC_POCKET_BACKEND_H
#define DSC_POCKET_BACKEND_H
#include "pocket_core.h"
/* The caller owns the Core. A successful backend owns its private state and ROM.
 * LCD is packed RGBA, audio is unsigned 8-bit interleaved stereo at 48 kHz. */
struct PocketCore {
    PocketPlatform kind;
    int width, height;
    unsigned cycles, hz;
    void *state;
    const uint32_t *lcd;
    uint8_t *ram;
    size_t length;
    int (*step)(PocketCore *,unsigned,PocketAudio,void *);
    size_t state_bytes;
    int (*snapshot)(PocketCore *,void *,int);
    int (*patch)(PocketCore *,uint32_t,uint8_t,int);
    void (*destroy)(void *);
};
int pocket_nes_open(PocketCore *,uint8_t *,size_t,const char **);
int pocket_gba_open(PocketCore *,uint8_t *,size_t,const char **);
#endif
