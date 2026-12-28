#include "desk.h"
#ifdef DESK_WITH_ALSA
#include <alsa/asoundlib.h>
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef DESK_WITH_ALSA
#include <alsa/asoundlib.h>
#endif

/* Goertzel evaluates the same eight Hann-windowed DFT magnitudes without
 * calling sin/cos for every frequency/sample pair on Cortex-A7. */
void desk_audio_analyze(const int16_t *samples,unsigned frames,unsigned channels,unsigned channel,double gain,double *rms,double *peak,double bands[8]){
    static const double frequencies[8]={80,160,315,630,1250,2500,5000,10000};
    double q1[8]={0},q2[8]={0},coef[8],energy=0;unsigned i,j;
    *rms=*peak=0;for(j=0;j<8;j++)bands[j]=0;
    if(!samples||frames<2||frames>512||!channels||channel>=channels)return;
    for(j=0;j<8;j++)coef[j]=2*cos(2*3.141592653589793*frequencies[j]/48000.0);
    for(i=0;i<frames;i++){
        double x=fmax(-1,fmin(1,samples[i*channels+channel]/32768.0*gain));
        double window=.5-.5*cos(2*3.141592653589793*i/(frames-1));
        energy+=x*x;if(fabs(x)>*peak)*peak=fabs(x);
        for(j=0;j<8;j++){double q=x*window+coef[j]*q1[j]-q2[j];q2[j]=q1[j];q1[j]=q;}
    }
    *rms=sqrt(energy/frames);
    for(j=0;j<8;j++)bands[j]=fmin(1,4*sqrt(fmax(0,q1[j]*q1[j]+q2[j]*q2[j]-coef[j]*q1[j]*q2[j]))/frames);
}

/* The shipped board initializes both DAC channels to 159. Keep that
 * verified level as the top of the user control; leave the amplifier gates alone. */
