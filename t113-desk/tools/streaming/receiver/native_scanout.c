/* Explicit V1 fb0 template: never recover its address from a potentially empty
 * V1/V2 layer cache and never request a framebuffer DMA-BUF export. */
#include "native_scanout.h"
#ifndef DSC_SPLASH_ONLY
#include "monitor.h"
#endif
#include <stdbool.h>
#include <stdint.h>
typedef uint32_t u32;
typedef int32_t s32;
#include "sunxi_display2.h"
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/utsname.h>
#include <unistd.h>
static int disp=-1,valid,error_code;
static unsigned failures,restores;
static struct fb_var_screeninfo original;
static struct disp_layer_config template,expected;
static int failure(int code){valid=0;error_code=code;failures++;return -1;}
static int command(unsigned op,struct disp_layer_config *layer){unsigned long args[4]={0,(unsigned long)layer,1,0};return ioctl(disp,op,args);}
static int equal_scanout(const struct disp_layer_config *a,const struct disp_layer_config *b){
    unsigned i;
    /* Disabled layers need only be confirmed disabled. Their pixel fields
       are not scanout state; present() rebuilds and validates every field. */
    if(!b->enable)return !a->enable&&a->channel==1&&a->layer_id==0;
    if(a->enable!=b->enable||a->channel!=1||a->layer_id!=0||a->info.mode!=LAYER_MODE_BUFFER||
       a->info.zorder!=16||a->info.alpha_mode!=1||a->info.alpha_value!=255||
       a->info.screen_win.x!=0||a->info.screen_win.y!=0||
       a->info.screen_win.width!=b->info.screen_win.width||a->info.screen_win.height!=b->info.screen_win.height||
       a->info.fb.format!=b->info.fb.format||a->info.fb.color_space!=DISP_BT601||
       a->info.fb.addr[0]!=b->info.fb.addr[0]||a->info.fb.addr[1]||a->info.fb.addr[2]||
       a->info.fb.crop.x!=b->info.fb.crop.x||a->info.fb.crop.y!=b->info.fb.crop.y||
       a->info.fb.crop.width!=b->info.fb.crop.width||a->info.fb.crop.height!=b->info.fb.crop.height||
       a->info.fb.flags!=DISP_BF_NORMAL||a->info.fb.scan!=DISP_SCAN_PROGRESSIVE)return 0;
    for(i=0;i<3;i++)if(a->info.fb.size[i].width!=b->info.fb.size[i].width||a->info.fb.size[i].height!=b->info.fb.size[i].height)return 0;
    return 1;
}
int native_scanout_validate(void){
    struct disp_layer_config got={.channel=1,.layer_id=0};
    if(disp<0)return failure(1);
    if(command(DISP_LAYER_GET_CONFIG,&got)<0)return failure(5);
    if(!equal_scanout(&got,&expected))return failure(6);
    valid=1;error_code=0;return 0;
}
/* The boot/recovery helper owns only fb0. The running receiver also
 * retires the cursor in the same layer transaction. */
static int submit_rgb(void){
#ifdef DSC_SPLASH_ONLY
    return command(DISP_LAYER_SET_CONFIG,&expected);
#else
    return cursor_present_native(disp,&expected);
#endif
}
int native_scanout_present(int fb,unsigned yoffset){
    struct fb_var_screeninfo pan=original;
    if(disp<0||yoffset>original.yres_virtual-original.yres)return failure(1);
    expected=template;expected.info.fb.crop.y=(int64_t)yoffset<<32;
    /* Populate the full V1 layer before the BSP's pan reads it and caches it. */
    if(submit_rgb()<0)return failure(2);
    restores++;
    if(native_scanout_validate()<0)return -1;
    pan.yoffset=yoffset;
    if(ioctl(fb,FBIOPAN_DISPLAY,&pan)<0)return failure(3);
    if(native_scanout_validate()<0)return -1;
    {struct fb_var_screeninfo actual;if(ioctl(fb,FBIOGET_VSCREENINFO,&actual)<0||actual.xoffset!=original.xoffset||actual.yoffset!=yoffset)return failure(4);}
    valid=1;error_code=0;return 0;
}
/* Dedicated DMA surface, separate from both RGB565 fb0 pages. Never pan
 * fbdev into it. The caller holds this local allocation until scanout retires. */
int native_scanout_rgb888(uintptr_t iova){
    const unsigned width=2048,height=1536;
    if(disp<0||iova<width*height*4u||(iova&15)||iova>UINT32_MAX-width*height*3u)return failure(7);
    expected=template;
    expected.info.fb.addr[0]=iova;
    expected.info.fb.format=DISP_FORMAT_RGB_888;
    expected.info.fb.crop.x=expected.info.fb.crop.y=0;
    expected.info.fb.size[0]=(struct disp_rectsz){width,height};
    expected.info.fb.size[1]=expected.info.fb.size[2]=(struct disp_rectsz){0,0};
    if(submit_rgb()<0)return failure(2);
    restores++;
    return native_scanout_validate();
}
/* The DE reads the union of visible UI rectangles. If VI and full-size
 * RGB are enabled on separate commits, one refresh can fetch both surfaces
 * and the next can shrink UI down to the HUD. Swap them in one V1 batch.
 * The optional transparent bounds layer must NEVER be active over fb0. */
