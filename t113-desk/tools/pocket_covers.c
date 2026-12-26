/* Generate small static library covers by playing the bundled homebrew demos.
 * This build tool runs on the host, never when opening the on-device library. */
#include "../device/src/pocket_core.h"
#include "../device/src/pocket_builtin.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int capture(FILE *out,int slot){
    const char *error=NULL;size_t bytes;
    static const char *names[]={"pk_star_art","pk_pulse_art","pk_rail_art","pk_ridge_art"};
    static const int last[]={50,64,49,65};
    uint8_t *data=pocket_builtin(slot,&bytes);if(!data)return 0;
    PocketCore *game=pocket_load_as((PocketPlatform)slot,data,bytes,&error);
    if(!game){fprintf(stderr,"%s\n",error);return 0;}
    for(int t=0;t<=last[slot];t++){
        int key=slot==3?(t==50?PK_L:0):t==12?PK_A:!slot&&t>12&&t<28?PK_RIGHT:0;
        if(!pocket_step(game,key,NULL,NULL)){pocket_free(game);return 0;}
    }
    int total=pocket_width(game)*pocket_height(game);
    const uint32_t *pixels=pocket_lcd(game);int n=0;
    fprintf(out,"static const PocketRun %s[]={\n",names[slot]);
    for(int i=0;i<total;){
        uint32_t pixel=pixels[i++];while(i<total&&pixels[i]==pixel)i++;
        unsigned v=((pixel&248)<<8)|((pixel>>5)&2016)|((pixel>>19)&31);
        fprintf(out,"{%d,0x%04x},%s",i,v,++n%7?"":"\n");
    }
    fprintf(out,"\n};\n");pocket_free(game);return 1;
}
int main(int argc,char **argv){
    if(argc!=2)return 2;
    FILE *out=fopen(argv[1],"wb");if(!out)return 1;
    fprintf(out,"/* Generated from the DSC demo cartridges with tools/pocket_covers.c. */\ntypedef struct {uint16_t end,rgb;} PocketRun;\n");
    int ok=1;for(int i=0;i<PK_DEMOS;i++)if(!capture(out,i)){ok=0;break;}
    return fclose(out)||!ok;
}
