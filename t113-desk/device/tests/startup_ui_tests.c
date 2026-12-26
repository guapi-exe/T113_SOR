#include "desk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(expr) do{if(!(expr)){fprintf(stderr,"Startup UI test line %d: %s\n",__LINE__,#expr);exit(1);}}while(0)
static const cJSON *find(const cJSON *s,const char *group,const char *id){
    for(const cJSON *p=dj_get(s,group)->child;p;p=p->next)if(!strcmp(dj_str(p,"id",""),id))return p;
    return NULL;
}
static void flag(const char *key,int value){
#ifdef _WIN32
    _putenv_s(key,value?"1":"0");
#else
    setenv(key,value?"1":"0",1);
#endif
}
static cJSON *capture(Desk *d,int safe,const char *out){
    char err[DESK_ERR]={0};flag("DSC_SAFE_MODE",safe);CHECK(desk_ui_begin(d));
    cJSON *scene=desk_ui_scene(d);CHECK(desk_scene_valid(scene,err));
    CHECK(find(scene,"actions",safe?"retry-normal":"guide-start"));
    CHECK(find(scene,"actions",safe?"safe-home":"guide-skip"));
    CHECK(!find(scene,"actions","reset-confirm"));
    if(out){
        char path[DESK_PATH];snprintf(path,sizeof(path),"%s/%s-%s-%d.json",out,safe?"safe":"welcome",dj_str(d->settings,"theme",""),d->width);
        FILE *fp=fopen(path,"wb");CHECK(fp);char *text=cJSON_PrintUnformatted(scene);CHECK(text&&fputs(text,fp)>=0);fclose(fp);free(text);
    }
    desk_ui_close(d);return scene;
}
static void aligned(const cJSON *a,const cJSON *b,const char *group,const char *first,const char *second){
    const cJSON *p=find(a,group,first),*q=find(b,group,second);CHECK(p&&q);
    const char *keys[]={"x","y","width","height"};
    for(int i=0;i<4;i++)CHECK(dj_num(p,keys[i],-1)==dj_num(q,keys[i],-2));
    CHECK(dj_num(p,"x",-1)>=0&&dj_num(p,"y",-1)>=0);
    CHECK(dj_num(p,"x",0)+dj_num(p,"width",0)<=dj_num(a,"width",0));
    CHECK(dj_num(p,"y",0)+dj_num(p,"height",0)<=dj_num(a,"height",0));
}
int main(int argc,char **argv){
    Desk d;char err[DESK_ERR]={0};CHECK(argc>=3&&desk_init(&d,argv[1],argv[2],err));
    d.headless=d.home.enabled=1;flag("DSC_FIRST_RUN",1);
    for(int i=0;i<4;i++){
        d.width=i&1?1536:2048;d.height=i&1?2048:1536;
        dj_set(d.settings,"theme",cJSON_CreateString(i&2?"light":"dark"));
        cJSON *a=capture(&d,0,argc==4?argv[3]:NULL),*b=capture(&d,1,argc==4?argv[3]:NULL);
        const char *common[]={"stage-brand","settings-title","stage-heading","stage-info","stage-note","stage-help","stage-help-press"};
        for(int j=0;j<7;j++)aligned(a,b,"nodes",common[j],common[j]);
        aligned(a,b,"actions","hw-check","hw-check");aligned(a,b,"actions","guide-start","retry-normal");
        aligned(a,b,"actions","guide-skip","safe-home");cJSON_Delete(a);cJSON_Delete(b);
    }
    CHECK(desk_ui_begin(&d));CHECK(desk_ui_action(&d,"safe-home",err)&&!d.settings_ui);
    flag("DSC_SAFE_MODE",0);CHECK(desk_ui_begin(&d));desk_ui_close(&d);desk_close(&d);
    puts("First run and recovery: themes, orientation, shared geometry and safe exit passed");return 0;
}
