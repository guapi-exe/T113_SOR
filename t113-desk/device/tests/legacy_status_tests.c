#include "desk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int failed;
#define CHECK(c) do{if(!(c)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#c);failed++;}}while(0)
int main(int argc,char **argv){
 if(argc!=2)return 2;Desk d;char error[DESK_ERR]={0},path[DESK_PATH],dir[DESK_PATH];
 desk_mkdir(argv[1]);snprintf(dir,sizeof(dir),"%s/run-%llu",argv[1],(unsigned long long)desk_millis());desk_mkdir(dir);
 if(!desk_init(&d,dir,dir,error)){fprintf(stderr,"%s\n",error);return 2;}
 CHECK(desk_legacy_home_requested("mode=wifi exit_requested=1 connected=0"));
 CHECK(!desk_legacy_home_requested("mode=wifi holds=2"));
 CHECK(!desk_legacy_home_requested("exit_requested=0"));
 CHECK(!desk_legacy_home_requested("xexit_requested=1"));
 CHECK(!desk_legacy_home_requested("exit_requested=1junk"));
 CHECK(!desk_legacy_home_requested("exit_requested=1 exit_requested=0"));
 CHECK(!desk_legacy_home_requested("exit_requested=1 exit_requested=1"));
 d.headless=1;dj_set(d.settings,"mode",cJSON_CreateString("wireless"));
 /* No legacy helper is configured: observing an already-applied menu choice
  * must never try to invoke one or acquire display/GPIO resources. */
 CHECK(desk_legacy_observe(&d,"mode=usb page=0 profile=1 cap=60 holds=0",error));
 CHECK(!strcmp(dj_str(d.settings,"mode",""),"wired"));
 CHECK(!strcmp(dj_str(dj_get(d.settings,"secondaryDisplay"),"mode",""),"wired"));
 snprintf(path,sizeof(path),"%s/settings.json",dir);char *text=desk_read(path,DESK_MAX_BODY);cJSON *saved=text?dj_parse(text):NULL;
 CHECK(saved&&!strcmp(dj_str(saved,"mode",""),"wired"));free(text);cJSON_Delete(saved);
 CHECK(desk_legacy_observe(&d,"mode=wifi profile=2 cap=45 page=1 holds=1",error));
 CHECK(!strcmp(dj_str(d.settings,"mode",""),"wireless"));
 CHECK(!strcmp(dj_str(dj_get(d.settings,"secondaryDisplay"),"profile",""),"fast"));
 CHECK(dj_num(dj_get(d.settings,"secondaryDisplay"),"fpsLimit",0)==45);
 CHECK(desk_legacy_observe(&d,"mode=usb profile=3 cap=60 page=0",error));
 CHECK(!strcmp(dj_str(dj_get(d.settings,"secondaryDisplay"),"profile",""),"original"));
 CHECK(desk_legacy_observe(&d,"mode=wifi profile=3 cap=60 page=0",error));
 CHECK(!strcmp(dj_str(d.settings,"mode",""),"wireless"));
 CHECK(!strcmp(dj_str(dj_get(d.settings,"secondaryDisplay"),"profile",""),"original"));
 CHECK(desk_legacy_observe(&d,"mode=wifi profile=3 cap=60 brightness=73 shared_brightness=1",error));
 CHECK(dj_num(d.settings,"brightness",0)==73);
 text=desk_read(path,DESK_MAX_BODY);saved=text?dj_parse(text):NULL;
 CHECK(saved&&dj_num(saved,"brightness",0)==73);free(text);cJSON_Delete(saved);
 CHECK(desk_legacy_observe(&d,"mode=wifi profile=3 cap=60 brightness=20",error));
 CHECK(dj_num(d.settings,"brightness",0)==73);
 cJSON *before=dj_clone(d.settings);
 const char *bad[]={"mode=wifi profile=3 cap=60 shared_brightness=1 brightness=4", "mode=wifi profile=3 cap=60 shared_brightness=1 brightness=99x","mode=wifi profile=4 cap=60","mode=usb profile=1", "xmode=usb profile=1 cap=60", "mode=usb mode=wifi profile=1 cap=60", "mode=usb profile=1junk cap=60", "mode=usb profile=1 cap=120"};
 for(unsigned i=0;i<sizeof(bad)/sizeof(*bad);i++){CHECK(!desk_legacy_observe(&d,bad[i],error));CHECK(cJSON_Compare(before,d.settings,1));}
 snprintf(d.state_dir,sizeof(d.state_dir),"%s/missing/subdir",dir);
 CHECK(!desk_legacy_observe(&d,"mode=usb profile=1 cap=30",error));CHECK(cJSON_Compare(before,d.settings,1));
 snprintf(d.state_dir,sizeof(d.state_dir),"%s",dir);cJSON_Delete(before);
 dj_set(d.settings,"mode",cJSON_CreateString("cards"));
 CHECK(desk_legacy_observe(&d,"mode=usb profile=0 cap=30",error));CHECK(!strcmp(dj_str(d.settings,"mode",""),"cards"));
 desk_close(&d);printf("Receiver menu synchronization: %s\n",failed?"FAILED":"passed");return failed?1:0;
}
