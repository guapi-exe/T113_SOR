#ifndef DESK_MUSIC_H
#define DESK_MUSIC_H
#include "desk.h"
#include <stdio.h>

typedef struct MusicDecoder MusicDecoder;
/* Caller owns the stream and keeps it open until decoder_close. */
MusicDecoder *music_decoder_open(FILE *stream, unsigned *duration_ms);
unsigned music_decoder_kbps(const MusicDecoder *decoder);
unsigned music_levels(const int16_t *pcm,unsigned frames);
int music_decoder_seek(MusicDecoder *decoder, unsigned ms);
int music_decoder_read(MusicDecoder *decoder, int16_t *stereo, unsigned frames);
void music_decoder_close(MusicDecoder *decoder);

/* Bounded, authenticated render-output feed. No input-device recording. */
enum { MUSIC_HEADER=56, MUSIC_AUDIO=3840 };
int desk_music_levels(Desk *d,unsigned char levels[2][24]);
int desk_music_ready(Desk *d);
int desk_music_receive(Desk *d,const unsigned char *packet,size_t length);
uint16_t *desk_music_pixels(Desk *d,unsigned revision,unsigned *w,unsigned *h);
cJSON *desk_music_snapshot(Desk *d);
void desk_music_action(Desk *d,const char *id,double fraction);
int desk_music_scrub(Desk *d,const char *phase,double x,double y);
void desk_music_poll(Desk *d);
void desk_music_pause(void *user);
int desk_music_focus(void *user,int notification);
unsigned desk_music_interval(Desk *d,DeskCard *card);
void desk_music_close(Desk *d);
int desk_music_remote(Desk *d);
int desk_music_metadata(Desk *d);
void desk_renderer_music_changed(Desk *d);
cJSON *desk_music_exchange(Desk *d,const cJSON *sample);
#endif
