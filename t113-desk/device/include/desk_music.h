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

/* One bounded result, produced off the UI thread. Stale replies are discarded. */
enum { RADIO_MAX=12 };
typedef struct { char id[49], title[128], artist[96]; unsigned ms; } DeskMusicTrack;
typedef struct { int count; DeskMusicTrack rows[RADIO_MAX]; } DeskMusicRadio;
int desk_music_parse_radio(DeskMusicRadio *out,const char *json);
int desk_music_apply_radio(Desk *d,int station,const DeskMusicRadio *result,const char *error);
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
cJSON *desk_music_exchange(Desk *d,const cJSON *sample);
#endif
