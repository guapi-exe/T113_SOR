/* Optional 16 kHz mono mu-law bank. The build without local audio keeps
 * the normal synthesised clock and the stock notification. */
#if defined(__has_include)
# if __has_include("dsc_user_tones.h")
#  include "dsc_user_tones.h"
#  define DSC_USER_TONES 1
# endif
#endif
#ifndef DSC_USER_TONES
#include "notification_pcm.h"
#endif
static int notice_kind(const char *s){
    if(!s)return -1;
    if(!strcmp(s,"notification"))return NOTIFICATION;
    if(!strcmp(s,"agent-done"))return AGENT_DONE;
    if(!strcmp(s,"agent-input"))return AGENT_INPUT;
    if(!strcmp(s,"agent-error"))return AGENT_ERROR;
    return -1;
}
typedef struct {const unsigned char *bytes; unsigned length;} LocalTone;
static LocalTone local_tone(int kind){
#ifdef DSC_USER_TONES
#define CLIP(x) (LocalTone){tone_ ## x, (unsigned)sizeof(tone_ ## x)}
    switch(kind){
    case CHIME: return CLIP(alarm);
    case NOTIFICATION: return CLIP(notice);
    case AGENT_DONE: return CLIP(done);
    case AGENT_INPUT: return CLIP(input);
    case AGENT_ERROR: return CLIP(error);
    }
#undef CLIP
#else
    (void)kind;
#endif
    return (LocalTone){NULL,0};
}
static unsigned tone_duration(int kind){
    unsigned n=local_tone(kind).length;
    return n?(n+15)/16:1000;
}
#if defined(__linux__) && defined(DESK_WITH_ALSA)
static int tone_linear(unsigned char encoded){
    unsigned u=255u-encoded;
    int amplitude=(int)(((u&15u)*8u+132u)<<((u>>4)&7u))-132;
    return (u&128u)?-amplitude:amplitude;
}
#endif
