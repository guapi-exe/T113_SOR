#include "desk.h"
#include "../src/digit_motion.h"
#include "../src/spark_motion.h"
#include "../src/motion_timing.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(c,m) do{if(!(c)){fprintf(stderr,"FAIL: %s\n",m);failures++;}}while(0)
static unsigned long digest(const char *path){FILE *f=fopen(path,"rb");unsigned long hash=2166136261u;int c;if(!f)return 0;while((c=fgetc(f))!=EOF)hash=(hash^(unsigned)c)*16777619u;fclose(f);return hash;}
static void matches_rebuild(Desk *d,const cJSON *scene,const char *dir,const char *label){
    char a[DESK_PATH],b[DESK_PATH],error[DESK_ERR]={0};unsigned long partial,full;
    snprintf(a,sizeof(a),"%s/partial.ppm",dir);snprintf(b,sizeof(b),"%s/full.ppm",dir);
    CHECK(desk_renderer_scene(d,scene,error),label);CHECK(desk_renderer_ppm(d,a,error),"partial pixels");partial=digest(a);
    CHECK(desk_renderer_activate(d,0,error),"release renderer before video ownership");
    CHECK(d->renderer==NULL&&d->renderer_suspended,"video handoff retains no renderer buffers");
    CHECK(desk_renderer_activate(d,0,error),"repeated suspension is safe");
    CHECK(desk_renderer_activate(d,1,error)&&d->renderer&&!d->renderer_suspended,"resume allocates a fresh renderer");
    CHECK(desk_renderer_scene(d,scene,error),"full rebuild");CHECK(desk_renderer_ppm(d,b,error),"full pixels");full=digest(b);
    CHECK(partial&&partial==full,label);remove(a);remove(b);
}
static void test_curves(void){
    CHECK(motion_data_next(100,132,30,1)==165,"an early vblank cannot advance the same frame twice");
    CHECK(motion_data_next(100,151,60,0)==167,"missed data frames do not shift future deadlines");
    SparkPoint old[]={{0,30},{25,7},{61,84},{100,15}};
    SparkPoint next[]={{0,7},{32,84},{58,15},{100,44}};
    SparkPoint out[SPARK_PATH];SparkTween s;
    CHECK(spark_plan(&s,old,4,next,4),"rolling history starts a slide");
    int n=spark_sample(&s,.5f,out);
    CHECK(n==5&&out[2].x>32&&out[2].x<61&&out[2].y==84,"a peak travels instead of splitting into two smaller peaks");
    CHECK(out[4].y>15&&out[4].y<44,"new reading grows out of the old tip");
    CHECK(spark_plan(&s,out,n,next,4),"update during a slide");
    SparkPoint resume[SPARK_PATH];spark_sample(&s,0,resume);
    CHECK(!memcmp(out,resume,n*sizeof(*out)),"reversal starts exactly at the visible points");
    CHECK(spark_sample(&s,1,resume)==4&&!memcmp(next,resume,sizeof(next)),"final samples match irregular time axis");
    CHECK(!spark_plan(&s,next,4,next,4),"unchanged history does not repaint");
    SparkPoint gap[]={{101,1},{130,84}};
    CHECK(!spark_plan(&s,old,4,gap,2),"disjoint history is never connected");
    CHECK(spark_slope((SparkPoint){10,20},(SparkPoint){10,70})==0,"repeated timestamp is finite");
    CHECK(spark_tangent(3,-5)==0,"data extrema remain extrema");
    double previous=0;
    for(int j=0;j<=100;j++){
        float u=j*.01f,v=spark_curve(20,40,39,0,u);
        CHECK(v>=20&&v<=40,"interpolation cannot overstate a reading");
        double t=j/100.,amount=motion_expand(t,1);
        CHECK(amount>=previous&&amount<=1&&fabs(amount-motion_expand(1-t,0))<1e-6,"entry and return use one reversible trajectory");
        previous=amount;
    }
    /* A visible first step and no abrupt flash of detail text mid-flight. */
    for(int opening=0;opening<=1;opening++){
        int ms=opening?DSC_OPEN_MS:DSC_CLOSE_MS;
        double prev=opening?0.:1.;
        for(int frame=1;frame<=16;frame++){
            double p=fmin(1.,frame*1000./(DSC_PANEL_HZ*ms));
            double next=motion_detail_alpha(motion_expand(p,opening));
            if(opening&&frame==1)CHECK(next>.04,"first refresh reveals the incoming card");
            CHECK(next>=0&&next<=1&&fabs(next-prev)<.34,"bounded detail blend on a 60 Hz panel");
            prev=next;
        }
        CHECK(prev==opening,"transition ends on the complete native page");
    }
    for(int j=0;j<=5;j++){
        double prev=0,launch=j*.25;
        for(int i=1;i<=240;i++){
            double step=motion_glide(i/240.,launch);
            CHECK(step>=prev&&step<=1&&step-prev<=1.32/240.,"release never backtracks or rushes through the middle");
            prev=step;
        }
        CHECK(prev==1&&fabs(1-motion_glide(.999,launch))<.00001,"page reaches rest without a final step");
    }
    CHECK(motion_press(0)==0&&motion_press(.5)==1&&motion_press(1)==0,"cold launch feedback settles at the tile");
    CHECK(motion_expand(.01,1)<.001&&motion_expand(.99,0)<.001,"no first/last frame jump");
}
static int active_plots(Desk *d){
    cJSON *stats=desk_renderer_status(d);
    int n=(int)dj_num(dj_get(stats,"sparkMotion"),"active",-1);cJSON_Delete(stats);return n;
}
static unsigned long frame_hash(Desk *d,const char *dir){
    char path[DESK_PATH],error[DESK_ERR]={0};
    snprintf(path,sizeof(path),"%s/plot-frame.ppm",dir);
    CHECK(desk_renderer_ppm(d,path,error),"capture visible chart pixels");
    unsigned long hash=digest(path);remove(path);return hash;
}
static void test_plot_motion(Desk *d,const char *dir){
    char error[DESK_ERR]={0};
    cJSON *scene=dj_parse("{\"width\":320,\"height\":240,\"background\":\"#222326\",\"nodes\":["
        "{\"id\":\"plot-cpu\",\"type\":\"sparkline\",\"x\":10,\"y\":8,\"width\":300,\"height\":74,\"rangeMin\":0,\"rangeMax\":100,\"values\":[50,10,40,20]},"
        "{\"id\":\"ram\",\"type\":\"progress\",\"x\":10,\"y\":100,\"width\":300,\"height\":10,\"radius\":5,\"value\":0},"
        "{\"id\":\"usage\",\"type\":\"bars\",\"x\":10,\"y\":122,\"width\":300,\"height\":80,\"radius\":3,\"values\":[0,1,0.5,0]}]}");
    cJSON *nodes=dj_get(scene,"nodes"),*line=nodes->child,*meter=line->next,*bars=meter->next;
    d->headless=0;
    CHECK(desk_renderer_scene(d,scene,error)&&!active_plots(d),"first data is visible immediately");
    unsigned long before=frame_hash(d,dir);
    dj_set(line,"values",dj_parse("[10,40,20,96]"));dj_set(meter,"value",cJSON_CreateNumber(.91));
    dj_set(bars,"values",dj_parse("[1,0,1,0.9]"));
    CHECK(desk_renderer_scene(d,scene,error)&&active_plots(d)==3,"uniform series, meter and bars move together");
    CHECK(before==frame_hash(d,dir),"first data frame starts at the old pixels");
    desk_sleep(68);desk_renderer_poll(d);
    unsigned long mid=frame_hash(d,dir);
    CHECK(before!=mid,"motion renders a distinct in-between frame");
    /* A sensor becomes available while all three widgets are still moving. */
    cJSON_AddItemToArray(nodes,dj_parse("{\"type\":\"rect\",\"id\":\"optional\",\"color\":\"#222326\",\"x\":0,\"y\":0,\"width\":4,\"height\":4}"));
    dj_set(line,"values",dj_parse("[40,20,96,0]"));dj_set(meter,"value",cJSON_CreateNumber(0));
    dj_set(bars,"values",dj_parse("[0,0,0,0]"));
    CHECK(desk_renderer_scene(d,scene,error)&&active_plots(d)==3&&frame_hash(d,dir)==mid,
          "a structural refresh resumes the three painted shapes, including real zeros");
    desk_sleep(SPARK_DURATION_MS+10);desk_renderer_poll(d);
    CHECK(!active_plots(d)&&mid!=frame_hash(d,dir),"final frame settles and stops scheduling");
    d->headless=1;matches_rebuild(d,scene,dir,"interrupted plot pixels equal fresh static rendering");
    cJSON_Delete(scene);
}
static int moving_labels(Desk *d){
    cJSON *stats=desk_renderer_status(d);int n=(int)dj_num(stats,"rollingLabels",-1);cJSON_Delete(stats);return n;
}
static void reel_case(const char *before,const char *after,int clock_face,const char *expected){
    uint32_t a[64]={0},b[64]={0};DigitPlan plan;
    for(int k=0;before[k];k++)a[k]=(unsigned char)before[k];
    for(int k=0;after[k];k++)b[k]=(unsigned char)after[k];
    int ok=digit_plan(&plan,a,b,clock_face,0);
    if(!expected){CHECK(!ok,"non numeric / unrelated text does not roll");return;}
    char actual[DIGIT_GLYPHS+1]={0};
    for(int k=0;k<plan.count;k++)actual[k]=plan.slot[k].dir==1?'+':plan.slot[k].dir==-1?'-':'.';
    CHECK(ok&&!strcmp(actual,expected),before);
}
static void test_digits(Desk *d,const char *dir){
    reel_case("999","1,000",0,"+++++");
    reel_case("999","1.0k",0,"++++++");reel_case("1.00M","999.9k",0,"---.---");
    reel_case("9.9%","10%",0,"++++.");reel_case("10%","9.8%",0,"----.");
    reel_case("980 KB/s","1.2 MB/s",0,"+++++.+...");
    reel_case("3.4 MB/s","840 KB/s",0,"-----.-...");
    reel_case("42% / 9.9k","41.5% / 10.0k",0,".---....++.+.");
    reel_case("99%","100%",0,"+++.");reel_case("12:59:59","13:00:00",1,".+.++.++");
    reel_case("23:59","00:00",1,"++.++");reel_case("01:00","00:59",0,".-.--");
    reel_case("-3.0 C","-2.5 C",0,".+.+..");reel_case("1.2 / 10.4","1.6 / 10.2",0,"..+......-");
    reel_case("2 KB","3 MB",0,NULL);reel_case("--","42",0,NULL);
    char error[DESK_ERR]={0};
    cJSON *scene=dj_parse("{\"width\":320,\"height\":240,\"background\":\"#18191a\",\"nodes\":["
        "{\"id\":\"time\",\"type\":\"text\",\"text\":\"12:59:59\",\"align\":\"center\",\"x\":8,\"y\":22,\"width\":304,\"height\":66,\"fontSize\":38},"
        "{\"id\":\"value-cpu\",\"type\":\"text\",\"text\":\"99%\",\"align\":\"right\",\"x\":8,\"y\":124,\"width\":302,\"height\":62,\"fontSize\":44}]}");
    d->headless=0;cJSON *time=dj_get(scene,"nodes")->child,*cpu=time->next;
    cJSON *meter=dj_parse("{\"type\":\"progress\",\"id\":\"cpu-bar\",\"x\":10,\"y\":205,\"width\":300,\"height\":8,\"value\":0.35}");
    cJSON_AddItemToArray(dj_get(scene,"nodes"),meter);
    CHECK(desk_renderer_scene(d,scene,error)&&!moving_labels(d),"no rolling on first paint");
    unsigned long initial=frame_hash(d,dir);
    dj_set(meter,"value",cJSON_CreateNumber(1));
    dj_set(time,"text",cJSON_CreateString("13:00:00"));dj_set(cpu,"text",cJSON_CreateString("100%"));
    CHECK(desk_renderer_scene(d,scene,error)&&moving_labels(d)==2&&!desk_renderer_animating(d),"moving readouts leave navigation available");
    CHECK(initial==frame_hash(d,dir),"first rolling frame matches old static labels");
    cJSON *a=desk_renderer_status(d);
    desk_sleep(76);desk_renderer_poll(d);unsigned long middle=frame_hash(d,dir);
    cJSON *b=desk_renderer_status(d);
    CHECK(dj_num(b,"uiPresents",0)==1+dj_num(a,"uiPresents",0)&&dj_num(b,"uiMerged",0)==1+dj_num(a,"uiMerged",0),"numbers and meter share one display update");
    cJSON_Delete(a);cJSON_Delete(b);
    CHECK(initial!=middle,"visible intermediate rolling frame");
    /* Hold longer than both tweens. Input owns the display during the press,
     * then number and graph must continue together instead of skipping to 100%. */
    d->home.pressed=1;desk_renderer_poll(d);
    desk_sleep(SPARK_DURATION_MS+25);desk_renderer_poll(d);
    CHECK(middle==frame_hash(d,dir),"touch hold keeps the visible data frame stable");
    d->home.pressed=0;desk_renderer_poll(d);
    CHECK(moving_labels(d)==2&&active_plots(d)==1,"release resumes both data animations without spending the hold time");
    middle=frame_hash(d,dir);
    dj_set(cpu,"text",cJSON_CreateString("40%"));CHECK(desk_renderer_scene(d,scene,error),"new value during a roll");
    dj_set(cpu,"text",cJSON_CreateString("42%"));CHECK(desk_renderer_scene(d,scene,error)&&frame_hash(d,dir)==middle,"queued values do not rewind a reel");
    desk_sleep(DIGIT_MS+12);desk_renderer_poll(d);CHECK(moving_labels(d)==1,"coalesced to one trailing reading");
    desk_sleep(DIGIT_MS+12);desk_renderer_poll(d);CHECK(!moving_labels(d)&&middle!=frame_hash(d,dir),"readouts settle");
    d->headless=1;matches_rebuild(d,scene,dir,"rolled text matches a fresh static render");
    d->headless=0;dj_set(cpu,"text",cJSON_CreateString("23%"));
    CHECK(desk_renderer_scene(d,scene,error)&&moving_labels(d)==1,"resume after handoff");
    cJSON_DeleteItemFromArray(dj_get(scene,"nodes"),1);
    CHECK(desk_renderer_scene(d,scene,error)&&!moving_labels(d),"deleting a moving label releases the run");
    d->headless=1;cJSON_Delete(scene);
}
int main(int argc,char **argv){
    test_curves();
    Desk d;cJSON *scene,*nodes,*v,*stats;char error[DESK_ERR]={0};unsigned before;
    if(argc!=2)return 2;
    if(!desk_init(&d,"nonexistent-builtins",argv[1],error))return 2;
    d.width=320;d.height=240;d.headless=1;dj_set(d.settings,"showStatusBar",cJSON_CreateFalse());
    if(!desk_renderer_init(&d,NULL,error)){fprintf(stderr,"%s\n",error);desk_close(&d);return 2;}
    scene=dj_parse("{\"width\":320,\"height\":240,\"background\":\"#102030\",\"nodes\":[{\"id\":\"t\",\"type\":\"text\",\"x\":10,\"y\":8,\"width\":290,\"height\":35,\"text\":\"FIRST\",\"fontSize\":20},{\"id\":\"p\",\"type\":\"progress\",\"x\":10,\"y\":55,\"width\":280,\"height\":14,\"value\":0,\"color\":\"#40B090\"},{\"id\":\"b\",\"type\":\"bars\",\"x\":10,\"y\":90,\"width\":280,\"height\":100,\"values\":[0,0.4,0.8,0],\"color\":\"#F0B040\"}]}");
    nodes=dj_get(scene,"nodes");CHECK(desk_renderer_scene(&d,scene,error),"initial draw");
    CHECK(desk_renderer_scene(&d,scene,error),"unchanged scene");stats=desk_renderer_status(&d);CHECK(dj_num(stats,"fullFrames",0)==1&&dj_num(stats,"skippedFrames",0)==1,"unchanged scene performs no full refresh");cJSON_Delete(stats);
    dj_set(cJSON_GetArrayItem(nodes,0),"text",cJSON_CreateString("CHANGED"));dj_set(cJSON_GetArrayItem(nodes,1),"value",cJSON_CreateNumber(.72));dj_set(cJSON_GetArrayItem(nodes,2),"values",dj_parse("[0.8,0,0.2,1]"));
    CHECK(desk_renderer_scene(&d,scene,error),"incremental values");stats=desk_renderer_status(&d);CHECK(dj_num(stats,"partialFrames",0)==1&&dj_num(stats,"fullFrames",0)==1,"value changes reuse widgets");cJSON_Delete(stats);
    matches_rebuild(&d,scene,argv[1],"updated text, progress and bars match full-render pixels");
    dj_set(cJSON_GetArrayItem(nodes,1),"value",cJSON_CreateNumber(0));dj_set(cJSON_GetArrayItem(nodes,2),"values",dj_parse("[0,0,0,0]"));matches_rebuild(&d,scene,argv[1],"zero values erase old progress/bar pixels");
    dj_set(cJSON_GetArrayItem(nodes,2),"values",dj_parse("[0.2,1]"));matches_rebuild(&d,scene,argv[1],"changed bar count rebuilds safely");
    dj_set(cJSON_GetArrayItem(nodes,2),"values",dj_parse("[]"));CHECK(desk_renderer_scene(&d,scene,error),"empty bars");cJSON_DeleteItemFromObjectCaseSensitive(cJSON_GetArrayItem(nodes,2),"values");matches_rebuild(&d,scene,argv[1],"missing optional values after empty bars");
    cJSON_Delete(scene);
    scene=dj_parse("{\"width\":320,\"height\":240,\"background\":\"#102030\",\"nodes\":[{\"id\":\"annual\",\"type\":\"heatmap\",\"x\":10,\"y\":8,\"width\":300,\"height\":80,\"startWeekday\":6,\"cellGap\":1,\"values\":[]},{\"id\":\"trend\",\"type\":\"usage-chart\",\"x\":10,\"y\":105,\"width\":300,\"height\":90,\"series\":[{\"label\":\"input\",\"color\":\"#82B7FF\",\"values\":[0,0.2,-1,0.6,0.1]},{\"label\":\"output\",\"color\":\"#C2A2FF\",\"values\":[0.1,0.1,-1,0.1,0.3]}]}]}");
    nodes=dj_get(scene,"nodes");cJSON *heat=cJSON_GetArrayItem(nodes,0),*trend=cJSON_GetArrayItem(nodes,1);
    cJSON *samples=dj_get(heat,"values");for(int day=0;day<366;day++)cJSON_AddItemToArray(samples,cJSON_CreateNumber(day%3==0?-1:day>330?-2:0));
    CHECK(desk_scene_valid(scene,error)&&desk_renderer_scene(&d,scene,error),"dense year and multi-series charts validate and render");
    char image_path[DESK_PATH];snprintf(image_path,sizeof(image_path),"%s/dense.ppm",argv[1]);CHECK(desk_renderer_ppm(&d,image_path,error),"initial dense pixels");unsigned long original=digest(image_path);
    dj_set(heat,"values",cJSON_CreateArray());samples=dj_get(heat,"values");for(int day=0;day<366;day++)cJSON_AddItemToArray(samples,cJSON_CreateNumber((day%5)/4.0));
    CHECK(desk_renderer_scene(&d,scene,error)&&desk_renderer_ppm(&d,image_path,error),"annual samples update in place");CHECK(original!=digest(image_path),"known annual samples change visible pixels");remove(image_path);
    matches_rebuild(&d,scene,argv[1],"366-day incremental heatmap matches a clean rebuild");
    dj_set(trend,"series",dj_parse("[{\"label\":\"cache\",\"color\":\"#67D5B4\",\"values\":[0.8,0,-1,0.5,0.2]}]"));
    matches_rebuild(&d,scene,argv[1],"series count and colors update without ghost bars");
    dj_set(trend,"variant",cJSON_CreateString("candles"));dj_set(trend,"bucketSize",cJSON_CreateNumber(2));
    matches_rebuild(&d,scene,argv[1],"calendar candle buckets preserve zero and skip missing samples");
    dj_set(heat,"startWeekday",cJSON_CreateNumber(7));CHECK(!desk_scene_valid(scene,error),"invalid calendar offset is rejected");dj_set(heat,"startWeekday",cJSON_CreateNumber(6));
    cJSON_Delete(scene);
    scene=dj_parse("{\"width\":320,\"height\":240,\"background\":\"#181818\",\"nodes\":[{\"id\":\"selector\",\"type\":\"rect\",\"motion\":\"selection\",\"x\":10,\"y\":8,\"width\":90,\"height\":40,\"radius\":10,\"color\":\"#323235\",\"opacity\":1}]}");
    CHECK(desk_renderer_scene(&d,scene,error),"shared selection marker");v=cJSON_GetArrayItem(dj_get(scene,"nodes"),0);
    dj_set(v,"x",cJSON_CreateNumber(150));dj_set(v,"y",cJSON_CreateNumber(80));dj_set(v,"width",cJSON_CreateNumber(140));dj_set(v,"opacity",cJSON_CreateNumber(.13));
    stats=desk_renderer_status(&d);before=(unsigned)dj_num(stats,"fullFrames",0);cJSON_Delete(stats);
    CHECK(desk_renderer_scene(&d,scene,error),"selection geometry updates");stats=desk_renderer_status(&d);CHECK(dj_num(stats,"fullFrames",0)==before,"moving marker reuses its widget");cJSON_Delete(stats);
    matches_rebuild(&d,scene,argv[1],"selector position, dimensions and opacity match fresh pixels");
    dj_set(v,"opacity",cJSON_CreateNumber(0));matches_rebuild(&d,scene,argv[1],"hidden selector erases previous pixels");
    dj_set(v,"motion",cJSON_CreateString("invalid"));CHECK(!desk_scene_valid(scene,error),"unsupported selector motion rejected");dj_set(v,"motion",cJSON_CreateString("selection"));
    dj_set(d.settings,"showStatusBar",cJSON_CreateTrue());CHECK(desk_renderer_scene(&d,scene,error),"show status bar");d.focused=1;matches_rebuild(&d,scene,argv[1],"focus changes update status guidance");
    dj_set(d.settings,"rotation",cJSON_CreateNumber(180));matches_rebuild(&d,scene,argv[1],"rotation invalidates cached scene");
    cJSON_Delete(scene);d.focused=0;dj_set(d.settings,"showStatusBar",cJSON_CreateFalse());
    scene=dj_parse("{\"width\":320,\"height\":240,\"background\":\"#17191B\",\"nodes\":[{\"type\":\"sparkline\",\"id\":\"trace\",\"x\":8,\"y\":24,\"width\":300,\"height\":168,\"strokeWidth\":3,\"rangeMin\":0,\"rangeMax\":100,\"background\":\"#247ACB\",\"values\":[10,50,0,100],\"xValues\":[0,0.1,0.8,1]}]}");
    CHECK(desk_renderer_scene(&d,scene,error),"shaded plot initial draw");
    v=cJSON_GetArrayItem(dj_get(scene,"nodes"),0);
    dj_set(v,"values",dj_parse("[50,0,100,25]"));dj_set(v,"xValues",dj_parse("[0,0.52,0.52,0.87]"));
    d.headless=0;
    CHECK(desk_renderer_scene(&d,scene,error),"start rolling trace");
    stats=desk_renderer_status(&d);
    CHECK(dj_num(dj_get(stats,"sparkMotion"),"active",0)==1&&!desk_renderer_animating(&d),"chart leaves navigation available");cJSON_Delete(stats);
    CHECK(desk_renderer_plot_busy(&d,desk_millis())&&!desk_renderer_plot_busy(&d,desk_millis()+500),"only periodic redraws can yield, for at most one slide");
    desk_sleep(24);desk_renderer_poll(&d);
    desk_sleep(SPARK_DURATION_MS);desk_renderer_poll(&d);d.headless=1;
    stats=desk_renderer_status(&d);CHECK(dj_num(dj_get(stats,"sparkMotion"),"completed",0)==1,"missed frame reaches final state");cJSON_Delete(stats);
    matches_rebuild(&d,scene,argv[1],"rolled plot and marker leave no stale pixels at 180 degrees");
    cJSON_Delete(scene);test_plot_motion(&d,argv[1]);
    test_digits(&d,argv[1]);desk_close(&d);if(!failures)puts("Incremental renderer passed: unchanged skip, changed-widget reuse, pixel equivalence, zero/missing bars, focus and rotation.");return failures?1:0;
}
