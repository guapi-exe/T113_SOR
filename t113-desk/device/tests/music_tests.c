#include "desk_music.h"
#include <stdlib.h>
#include <string.h>

static char err[DESK_ERR];
#define CHECK(x) do { if(!(x)){fprintf(stderr,"music:%d: %s: %s\n",__LINE__,#x,err);exit(1);} } while(0)
static void little(FILE *f,unsigned n,int bytes){for(int i=0;i<bytes;i++)fputc((n>>(8*i))&255,f);}
static void audio_file(const char *name){
    FILE *f=fopen(name,"wb");CHECK(f);
    fwrite("RIFF",1,4,f);little(f,48036,4);fwrite("WAVEfmt ",1,8,f);
    little(f,16,4);little(f,1,2);little(f,1,2);little(f,24000,4);little(f,48000,4);little(f,2,2);little(f,16,2);
    fwrite("data",1,4,f);little(f,48000,4);
    for(int i=0;i<24000;i++)little(f,i<12000?0:1234,2);
    CHECK(fclose(f)==0);f=fopen(name,"rb");CHECK(f);
    unsigned length=0;MusicDecoder *dec=music_decoder_open(f,&length);CHECK(dec&&length==1000);
    CHECK(music_decoder_kbps(dec)==384); /* source is mono 24 kHz, not 48 kHz output */
    const int16_t lr[]={-32768,0,0,32767,0,0};
    CHECK(music_levels(lr,1)==255&&music_levels(lr+2,1)==65280&&music_levels(lr+4,1)==0);
    int16_t stereo[1920];CHECK(music_decoder_read(dec,stereo,960)==960&&stereo[74]==0);
    CHECK(music_decoder_seek(dec,700));CHECK(music_decoder_read(dec,stereo,960)==960);
    CHECK(stereo[318]>1000&&stereo[319]==stereo[318]);music_decoder_close(dec);fclose(f);
}
static cJSON *find_id(const cJSON *frame,const char *group,const char *id){
    cJSON *x; cJSON_ArrayForEach(x,dj_get(frame,group))if(!strcmp(dj_str(x,"id",""),id))return x;
    return NULL;
}
static void tap(Desk *d,const char *id,double part){
    cJSON *a=find_id(d->frame,"actions",id);
    if(!a){fprintf(stderr,"No action: %s\n",id);cJSON *actions=dj_get(d->frame,"actions");if(actions)fprintf(stderr,"%s\n",cJSON_PrintUnformatted(actions));}
    CHECK(a);
    double x=dj_num(a,"x",0)+dj_num(a,"width",0)*part,y=dj_num(a,"y",0)+dj_num(a,"height",0)/2;
    CHECK(desk_card_touch(d,x/dj_num(d->frame,"width",1),y/dj_num(d->frame,"height",1),err)==1);
}
static void image(Desk *d,const char *out,const char *name){
    CHECK(desk_scene_valid(d->frame,err));CHECK(find_id(d->frame,"nodes","song"));
    if(out){char path[DESK_PATH];snprintf(path,sizeof path,"%s/%s.ppm",out,name);CHECK(desk_renderer_ppm(d,path,err));}
}
static void check_roll(Desk *d,cJSON *song,const char *id){
    /* Keep the memory framebuffer, but tick the real animation scheduler. */
    int headless=d->headless;d->headless=0;
    cJSON *before=desk_renderer_status(d);
    CHECK(dj_num(find_id(d->frame,"nodes",id),"revision",0)>0);
    dj_set(song,"positionMs",cJSON_CreateNumber(96030));
    cJSON *reply=desk_music_exchange(d,song);CHECK(reply);cJSON_Delete(reply);
    CHECK(desk_render(d,err));cJSON *after=desk_renderer_status(d);
    CHECK(dj_bool(after,"lyricRolling",0)&&dj_num(after,"lyricRolls",0)==dj_num(before,"lyricRolls",0)+1);
    cJSON_Delete(after);cJSON_Delete(before);
    uint64_t start=desk_millis();
    /* E.g. the clock tile refreshes mid-roll. Neither restart nor cut it. */
    desk_sleep(24);desk_renderer_poll(d);CHECK(desk_render(d,err));
    after=desk_renderer_status(d);CHECK(dj_bool(after,"lyricRolling",0));cJSON_Delete(after);
    do{desk_sleep(10);desk_renderer_poll(d);}while(desk_millis()-start<330);
    after=desk_renderer_status(d);CHECK(!dj_bool(after,"lyricRolling",1)&&dj_num(after,"lastLyricFrames",0)>=3);
    cJSON_Delete(after);d->headless=headless;
    dj_set(song,"positionMs",cJSON_CreateNumber(87000));
    reply=desk_music_exchange(d,song);CHECK(reply);cJSON_Delete(reply);CHECK(desk_render(d,err));
}
int main(int argc,char **argv){
    static Desk d;char dir[DESK_PATH],path[DESK_PATH];CHECK(argc>=3&&desk_mkdir(argv[2]));
    snprintf(dir,sizeof dir,"%s/run-%llu",argv[2],(unsigned long long)desk_millis());CHECK(desk_init(&d,argv[1],dir,err));
    snprintf(dir,sizeof dir,"%s/music",d.state_dir);CHECK(desk_mkdir(dir));
#ifdef _WIN32
    _putenv_s("DSC_MUSIC_DIR",dir);
#else
    setenv("DSC_MUSIC_DIR",dir,1);
#endif
    snprintf(path,sizeof path,"%s/Studio - Dawn.wav",dir);audio_file(path);
    snprintf(path,sizeof path,"%s/Studio - Dawn.lrc",dir);CHECK(desk_write_atomic(path,"[ti:晨光]\r\n[ar:DSC]\r\n[offset:+110]\n[00:00.32][00:00.80]海风\n[00:00.10]清晨\n[00:00.10]Morning\n",err));
    const char *out=argc>=5?argv[4]:NULL;
    d.display.state=DESK_DISPLAY_ACTIVE;d.width=2048;d.height=1536;d.home.enabled=d.focused=d.headless=1;d.orientation.initialized=1;
    dj_set(d.settings,"activeCardId",cJSON_CreateString("music"));dj_set(d.settings,"theme",cJSON_CreateString("dark"));
    if(argc>=4)snprintf(d.font_path,sizeof d.font_path,"%s",argv[3]);
    CHECK(desk_renderer_init(&d,NULL,err));DeskCard *card=desk_find(&d,"music");CHECK(card&&card->builtin&&card->enabled);
    CHECK(desk_render(&d,err));image(&d,out,"music-offline");
    CHECK(desk_music_remote(&d)&&!desk_music_ready(&d));
    CHECK(find_id(d.frame,"actions","speaker")&&!find_id(d.frame,"actions","online"));
    tap(&d,"local",.5);image(&d,out,"local");
    cJSON *v=desk_music_snapshot(&d),*rows=dj_get(v,"lines");CHECK(dj_num(v,"count",0)==1&&!strcmp(dj_str(v,"title",""),"晨光"));
    CHECK(cJSON_GetArraySize(rows)==3&&dj_num(v,"line",0)==1&&!strcmp(dj_str(cJSON_GetArrayItem(rows,0),"translation",""),"Morning"));
    CHECK(dj_num(cJSON_GetArrayItem(rows,1),"ms",0)==210);cJSON_Delete(v);
    tap(&d,"library",.5);CHECK(find_id(d.frame,"actions","song-0"));tap(&d,"scan",.5);tap(&d,"library",.5);
    tap(&d,"repeat",.5);v=desk_music_snapshot(&d);CHECK(dj_num(v,"loop",0)==1);cJSON_Delete(v);
    cJSON *song=dj_parse("{\"key\":\"sample\",\"title\":\"晚风来信\",\"artist\":\"海岸线\",\"positionMs\":87000,\"durationMs\":221000,\"playing\":true,\"toggle\":true,\"previous\":true,\"next\":true,\"seek\":true}");
    CHECK(!desk_music_exchange(&d,song));tap(&d,"computer",.5);CHECK(desk_music_remote(&d));
    /* Auto mode shouldn't ask for a tap while loading or backing off. */
    const char *states[]={"checking","searching","retrying","incomplete","missing","error","disabled","manual"};
    for(size_t i=0;i<sizeof states/sizeof *states;i++){
        dj_set(song,"lyricsState",cJSON_CreateString(states[i]));
        cJSON *answer=desk_music_exchange(&d,song);CHECK(answer);cJSON_Delete(answer);
        CHECK(desk_render(&d,err));
        CHECK(!!find_id(d.frame,"actions","lyrics")== (i>=4));
        if(i==2) CHECK(strstr(dj_str(find_id(d.frame,"nodes","lyric-hint"),"text",""),"自动重试"));
    }
    cJSON_DeleteItemFromObject(song,"lyricsState");
    cJSON_AddStringToObject(song,"lrc","[00:01.00]灯光亮起\n[01:03]远处的帆慢慢靠岸\n[01:14.50]我听见潮水漫过长堤\n[01:25]晚风替我寄来一封信\n[01:25]A letter on the evening breeze\n[01:36]写着那一年的夏天\n[01:48]还有等在窗边的你");
    cJSON_AddStringToObject(song,"album","播放测试");cJSON_AddStringToObject(song,"source","QQ 音乐");
    cJSON_AddStringToObject(song,"lyricsState","ready");cJSON_AddStringToObject(song,"lyricsSource","local");
    cJSON_AddNumberToObject(song,"kbps",320);cJSON_AddBoolToObject(song,"meter",1);
    cJSON_AddItemToObject(song,"levels",dj_parse("[[17,35,59,121,187,96,23,63,82,151,158,125,91,65,40,59,51,91,216,113,91,74,51,80],[55,30,15,21,86,73,191,215,135,75,88,95,41,35,49,89,61,71,122,89,68,37,22,13]]"));
    const char *fixture=getenv("DSC_TEST_COVER_B64");
    if(fixture){
        FILE *src=fopen(fixture,"rb");char data[42001];CHECK(src);
        size_t n=fread(data,1,sizeof data,src);fclose(src);CHECK(n>0&&n<sizeof data);data[n]=0;
        cJSON_AddStringToObject(song,"cover",data);cJSON_AddNumberToObject(song,"coverRev",18);
    }
    cJSON *reply=desk_music_exchange(&d,song);CHECK(reply&&dj_bool(reply,"hasLyrics",0));
    CHECK(dj_bool(reply,"meter",0));
    cJSON *meta=desk_music_snapshot(&d);
    CHECK(!strcmp(dj_str(meta,"album",""),"播放测试")&&!strcmp(dj_str(meta,"lyricsSource",""),"local"));
    CHECK(!strcmp(dj_str(meta,"source",""),"QQ 音乐"));cJSON_Delete(meta);
    if(fixture){CHECK(dj_num(reply,"coverRev",0)==18);cJSON_DeleteItemFromObject(song,"cover");}
    cJSON_Delete(reply);cJSON *sheet=cJSON_DetachItemFromObject(song,"lrc");CHECK(sheet);
    CHECK(desk_render(&d,err));image(&d,out,"music");CHECK(find_id(d.frame,"nodes","word-3-tr"));
    const cJSON *left=find_id(d.frame,"nodes","level-L"),*right=find_id(d.frame,"nodes","level-R");
    CHECK(left&&right&&strstr(dj_str(find_id(d.frame,"nodes","status"),"text",""),"320 kbps"));
    CHECK(cJSON_GetArrayItem(dj_get(left,"values"),23)->valuedouble<cJSON_GetArrayItem(dj_get(right,"values"),0)->valuedouble);
    if(fixture)CHECK(find_id(d.frame,"nodes","music-cover"));
    /* A normal clock update must not rebuild the entire playback scene. */
    cJSON *before=desk_renderer_status(&d);
    dj_set(song,"positionMs",cJSON_CreateNumber(88900));
    reply=desk_music_exchange(&d,song);CHECK(reply&&!desk_music_ready(&d));cJSON_Delete(reply);
    CHECK(desk_render(&d,err));cJSON *after=desk_renderer_status(&d);
    CHECK(dj_num(after,"fullFrames",0)==dj_num(before,"fullFrames",-1));
    CHECK(dj_num(after,"partialFrames",0)>dj_num(before,"partialFrames",0));
    cJSON_Delete(before);cJSON_Delete(after);
    check_roll(&d,song,"word-3");
    d.focused=0;CHECK(desk_render(&d,err));
    check_roll(&d,song,"home-music-lyric");
    d.focused=1;dj_set(d.settings,"activeCardId",cJSON_CreateString("clock"));desk_music_poll(&d);
    CHECK(!desk_music_remote(&d)&&desk_music_metadata(&d)&&!desk_music_ready(&d));
    CHECK(!desk_music_exchange(&d,song));
    dj_set(song,"metadataWhileHidden",cJSON_CreateTrue());dj_set(song,"capture",cJSON_CreateTrue());
    dj_set(song,"outputTicket",cJSON_CreateNumber(79));dj_set(song,"speakerAllowed",cJSON_CreateTrue());
    dj_set(song,"playing",cJSON_CreateFalse());reply=desk_music_exchange(&d,song);
    CHECK(reply&&!dj_bool(reply,"visible",1)&&!dj_bool(reply,"meter",1)&&!dj_bool(reply,"speaker",1));
    CHECK(!dj_num(reply,"outputTicket",1)&&!desk_music_ready(&d));cJSON_Delete(reply);
    d.display.standby=1;CHECK(!desk_music_exchange(&d,song));d.display.standby=0;
    dj_set(d.settings,"activeCardId",cJSON_CreateString("music"));desk_music_poll(&d);
    v=desk_music_snapshot(&d);CHECK(dj_bool(v,"connected",0)&&!dj_bool(v,"playing",1)&&!dj_get(v,"cueRevision"));
    CHECK(!strcmp(dj_str(v,"title",""),dj_str(song,"title","")));cJSON_Delete(v);
    /* Opt-in because this intentionally waits through a real heartbeat timeout. */
    if(getenv("DSC_TEST_MUSIC_EXPIRY")){
        desk_sleep(1300);desk_music_poll(&d);v=desk_music_snapshot(&d);
        CHECK(dj_bool(v,"connected",0)&&!dj_bool(v,"playing",1)&&!strcmp(dj_str(v,"title",""),dj_str(song,"title","")));cJSON_Delete(v);
        desk_sleep(4850);desk_music_poll(&d);v=desk_music_snapshot(&d);
        CHECK(!dj_bool(v,"connected",1)&&!*dj_str(v,"title","")&&!dj_bool(v,"toggle",1)&&!dj_get(v,"cueRevision"));cJSON_Delete(v);
        CHECK(desk_render(&d,err));CHECK(!find_id(d.frame,"actions","toggle"));
        reply=desk_music_exchange(&d,song);CHECK(reply&&!dj_bool(reply,"hasLyrics",1));cJSON_Delete(reply);desk_music_poll(&d);
        v=desk_music_snapshot(&d);CHECK(dj_bool(v,"connected",0)&&!dj_bool(v,"playing",1)&&!strcmp(dj_str(v,"title",""),dj_str(song,"title","")));cJSON_Delete(v);
        CHECK(desk_render(&d,err));CHECK(find_id(d.frame,"actions","toggle"));
        /* The sender resends the sheet only after hasLyrics becomes false. */
        cJSON_AddItemReferenceToObject(song,"lrc",sheet);
        reply=desk_music_exchange(&d,song);CHECK(reply&&dj_bool(reply,"hasLyrics",0));cJSON_Delete(reply);
        cJSON_DeleteItemFromObject(song,"lrc");
        CHECK(desk_render(&d,err));CHECK(find_id(d.frame,"nodes","word-3-tr"));
    }
    cJSON_Delete(sheet);
    cJSON_DeleteItemFromObject(song,"capture");cJSON_DeleteItemFromObject(song,"speakerAllowed");
    cJSON_DeleteItemFromObject(song,"outputTicket");dj_set(song,"playing",cJSON_CreateTrue());
    dj_set(song,"positionMs",cJSON_CreateNumber(95750));
    reply=desk_music_exchange(&d,song);CHECK(reply);cJSON_Delete(reply);
    unsigned wait=desk_music_interval(&d,desk_find(&d,"music"));CHECK(wait>0&&wait<=250);
    dj_set(song,"positionMs",cJSON_CreateNumber(87000));
    reply=desk_music_exchange(&d,song);CHECK(reply);cJSON_Delete(reply);
    CHECK(desk_render(&d,err));tap(&d,"large",.5);image(&d,out,"lyrics");CHECK(find_id(d.frame,"nodes","word-3-tr"));
    check_roll(&d,song,"word-3");
    tap(&d,"cue-96000",.5);reply=desk_music_exchange(&d,song);CHECK(reply&&dj_num(reply,"ms",0)==96000);cJSON_Delete(reply);
    reply=desk_music_exchange(&d,song);CHECK(reply&&!dj_get(reply,"action"));cJSON_Delete(reply);
    tap(&d,"large",.5);tap(&d,"seek",.25);reply=desk_music_exchange(&d,song);CHECK(reply&&dj_num(reply,"ms",0)==55250);cJSON_Delete(reply);
    cJSON *bar=find_id(d.frame,"actions","seek");CHECK(bar);
    double x=dj_num(bar,"x",0)/2048,w=dj_num(bar,"width",0)/2048,y=(dj_num(bar,"y",0)+dj_num(bar,"height",0)/2)/1536;
    CHECK(desk_home_touch(&d,"down",x+w*.15,y,err));CHECK(desk_home_touch(&d,"move",x+w*.85,y,err));
    reply=desk_music_exchange(&d,song);CHECK(reply&&!dj_get(reply,"action"));cJSON_Delete(reply);
    CHECK(desk_home_touch(&d,"up",x+w*.5,y,err));CHECK(desk_music_remote(&d));
    reply=desk_music_exchange(&d,song);CHECK(reply&&dj_num(reply,"ms",0)==110500);cJSON_Delete(reply);
    CHECK(desk_home_touch(&d,"down",x+w*.3,y,err));CHECK(desk_home_touch(&d,"cancel",0,0,err));
    reply=desk_music_exchange(&d,song);CHECK(reply&&!dj_get(reply,"action"));cJSON_Delete(reply);
    tap(&d,"toggle",.5);reply=desk_music_exchange(&d,song);CHECK(reply&&!strcmp(dj_str(reply,"action",""),"toggle"));cJSON_Delete(reply);
    d.focused=0;CHECK(desk_render(&d,err));CHECK(desk_music_remote(&d));
    CHECK(find_id(d.frame,"nodes","home-music-level-L")&&find_id(d.frame,"nodes","home-music-level-R"));
    if(out){snprintf(path,sizeof path,"%s/music-home.ppm",out);CHECK(desk_renderer_ppm(&d,path,err));}
    cJSON *tile=desk_card_scene(&d,card);CHECK(tile&&desk_scene_valid(tile,err));cJSON_Delete(tile);
    d.focused=1;d.orientation.applied=90;dj_set(d.settings,"theme",cJSON_CreateString("light"));CHECK(desk_render(&d,err));image(&d,out,"portrait");
    dj_set(song,"levels",dj_parse("[[100],[110]]"));cJSON_DeleteItemFromObject(song,"kbps");
    tap(&d,"next",.5);dj_set(song,"key",cJSON_CreateString("other"));reply=desk_music_exchange(&d,song);
    CHECK(reply&&!dj_get(reply,"action")&&!dj_bool(reply,"hasLyrics",1)&&!dj_num(reply,"coverRev",0));cJSON_Delete(reply);
    v=desk_music_snapshot(&d);CHECK(!dj_get(v,"levels")&&!dj_get(v,"kbps"));cJSON_Delete(v);
    d.orientation.applied=0;dj_set(d.settings,"theme",cJSON_CreateString("dark"));
    cJSON_Delete(song);

    /* System loopback works without a media session or transport controls. */
    unsigned char packet[MUSIC_HEADER+MUSIC_AUDIO]={'D','R',1,0,1},levels[2][24];
    CHECK(!desk_music_receive(&d,packet,MUSIC_HEADER));
    cJSON *pc=dj_parse("{\"capture\":true,\"speakerAllowed\":false,\"outputTicket\":1}");
    reply=desk_music_exchange(&d,pc);CHECK(reply&&desk_music_ready(&d)&&!dj_bool(reply,"speaker",1));cJSON_Delete(reply);
    CHECK(desk_render(&d,err));image(&d,out,"music-system");
    CHECK(!strcmp(dj_str(find_id(d.frame,"nodes","song"),"text",""),"电脑音频"));
    CHECK(!find_id(d.frame,"actions","toggle")&&!find_id(d.frame,"actions","seek"));
    tap(&d,"speaker",.5);reply=desk_music_exchange(&d,pc);
    CHECK(reply&&dj_bool(reply,"speakerRequested",0)&&!dj_bool(reply,"speaker",1));cJSON_Delete(reply);
    CHECK(!desk_music_receive(&d,packet,MUSIC_HEADER-1)&&!desk_music_receive(&d,packet,sizeof packet));
    packet[2]=2;CHECK(!desk_music_receive(&d,packet,MUSIC_HEADER));packet[2]=1;
    packet[3]=1;CHECK(!desk_music_receive(&d,packet,MUSIC_HEADER));packet[3]=0;
    packet[7]=1;CHECK(!desk_music_receive(&d,packet,MUSIC_HEADER));packet[7]=0;
    packet[8]=150;packet[55]=59;CHECK(desk_music_receive(&d,packet,MUSIC_HEADER));
    CHECK(desk_music_levels(&d,levels)&&!memcmp(levels,packet+8,sizeof levels));
    CHECK(desk_render(&d,err));before=desk_renderer_status(&d);
    /* The next packet must reach the panel without calling desk_render. */
    packet[8]=8;packet[32]=123;CHECK(desk_music_receive(&d,packet,MUSIC_HEADER));
    desk_renderer_poll(&d);after=desk_renderer_status(&d);
    CHECK(dj_num(after,"uiPresents",0)>dj_num(before,"uiPresents",0)&&!desk_renderer_animating(&d));
    CHECK(dj_num(after,"fullFrames",0)==dj_num(before,"fullFrames",-1));
    CHECK(dj_num(after,"partialFrames",0)==dj_num(before,"partialFrames",-1));
    cJSON_Delete(before);cJSON_Delete(after);
    dj_set(pc,"speakerAllowed",cJSON_CreateTrue());
    reply=desk_music_exchange(&d,pc);CHECK(reply&&dj_bool(reply,"speaker",0)&&!dj_bool(reply,"speakerRequested",1));cJSON_Delete(reply);
    CHECK(desk_render(&d,err));tap(&d,"speaker",.5);
    reply=desk_music_exchange(&d,pc);CHECK(reply&&!dj_bool(reply,"speaker",1));cJSON_Delete(reply);
    CHECK(desk_music_focus(&d,1));reply=desk_music_exchange(&d,pc);
    CHECK(reply&&!dj_bool(reply,"speaker",1));cJSON_Delete(reply);
    /* A computer output device change must not undo screen-side mute. */
    dj_set(pc,"capture",cJSON_CreateFalse());reply=desk_music_exchange(&d,pc);
    CHECK(reply&&!desk_music_ready(&d)&&!dj_bool(reply,"speaker",1)&&!desk_music_receive(&d,packet,MUSIC_HEADER));cJSON_Delete(reply);
    dj_set(pc,"capture",cJSON_CreateTrue());reply=desk_music_exchange(&d,pc);
    CHECK(reply&&desk_music_ready(&d)&&!dj_bool(reply,"speaker",1));cJSON_Delete(reply);
    packet[3]=1;packet[32]=71;CHECK(desk_music_receive(&d,packet,sizeof packet));
    CHECK(desk_music_levels(&d,levels)&&levels[1][0]==71);
    tap(&d,"speaker",.5);reply=desk_music_exchange(&d,pc);CHECK(reply&&dj_bool(reply,"speaker",0));cJSON_Delete(reply);
    CHECK(desk_music_receive(&d,packet,sizeof packet));
    dj_set(pc,"outputTicket",cJSON_CreateNumber(2));reply=desk_music_exchange(&d,pc);CHECK(reply);cJSON_Delete(reply);
    CHECK(!desk_music_receive(&d,packet,sizeof packet));packet[4]=2;
    int settings_open=1;d.settings_ui=&settings_open;
    CHECK(!desk_music_ready(&d)&&!desk_music_receive(&d,packet,sizeof packet));d.settings_ui=NULL;
    CHECK(desk_music_receive(&d,packet,sizeof packet));
    d.focused=0;CHECK(desk_render(&d,err)&&desk_music_ready(&d));
    before=desk_renderer_status(&d);
    packet[3]=0;packet[8]=255;CHECK(desk_music_receive(&d,packet,MUSIC_HEADER));
    desk_renderer_poll(&d);after=desk_renderer_status(&d);
    CHECK(dj_num(after,"uiPresents",0)>dj_num(before,"uiPresents",0));
    cJSON_Delete(before);cJSON_Delete(after);
    d.focused=1;CHECK(desk_render(&d,err));
    d.display.standby=1;CHECK(!desk_music_ready(&d)&&!desk_music_receive(&d,packet,MUSIC_HEADER));
    desk_renderer_poll(&d);d.display.standby=0;
    tap(&d,"local",.5);CHECK(!desk_music_ready(&d)&&!desk_music_receive(&d,packet,MUSIC_HEADER));
    cJSON_Delete(pc);desk_music_close(&d);CHECK(desk_render(&d,err)&&desk_music_remote(&d)&&!desk_music_ready(&d));
    desk_close(&d);
    /* Optional extra audio fixtures: check length, non-silent stereo output and seek. */
    for(int i=5;i<argc;i++){
        FILE *f=fopen(argv[i],"rb");CHECK(f);unsigned length=0;
        MusicDecoder *dec=music_decoder_open(f,&length);CHECK(dec&&length>2000);
        CHECK(music_decoder_seek(dec,length/2+200));int16_t samples[1920];
        CHECK(music_decoder_read(dec,samples,960)==960);int peak=0;
        for(int j=0;j<1920;j++)if(abs(samples[j])>peak)peak=abs(samples[j]);
        CHECK(peak>5);printf("%s duration=%u ms, peak=%d\n",argv[i],length,peak);
        music_decoder_close(dec);fclose(f);
    }
    puts("music playback, LRC, touch, preview, transport, spectrum and speaker controls OK");return 0;
}
