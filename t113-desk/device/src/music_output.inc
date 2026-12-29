/* Owned by the UI thread. The ALSA worker never touches Desk or a socket.
 * At most six 20 ms periods; drop old audio rather than building up latency. */
#ifdef MUSIC_ALSA
enum { OUTPUT_QUEUE=6, OUTPUT_FRAMES=MUSIC_AUDIO/4 };
typedef struct { int16_t pcm[OUTPUT_FRAMES*2]; uint64_t at; } OutputBlock;
struct MusicOutput {
    pthread_t thread;
    pthread_mutex_t lock;
    OutputBlock blocks[OUTPUT_QUEUE];
    unsigned head,count,stop,active,failed,volume;
};
static void *output_worker(void *arg){
    MusicOutput *o=arg; snd_pcm_t *out=NULL;void *amp=NULL;
    int failed=0,primed=0;uint64_t last=desk_millis();
    if(snd_pcm_open(&out,"hw:0,0",SND_PCM_STREAM_PLAYBACK,SND_PCM_NONBLOCK)<0||
       snd_pcm_set_params(out,SND_PCM_FORMAT_S16_LE,SND_PCM_ACCESS_RW_INTERLEAVED,2,48000,0,80000)<0||
       !(amp=desk_tv_sound_begin())){failed=1;goto end;}
    while(!LOAD(o->stop)){
        OutputBlock block;int have=0;
        pthread_mutex_lock(&o->lock);
        if(o->count&&(primed||o->count>1||desk_millis()-o->blocks[o->head].at>=40)){
            block=o->blocks[o->head];o->head=(o->head+1)%OUTPUT_QUEUE;--o->count;have=1;
        }
        pthread_mutex_unlock(&o->lock);
        if(!have){
            if(desk_millis()-last>110){STORE(o->active,0);primed=0;}
            usleep(3500);continue;
        }
        if(desk_millis()-block.at>145)continue;
        if(!LOAD(o->volume))memset(block.pcm,0,sizeof block.pcm);
        for(int at=0;at<OUTPUT_FRAMES&&!LOAD(o->stop);){
            snd_pcm_sframes_t n=snd_pcm_writei(out,block.pcm+at*2,OUTPUT_FRAMES-at);
            if(n>0){at+=(int)n;last=desk_millis();primed=1;STORE(o->active,1);continue;}
            if(desk_millis()-block.at>210){failed=1;goto end;}
            if(!n||n==-EAGAIN){usleep(2500);continue;}
            if((n!=-EPIPE&&n!=-ESTRPIPE)||snd_pcm_prepare(out)<0){failed=1;goto end;}
            primed=0;
        }
    }
end:
    if(out){snd_pcm_drop(out);snd_pcm_close(out);}
    if(amp)desk_tv_sound_end(amp);
    STORE(o->active,0);STORE(o->failed,failed);return NULL;
}
static void output_close(Music *m){
    MusicOutput *o=m->output;if(!o)return;
    STORE(o->stop,1);pthread_join(o->thread,NULL);
    pthread_mutex_destroy(&o->lock);free(o);m->output=NULL;
}
static int output_active(Music *m){return m->output&&LOAD(m->output->active);}
static void output_write(Music *m,Desk *d,const unsigned char *bytes,uint64_t now){
    unsigned volume=(unsigned)dj_num(d->settings,"speakerVolume",50);
    if(d->headless||!volume||now<m->retry_after)return;
    if(!m->output){
        MusicOutput *newout=calloc(1,sizeof *newout);
        m->retry_after=now+1800;
        if(!newout)return;
        newout->volume=volume;
        if(pthread_mutex_init(&newout->lock,NULL)){free(newout);return;}
        if(pthread_create(&newout->thread,NULL,output_worker,newout)){
            pthread_mutex_destroy(&newout->lock);free(newout);return;
        }
        m->output=newout;m->retry_after=0;
    }
    MusicOutput *o=m->output;
    pthread_mutex_lock(&o->lock);
    if(o->count==OUTPUT_QUEUE){o->head=(o->head+1)%OUTPUT_QUEUE;--o->count;}
    OutputBlock *b=&o->blocks[(o->head+o->count)%OUTPUT_QUEUE];
    b->at=now;memcpy(b->pcm,bytes,MUSIC_AUDIO);o->count++;
    pthread_mutex_unlock(&o->lock);
    m->audio_at=now;
}
static void output_poll(Music *m,Desk *d){
    if(!m->output)return;
    unsigned volume=(unsigned)dj_num(d->settings,"speakerVolume",50);
    const char *busy="扬声器忙，稍后重试";
    if(!volume){output_close(m);m->retry_after=0;return;}
    if(LOAD(m->output->failed)){
        output_close(m);m->retry_after=desk_millis()+3000;
        strcpy(m->message,busy);desk_card_invalidate_auto(d,"music");
    }else if(desk_millis()-m->audio_at>750)output_close(m);
    else {
        STORE(m->output->volume,volume);
        if(output_active(m)&&!strcmp(m->message,busy)){
            m->message[0]=0;desk_card_invalidate_auto(d,"music");
        }
    }
}
#else
static void output_close(Music *m){(void)m;}
static int output_active(Music *m){(void)m;return 0;}
static void output_poll(Music *m,Desk *d){(void)m;(void)d;}
static void output_write(Music *m,Desk *d,const unsigned char *bytes,uint64_t now){(void)m;(void)d;(void)bytes;(void)now;}
#endif
static void output_reset(Music *m){
    output_close(m);m->ticket=0;m->capture=m->allowed=m->speaker=m->request=0;
    m->packet_at=m->retry_after=m->audio_at=0;
}
