#ifndef SIDE_NATIVE_SCANOUT_H
#define SIDE_NATIVE_SCANOUT_H
#include <linux/fb.h>
#include <stdint.h>
/* All calls run under the existing display mutex, except initial setup/cleanup. */
int native_scanout_init(int fb,const struct fb_var_screeninfo *var,const struct fb_fix_screeninfo *fix);
int native_scanout_present(int fb,unsigned yoffset);
int native_scanout_rgb888(uintptr_t iova);
int native_scanout_validate(void);
struct disp_layer_config;
int native_scanout_to_video(int fd,const struct disp_layer_config *video,
                            const struct disp_layer_config *bounds);
int native_scanout_hide(void);
int native_scanout_visible(void);
void native_scanout_close(void);
int native_scanout_valid(void);
int native_scanout_error(void);
unsigned native_scanout_failures(void);
unsigned native_scanout_restores(void);
#endif
