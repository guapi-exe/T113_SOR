/* Keep the file open across decode/seek, including when a card is removed.
 * miniaudio does file decoding + format conversion only; DSC owns the DAC. */
#include "desk_music.h"
#include <math.h>
#include <string.h>
#include <limits.h>
#include <stdlib.h>
#define MA_NO_DEVICE_IO
#define MA_NO_THREADING
#define MA_NO_ENGINE
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_GENERATION
#define MA_NO_ENCODING
#define MA_NO_RUNTIME_LINKING
#define MINIAUDIO_IMPLEMENTATION
#include "../../vendor/miniaudio/miniaudio.h"

struct MusicDecoder { ma_decoder decoder; unsigned kbps; };
/* Count encoded data only. Walk a bounded number of metadata headers, then
 * rewind before giving the same handle (including fmemopen) to the decoder. */
static unsigned payload_size(FILE *f){
    unsigned char h[12];
    if(fseek(f,0,SEEK_END))return 0;
    long last=ftell(f);
    if(last<12||last>INT_MAX||fseek(f,0,SEEK_SET)||fread(h,1,12,f)!=12)return 0;
    unsigned end=(unsigned)last,at=0;
    if(!memcmp(h,"RIFF",4)&&!memcmp(h+8,"WAVE",4)){
        at=12;
        for(int i=0;i<64&&at+8<=end;i++){
            if(fseek(f,(long)at,SEEK_SET)||fread(h,1,8,f)!=8)return 0;
            unsigned bytes=h[4]|(h[5]<<8)|(h[6]<<16)|((unsigned)h[7]<<24);
            if(bytes>end-at-8)return 0;
            if(!memcmp(h,"data",4))return bytes;
            at+=8+bytes+(bytes&1);
        }
        return 0;
    }
    if(!memcmp(h,"ID3",3)){
        for(int i=6;i<10;i++){if(h[i]&128)return 0;at=at*128+h[i];}
        at+=10+((h[3]==4&&(h[5]&16))?10:0);
        if(at>=end||fseek(f,(long)at,SEEK_SET)||fread(h,1,4,f)!=4)return 0;
    }
    if(!memcmp(h,"fLaC",4)){
        at+=4;
        for(int i=0;i<64&&at+4<=end;i++){
            if(fseek(f,(long)at,SEEK_SET)||fread(h,1,4,f)!=4)return 0;
            at+=4+(h[1]<<16)+(h[2]<<8)+h[3];
            if(h[0]&128)return at<end?end-at:0;
        }
        return 0;
    }
    if(h[0]!=255||(h[1]&224)!=224)return 0;
    if(end>=128&&!fseek(f,(long)(end-128),SEEK_SET)&&fread(h,1,3,f)==3&&!memcmp(h,"TAG",3))end-=128;
    return at<end?end-at:0;
}
unsigned music_decoder_kbps(const MusicDecoder *m){return m?m->kbps:0;}

/* Stereo PCM16 envelope, packed so a reader cannot combine channels from
 * two different blocks. No sample allocation or UI locks on the ALSA path. */
unsigned music_levels(const int16_t *pcm,unsigned frames){
    if(!pcm||!frames)return 0;
    unsigned packed=0;
    for(unsigned side=0;side<2;side++){
        uint64_t sum=0;unsigned peak=0;
        for(unsigned i=0;i<frames;i++){
            int v=pcm[2*i+side];unsigned mag=(unsigned)abs(v);
            sum+=mag*mag;if(mag>peak)peak=mag;
        }
        float rms=sqrtf((float)sum/frames);
        float level=1.5f*powf((.7f*rms+.3f*peak)/32768.f,.7f);
        packed|=(unsigned)(fminf(1.f,level)*255+.5f)<<(side*8);
    }
    return packed;
}

static ma_result read_data(ma_decoder *dec,void *dst,size_t bytes,size_t *read){
    FILE *f=(FILE*)dec->pUserData;
    *read=fread(dst,1,bytes,f);
    if(ferror(f))return MA_IO_ERROR;
    return *read || !bytes ? MA_SUCCESS : MA_AT_END;
}
static ma_result seek_data(ma_decoder *dec,ma_int64 off,ma_seek_origin origin){
    if(off>LONG_MAX||off<LONG_MIN)return MA_OUT_OF_RANGE;
    int from=origin==ma_seek_origin_start?SEEK_SET:origin==ma_seek_origin_current?SEEK_CUR:SEEK_END;
    return fseek((FILE*)dec->pUserData,(long)off,from)?MA_BAD_SEEK:MA_SUCCESS;
}
MusicDecoder *music_decoder_open(FILE *stream,unsigned *duration_ms){
    ma_decoder_config config=ma_decoder_config_init(ma_format_s16,2,48000);
    MusicDecoder *m=calloc(1,sizeof(*m));
    if(!m||!stream){free(m);return NULL;}
    unsigned bytes=payload_size(stream);rewind(stream);
    if(ma_decoder_init(read_data,seek_data,stream,&config,&m->decoder)!=MA_SUCCESS){free(m);return NULL;}
    ma_uint64 frames=0;
    ma_decoder_get_length_in_pcm_frames(&m->decoder,&frames);
    *duration_ms=frames/48<=86400000?(unsigned)(frames/48):0;
    if(*duration_ms){
        uint64_t rate=((uint64_t)bytes*8+*duration_ms/2)/ *duration_ms;
        if(rate<=100000)m->kbps=(unsigned)rate;
    }
    return m;
}
int music_decoder_seek(MusicDecoder *m,unsigned ms){
    return m&&ma_decoder_seek_to_pcm_frame(&m->decoder,(ma_uint64)ms*48)==MA_SUCCESS;
}
int music_decoder_read(MusicDecoder *m,int16_t *stereo,unsigned frames){
    ma_uint64 n=0;
    ma_result result=ma_decoder_read_pcm_frames(&m->decoder,stereo,frames,&n);
    return result==MA_SUCCESS||result==MA_AT_END?(int)n:-1;
}
void music_decoder_close(MusicDecoder *m){if(m){ma_decoder_uninit(&m->decoder);free(m);}}
