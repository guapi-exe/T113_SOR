#ifndef DSC_POCKET_BUILTIN_H
#define DSC_POCKET_BUILTIN_H
#include "pocket_core.h"
#include "pocket_demos.h"
#include <stdlib.h>
#include <string.h>
static inline uint8_t *pocket_builtin(unsigned index,size_t *size){
    static const struct {const unsigned char *data;size_t bytes,length;} carts[]={
        {demo_star,sizeof demo_star,DEMO_STAR_SIZE},{demo_pulse,sizeof demo_pulse,DEMO_PULSE_SIZE},
        {demo_rail,sizeof demo_rail,DEMO_RAIL_SIZE},{demo_ridge,sizeof demo_ridge,DEMO_RIDGE_SIZE}
    };
    if(index>=PK_DEMOS||carts[index].bytes>carts[index].length)return NULL;
    *size=carts[index].length;
    uint8_t *rom=calloc(1,*size);
    if(rom)memcpy(rom,carts[index].data,carts[index].bytes);
    return rom;
}
#endif
