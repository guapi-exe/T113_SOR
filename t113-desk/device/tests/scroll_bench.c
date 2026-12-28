/* Rendering benchmark, opt-in. Run with cards, a new state directory and a font. */
#include "desk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#define CHECK(x) do{if(!(x)){fprintf(stderr,"line %d: %s %s\n",__LINE__,#x,error);return 1;}}while(0)
static double now(void){return desk_micros()/1000.;}
static int cmp(const void *a,const void *b){return (*(const double*)a>*(const double*)b)-(*(const double*)a<*(const double*)b);}
static void stats(const char *name,double *samples,int size){if(!size)return;qsort(samples,size,sizeof(double),cmp);printf("%s %d p50 %.3f p95 %.3f max %.3f ms\n",name,size,samples[size/2],samples[(95*size-1)/100],samples[size-1]);}
static int bench(Desk *d){
    char error[DESK_ERR]={0};double shift[450],remount[450],full[80];int a=0,b=0,c=0;
    CHECK(d->scroll.live);int max=d->scroll.limit;CHECK(max>0);unsigned baseline=d->scroll.recycled;
    for(int i=1;i<=420;i++){
        int y=(i*29)%(2*max);if(y>max)y=2*max-y;
        int n=d->scroll.shifts;double start=now();d->scroll.position=y;d->scroll.dirty=1;d->scroll.next=0;
        desk_renderer_poll(d);double cost=now()-start;
        CHECK(d->scroll.visible==y);if(n!=d->scroll.shifts)shift[a++]=cost;else remount[b++]=cost;
    }
    cJSON *metrics=desk_renderer_status(d);
    const cJSON *timing=dj_get(metrics,"scrollTiming");
    CHECK(dj_num(dj_get(timing,"shift"),"samples",0)+dj_num(dj_get(timing,"rebind"),"samples",0)==120);
    CHECK(!dj_num(dj_get(timing,"coastInterval"),"samples",0));
    cJSON_Delete(metrics);
    for(int i=1;i<=48;i++){
        d->scroll.history[d->scroll.slot].offset=i*27%max;double start=now();CHECK(desk_render(d,error));desk_renderer_poll(d);full[c++]=now()-start;
    }
    printf("Angle %d total %d recycled %d\n",d->orientation.applied,max,d->scroll.recycled-baseline);stats("shift",shift,a);stats("remount",remount,b);stats("full",full,c);return 0;
}

int main(int argc,char **argv){
    static Desk d;
    char error[DESK_ERR]={0};
    struct stat info;
    if(argc!=4||stat(argv[2],&info)==0){
        fprintf(stderr,"Usage: desk-scroll-bench CARDS NEW_STATE_PATH FONT\n");return 2;
    }
    CHECK(desk_init(&d,argv[1],argv[2],error));
    d.width=2048;d.height=1536;d.home.enabled=d.headless=d.touch_navigation=1;
    CHECK(strlen(argv[3])<sizeof(d.font_path));strcpy(d.font_path,argv[3]);
    cJSON *s=desk_default_settings();
    dj_set(s,"theme",cJSON_CreateString("dark"));
    dj_set(s,"activeCardId",cJSON_CreateString("clock"));
    CHECK(desk_save_settings(&d,s,error));cJSON_Delete(s);
    CHECK(desk_renderer_init(&d,NULL,error));CHECK(desk_render(&d,error));
    const char *titles[]={"3D 打印已完成","定时结束","工作室 NAS","便签提醒","无线网络","电脑任务已完成"};
    const char *body[]={"工作室 P1S · DSC 外壳已打印完成，耗时 2 小时 16 分钟。","专注时间已结束，休息 5 分钟吧。","备份卷使用率已到 91%，请检查存储空间。","周五下午 3 点，确认下一批样机的装配清单。","已连接至工作室网络。","构建已结束，文件已保存在输出目录。"};
    for(int i=0;i<32;i++){int k=(31-i)%6;desk_notify(&d,titles[k],body[k],0);d.history[i].at-=((31-i)*1087);if(k==1)desk_notify(&d,titles[k],body[k],0);if(k==2||k==4)desk_inbox_read(&d,d.history[i].id,0);}
    CHECK(desk_home_control(&d,error)&&desk_ui_action(&d,"center-tab-1",error));
    d.orientation.initialized=1;
    const int turns[]={0,180,90,270};
    for(unsigned i=0;i<4;i++){
        d.orientation.applied=turns[i];CHECK(desk_render(&d,error));CHECK(bench(&d)==0);
    }
    desk_close(&d);return 0;
}
