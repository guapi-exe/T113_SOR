#ifndef DSC_CLOCK_SOUNDS_H
#define DSC_CLOCK_SOUNDS_H
#include <stdint.h>
#include <stdio.h>
#include "cJSON.h"
#define DESK_SOUND_ID_BYTES 72
#define DESK_SOUND_MAX_BYTES 720044u
#define DESK_SOUND_MAX_FILES 4u
#define DESK_SOUND_LIBRARY_BYTES 3145728u
typedef struct DeskSoundLibrary DeskSoundLibrary;
typedef struct DeskSoundInfo {char id[72],name[97],sha256[65];unsigned bytes,duration_ms;int64_t created;int available;} DeskSoundInfo;
int desk_sound_id_valid(const char *id);
DeskSoundLibrary *desk_sounds_open(const char *state_directory);
void desk_sounds_close(DeskSoundLibrary *library);
const char *desk_sounds_warning(const DeskSoundLibrary *library);
unsigned desk_sounds_count(const DeskSoundLibrary *library);
const DeskSoundInfo *desk_sounds_at(const DeskSoundLibrary *library,unsigned index);
const DeskSoundInfo *desk_sounds_find(const DeskSoundLibrary *library,const char *id);
uint64_t desk_sounds_free_bytes(const DeskSoundLibrary *library);
void desk_sounds_refresh(DeskSoundLibrary *library);
int desk_sounds_resolve(DeskSoundLibrary *library,const char *id,unsigned *duration_ms);
/* Upload/delete produce a sound/deleted result; failures own {code,message}. */
int desk_sounds_upload(DeskSoundLibrary *library,const cJSON *body,int64_t utc,cJSON **result);
int desk_sounds_delete(DeskSoundLibrary *library,const char *id,int referenced,cJSON **result);
cJSON *desk_sound_json(const DeskSoundInfo *sound,int referenced);
/* Internal child-only read: hash-derived name, private regular file, strict WAV
 * and complete SHA256 verified. Returned stream is positioned at PCM byte 44. */
FILE *desk_sound_file_open(const char *state_directory,const char *id,unsigned *samples);
#endif
