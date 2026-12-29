/* Shared by the desktop screen and the secondary-screen receiver.
 * Include once per executable with <alsa/asoundlib.h>. */
typedef struct {snd_mixer_elem_t *element;int channels[2],valid[2];} ToneGate;
static int gate_switch(ToneGate *gate,int enabled){
    for(int i=0;i<2;i++)if(gate->valid[i]&&
       snd_mixer_selem_set_playback_switch(gate->element,(snd_mixer_selem_channel_id_t)i,enabled)<0)return 0;
    return gate->valid[0]||gate->valid[1];
}
static int gate_open(snd_mixer_t *mixer,const char *name,ToneGate *gate,int enabled){
    snd_mixer_selem_id_t *id;snd_mixer_selem_id_alloca(&id);
    snd_mixer_selem_id_set_index(id,0);snd_mixer_selem_id_set_name(id,name);
    gate->element=snd_mixer_find_selem(mixer,id);
    if(!gate->element||!snd_mixer_selem_has_playback_switch(gate->element))return 0;
    /* Snapshot both channels before changing a joined control. */
    for(int i=0;i<2;i++){
        snd_mixer_selem_channel_id_t ch=(snd_mixer_selem_channel_id_t)i;
        if(!snd_mixer_selem_has_playback_channel(gate->element,ch))continue;
        if(snd_mixer_selem_get_playback_switch(gate->element,ch,gate->channels+i)<0)return 0;
        gate->valid[i]=1;
    }
    return gate_switch(gate,enabled);
}
static int gate_enable(snd_mixer_t *mixer,const char *name,ToneGate *gate){return gate_open(mixer,name,gate,1);}
static void gate_restore(ToneGate *gate){if(gate->element)for(int i=0;i<2;i++)if(gate->valid[i])snd_mixer_selem_set_playback_switch(gate->element,(snd_mixer_selem_channel_id_t)i,gate->channels[i]);}
typedef struct {const char *name;long previous[2],applied;unsigned count;int valid;} ToneLevel;
static int tone_level_set(snd_ctl_t *ctl,const char *name,long level,ToneLevel *saved){
    snd_ctl_elem_id_t *id;snd_ctl_elem_info_t *info;snd_ctl_elem_value_t *value;
    snd_ctl_elem_id_alloca(&id);snd_ctl_elem_info_alloca(&info);snd_ctl_elem_value_alloca(&value);
    snd_ctl_elem_id_set_interface(id,SND_CTL_ELEM_IFACE_MIXER);snd_ctl_elem_id_set_name(id,name);
    snd_ctl_elem_info_set_id(info,id);snd_ctl_elem_value_set_id(value,id);
    if(snd_ctl_elem_info(ctl,info)<0||snd_ctl_elem_info_get_type(info)!=SND_CTL_ELEM_TYPE_INTEGER||
       level<snd_ctl_elem_info_get_min(info)||level>snd_ctl_elem_info_get_max(info)||snd_ctl_elem_read(ctl,value)<0)return 0;
    unsigned count=snd_ctl_elem_info_get_count(info);if(!count||count>2)return 0;
    saved->name=name;saved->count=count;saved->applied=level;
    for(unsigned i=0;i<count;i++){saved->previous[i]=snd_ctl_elem_value_get_integer(value,i);snd_ctl_elem_value_set_integer(value,i,level);}
    if(snd_ctl_elem_write(ctl,value)<0)return 0;saved->valid=1;return 1;
}
static void tone_level_restore(snd_ctl_t *ctl,ToneLevel *saved){
    if(!ctl||!saved->valid)return;
    snd_ctl_elem_id_t *id;snd_ctl_elem_value_t *value;snd_ctl_elem_id_alloca(&id);snd_ctl_elem_value_alloca(&value);
    snd_ctl_elem_id_set_interface(id,SND_CTL_ELEM_IFACE_MIXER);snd_ctl_elem_id_set_name(id,saved->name);snd_ctl_elem_value_set_id(value,id);
    if(snd_ctl_elem_read(ctl,value)<0)return;
    /* A simultaneous user volume change wins over our saved media level. */
    for(unsigned i=0;i<saved->count;i++)if(snd_ctl_elem_value_get_integer(value,i)!=saved->applied)return;
    for(unsigned i=0;i<saved->count;i++)snd_ctl_elem_value_set_integer(value,i,saved->previous[i]);
    (void)snd_ctl_elem_write(ctl,value);
}
/* Only TV has a private stereo DAC envelope. Music, games and the secondary
 * receiver still use the normal user volume. Never touch microphone gain. */
