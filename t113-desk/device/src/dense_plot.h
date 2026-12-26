/* Bounded immediate-mode plots: one LVGL object per chart, no full-screen
 * canvas allocation and no object for every day. Included by renderer.c. */
typedef struct {
    int heatmap,candles,count,groups,weekday,bucket,gap,opacity;
    lv_color_t background,stroke,palette[5],colors[6];
    float values[6][366];
} DensePlot;

static void dense_load(DensePlot *p,const cJSON *n,double scale){
    memset(p,0,sizeof(*p));p->heatmap=!strcmp(dj_str(n,"type",""),"heatmap");
    p->candles=!strcmp(dj_str(n,"variant","stacked"),"candles");
    p->weekday=(int)dj_num(n,"startWeekday",0);p->bucket=(int)dj_num(n,"bucketSize",1);
    p->gap=(int)lround(dj_num(n,"cellGap",2)*scale);p->opacity=(int)(255*dj_num(n,"opacity",1));
    p->background=color(dj_str(n,"background","#232327"));p->stroke=color(dj_str(n,"color","#50545B"));
    if(p->heatmap){
        static const char *fallback[]={"#2D3035","#2F4A60","#426C89","#699AB7","#9DCEE8"};
        const cJSON *palette=dj_get(n,"palette"),*v=dj_get(n,"values");
        for(int i=0;i<5;i++){const cJSON *c=cJSON_GetArrayItem(palette,i);p->palette[i]=color(cJSON_IsString(c)?c->valuestring:fallback[i]);}
        p->groups=1;p->count=cJSON_GetArraySize(v);int i=0;
        for(const cJSON *a=v?v->child:NULL;a&&i<366;a=a->next)p->values[0][i++]=(float)a->valuedouble;
    }else{
        const cJSON *groups=dj_get(n,"series");int k=0;
        for(const cJSON *g=groups?groups->child:NULL;g&&k<6;g=g->next,k++){
            p->colors[k]=color(dj_str(g,"color","#82B7FF"));const cJSON *values=dj_get(g,"values");
            p->count=cJSON_GetArraySize(values);int i=0;
            for(const cJSON *v=values?values->child:NULL;v&&i<366;v=v->next)p->values[k][i++]=(float)v->valuedouble;
        }
        p->groups=k;
    }
}
static void dense_box(const lv_area_t *clip,int x,int y,int w,int h,lv_color_t c,int radius,int opacity,int border){
    if(w<1||h<1||opacity<1||x>clip->x2||y>clip->y2||x+w<=clip->x1||y+h<=clip->y1)return;
    lv_area_t a={x,y,x+w-1,y+h-1};lv_draw_rect_dsc_t d;lv_draw_rect_dsc_init(&d);
    d.radius=(lv_coord_t)radius;d.bg_color=c;d.bg_opa=border?LV_OPA_TRANSP:(lv_opa_t)opacity;
    d.border_color=c;d.border_width=border;d.border_opa=border?(lv_opa_t)opacity:LV_OPA_TRANSP;
    lv_draw_rect(&a,clip,&d);
}
static void dense_event(lv_event_t *event){
    DensePlot *p=lv_event_get_user_data(event);lv_event_code_t code=lv_event_get_code(event);
    if(code==LV_EVENT_DELETE){free(p);return;}
    if(code!=LV_EVENT_DRAW_MAIN||!p||p->count<1||p->groups<1)return;
    lv_obj_t *obj=lv_event_get_target(event);lv_area_t a,clip;
    lv_obj_get_coords(obj,&a);const lv_area_t *event_clip=lv_event_get_param(event);
    if(!_lv_area_intersect(&clip,&a,event_clip))return;
    int w=lv_area_get_width(&a),h=lv_area_get_height(&a);
    if(p->heatmap){
        int cols=(p->weekday+p->count+6)/7;
        double dx=(double)(w+p->gap)/cols,dy=(double)(h+p->gap)/7;
        int cell=(int)floor(fmin(dx,dy)-p->gap);if(cell<1)cell=1;
        for(int i=0;i<p->count;i++){
            int index=p->weekday+i,x=a.x1+(int)lround((index/7)*dx),y=a.y1+(int)lround((index%7)*dy);
            double value=p->values[0][i];
            if(value==-2){int dot=cell>6?2:1;dense_box(&clip,x+(cell-dot)/2,y+(cell-dot)/2,dot,dot,p->stroke,1,p->opacity/2,0);}
            else if(value<0)dense_box(&clip,x,y,cell,cell,p->stroke,cell>6?2:0,p->opacity/2,1);
            else{int level=value>0?(int)ceil(value*4):0;if(level>4)level=4;dense_box(&clip,x,y,cell,cell,p->palette[level],cell>6?2:0,p->opacity,0);}
        }
    }else if(!p->candles){
        double step=(double)w/p->count;
        for(int i=0;i<p->count;i++){
            double stacked=0;int x=a.x1+(int)floor(i*step),bw=(int)ceil(step)-1;if(bw<1)bw=1;
            for(int k=0;k<p->groups;k++){
                double value=p->values[k][i];if(value<0)continue;
                int bottom=a.y2-(int)lround(fmin(1,stacked)*h)+1;
                stacked+=value;int top=a.y2-(int)lround(fmin(1,stacked)*h)+1;
                dense_box(&clip,x,top,bw,bottom-top,p->colors[k],0,p->opacity,0);
            }
        }
    }else{
        int bucket=p->bucket>0?p->bucket:1,total=(p->count+bucket-1)/bucket;
        double step=(double)w/total,part=step/p->groups;
        for(int b=0;b<total;b++){
            /* Anchor buckets to the latest day, as in Token Monitor. */
            int end=p->count-(total-1-b)*bucket,start=end-bucket;if(start<0)start=0;
            for(int k=0;k<p->groups;k++){
                double open=-1,close=-1,high=-1,low=2;
                for(int i=start;i<end;i++){double v=p->values[k][i];if(v<0)continue;if(open<0)open=v;close=v;if(v>high)high=v;if(v<low)low=v;}
                if(open<0)continue;
                int x=a.x1+(int)lround(b*step+(k+.5)*part),bw=(int)floor(part*.65);if(bw<1)bw=1;
                int yy=a.y2-(int)lround(high*(h-1)),yb=a.y2-(int)lround(low*(h-1));
                int top=a.y2-(int)lround(fmax(open,close)*(h-1)),bottom=a.y2-(int)lround(fmin(open,close)*(h-1));
                dense_box(&clip,x,yy,1,yb-yy+1,p->colors[k],0,p->opacity,0);
                dense_box(&clip,x-bw/2,top,bw,bottom-top+1,p->colors[k],0,close<open?p->opacity*2/3:p->opacity,0);
            }
        }
    }
}
static lv_obj_t *dense_create(lv_obj_t *screen,const cJSON *n,int x,int y,int w,int h,double scale){
    DensePlot *p=calloc(1,sizeof(*p));if(!p)return NULL;dense_load(p,n,scale);
    lv_obj_t *obj=lv_obj_create(screen);lv_obj_remove_style_all(obj);lv_obj_clear_flag(obj,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(obj,x,y);lv_obj_set_size(obj,w>0?w:1,h>0?h:1);lv_obj_set_user_data(obj,p);
    lv_obj_add_event_cb(obj,dense_event,LV_EVENT_ALL,p);return obj;
}
