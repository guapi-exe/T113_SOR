#ifndef SIDE_VIDEO_H
#define SIDE_VIDEO_H
#include <stdint.h>
#include <stddef.h>
enum { VIDEO_W=1440, VIDEO_H=1080, VIDEO_PROOF_W=32, VIDEO_PROOF_H=24 };
#ifdef DSC_PHONE_VIDEO
int video_hevc_available(void);
#endif
void video_set_hevc(int enabled);
void video_set_mode(unsigned profile,int fbfd,int wide);
#ifndef DSC_PHONE_VIDEO
void video_native_60(int enabled);
void video_cadence(char *out,size_t n);
#endif
unsigned video_width(void);
unsigned video_height(void);
int video_decode(const uint8_t *packet,size_t bytes,uint32_t sequence);
int video_show(void);
void video_hide(void);
void video_orientation(unsigned degrees);
void video_source_orientation(unsigned degrees);
int video_rotation_backend(void);
void video_close(void);
int video_proof(uint8_t *grid,size_t capacity,uint32_t *sequence);
int video_visible(void);
uint32_t video_sequence(void);
uint32_t video_crc(void);
int video_shared_domain(void);
void video_scanout_stats(unsigned out[3]);
void video_get_profile(unsigned out[11]);
#endif
