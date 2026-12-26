#ifndef DSC_SPARK_MOTION_H
#define DSC_SPARK_MOTION_H

#include <math.h>
#include <string.h>

/* The live providers retain 30 or 60 samples. Larger static series use the
 * same bounded curve renderer, without an animation buffer. */
enum { SPARK_LIVE=64, SPARK_HEADROOM=8, SPARK_PATH=SPARK_LIVE+SPARK_HEADROOM,
       SPARK_DURATION_MS=320, METER_DURATION_MS=210 };
typedef struct {float x,y;} SparkPoint;
typedef struct {
    SparkPoint from[SPARK_PATH],to[SPARK_PATH];
    int count,drop,target_count;
} SparkTween;

/* Match samples rather than array indices. A retained peak moves left,
 * rather than fading out of one slot and rising in the next. Extra vertices
 * collapse onto the two end samples, leaving the curve continuous at rest. */
static inline int spark_plan(SparkTween *s,const SparkPoint *old,int a,const SparkPoint *next,int b){
    if(a<2||b<2||a>SPARK_PATH||b>SPARK_LIVE||old[0].x>next[b-1].x||next[0].x>old[a-1].x)return 0;
    if(a==b&&!memcmp(old,next,a*sizeof(*old)))return 0;
    int flat=1;
    for(int i=1;i<a;i++)if(old[i].y!=old[0].y)flat=0;
    for(int i=0;i<b;i++)if(next[i].y!=old[0].y)flat=0;
    if(flat&&old[0].x==next[0].x&&old[a-1].x==next[b-1].x)return 0;
    int drop=0;
    for(int k=a>b?a-b:0;k<=SPARK_HEADROOM&&k<=a-2;k++){
        int i=0;
        while(i<a-k&&fabsf(old[i+k].y-next[i].y)<.001f)i++;
        if(i==a-k){drop=k;break;}
    }
    /* When ranges change or another update interrupts a slide, interpolate
     * directly from what is on screen, never from an unpainted target. */
    s->drop=drop;s->target_count=b;s->count=a>b+drop?a:b+drop;
    for(int i=0;i<s->count;i++){
        s->from[i]=old[i<a?i:a-1];
        s->to[i]=next[i<drop?0:i-drop<b?i-drop:b-1];
    }
    return 1;
}
/* Discrete bars and meters keep their category. Never slide a value
 * from a different date or treat a missing observation as a zero. */
static inline int spark_plan_bars(SparkTween *s,const SparkPoint *old,int a,const SparkPoint *next,int b){
    if(a!=b||!a||a>SPARK_LIVE||!memcmp(old,next,a*sizeof(*old)))return 0;
    s->count=s->target_count=a;s->drop=0;
    memcpy(s->from,old,a*sizeof(*old));memcpy(s->to,next,a*sizeof(*next));return 1;
}
static inline int spark_sample(const SparkTween *s,float time,SparkPoint *out){
    if(time>=1){
        memcpy(out,s->to+s->drop,s->target_count*sizeof(*out));return s->target_count;
    }
    float u=time<=0?0:time*time*(3-2*time);
    for(int i=0;i<s->count;i++){
        SparkPoint a=s->from[i],b=s->to[i];
        out[i].x=a.x+(b.x-a.x)*u;out[i].y=a.y+(b.y-a.y)*u;
    }
    return s->count;
}
/* Harmonic mean tangents flatten at reversals. Do not round until rasterizing:
 * tiny changes to a steep edge must not produce false high/low readings. */
static inline float spark_slope(SparkPoint a,SparkPoint b){
    return b.x-a.x>.001f?(b.y-a.y)/(b.x-a.x):0;
}
static inline float spark_tangent(float a,float b){return a*b>0?2*a*b/(a+b):0;}
static inline float spark_curve(float a,float b,float left,float right,float t){
    float v=1-t;
    return a+(b-a)*t*t*(1+2*v)+t*v*(v*left-t*right);
}
#endif
