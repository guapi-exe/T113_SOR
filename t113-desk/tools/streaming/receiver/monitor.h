#ifndef SCREEN_MONITOR_H
#define SCREEN_MONITOR_H
#include <stddef.h>
#include <stdint.h>
/* Borrowed in display-mutex scope only. Never accept a DMA address on the wire. */
uint8_t *desktop_rgb_open(void);
int desktop_rgb_show(void);
void desktop_rgb_flush(size_t offset,size_t bytes);
void desktop_rgb_release(void);
void monitor_frame(size_t bytes);
enum monitor_source { MONITOR_RGB, MONITOR_AVC, MONITOR_HEVC };
void monitor_tick(unsigned detail,unsigned transparency,int wifi,enum monitor_source source,int visible);
void monitor_hide(void);
void monitor_orientation(unsigned degrees);
void monitor_close(void);
int monitor_visible(void);
unsigned monitor_fps10(void);
unsigned monitor_p95(void);
unsigned monitor_updates(void);
int monitor_error(void);
enum { CURSOR_MAX=96 };
struct disp_layer_config;
int cursor_present_video(int fd,struct disp_layer_config *video);
int cursor_present_native(int fd,const struct disp_layer_config *rgb);
void cursor_video_released(void);
int cursor_flush_timeout(void);
enum cursor_surface { CURSOR_OFF, CURSOR_RGB, CURSOR_VIDEO };
int cursor_begin(enum cursor_surface surface,unsigned degrees);
void cursor_end(void);
void cursor_gate(enum cursor_surface surface,unsigned degrees);
int cursor_update(unsigned x,unsigned y,unsigned w,unsigned h,unsigned hx,unsigned hy,const uint8_t *pixels);
void cursor_status(char *s,size_t n);
#endif
