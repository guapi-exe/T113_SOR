#include "desk.h"
#include "clock_sounds.h"
#include "update_sha256.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures,checks;
#define CHECK(v) do{checks++;if(!(v)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#v);failures++;}}while(0)
static void u32(unsigned char *p,unsigned v){for(int i=0;i<4;i++)p[i]=(unsigned char)(v>>(8*i));}
static cJSON *upload(unsigned seed,int bad_header){
    unsigned char wav[52]={0},digest[32];char hash[65],encoded[73];
    memcpy(wav,"RIFF",4);u32(wav+4,44);memcpy(wav+8,"WAVEfmt ",8);u32(wav+16,16);
    wav[20]=wav[22]=1;u32(wav+24,bad_header?48000:24000);u32(wav+28,48000);wav[32]=2;wav[34]=16;
    memcpy(wav+36,"data",4);u32(wav+40,8);wav[44]=(unsigned char)seed;
    DscSha256 sha;dsc_sha_init(&sha);dsc_sha_update(&sha,wav,sizeof(wav));dsc_sha_final(&sha,digest);dsc_sha_hex(digest,hash);
    const char *abc="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";unsigned j=0;
    for(unsigned i=0;i<sizeof(wav);i+=3){unsigned n=(unsigned)wav[i]<<16;if(i+1<sizeof(wav))n|=(unsigned)wav[i+1]<<8;if(i+2<sizeof(wav))n|=wav[i+2];encoded[j++]=abc[n>>18];encoded[j++]=abc[(n>>12)&63];encoded[j++]=i+1<sizeof(wav)?abc[(n>>6)&63]:'=';encoded[j++]=i+2<sizeof(wav)?abc[n&63]:'=';}
    encoded[j]=0;cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"name","测试铃声");cJSON_AddStringToObject(v,"sha256",hash);cJSON_AddStringToObject(v,"wavBase64",encoded);return v;
}
int main(int argc,char **argv){
    if(argc!=2)return 2;char path[DESK_PATH],file_path[DESK_PATH],id[72];
    CHECK(desk_mkdir(argv[1]));snprintf(path,sizeof(path),"%s/run-%llu",argv[1],(unsigned long long)desk_millis());CHECK(desk_mkdir(path));
    DeskSoundLibrary *lib=desk_sounds_open(path);CHECK(lib!=NULL);if(!lib)return 1;
    cJSON *body=upload(1,1),*result=NULL;
    CHECK(desk_sounds_upload(lib,body,1796601600,&result)==400);cJSON_Delete(result);cJSON_Delete(body);
    body=upload(1,0);cJSON_ReplaceItemInObjectCaseSensitive(body,"sha256",cJSON_CreateString("0000000000000000000000000000000000000000000000000000000000000000"));
    CHECK(desk_sounds_upload(lib,body,1796601600,&result)==400);CHECK(desk_sounds_count(lib)==0);cJSON_Delete(result);cJSON_Delete(body);
    body=upload(1,0);CHECK(desk_sounds_upload(lib,body,1796601600,&result)==201);snprintf(id,sizeof(id),"%s",dj_str(result,"id",""));CHECK(desk_sound_id_valid(id));cJSON_Delete(result);
    CHECK(desk_sounds_upload(lib,body,1796601601,&result)==200);CHECK(desk_sounds_count(lib)==1);cJSON_Delete(result);cJSON_Delete(body);
    unsigned samples=0,duration=0;FILE *audio=desk_sound_file_open(path,id,&samples);CHECK(audio!=NULL&&samples==4);if(audio)fclose(audio);
    CHECK(desk_sounds_delete(lib,id,1,&result)==409);CHECK(desk_sounds_count(lib)==1);cJSON_Delete(result);
    desk_sounds_close(lib);lib=desk_sounds_open(path);CHECK(desk_sounds_count(lib)==1);CHECK(desk_sounds_resolve(lib,id,&duration)&&duration==1);
    for(unsigned i=2;i<=4;i++){body=upload(i,0);CHECK(desk_sounds_upload(lib,body,1796601600,&result)==201);cJSON_Delete(result);cJSON_Delete(body);}
    body=upload(5,0);CHECK(desk_sounds_upload(lib,body,1796601600,&result)==409);CHECK(desk_sounds_count(lib)==4);cJSON_Delete(result);cJSON_Delete(body);
    snprintf(file_path,sizeof(file_path),"%s/sounds/%s.wav",path,id);audio=fopen(file_path,"r+b");CHECK(audio!=NULL);
    if(audio){CHECK(!fseek(audio,44,SEEK_SET));CHECK(fputc(99,audio)!=EOF);fclose(audio);}
    CHECK(!desk_sounds_resolve(lib,id,&duration));CHECK(desk_sound_file_open(path,id,&samples)==NULL);desk_sounds_refresh(lib);
    CHECK(!desk_sounds_find(lib,id)->available);CHECK(desk_sounds_delete(lib,"custom-../escape",0,&result)==400);cJSON_Delete(result);
    while(desk_sounds_count(lib)){snprintf(id,sizeof(id),"%s",desk_sounds_at(lib,0)->id);CHECK(desk_sounds_delete(lib,id,0,&result)==200);cJSON_Delete(result);if(failures>10)break;}
    desk_sounds_close(lib);lib=desk_sounds_open(path);CHECK(desk_sounds_count(lib)==0);desk_sounds_close(lib);
    printf("Clock sound library: %d checks, %d failures\n",checks,failures);return failures?1:0;
}