int desk_speaker_level(int requested,int *level,char *error){
#ifdef DESK_WITH_ALSA
    snd_ctl_t *ctl=NULL;
    snd_ctl_elem_id_t *id; snd_ctl_elem_info_t *info; snd_ctl_elem_value_t *value;
    int rc,channel;
    long lo,hi,raw;
    snd_ctl_elem_id_alloca(&id); snd_ctl_elem_info_alloca(&info); snd_ctl_elem_value_alloca(&value);
    snd_ctl_elem_id_set_interface(id,SND_CTL_ELEM_IFACE_MIXER);
    snd_ctl_elem_id_set_name(id,"DAC volume");
    snd_ctl_elem_info_set_id(info,id); snd_ctl_elem_value_set_id(value,id);
    rc=snd_ctl_open(&ctl,"hw:0",0);
    if(rc>=0)rc=snd_ctl_elem_info(ctl,info);
    if(rc>=0 && snd_ctl_elem_info_get_type(info)!=SND_CTL_ELEM_TYPE_INTEGER)rc=-EINVAL;
    if(rc>=0)rc=snd_ctl_elem_read(ctl,value);
    if(rc>=0){
        lo=snd_ctl_elem_info_get_min(info); hi=snd_ctl_elem_info_get_max(info);
        if(hi>159)hi=159;
        if(hi<=lo)rc=-EINVAL;
        else if(requested>=0){
            raw=lo+((hi-lo)*(requested>100?100:requested)+50)/100;
            for(channel=0;channel<(int)snd_ctl_elem_info_get_count(info);channel++)
                snd_ctl_elem_value_set_integer(value,channel,raw);
            rc=snd_ctl_elem_write(ctl,value);
        }
        if(rc>=0){raw=snd_ctl_elem_value_get_integer(value,0);*level=(int)lround(100.*(raw-lo)/(hi-lo));if(*level>100)*level=100;}
    }
    if(ctl)snd_ctl_close(ctl);
    if(rc>=0)return 1;
#elif defined(DESK_TEST_MIXER)
    static int test_level=48;
    if(requested>=0)test_level=requested>100?100:requested;
    *level=test_level;return 1;
#else
    (void)requested;(void)level;
#endif
    snprintf(error,DESK_ERR,"播放音量暂不可用");return 0;
}
static int valid(const cJSON *v,char *error){
    const char *device=dj_str(v,"device",NULL),*p;const cJSON *item;
    double channel=dj_num(v,"channel",-1),gain=dj_num(v,"gain",0);
    if(!dj_type(v,cJSON_Object)||(!dj_type(dj_get(v,"enabled"),cJSON_True)&&!dj_type(dj_get(v,"enabled"),cJSON_False))||
       !device||!*device||strlen(device)>=128||!(channel==0||channel==1)||!isfinite(gain)||gain<.1||gain>8){
        snprintf(error,DESK_ERR,"Invalid audio configuration (channel 0/1; gain 0.1..8)");return 0;
    }
    for(item=v->child;item;item=item->next)if(!item->string||(strcmp(item->string,"enabled")&&strcmp(item->string,"device")&&strcmp(item->string,"channel")&&strcmp(item->string,"gain"))){snprintf(error,DESK_ERR,"Unknown audio configuration field");return 0;}
    for(p=device;*p;p++)if((unsigned char)*p<32||(unsigned char)*p==127){snprintf(error,DESK_ERR,"Invalid ALSA device name");return 0;}
    return 1;
}
static void apply(Desk *d,const cJSON *v){
    d->audio_enabled=dj_bool(v,"enabled",0);d->audio_channel=(int)dj_num(v,"channel",0);d->audio_gain=dj_num(v,"gain",1);
    snprintf(d->audio_device,sizeof(d->audio_device),"%s",dj_str(v,"device","default"));d->audio_revision++;
}
void desk_audio_load(Desk *d){
    char path[DESK_PATH],error[DESK_ERR],*text;cJSON *v;
    d->audio_gain=1;snprintf(d->audio_device,sizeof(d->audio_device),"default");
    snprintf(path,sizeof(path),"%s/audio.json",d->state_dir);text=desk_read(path,4096);v=text?dj_parse(text):NULL;free(text);
    if(v){if(valid(v,error))apply(d,v);else snprintf(d->audio_error,sizeof(d->audio_error),"Invalid saved audio configuration; capture disabled");}cJSON_Delete(v);
}
int desk_audio_save(Desk *d,const cJSON *v,char *error){
    char path[DESK_PATH];cJSON *empty;
    if(!valid(v,error))return 0;
#ifndef DESK_WITH_ALSA
    if(dj_bool(v,"enabled",0)){snprintf(error,DESK_ERR,"unsupported: this runtime was built without ALSA capture");return 0;}
#endif
    snprintf(path,sizeof(path),"%s/audio.json",d->state_dir);if(!desk_write_json(path,v,error))return 0;
    apply(d,v);d->audio_error[0]=0;
    empty=desk_default_data();dj_set(d->data,"audio",dj_clone(dj_get(empty,"audio")));cJSON_Delete(empty);
    return 1;
}
cJSON *desk_audio_status(Desk *d){
    cJSON *v=cJSON_CreateObject(),*config=cJSON_CreateObject(),*devices=cJSON_CreateArray(),*levels=dj_get(d->data,"audio");int supported=0;
#ifdef DESK_WITH_ALSA
    void **hints=NULL,**hint;supported=1;
    if(snd_device_name_hint(-1,"pcm",&hints)>=0){
        for(hint=hints;hint&&*hint;hint++){
            char *name=snd_device_name_get_hint(*hint,"NAME"),*desc=snd_device_name_get_hint(*hint,"DESC"),*io=snd_device_name_get_hint(*hint,"IOID");
            if(name&&strcmp(name,"null")&&(!io||strcmp(io,"Output"))&&cJSON_GetArraySize(devices)<64){cJSON *entry=cJSON_CreateObject();cJSON_AddStringToObject(entry,"id",name);cJSON_AddStringToObject(entry,"name",desc?desc:name);cJSON_AddItemToArray(devices,entry);}
            free(name);free(desc);free(io);
        }snd_device_name_free_hint(hints);
    }
#endif
    cJSON_AddBoolToObject(config,"enabled",d->audio_enabled);cJSON_AddStringToObject(config,"device",d->audio_device);
    cJSON_AddNumberToObject(config,"channel",d->audio_channel);cJSON_AddNumberToObject(config,"gain",d->audio_gain);
    cJSON_AddItemToObject(v,"config",config);cJSON_AddBoolToObject(v,"supported",supported);
    cJSON_AddBoolToObject(v,"available",dj_bool(levels,"available",0));cJSON_AddBoolToObject(v,"capturing",d->audio_enabled&&dj_bool(levels,"available",0));
    cJSON_AddItemToObject(v,"devices",devices);
    if(*d->audio_error)cJSON_AddStringToObject(v,"error",d->audio_error);else if(!supported)cJSON_AddStringToObject(v,"error","This runtime was built without ALSA capture");else cJSON_AddNullToObject(v,"error");
    cJSON_AddItemToObject(v,"levels",dj_clone(levels));return v;
}
