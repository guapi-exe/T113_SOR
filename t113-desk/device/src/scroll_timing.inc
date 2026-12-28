/* On-demand, memory-only measurements. No sorting, allocation or file I/O in
 * the rendering loop. Measure LVGL work through submission, not panel latency. */
#define LANE_WINDOW 120
typedef struct LaneTiming {
    struct { uint32_t cost, gap; unsigned char rebuild; } frame[LANE_WINDOW];
    uint64_t previous;
    unsigned cursor, count;
} LaneTiming;
static void lane_sample(LaneTiming *t,uint64_t start,int rebuild,int continuing){
    uint64_t end=desk_micros(),cost=end-start;
    unsigned i=t->cursor;
    t->frame[i].cost=cost>UINT32_MAX?UINT32_MAX:(uint32_t)cost;
    t->frame[i].gap=t->previous&&end>t->previous&&end-t->previous<UINT32_MAX?(uint32_t)(end-t->previous):0;
    t->frame[i].rebuild=(unsigned char)rebuild;
    t->previous=continuing?end:0;
    t->cursor=(i+1)%LANE_WINDOW;
    if(t->count<LANE_WINDOW)t->count++;
}
static int lane_cmp(const void *a,const void *b){
    uint32_t x=*(const uint32_t*)a,y=*(const uint32_t*)b;
    return (x>y)-(x<y);
}
static void lane_stats(cJSON *out,const char *name,uint32_t *samples,unsigned count){
    cJSON *v=cJSON_AddObjectToObject(out,name);
    cJSON_AddNumberToObject(v,"samples",count);
    if(!count)return;
    qsort(samples,count,sizeof(*samples),lane_cmp);
    cJSON_AddNumberToObject(v,"p50Ms",samples[(count-1)/2]/1000.);
    cJSON_AddNumberToObject(v,"p95Ms",samples[(95*count-1)/100]/1000.);
    cJSON_AddNumberToObject(v,"maxMs",samples[count-1]/1000.);
}
static void lane_report(cJSON *out,const LaneTiming *t){
    uint32_t shift[LANE_WINDOW],rebind[LANE_WINDOW],gap[LANE_WINDOW];
    unsigned a=0,b=0,c=0,slow=0;
    for(unsigned i=0;i<t->count;i++){
        if(t->frame[i].rebuild)rebind[b++]=t->frame[i].cost;
        else shift[a++]=t->frame[i].cost;
        if(t->frame[i].gap)gap[c++]=t->frame[i].gap;
        if(t->frame[i].cost>16666u)slow++;
    }
    cJSON *v=cJSON_AddObjectToObject(out,"scrollTiming");
    cJSON_AddNumberToObject(v,"window",LANE_WINDOW);
    cJSON_AddNumberToObject(v,"over60HzBudget",slow);
    lane_stats(v,"shift",shift,a);lane_stats(v,"rebind",rebind,b);lane_stats(v,"coastInterval",gap,c);
}
