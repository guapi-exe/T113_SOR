#include "desk.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#define REQUIRE(c) do { if(!(c)){fprintf(stderr,"scroll line %d: %s; %s %s\n",__LINE__,#c,error,d.cards[0].error);return 1;} }while(0)
static const char example[]=")()\nreturn {render=function(ctx) local d=ui.new(ctx) "
 " d.action('top',0,0,80,64,'top') d.box('title',0,0,d.w,64,'#221199') "
 " local a,b,y=d.window('test-list',80,d.h-160,1000,100,8) "
 " for i=a,b do local k='thing-'..i;d.box(k,20,y,d.w-40,92,i%2==1 and '#1FB47E' or '#D77233',10) "
 " d.text(k..'-value',44,y+20,130,40,i,20) d.action(k,20,y,d.w-40,92,k) y=y+100 end "
 " d.endWindow(); d.box('rail',0,d.h-70,d.w,60,'#996622');return d.finish() end,"
 " on_event=function(ctx,e) return {hit=e.id} end}";
static unsigned long digest(Desk *d,const char *dir){
    char path[DESK_PATH],err[DESK_ERR]={0};snprintf(path,sizeof(path),"%s/scroll.ppm",dir);
    if(!desk_renderer_ppm(d,path,err))return 0;
    FILE *f=fopen(path,"rb");if(!f)return 0;
    unsigned long hash=2166136261u;int c;
    while((c=fgetc(f))!=EOF)hash=(hash^(unsigned)c)*16777619u;
    fclose(f);remove(path);return hash;
}
int main(int argc,char **argv){
    static Desk d;char error[DESK_ERR]={0};REQUIRE(argc==3);
    REQUIRE(desk_init(&d,"no-cards",argv[2],error));
    char *src=desk_read(argv[1],65536);REQUIRE(src);
    d.card_count=1;DeskCard *c=&d.cards[0];strcpy(c->id,"scroll-test");c->builtin=c->enabled=1;
    c->manifest=dj_parse("{\"permissions\":[\"storage.state\"]}");c->settings=cJSON_CreateObject();c->state=cJSON_CreateObject();
    size_t length=strlen(src)+sizeof(example)+55;c->source=malloc(length);REQUIRE(c->source);
    snprintf(c->source,length,"local ui=(function()\n%s\nend%s",src,example);free(src);
    d.width=1024;d.height=768;d.headless=d.focused=d.touch_navigation=1;d.orientation.initialized=1;
    dj_set(d.settings,"activeCardId",cJSON_CreateString(c->id));
    REQUIRE(desk_renderer_init(&d,NULL,error));
    for(int turn=0;turn<4;turn++){
        d.orientation.applied=turn*90;memset(&d.scroll,0,sizeof(d.scroll));
        REQUIRE(desk_render(&d,error)&&d.scroll.live);
        REQUIRE(cJSON_GetArraySize(dj_get(d.frame,"nodes"))<=26);
        cJSON *bad=dj_clone(d.frame);dj_set(dj_get(bad,"scroll"),"nodeEnd",cJSON_CreateNumber(900));
        REQUIRE(!desk_scene_valid(bad,error));cJSON_Delete(bad);*error=0;
        int offsets[]={41,100,80,154,440,302,410,499,582,701,730,671,7,0};
        for(unsigned i=0;i<sizeof(offsets)/sizeof(*offsets);i++){
            d.scroll.position=offsets[i];d.scroll.dirty=1;d.scroll.next=0;
            REQUIRE(desk_scroll_tick(&d,desk_millis()));desk_renderer_poll(&d);
            unsigned long partial=digest(&d,argv[2]);REQUIRE(partial);
            REQUIRE(desk_render(&d,error));unsigned long full=digest(&d,argv[2]);
            if(partial!=full)fprintf(stderr,"mismatch angle=%d offset=%d\n",turn*90,offsets[i]);
            REQUIRE(partial==full);
        }
        REQUIRE(d.scroll.shifts>4&&d.scroll.rebinds>0&&d.scroll.recycled>0);
    }
    cJSON *stats=desk_renderer_status(&d);REQUIRE(dj_num(stats,"damageOnlyRestores",0)>2);cJSON_Delete(stats);
    d.orientation.applied=0;REQUIRE(desk_render(&d,error));
    d.home.down_y=380;d.home.pressed=1;desk_scroll_input(&d,"down",0,0,1000);
    REQUIRE(desk_scroll_input(&d,"move",0,-150,1090));REQUIRE(desk_scroll_tick(&d,1090));desk_renderer_poll(&d);
    REQUIRE(d.scroll.visible==150&&d.scroll.base==0);
    REQUIRE(desk_scroll_input(&d,"up",0,-150,1100)&&d.scroll.coasting);
    REQUIRE(desk_scroll_tick(&d,1120)&&d.scroll.visible>150);desk_renderer_poll(&d);
    REQUIRE(desk_scroll_input(&d,"down",0,0,1121)&&!d.scroll.coasting);
    REQUIRE(desk_scroll_input(&d,"up",0,0,1123));
    d.scroll.position=150;d.scroll.dirty=1;REQUIRE(desk_scroll_tick(&d,1150));desk_renderer_poll(&d);
    REQUIRE(!desk_card_touch(&d,.5,.07,error));
    REQUIRE(desk_card_touch(&d,.5,100./768,error)==1);
    REQUIRE(!strcmp(dj_str(c->state,"hit",""),"thing-2"));
    cJSON *step=dj_parse("{\"type\":\"rotate\",\"delta\":1}");
    for(int i=0;i<17;i++)REQUIRE(desk_event(&d,step,error));cJSON_Delete(step);
    REQUIRE(d.scroll.visible>1000);desk_close(&d);return 0;
}
