#include "desk.h"
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
static void spectrum_equivalence(void){
    const double frequencies[]={80,160,315,630,1250,2500,5000,10000};
    const unsigned counts[]={32,100,512};int16_t samples[1024];unsigned c,j,i,channel;
    for(i=0;i<512;i++){samples[i*2]=(int16_t)(5000*sin(i*.37)+2000*cos(i*.013));samples[i*2+1]=(int16_t)(12000*cos(i*.83));}
    for(c=0;c<3;c++)for(channel=0;channel<2;channel++){
        unsigned count=counts[c];double gain=channel?8:.7,rms,peak,bands[8],energy=0,p=0;
        desk_audio_analyze(samples,count,2,channel,gain,&rms,&peak,bands);
        for(i=0;i<count;i++){double x=fmax(-1,fmin(1,samples[i*2+channel]/32768.0*gain));energy+=x*x;if(fabs(x)>p)p=fabs(x);}
        assert(fabs(rms-sqrt(energy/count))<1e-12&&fabs(peak-p)<1e-12);
        for(j=0;j<8;j++){
            double real=0,imag=0;
            for(i=0;i<count;i++){
                double window=.5-.5*cos(2*3.141592653589793*i/(count-1)),phase=2*3.141592653589793*frequencies[j]*i/48000.0;
                double x=fmax(-1,fmin(1,samples[i*2+channel]/32768.0*gain))*window;
                real+=x*cos(phase);imag-=x*sin(phase);
            }
            assert(fabs(bands[j]-fmin(1,4*sqrt(real*real+imag*imag)/count))<1e-8);
        }
    }
    puts("Goertzel matches direct DFT: 3 block sizes, both channels, clipping, RMS and peak");
}
int main(int argc,char **argv){
    Desk d={0},reopened={0};char error[DESK_ERR],path[DESK_PATH],*before,*after;cJSON *config,*status;
    spectrum_equivalence();assert(argc==2);assert(desk_mkdir(argv[1]));snprintf(d.state_dir,sizeof(d.state_dir),"%s",argv[1]);d.data=desk_default_data();desk_audio_load(&d);
    config=dj_parse("{\"enabled\":false,\"device\":\"default\",\"channel\":1,\"gain\":2.5}");
    assert(desk_audio_save(&d,config,error));assert(d.audio_channel==1&&d.audio_gain==2.5&&!d.audio_enabled);
    snprintf(path,sizeof(path),"%s/audio.json",argv[1]);before=desk_read(path,4096);assert(before);
    dj_set(config,"gain",cJSON_CreateNumber(100));assert(!desk_audio_save(&d,config,error));after=desk_read(path,4096);assert(after&&!strcmp(before,after));free(after);
    dj_set(config,"gain",cJSON_CreateNumber(1));dj_set(config,"channel",cJSON_CreateNumber(-1));assert(!desk_audio_save(&d,config,error));
    snprintf(reopened.state_dir,sizeof(reopened.state_dir),"%s",argv[1]);reopened.data=desk_default_data();desk_audio_load(&reopened);assert(reopened.audio_channel==1&&reopened.audio_gain==2.5&&!reopened.audio_enabled);
    status=desk_audio_status(&reopened);assert(!dj_bool(status,"available",1)&&!dj_bool(status,"capturing",1));assert(dj_type(dj_get(status,"devices"),cJSON_Array));
    if(!dj_bool(status,"supported",0)){dj_set(config,"channel",cJSON_CreateNumber(0));dj_set(config,"enabled",cJSON_CreateTrue());assert(!desk_audio_save(&d,config,error));assert(strstr(error,"unsupported:"));}
    after=desk_read(path,4096);assert(after&&!strcmp(before,after));free(before);free(after);cJSON_Delete(config);cJSON_Delete(status);cJSON_Delete(d.data);cJSON_Delete(reopened.data);
    puts("audio configuration validation, atomic failure, restart and unsupported capture passed");return 0;
}
