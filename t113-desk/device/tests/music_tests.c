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
    CHECK(desk_render(&d,err));image(&d,out,"local");
    cJSON *v=desk_music_snapshot(&d),*rows=dj_get(v,"lines");CHECK(dj_num(v,"count",0)==1&&!strcmp(dj_str(v,"title",""),"晨光"));
    CHECK(cJSON_GetArraySize(rows)==3&&dj_num(v,"line",0)==1&&!strcmp(dj_str(cJSON_GetArrayItem(rows,0),"translation",""),"Morning"));
    CHECK(dj_num(cJSON_GetArrayItem(rows,1),"ms",0)==210);cJSON_Delete(v);
    tap(&d,"library",.5);CHECK(find_id(d.frame,"actions","song-0"));tap(&d,"scan",.5);tap(&d,"library",.5);
    tap(&d,"repeat",.5);v=desk_music_snapshot(&d);CHECK(dj_num(v,"loop",0)==1);cJSON_Delete(v);
    cJSON *song=dj_parse("{\"key\":\"sample\",\"title\":\"晚风来信\",\"artist\":\"海岸线\",\"positionMs\":87000,\"durationMs\":221000,\"playing\":true,\"toggle\":true,\"previous\":true,\"next\":true,\"seek\":true}");
    CHECK(!desk_music_exchange(&d,song));tap(&d,"computer",.5);CHECK(desk_music_remote(&d));
    cJSON_AddStringToObject(song,"lrc","[00:01.00]灯光亮起\n[01:03]远处的帆慢慢靠岸\n[01:14.50]我听见潮水漫过长堤\n[01:25]晚风替我寄来一封信\n[01:25]A letter on the evening breeze\n[01:36]写着那一年的夏天\n[01:48]还有等在窗边的你");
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
    if(fixture){CHECK(dj_num(reply,"coverRev",0)==18);cJSON_DeleteItemFromObject(song,"cover");}
    cJSON_Delete(reply);cJSON_DeleteItemFromObject(song,"lrc");
    CHECK(desk_render(&d,err));image(&d,out,"music");CHECK(find_id(d.frame,"nodes","word-3-tr"));
    const cJSON *left=find_id(d.frame,"nodes","level-L"),*right=find_id(d.frame,"nodes","level-R");
    CHECK(left&&right&&strstr(dj_str(find_id(d.frame,"nodes","status"),"text",""),"320 kbps"));
    CHECK(cJSON_GetArrayItem(dj_get(left,"values"),23)->valuedouble<cJSON_GetArrayItem(dj_get(right,"values"),0)->valuedouble);
    if(fixture)CHECK(find_id(d.frame,"nodes","music-cover"));
    tap(&d,"large",.5);image(&d,out,"lyrics");CHECK(find_id(d.frame,"nodes","word-3-tr"));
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
    if(out){snprintf(path,sizeof path,"%s/music-home.ppm",out);CHECK(desk_renderer_ppm(&d,path,err));}
    cJSON *tile=desk_card_scene(&d,card);CHECK(tile&&desk_scene_valid(tile,err));cJSON_Delete(tile);
    d.focused=1;d.orientation.applied=90;dj_set(d.settings,"theme",cJSON_CreateString("light"));CHECK(desk_render(&d,err));image(&d,out,"portrait");
    dj_set(song,"levels",dj_parse("[[100],[110]]"));cJSON_DeleteItemFromObject(song,"kbps");
    tap(&d,"next",.5);dj_set(song,"key",cJSON_CreateString("other"));reply=desk_music_exchange(&d,song);
    CHECK(reply&&!dj_get(reply,"action")&&!dj_bool(reply,"hasLyrics",1)&&!dj_num(reply,"coverRev",0));cJSON_Delete(reply);
    v=desk_music_snapshot(&d);CHECK(!dj_get(v,"levels")&&!dj_get(v,"kbps"));cJSON_Delete(v);
    d.orientation.applied=0;dj_set(d.settings,"theme",cJSON_CreateString("dark"));
    cJSON_AddStringToObject(song,"source","Audius");cJSON_AddStringToObject(song,"audius","../path");
    reply=desk_music_exchange(&d,song);CHECK(reply);cJSON_Delete(reply);CHECK(desk_render(&d,err));
    CHECK(!find_id(d.frame,"actions","favorite"));
    /* A public track is saved locally only on an explicit tap. */
    dj_set(song,"audius",cJSON_CreateString("YZv07"));dj_set(song,"title",cJSON_CreateString("Lofi"));
    dj_set(song,"artist",cJSON_CreateString("sorrydeath"));
    reply=desk_music_exchange(&d,song);CHECK(reply);cJSON_Delete(reply);CHECK(desk_render(&d,err));
    tap(&d,"favorite",.5);v=desk_music_snapshot(&d);CHECK(dj_bool(v,"saved",0));cJSON_Delete(v);
    tap(&d,"online",.5);CHECK(!desk_music_remote(&d));CHECK(!desk_music_exchange(&d,song));cJSON_Delete(song);
    v=desk_music_snapshot(&d);CHECK(dj_bool(v,"online",0)&&dj_num(v,"count",0)==1&&!strcmp(dj_str(v,"title",""),"Lofi"));cJSON_Delete(v);
    CHECK(find_id(d.frame,"actions","song-0"));image(&d,out,"online");
    tap(&d,"local",.5);v=desk_music_snapshot(&d);CHECK(!dj_bool(v,"online",1)&&!strcmp(dj_str(v,"title",""),"晨光"));cJSON_Delete(v);
    desk_music_close(&d);CHECK(desk_render(&d,err));tap(&d,"online",.5);
    CHECK(find_id(d.frame,"actions","song-0"));tap(&d,"song-0",.5);tap(&d,"unfavorite",.5);
    CHECK(!find_id(d.frame,"actions","song-0"));CHECK(!find_id(d.frame,"actions","scan"));
    desk_music_close(&d);CHECK(desk_render(&d,err));tap(&d,"online",.5);
    v=desk_music_snapshot(&d);CHECK(dj_num(v,"count",-1)==0&&!*dj_str(v,"title",""));cJSON_Delete(v);
    /* First online visit with no favorites: render a station, never autoplay.
       Exercise late replies, malformed tracks and restarting with local saves. */
    DeskMusicRadio radio={0};
    CHECK(!desk_music_parse_radio(&radio,"not JSON"));
    CHECK(desk_music_parse_radio(&radio,"{\"data\":["
        "{\"id\":\"/unsafe\",\"title\":\"a\",\"is_streamable\":true,\"duration\":120},"
        "{\"id\":\"test1\",\"title\":\"b\",\"is_streamable\":true,\"duration\":120,\"is_stream_gated\":true},"
        "{\"id\":\"test2\",\"title\":\"c\",\"is_streamable\":true,\"duration\":3600},"
        "{\"id\":\"test3\",\"title\":\"d\",\"is_streamable\":true,\"duration\":120,\"access\":{\"stream\":false}},"
        "{\"id\":\"ab\",\"title\":\"海岸\",\"is_streamable\":true,\"duration\":123,\"user\":{\"name\":\"海风\"}},"
        "{\"id\":\"ab\",\"title\":\"duplicate\",\"is_streamable\":true,\"duration\":90}]}" )==1);
    CHECK(!strcmp(radio.rows[0].title,"海岸")&&radio.rows[0].ms==123000);
    tap(&d,"radio-2",.5);CHECK(!desk_music_apply_radio(&d,1,&radio,NULL));
    CHECK(!desk_music_apply_radio(&d,2,NULL,"电台加载失败"));CHECK(desk_render(&d,err));
    tap(&d,"radio-retry",.5);CHECK(desk_music_apply_radio(&d,2,&radio,NULL));CHECK(desk_render(&d,err));
    tap(&d,"radio-save",.5);tap(&d,"radio-0",.5);
    v=desk_music_snapshot(&d);CHECK(dj_num(v,"count",0)==1&&dj_num(v,"durationMs",0)==123000);cJSON_Delete(v);
    desk_music_close(&d);CHECK(desk_render(&d,err));tap(&d,"online",.5);
    v=desk_music_snapshot(&d);CHECK(dj_num(v,"durationMs",0)==123000&&!strcmp(dj_str(v,"title",""),"海岸"));cJSON_Delete(v);
    tap(&d,"unfavorite",.5);tap(&d,"radio-start",.5);
    const char *catalog=getenv("DSC_TEST_RADIO_JSON");
    if(catalog){
        char *sample=desk_read(catalog,262144);CHECK(sample&&desk_music_parse_radio(&radio,sample)>0);free(sample);
        printf("Station search: %d playable tracks\n",radio.count);
    }
    CHECK(desk_music_apply_radio(&d,1,&radio,NULL));CHECK(desk_render(&d,err));
    v=desk_music_snapshot(&d);CHECK(!dj_bool(v,"playing",1)&&!dj_bool(v,"searching",1));cJSON_Delete(v);
    image(&d,out,"radio");
    d.orientation.applied=90;dj_set(d.settings,"theme",cJSON_CreateString("light"));CHECK(desk_render(&d,err));image(&d,out,"radio-portrait");
    d.orientation.applied=0;dj_set(d.settings,"theme",cJSON_CreateString("dark"));CHECK(desk_render(&d,err));
    tap(&d,"radio-3",.5);
    for(int i=radio.count;i<8;i++){radio.rows[i]=radio.rows[0];snprintf(radio.rows[i].id,49,"page%d",i);}
    radio.count=8;CHECK(desk_music_apply_radio(&d,3,&radio,NULL));CHECK(desk_render(&d,err));
    tap(&d,"later",.5);tap(&d,"song-7",.5);tap(&d,"earlier",.5);
    v=desk_music_snapshot(&d);CHECK(dj_num(v,"selected",0)==7&&dj_num(v,"page",1)==0);cJSON_Delete(v);
    tap(&d,"radio-save",.5);tap(&d,"radio-save",.5);tap(&d,"radio-0",.5);
    CHECK(!find_id(d.frame,"actions","song-0"));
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
    puts("music playback, LRC, touch, preview and transport OK");return 0;
}