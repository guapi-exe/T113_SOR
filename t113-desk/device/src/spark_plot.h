/* Included by renderer.c. One object per curve; no scene rebuild or frame
 * buffer allocation while samples roll through the visible time window. */
#include "spark_motion.h"
struct SparkPlot {
    SparkBank *bank;
    lv_obj_t *object;
    SparkTween *slide;
    uint64_t start,id;
    lv_color_t color,track;
    PlotKind kind;
    int count,width,height,stroke,padding,opacity,shade,radius,capacity;
    SparkPoint *points;
};

static int plot_points(const cJSON *n,int w,int h,SparkPoint *points){
    const cJSON *values=dj_get(n,"values"),*xs=dj_get(n,"xValues"),*v;
    int count=cJSON_GetArraySize(values),i=0;if(count>512)return 0;
    PlotKind kind=plot_kind(n);
    if(kind==PLOT_RING){
        points[0]=(SparkPoint){(float)(360*fmax(0,fmin(1,dj_num(n,"value",0)))),0};return 1;
    }
    if(kind==PLOT_METER){
        double part=fmax(0,fmin(1,dj_num(n,"value",0)));
        points[0]=(SparkPoint){part>0?(float)LV_MAX(1,(int)(w*part)):0,0};return 1;
    }
    if(kind==PLOT_BARS){
        double ceiling=1;
        for(v=values?values->child:NULL;v;v=v->next)if(v->valuedouble>ceiling)ceiling=v->valuedouble;
        for(v=values?values->child:NULL;v;v=v->next,i++)
            points[i]=(SparkPoint){0,(float)(int)(h*fmax(0,v->valuedouble)/ceiling)};
        return count;
    }
    double low=1e300,high=-1e300;
    for(v=values?values->child:NULL;v;v=v->next){if(v->valuedouble<low)low=v->valuedouble;if(v->valuedouble>high)high=v->valuedouble;}
    if(dj_get(n,"rangeMin")){low=dj_num(n,"rangeMin",0);high=dj_num(n,"rangeMax",100);}
    if(high==low){low-=.5;high+=.5;}
    const cJSON *xp=xs?xs->child:NULL;
    for(v=values?values->child:NULL;v;v=v->next,i++){
        double x=xp?xp->valuedouble:count>1?(double)i/(count-1):1;
        double value=high>low?(v->valuedouble-low)/(high-low):.5;
        points[i].x=(float)(w*fmax(0,fmin(1,x)));
        points[i].y=(float)(h*(1-fmax(0,fmin(1,value))));if(xp)xp=xp->next;
    }
    return count;
}

static void spark_stop(SparkPlot *p){
    SparkBank *bank=p->bank;p->start=0;
    for(int i=0;i<bank->running;i++)if(bank->slots[i]==p){
        bank->slots[i]=bank->slots[--bank->running];break;
    }
}
/* A neighbouring label may appear/disappear between samples. Temporarily
 * keep only the small data buffers while replacing this group, never a
 * pointer to a deleted LVGL object. No extra framebuffer or time series. */
