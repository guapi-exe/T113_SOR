#ifndef DESK_CLOCK_H
#define DESK_CLOCK_H
#include <stdint.h>
#include "cJSON.h"

#define DESK_CLOCK_ERROR_BYTES 256
typedef struct DeskClock DeskClock;
/* A test/platform override. Must return promptly; stop!=0 cancels playback.
 * NULL uses the optional Linux/ALSA internal helper, never a caller shell. */
typedef void (*DeskClockSoundFn)(void *user,const char *sound,unsigned volume,int stop);
typedef struct DeskClockOptions {
    const char *state_directory;
    const char *time_zone;
    int enable_sound;
    DeskClockSoundFn sound;
    void *sound_user;
} DeskClockOptions;
enum DeskClockTickFlags {
    DESK_CLOCK_CHANGED=1,
    DESK_CLOCK_RING_STARTED=2,
    DESK_CLOCK_RING_STOPPED=4,
    DESK_CLOCK_WARNING=8
};
DeskClock *desk_clock_init(const DeskClockOptions *options,uint64_t monotonic_ms,int64_t utc_seconds,char error[DESK_CLOCK_ERROR_BYTES]);
void desk_clock_free(DeskClock *clock);
void desk_clock_audio_focus(DeskClock *clock,int (*acquire)(void *,int),void *user);
int desk_clock_has_ring(const DeskClock *clock);
cJSON *desk_clock_first_ring(DeskClock *clock); /* owned clone, or NULL; no tick */
uint64_t desk_clock_revision(const DeskClock *clock);
int desk_clock_stopwatch_running(const DeskClock *clock);
uint64_t desk_clock_elapsed(const DeskClock *clock);
enum { DSC_TONE_NOTICE=1, DSC_TONE_DONE, DSC_TONE_INPUT, DSC_TONE_FAILURE };
void desk_clock_notification_tone(DeskClock *clock,int tone);
void desk_clock_notification_sound(DeskClock *clock);
/* Single event-loop owner, no internal API locks. Uses the offline IANA catalog.
 * Tick must be called regardless of selected card/video mode. */
unsigned desk_clock_tick(DeskClock *clock,uint64_t monotonic_ms,int64_t utc_seconds,const char *time_zone);
/* Both advance the service with the supplied real/fake clocks before reading. */
cJSON *desk_clock_snapshot(DeskClock *clock,uint64_t monotonic_ms,int64_t utc_seconds,const char *time_zone);
/* Home overview: current timer and enabled alarms only. Does not tick, persist,
 * inspect audio files or start playback; the main loop remains the time owner. */
cJSON *desk_clock_glance(const DeskClock *clock);
/* Returns an HTTP status (200/400/404/409/500); on success owns *reply containing
 * {snapshot,duplicate}. Caller must authorize HTTP or clock.control first. */
int desk_clock_action(DeskClock *clock,const cJSON *action,uint64_t monotonic_ms,int64_t utc_seconds,const char *time_zone,cJSON **reply,char error[DESK_CLOCK_ERROR_BYTES]);
/* Caller authorizes first. Returns 1 for the sound routes, 0 if unmatched.
 * Owns *result, including {code,message} failures; *status is HTTP status. */
int desk_clock_sounds_route(DeskClock *clock,const char *method,const char *path,const cJSON *body,uint64_t monotonic_ms,int64_t utc_seconds,const char *time_zone,cJSON **result,int *status);
/* Root registers main's fixed --clock-tone SOUND VOLUME dispatch before desk_init.
 * Optional ALSA backend, bounded short PCM only. Never call from the main loop.
 * Returns 0 success or a nonzero failure; no hardware is touched by unit tests. */
int desk_clock_sound_helper(const char *sound,const char *volume);
int desk_clock_sound_file_helper(const char *sound,const char *volume,const char *state_directory);
#endif