int native_scanout_to_video(int fd,const struct disp_layer_config *video,
                            const struct disp_layer_config *bounds){
    if(disp<0||!valid||!expected.enable||!video||!video->enable||
       video->channel||video->layer_id)return failure(8);
    struct disp_layer_config layers[3]={*video,expected};
    layers[1].enable=0;
    if(bounds)layers[2]=*bounds;
    unsigned long args[4]={0,(unsigned long)layers,bounds?3:2,0};
    if(ioctl(fd,DISP_LAYER_SET_CONFIG,args)<0)return failure(8);
    /* The batch landed. The caller must record ownership of its overlay
     * before validating fb0: a failed GET does not roll back this SET. */
    expected.enable=0;
    return 0;
}
int native_scanout_hide(void){
    if(disp<0)return failure(1);
    if(expected.enable){
        /* UI layers share a mixer channel. An enabled full-screen fb0 can
           obscure the VI image when the HUD raises that UI channel. Keep the
           full template while disabling fb0; do not use the BSP blank cache. */
        expected.enable=0;
        if(command(DISP_LAYER_SET_CONFIG,&expected)<0)return failure(2);
    }
    return native_scanout_validate();
}
int native_scanout_visible(void){return valid&&expected.enable;}
static int verified_zero_bsp(const struct fb_var_screeninfo *v,const struct fb_fix_screeninfo *f){
    struct utsname kernel;FILE *sys;char line[512];size_t read_bytes=0;int iommu=0;
    if(f->smem_len!=12582912U||f->line_length!=4096U||v->xres!=2048U||v->yres!=1536U||
       v->xres_virtual!=2048U||v->yres_virtual!=3072U||v->bits_per_pixel!=16U||
       uname(&kernel)<0||strcmp(kernel.release,"5.4.61"))return 0;
    sys=fopen("/sys/class/disp/disp/attr/sys","r");if(!sys)return 0;
    while(read_bytes<32768U&&fgets(line,sizeof(line),sys)){
        read_bytes+=strlen(line);
        if(strstr(line,"mgr0:")&&strstr(line,"iommu[1]")){iommu=1;break;}
    }
    fclose(sys);return iommu;
}
int native_scanout_init(int fb,const struct fb_var_screeninfo *v,const struct fb_fix_screeninfo *f){
    uint64_t stride=f->line_length,bytes=f->smem_len,base=f->smem_start;
    unsigned i;
    valid=0;error_code=0;failures=restores=0;
    /* This fixed 5.4.61 BSP was checked against registered_fb[0]: flags=0,
       real dma_addr=0. Require its exact geometry and active mgr0 IOMMU before
       accepting zero; no environment override or boot-time module dependency. */
    if(!base&&!verified_zero_bsp(v,f))return failure(7);
    if(!stride||(stride&1)||v->bits_per_pixel!=16||v->red.offset!=11||v->red.length!=5||
       v->green.offset!=5||v->green.length!=6||v->blue.offset!=0||v->blue.length!=5||
       v->xres!=2048||v->yres!=1536||v->yres_virtual<v->yres||v->yres_virtual>16384||
       (uint64_t)v->xoffset+v->xres>stride/2||v->yoffset>v->yres_virtual-v->yres||
       (uint64_t)v->yres_virtual*stride>bytes||base+bytes<base)return failure(1);
    /* A positively verified zero IOVA is allowed; readback must equal the
       chosen address and match full geometry/format/alpha, not merely enable. */
    original=*v;memset(&template,0,sizeof(template));template.channel=1;template.layer_id=0;template.enable=1;
    template.info.mode=LAYER_MODE_BUFFER;template.info.zorder=16;template.info.alpha_mode=1;template.info.alpha_value=255;
    template.info.screen_win=(struct disp_rect){0,0,v->xres,v->yres};
    template.info.fb.addr[0]=base;
    for(i=0;i<3;i++)template.info.fb.size[i]=(struct disp_rectsz){(unsigned)(stride/2),v->yres_virtual};
    template.info.fb.format=DISP_FORMAT_RGB_565;template.info.fb.color_space=DISP_BT601;
    template.info.fb.crop.x=(int64_t)v->xoffset<<32;template.info.fb.crop.y=(int64_t)v->yoffset<<32;
    template.info.fb.crop.width=(int64_t)v->xres<<32;template.info.fb.crop.height=(int64_t)v->yres<<32;
    template.info.fb.flags=DISP_BF_NORMAL;template.info.fb.scan=DISP_SCAN_PROGRESSIVE;
    disp=open("/dev/disp",O_RDWR|O_CLOEXEC);if(disp<0)return failure(1);
    return native_scanout_present(fb,v->yoffset);
}
void native_scanout_close(void){if(disp>=0)close(disp);disp=-1;valid=0;}
int native_scanout_valid(void){return valid;}
int native_scanout_error(void){return error_code;}
unsigned native_scanout_failures(void){return failures;}
unsigned native_scanout_restores(void){return restores;}