static void spark_release_retained(SparkBank *bank){
    while(bank->retained_count)free(bank->retained[--bank->retained_count]);
}
static void spark_draw(lv_event_t *e){
    SparkPlot *p=lv_event_get_user_data(e);
    if(lv_event_get_code(e)==LV_EVENT_DELETE){
        SparkBank *b=p->bank;
        spark_stop(p);free(p->slide);p->slide=NULL;p->object=NULL;
        if(b->retain&&p->count&&p->count<=SPARK_PATH&&b->retained_count<SPARK_SLOTS)
            b->retained[b->retained_count++]=p;
        else free(p);
        return;
    }
    if(lv_event_get_code(e)!=LV_EVENT_DRAW_MAIN||!p->count)return;
    lv_area_t box,clip;lv_obj_get_coords(p->object,&box);
    if(!_lv_area_intersect(&clip,&box,lv_event_get_param(e)))return;
    if(p->kind==PLOT_RING){
        int r=LV_MIN(p->width,p->height)/2;
        if(r<1)return;
        int cx=box.x1+p->width/2,cy=box.y1+p->height/2;
        int deg=LV_MIN(360,(int)lroundf(p->points[0].x));
        lv_draw_arc_dsc_t pen;lv_draw_arc_dsc_init(&pen);
        pen.width=LV_MIN(r,p->stroke);pen.color=p->track;pen.opa=p->opacity;
        lv_draw_arc(cx,cy,r,0,360,&clip,&pen);
        pen.color=p->color;pen.rounded=deg<360;
        if(deg>0)lv_draw_arc(cx,cy,r,deg==360?0:270,deg==360?360:(270+deg)%360,&clip,&pen);
        return;
    }
    if(p->kind==PLOT_METER){
        dense_box(&clip,box.x1,box.y1,p->width,p->height,p->track,p->radius,p->opacity,0);
        dense_box(&clip,box.x1,box.y1,(int)lroundf(p->points[0].x),p->height,p->color,p->radius,p->opacity,0);
        return;
    }
    if(p->kind==PLOT_BARS){
        int step=p->width/p->count;
        for(int i=0;i<p->count;i++){
            int h=(int)lroundf(p->points[i].y);
            dense_box(&clip,box.x1+i*step,box.y1+p->height-h,step>3?step-2:1,h,p->color,p->radius,p->opacity,0);
        }
        return;
    }
    if(p->count<2)return;
    lv_draw_line_dsc_t pen;lv_draw_line_dsc_init(&pen);
    pen.width=p->stroke;pen.color=p->color;pen.opa=p->opacity;pen.round_start=pen.round_end=1;
    int x=box.x1+p->padding,y=box.y1+p->padding;
    const SparkPoint *pts=p->points;
    lv_point_t prev={x+(int)lroundf(pts[0].x),y+(int)lroundf(pts[0].y)};
    float slope=0;
    for(int i=1;i<p->count;i++){
        SparkPoint a=pts[i-1],b=pts[i];float dx=b.x-a.x;
        float here=spark_slope(a,b),next=i+1<p->count?spark_slope(b,pts[i+1]):0;
        float left=dx*spark_tangent(slope,here),right=dx*spark_tangent(here,next);slope=here;
        if(x+b.x+p->padding<clip.x1){
            prev=(lv_point_t){x+(int)lroundf(b.x),y+(int)lroundf(b.y)};continue;
        }
        if(x+a.x-p->padding>clip.x2)return;
        int steps=dx<3||fabsf(a.y-b.y)<2?1:LV_MIN(6,2+(int)dx/7);
        for(int j=1;j<=steps;j++){
            float t=(float)j/steps;
            lv_point_t cur={x+(int)lroundf(a.x+dx*t),y+(int)lroundf(spark_curve(a.y,b.y,left,right,t))};
            if(cur.x==prev.x&&cur.y==prev.y)continue;
            if(p->shade){
                /* Merge equal-height strips on shallow slopes. Pixel coverage
                 * is unchanged, but a flat segment needs just one blend. */
                int run=prev.x,top=prev.y;
                for(int sx=prev.x+2;sx<cur.x;sx+=2){
                    int h=prev.y+(cur.y-prev.y)*(sx-prev.x)/(cur.x-prev.x);
                    if(h==top)continue;
                    dense_box(&clip,run,top,sx-run,y+p->height-top+1,p->color,0,p->opacity/7,0);
                    top=h;run=sx;
                }
                dense_box(&clip,run,top,cur.x-run,y+p->height-top+1,p->color,0,p->opacity/7,0);
            }
            lv_draw_line(&prev,&cur,&clip,&pen);
            prev=cur;
        }
    }
    if(p->shade){
        int radius=LV_MIN(10,p->stroke+1);
        dense_box(&clip,prev.x-radius,prev.y-radius,2*radius+1,2*radius+1,p->color,radius,p->opacity,0);
    }
}
static void spark_update(Desk *d,Renderer *r,lv_obj_t *obj,const cJSON *n);
static void spark_create(Desk *d,Renderer *r,lv_obj_t *screen,const cJSON *n,int x,int y,int w,int h,
                         lv_color_t fg,lv_color_t bg,int radius,int opacity){
    SparkBank *bank=&r->plots;PlotKind kind=plot_kind(n);
    int capacity=(kind==PLOT_METER||kind==PLOT_RING)?1:kind==PLOT_BARS?SPARK_LIVE:512;
    SparkPlot *p=calloc(1,sizeof(*p)+(size_t)capacity*sizeof(SparkPoint));if(!p)return;
    p->bank=bank;p->id=spark_id(n);p->kind=kind;p->width=w;p->height=h;
    p->points=(SparkPoint*)(p+1);p->capacity=capacity;
    p->color=fg;p->track=bg;p->radius=radius;p->opacity=opacity;
    p->stroke=LV_MAX(1,coordinate(dj_num(n,"strokeWidth",2)));
    p->shade=kind==PLOT_LINE&&dj_get(n,"background")!=NULL;
    for(int i=0;i<bank->retained_count;i++){
        const SparkPlot *old=bank->retained[i];
        if(old->id!=p->id||old->kind!=kind||old->width!=w||old->height!=h||old->count>capacity)continue;
        p->count=old->count;memcpy(p->points,old->points,p->count*sizeof(*p->points));break;
    }
    /* Include both stroke caps and the complete last-sample marker. */
    int pad=p->padding=kind==PLOT_LINE?p->stroke+2:0;
    int extra=kind==PLOT_LINE?2*pad+1:0;
    lv_obj_t *obj=p->object=lv_obj_create(screen);lv_obj_remove_style_all(obj);
    lv_obj_clear_flag(obj,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(obj,x-pad,y-pad);lv_obj_set_size(obj,LV_MAX(1,w+extra),LV_MAX(1,h+extra));
    lv_obj_set_user_data(obj,p);lv_obj_add_event_cb(obj,spark_draw,LV_EVENT_ALL,p);
    spark_update(d,r,obj,n);
}

static void spark_update(Desk *d,Renderer *r,lv_obj_t *obj,const cJSON *n){
    SparkPlot *p=lv_obj_get_user_data(obj);if(!p)return;
    SparkBank *bank=p->bank;
    int animate=r->motion_style!=2&&!d->headless&&r->active&&!r->motion.preparing&&d->display.state==DESK_DISPLAY_ACTIVE;
    if(animate&&r->rebase){
        /* Begin where the cached expand ended, not at an unrelated chart
         * that occupied this LVGL slot on the last page. */
        p->count=0;
        if(r->rebase->live_plot&&same_page(r->rebase->view,r->motion.view)){
            uint64_t id=spark_id(n);
            for(int i=0;i<SPARK_SLOTS;i++){
                const SparkSnapshot *s=&bank->recent[i];
                if(s->page!=r->rebase->key||s->id!=id||s->width!=p->width||s->height!=p->height||s->count>p->capacity)continue;
                p->count=s->count;memcpy(p->points,s->points,s->count*sizeof(*s->points));break;
            }
        }
    }else if(r->staging)animate=0;
    if(animate&&p->count&&p->count<=SPARK_PATH&&cJSON_GetArraySize(dj_get(n,"values"))<=SPARK_LIVE){
        SparkPoint target[SPARK_LIVE];int count=plot_points(n,p->width,p->height,target);
        /* A repeated host frame must not restart a half-painted transition. */
        if(!r->rebase&&p->slide&&p->start&&p->slide->target_count==count&&
           !memcmp(p->slide->to+p->slide->drop,target,count*sizeof(*target)))return;
        spark_stop(p);
        if(!p->slide)p->slide=malloc(sizeof(*p->slide));
        if(bank->running<SPARK_SLOTS&&p->slide&&(p->kind==PLOT_LINE?
           spark_plan(p->slide,p->points,p->count,target,count):
           spark_plan_bars(p->slide,p->points,p->count,target,count))){
            p->start=UINT64_MAX; /* armed together in remember_frame */
            if(!bank->running){
                bank->next=bank->last=bank->gap=bank->work=bank->frames=0;
            }
            bank->slots[bank->running++]=p;return;
        }
        p->count=count;memcpy(p->points,target,count*sizeof(*target));
    }else{
        spark_stop(p);p->count=plot_points(n,p->width,p->height,p->points);
    }
    lv_obj_invalidate(obj);
}
static void spark_bounds(const SparkPlot *p,int *top,int *bottom){
    for(int i=0;i<p->count;i++){
        int y=(int)lroundf(p->points[i].y);
        if(y<*top)*top=y;
        if(y>*bottom)*bottom=y;
    }
}
static int spark_advance(Renderer *r,uint64_t now,uint64_t sample,int hz,int synced){
    SparkBank *bank=&r->plots;
    if(sample<bank->next)return 0;
    uint64_t start=desk_millis();int painted=0;
    for(int i=bank->running-1;i>=0;i--){
        SparkPlot *p=bank->slots[i];
        if(sample<=p->start)continue;
        if(p->kind!=PLOT_LINE){
            lv_area_t area;lv_obj_get_coords(p->object,&area);
            float phase=(float)(sample-p->start)/motion_adjust_ms(METER_DURATION_MS,r->motion_style,0);
            SparkPoint next[SPARK_LIVE];int count=spark_sample(p->slide,phase,next);
            if(phase>=1)spark_stop(p);
            int first=count,last=-1,top=p->height;
            for(int j=0;j<count;j++){
                if(p->kind==PLOT_RING){
                    if(lroundf(p->points[j].x)==lroundf(next[j].x))continue;
                }else if(p->kind==PLOT_METER){
                    int a=(int)lroundf(p->points[j].x),b=(int)lroundf(next[j].x);
                    if(a==b)continue;
                    /* Cover the rounded cap, including a transition to zero. */
                    area.x2=LV_MIN(area.x2,area.x1+LV_MAX(a,b));
                    area.x1+=LV_MAX(0,LV_MIN(a,b)-p->height-1);
                }else{
                    int a=(int)lroundf(p->points[j].y),b=(int)lroundf(next[j].y);
                    if(a==b)continue;
                    top=LV_MIN(top,p->height-LV_MAX(a,b));
                }
                first=LV_MIN(first,j);last=j;
            }
            memcpy(p->points,next,count*sizeof(*next));p->count=count;
            if(last<0)continue;
            if(p->kind==PLOT_BARS){
                int step=p->width/count;
                area.x2=area.x1+LV_MAX(1,step*(last+1))-1;area.x1+=first*step;area.y1+=top;
            }
            lv_obj_invalidate_area(p->object,&area);painted=1;continue;
        }
        int top=p->height,bottom=0;
        float first=p->points[0].x,last=p->points[p->count-1].x;
        spark_bounds(p,&top,&bottom);
        float phase=(float)(sample-p->start)/motion_adjust_ms(SPARK_DURATION_MS,r->motion_style,0);
        p->count=spark_sample(p->slide,phase,p->points);
        spark_bounds(p,&top,&bottom);
        if(phase>=1)spark_stop(p);
        lv_area_t area;lv_obj_get_coords(p->object,&area);
        /* The curve is bounded by the samples. Cover old and new positions,
         * including the stroke/dot halo; never repaint the surrounding text. */
        /* Below both curves a shaded area is identical unless its domain
         * changes. This is substantial for low-usage CPU/GPU charts. */
        if(!p->shade||(first==p->points[0].x&&last==p->points[p->count-1].x))
            area.y2=area.y1+bottom+2*p->padding;
        area.y1+=top;
        lv_obj_invalidate_area(p->object,&area);painted=1;
    }
    if(painted)r->ui_pending|=UI_PLOT;
    uint64_t work=desk_millis()-start;
    if(work>bank->work)bank->work=work;
    if(painted){
        if(bank->last&&now>bank->last&&now-bank->last>bank->gap)bank->gap=now-bank->last;
        bank->last=now;bank->frames++;
    }
    if(!bank->running){
        bank->last_frames=bank->frames;bank->last_gap=bank->gap;
        bank->last_work=bank->work;bank->completed++;return painted;
    }
    if(sample<=bank->start)return painted;
    bank->next=motion_data_next(bank->start,sample,hz,synced);
    return painted;
}