#include "tv_gain.h"
typedef struct { snd_mixer_t *mixer; snd_ctl_t *ctl; ToneGate gates[2]; ToneLevel levels[2],dac; } TVSound;
int desk_tv_sound_gain(void *handle,int raw){
    TVSound *s=handle;
    if(!s||!s->dac.valid||raw<1||raw>TV_DAC_MAX)return 0;
    if(s->dac.applied==raw)return 1;
    snd_ctl_elem_value_t *value;snd_ctl_elem_value_alloca(&value);
    snd_ctl_elem_value_set_interface(value,SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_value_set_name(value,s->dac.name);
    for(unsigned i=0;i<s->dac.count;i++)snd_ctl_elem_value_set_integer(value,i,raw);
    if(snd_ctl_elem_write(s->ctl,value)<0)return 0;
    s->dac.applied=raw;return 1;
}
void desk_tv_sound_master(void *handle,int percent){
    TVSound *s=handle;if(!s||!s->dac.valid||percent<0||percent>100)return;
    /* Same scale as desk_speaker_level, applied only after the PA closes. */
    for(unsigned i=0;i<s->dac.count;i++)s->dac.previous[i]=(159*percent+50)/100;
}
void desk_tv_sound_end(void *handle){
    TVSound *s=handle;if(!s)return;
    /* Attenuate before disconnecting the output, restore only behind the gates. */
    if(s->dac.valid&&s->dac.applied>TV_DAC_QUIET)(void)desk_tv_sound_gain(s,TV_DAC_QUIET);
    gate_restore(&s->gates[1]);gate_restore(&s->gates[0]);
    if(s->mixer)snd_mixer_close(s->mixer);
    for(int i=1;i>=0;i--)tone_level_restore(s->ctl,&s->levels[i]);
    tone_level_restore(s->ctl,&s->dac);
    if(s->ctl)snd_ctl_close(s->ctl);
    free(s);
}
int desk_tv_sound_pa(void *handle,int speaker){
    TVSound *s=handle;
    return s&&gate_switch(s->gates+1,speaker);
}
void *desk_tv_sound_start(int raw,int speaker){
    if(raw>TV_DAC_MAX||raw<0)return NULL;
    /* raw == 0 is the legacy non-TV path. For a cast, set the analogue
     * attenuator once, behind closed gates. Do not step HP during playback. */
    const int hp=raw?TV_HP_LEVEL:7, digital=raw?TV_DIGITAL_LEVEL:61;
    TVSound *s=calloc(1,sizeof *s);if(!s)return NULL;
    if(snd_ctl_open(&s->ctl,"hw:0",0)<0||
       (raw&&!tone_level_set(s->ctl,"DAC volume",raw,&s->dac))||
       !tone_level_set(s->ctl,"Headphone volume",hp,s->levels)||
       !tone_level_set(s->ctl,"digital volume",digital,s->levels+1)||snd_mixer_open(&s->mixer,0)<0||
       snd_mixer_attach(s->mixer,"hw:0")||snd_mixer_selem_register(s->mixer,NULL,NULL)||snd_mixer_load(s->mixer)){
        desk_tv_sound_end(s);return NULL;
    }
    if(!gate_enable(s->mixer,"Headphone",s->gates)||!gate_open(s->mixer,"HpSpeaker",s->gates+1,speaker)){
        desk_tv_sound_end(s);return NULL;
    }
    return s;
}
void *desk_tv_sound_begin(void){return desk_tv_sound_start(0,1);}
