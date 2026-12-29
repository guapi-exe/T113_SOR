/* Host test: run with the project's sunxi_display2.h and no display or SDK.
 * cc -std=gnu11 -I../../../../vendor/t113-uapi -pthread scanout_handoff_test.c -o test
 * The mock tracks all committed layer combinations, not just the final state. */
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdint.h>
#include <time.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>
static int mock_ioctl(int fd, unsigned long op, void *payload);
#define ioctl mock_ioctl
#define open(path, flags) (5)
#define close(fd) (0)
#include "../native_scanout.c"
#include "../video.h"
static int direct_shown,dev=5;
int video_direct_visible(void){return direct_shown;}
int video_shared_domain(void){return 1;}
void video_direct_retired(void){direct_shown=0;}
static struct { int ve_get_phyaddr,ve_get_viraddr; } ops={1,1}, *mem=&ops;
#define MemAdapterGetOpsS() (&ops)
#define CdcMemOpen(m) 0
#define CdcMemGetPhysicAddress(m,addr) (addr)
#define CdcMemGetVirtualAddress(m,addr) (addr)
#define CdcMemFlushCache(m,p,n) ((void)0)
#define CdcGetBufferFd(m,p) (-1)
#define CdcMemPalloc(m,s,a,b) calloc(1,s)
#define CdcMemPfree(m,p,a,b) free(p)
static int config(int op,struct disp_layer_config2 *layer){(void)op;(void)layer;return -1;}
enum {UI_BOUNDS_LAYER=1,UI_HUD_LAYER=2,UI_CURSOR_LAYER=3};
#include "../cursor.inc"

static struct disp_layer_config hw[2][4];
static struct fb_var_screeninfo page;
static int reject,fail_read,commits;
static int mock_ioctl(int fd,unsigned long op,void *payload){
    (void)fd;
    if(op==FBIOPAN_DISPLAY){page=*(struct fb_var_screeninfo*)payload;return 0;}
    if(op==FBIOGET_VSCREENINFO){*(struct fb_var_screeninfo*)payload=page;return 0;}
    unsigned long *args=payload;
    struct disp_layer_config *layer=(struct disp_layer_config*)args[1];
    if(op==DISP_LAYER_GET_CONFIG){
        if(fail_read&&layer->channel==1&&layer->layer_id==0){fail_read=0;return -1;}
        *layer=hw[layer->channel][layer->layer_id];
        return 0;
    }
    assert(op==DISP_LAYER_SET_CONFIG&&args[2]&&args[2]<=3);
    if(reject){reject=0;return -1;}
    for(unsigned i=0;i<args[2];++i){
        assert(layer[i].channel<2&&layer[i].layer_id<4);
        hw[layer[i].channel][layer[i].layer_id]=layer[i];
    }
    commits++;
    assert(!(hw[1][0].enable&&hw[0][0].enable));
    assert(!(hw[1][0].enable&&hw[1][1].enable&&hw[1][1].info.id==0x113e1));
    return 0;
}
static struct disp_layer_config video={.channel=0,.layer_id=0,.enable=1};
int main(void){
    struct fb_var_screeninfo v={.xres=2048,.yres=1536,.xres_virtual=2048,.yres_virtual=3072,
        .bits_per_pixel=16,.red={11,5,0},.green={5,6,0},.blue={0,5,0}};
    struct fb_fix_screeninfo f={.line_length=4096,.smem_len=12582912,.smem_start=16777216};
    const uintptr_t rgb=0x2600000;
    assert(native_scanout_init(4,&v,&f)==0);
    for(int i=0;i<1000;i++){
        int before=commits;
        assert(cursor_present_video(5,&video)==0);
        direct_shown=1;
        assert(hw[0][0].enable&&hw[1][1].enable&&!hw[1][1].info.alpha_value);
        assert(commits==before+1);
        if(i%3==1)cursor_end();
        cursor_gate(i%3==0?CURSOR_OFF:CURSOR_RGB,0);
        assert(hw[1][1].enable);
        if(i&1)assert(native_scanout_rgb888(rgb)==0);
        else assert(native_scanout_present(4,(i&2)?1536:0)==0);
        assert(!direct_shown&&hw[1][0].enable&&!hw[1][1].enable);
        assert(commits==before+2);
    }
    puts("1000 RGB565 / RGB888 round trips passed");fflush(stdout);
    /* Never take over a layer already in use by another client. */
    hw[1][1].enable=1;hw[1][1].info.id=7;
    assert(cursor_present_video(5,&video)==0);direct_shown=1;
    assert(native_scanout_present(4,0)==0);
    assert(hw[1][1].enable&&hw[1][1].info.id==7);hw[1][1].enable=0;
    reject=1;
    assert(cursor_present_video(5,&video)<0);
    assert(hw[1][0].enable&&!hw[0][0].enable&&!hw[1][1].enable);
    assert(native_scanout_rgb888(rgb)==0);
    /* The write landed, but fb0 validation failed. Simulate a fallback to
     * mapped video followed by its shutdown and a return to the main menu. */
    fail_read=1;
    assert(cursor_present_video(5,&video)<0);
    assert(hw[0][0].enable&&!hw[1][0].enable);
    hw[0][0].enable=0;
    cursor_video_released();
    assert(!hw[1][1].enable);
    assert(native_scanout_present(4,0)==0);
    assert(hw[1][0].enable);
    pointer_free();native_scanout_close();
    puts("occupied layer, refused SET, failed GET after SET passed");
    return 0;
}
