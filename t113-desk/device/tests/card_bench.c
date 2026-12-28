/* Optional card workload replay. Compile only the bench, never the app, with
 * this context adapter. Keeping the real model in this translation unit lets
 * the static linker omit the original model.o without a production test hook. */
#include "desk.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#ifdef _WIN32
#include <direct.h>
#define fresh_directory(path) (_mkdir(path)==0)
#else
#include <sys/stat.h>
#define fresh_directory(path) (mkdir(path,0700)==0)
#endif

#define desk_context bench_default_context
#include "../src/model.c"
#undef desk_context

#define CHECK(x) do { if(!(x)) { fprintf(stderr,"card bench:%d: %s: %s\n",__LINE__,#x,reason); return 1; } } while(0)
enum { WARM=2, FRAMES=60 };
static Desk board;
static char reason[DESK_ERR];
static const cJSON *fixture;

static void overlay(cJSON *dst,const cJSON *src){
    const cJSON *p;
    cJSON_ArrayForEach(p,src){
        if(!p->string)continue;
        if(!strcmp(p->string,"data")&&dj_get(dst,"data"))overlay(dj_get(dst,"data"),p);
        else dj_set(dst,p->string,dj_clone(p));
    }
}

cJSON *desk_context(Desk *d,DeskCard *card){
    cJSON *ctx=bench_default_context(d,card);
    if(!ctx)return NULL;
    overlay(ctx,dj_get(fixture,"common"));
    /* These two use the real data projection, including the AI date window. */
    if(strcmp(card->id,"ai-usage")&&strcmp(card->id,"system"))overlay(ctx,dj_get(fixture,card->id));
    dj_set(ctx,"theme",cJSON_CreateString("dark"));
    return ctx;
}

static int duration_compare(const void *a,const void *b){
    uint64_t x=*(const uint64_t *)a,y=*(const uint64_t *)b;
    return (x>y)-(x<y);
}

static int present(const char *name){const char *s=getenv(name);return s&&*s;}

static int run_page(const char *mode,const cJSON *order,int start,int count,FILE *csv){
    const char *id=cJSON_GetArrayItem(order,start)->valuestring;
    uint64_t times[FRAMES+WARM],sum=0;
    dj_set(board.settings,"activeCardId",cJSON_CreateString(id));
    board.focused=!strcmp(mode,"detail");
    for(int i=-WARM;i<FRAMES;i++){
        int refresh=!strcmp(mode,"full")?count:(i>=0&&i%8==0);
        for(int k=0;k<refresh;k++)desk_card_invalidate(&board,cJSON_GetArrayItem(order,start+k)->valuestring);
        uint64_t t=desk_micros();
        CHECK(desk_render(&board,reason));
        desk_renderer_poll(&board);
        times[i+WARM]=desk_micros()-t;
        if(i>=0)sum+=times[i+WARM];
        for(int k=0;k<(int)board.card_count;k++){
            DeskCard *card=&board.cards[k];
            if(*card->error){fprintf(stderr,"%s: %s\n",card->id,card->error);return 1;}
        }
    }
    /* Keep output and sorting out of the timed loop. */
    for(int i=-WARM;i<FRAMES;i++){
        int refresh=!strcmp(mode,"full")?count:(i>=0&&i%8==0);
        CHECK(fprintf(csv,"%s,%s,%d,%d,%d,%llu\n",mode,id,count,i,refresh,(unsigned long long)times[i+WARM])>0);
    }
    uint64_t *sorted=times+WARM;
    qsort(sorted,FRAMES,sizeof *sorted,duration_compare);
    printf("%s nodes=%d mean=%.1f p50=%llu p95=%llu peak=%llu\n",id,
        cJSON_GetArraySize(dj_get(board.frame,"nodes")),(double)sum/FRAMES,
        (unsigned long long)sorted[(FRAMES-1)/2],(unsigned long long)sorted[(FRAMES*95+99)/100-1],
        (unsigned long long)sorted[FRAMES-1]);
    fflush(stdout);
    return 0;
}

int main(int argc,char **argv){
    if(argc!=6||(strcmp(argv[5],"grid")&&strcmp(argv[5],"full")&&strcmp(argv[5],"single")&&strcmp(argv[5],"detail"))){
        fprintf(stderr,"Usage: desk-card-bench CARDS NEW_DIR FONT FIXTURE grid|full|single|detail\n");return 2;
    }
    CHECK(!present("DSC_CLOCK_STATE")&&!present("DSC_CLOCK_SOUND"));
    CHECK(strlen(argv[2])<DESK_PATH-100&&strlen(argv[3])<sizeof(board.font_path));
    FILE *font=fopen(argv[3],"rb");CHECK(font);fclose(font);
    char *json=desk_read(argv[4],1024*1024);CHECK(json);
    cJSON *spec=dj_parse(json);free(json);CHECK(spec);
    fixture=dj_get(spec,"inputs");CHECK(cJSON_IsObject(fixture));
    const cJSON *settings=dj_get(spec,"settings"),*order=dj_get(settings,"cardOrder");
    int total=cJSON_GetArraySize(order);CHECK(cJSON_IsArray(order)&&total>0&&total<=DESK_MAX_CARDS);
    CHECK(fresh_directory(argv[2]));
    CHECK(desk_init(&board,argv[1],argv[2],reason));
    for(size_t i=0;i<board.card_count;i++)board.cards[i].enabled=0;
    for(int i=0;i<total;i++){
        const cJSON *item=cJSON_GetArrayItem(order,i);
        CHECK(cJSON_IsString(item)&&desk_id_valid(item->valuestring));
        DeskCard *card=desk_find(&board,item->valuestring);
        CHECK(card&&!card->enabled&&card->builtin);
        card->enabled=1;
    }
    overlay(board.data,dj_get(dj_get(fixture,"ai-usage"),"data"));
    overlay(board.data,dj_get(dj_get(fixture,"system"),"data"));
    CHECK(desk_data_valid(board.data,reason));
    overlay(board.settings,settings);
    board.display.wall=(time_t)dj_num(dj_get(fixture,"common"),"epochSeconds",time(NULL));
    board.home.enabled=board.headless=board.touch_navigation=1;
    snprintf(board.font_path,sizeof(board.font_path),"%s",argv[3]);
    board.width=2048;board.height=1536;
    int step=(!strcmp(argv[5],"single")||!strcmp(argv[5],"detail"))?1:4;
    dj_set(board.settings,"appearance",dj_parse("{\"motion\":\"reduced\"}"));
    dj_set(board.settings,"cardSpans",cJSON_CreateObject());
    dj_set(board.settings,"layout",cJSON_CreateString(step==1?"single":"grid"));
    CHECK(desk_renderer_init(&board,NULL,reason));
    char path[DESK_PATH];snprintf(path,sizeof(path),"%s/frames.csv",argv[2]);
    FILE *csv=fopen(path,"wb");CHECK(csv);
    CHECK(fputs("mode,first_id,group_size,frame,invalidated,time_us\n",csv)>=0);
    for(int i=0;i<total;i+=step)CHECK(!run_page(argv[5],order,i,total-i<step?total-i:step,csv));
    CHECK(!fclose(csv));
    cJSON *summary=desk_card_metrics(&board);CHECK(summary);
    snprintf(path,sizeof(path),"%s/perf.json",argv[2]);
    CHECK(desk_write_json(path,summary,reason));
    cJSON_Delete(summary);desk_close(&board);cJSON_Delete(spec);return 0;
}
