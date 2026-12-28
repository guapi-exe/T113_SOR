/* Included by renderer.c. The normal LVGL label owns all settled frames.
 * Only a changing single line temporarily needs this small glyph run. */
struct DigitRoll {
    Renderer *renderer;
    lv_obj_t *label;
    uint64_t start;
    char target[DIGIT_BYTES],pending[DIGIT_BYTES];
    DigitPlan plan;
    uint32_t a[DIGIT_GLYPHS+1],b[DIGIT_GLYPHS+1];
    int16_t from[DIGIT_GLYPHS],to[DIGIT_GLYPHS];
    int left,right,top,travel,offset,width,clock_face,forward;
};
static int digit_layout(const char *text,uint32_t *glyph,int16_t *x,const lv_font_t *font,int width,int align){
    uint32_t off=0;int n=0,pixels=0;
    while(text[off]){
        if(n==DIGIT_GLYPHS||text[off]=='\n'||text[off]=='\r'||text[off]=='\t')return 0;
        glyph[n++]=_lv_txt_encoded_next(text,&off);
    }
    glyph[n]=0;
    for(int i=0;i<n;i++){
        x[i]=(int16_t)pixels;
        pixels+=lv_font_get_glyph_width(font,glyph[i],glyph[i+1]);
    }
    if(!pixels||pixels>width)return 0;
    int pad=align==LV_TEXT_ALIGN_CENTER?(width-pixels)/2:align==LV_TEXT_ALIGN_RIGHT?width-pixels:0;
    for(int i=0;i<n;i++)x[i]+=(int16_t)pad;
    return 1;
}
static int digit_prepare(DigitRoll *v,const char *old,const char *next){
    const lv_font_t *font=lv_obj_get_style_text_font(v->label,LV_PART_MAIN);
    int align=lv_obj_get_style_text_align(v->label,LV_PART_MAIN);
    if(!digit_layout(old,v->a,v->from,font,v->width,align)||!digit_layout(next,v->b,v->to,font,v->width,align)||
       !digit_plan(&v->plan,v->a,v->b,v->clock_face,v->forward))return 0;
    v->left=v->width;v->right=0;
    /* Roll the ink plus a little breathing room, not the whole line box
     * (CJK fonts often reserve a large ascender and descender). */
    v->top=0;v->travel=font->line_height;v->offset=0;
    int lo=font->line_height,hi=0;
    for(int k=0;k<v->plan.count;k++){
        DigitSlot s=v->plan.slot[k];if(!s.dir)continue;
        uint32_t glyphs[2]={s.was<0?0:v->a[s.was],s.now<0?0:v->b[s.now]};
        for(int t=0;t<2;t++){
            lv_font_glyph_dsc_t g;
            if(!glyphs[t]||!lv_font_get_glyph_dsc(font,&g,glyphs[t],0))continue;
            int bottom=font->line_height-font->base_line-g.ofs_y;
            lo=LV_MIN(lo,bottom-g.box_h);hi=LV_MAX(hi,bottom);
        }
    }
    if(hi>lo){
        int pad=LV_MAX(1,(hi-lo)/12);
        v->top=LV_MAX(0,lo-pad);v->travel=LV_MIN(font->line_height,hi+pad)-v->top;
        if(v->travel<1)return 0;
    }
    for(int k=0;k<v->plan.count;k++){
        DigitSlot s=v->plan.slot[k];
        int x=s.was<0?v->to[s.now]:v->from[s.was];
        int y=s.now<0?x:v->to[s.now];
        if(!s.dir&&x==y)continue;
        v->left=LV_MIN(v->left,LV_MIN(x,y));v->right=LV_MAX(v->right,LV_MAX(x,y));
    }
    v->left=LV_MAX(0,v->left-v->travel/6-2);
    v->right=LV_MIN(v->width-1,v->right+font->line_height+2);
    strcpy(v->target,next);v->start=UINT64_MAX;return 1;
}
static void digit_remove(DigitRoll *v){
    DigitBank *bank=&v->renderer->digits;
    for(int i=0;i<bank->count;i++)if(bank->slots[i]==v){
        bank->slots[i]=bank->slots[--bank->count];break;
    }
    free(v);
}
static void digit_draw(lv_event_t *e){
    DigitRoll *v=lv_event_get_user_data(e);
    if(lv_event_get_code(e)==LV_EVENT_DELETE){digit_remove(v);return;}
    if(lv_event_get_code(e)!=LV_EVENT_DRAW_MAIN)return;
    lv_area_t box,mask;lv_obj_get_coords(v->label,&box);
    if(!_lv_area_intersect(&mask,&box,lv_event_get_param(e)))return;
    lv_draw_label_dsc_t dsc;lv_draw_label_dsc_init(&dsc);
    lv_obj_init_draw_label_dsc(v->label,LV_PART_MAIN,&dsc);
    if(dsc.opa<=LV_OPA_MIN)return;
    lv_area_t strip=mask;
    strip.y1=LV_MAX(strip.y1,box.y1+v->top);
    strip.y2=LV_MIN(strip.y2,box.y1+v->top+v->travel-1);
    float phase=(float)v->offset/v->travel;
    lv_opa_t departing=(lv_opa_t)(dsc.opa*(1-.45f*phase*phase));
    lv_opa_t arriving=(lv_opa_t)(dsc.opa*(1-.45f*(1-phase)*(1-phase)));
    for(int i=0;i<v->plan.count;i++){
        DigitSlot s=v->plan.slot[i];
        int from=s.was<0?v->to[s.now]:v->from[s.was];
        int to=s.now<0?from:v->to[s.now];
        /* Anchor an extra leading place to its nearest paired column. */
        if(s.was<0||s.now<0){
            for(int k=i+1;k<v->plan.count;k++){
                DigitSlot next=v->plan.slot[k];
                if(next.was<0||next.now<0)continue;
                int shift=v->from[next.was]-v->to[next.now];
                if(s.was<0)from+=shift;else to-=shift;
                break;
            }
        }
        lv_point_t pos;
        pos.x=box.x1+from+(int)lroundf((float)(to-from)*v->offset/v->travel);
        if(pos.x+dsc.font->line_height<mask.x1||pos.x-dsc.font->line_height/3>mask.x2)continue;
        if(s.dir&&strip.y1>strip.y2)continue;
        if(s.was>=0){
            pos.y=box.y1-s.dir*v->offset;
            lv_draw_letter(&pos,s.dir?&strip:&mask,dsc.font,v->a[s.was],dsc.color,s.dir?departing:dsc.opa,dsc.blend_mode);
        }
        if(s.dir&&s.now>=0&&v->offset){
            pos.y=box.y1+s.dir*(v->travel-v->offset);
            lv_draw_letter(&pos,&strip,dsc.font,v->b[s.now],dsc.color,arriving,dsc.blend_mode);
        }
    }
}
static void digit_finish(DigitRoll *v,const char *text){
    lv_obj_remove_event_cb_with_user_data(v->label,digit_draw,v);
    lv_label_set_text(v->label,text);digit_remove(v);
}
/* Do not chase hundredths or keyboard input with long-running tweens. */
static int digit_watch_fraction(Desk *d,const char *watch){
    int index=atoi(watch+12);
    const cJSON *nodes=dj_get(d->frame,"nodes");
    for(const cJSON *n=nodes?nodes->child:NULL;n;n=n->next){
        const char *point=strstr(dj_str(n,"id",""),"watch-digit-");
        if(point&&!strcmp(dj_str(n,"text",""),"."))return index>atoi(point+12);
    }
    return index>5;
}
static int digit_eligible(Desk *d,Renderer *r,const char *id,const char *text){
    return r->motion_style!=2&&r->plots.carry_allowed&&!r->staging&&!d->settings_ui&&!d->pocket&&!d->screen_terminal&&
        d->display.state==DESK_DISPLAY_ACTIVE&&!d->home.panel&&!d->clock_notice_visible&&
        *id&&strpbrk(text,"0123456789")&&strlen(text)<DIGIT_BYTES&&!strstr(id,"password")&&
        !strstr(id,"pair-code")&&!strstr(id,"editor")&&!strstr(id,"keyboard")&&!strstr(id,"text-input")&&strcmp(id,"input");
}
static void digit_update(Desk *d,Renderer *r,lv_obj_t *label,const cJSON *node,int width,const char *prior){
    const char *id=dj_str(node,"id",""),*text=dj_str(node,"text","");
    DigitBank *bank=&r->digits;DigitRoll *v=NULL;
    for(int i=0;i<bank->count;i++)if(bank->slots[i]->label==label){v=bank->slots[i];break;}
    const char *watch=strstr(id,"watch-digit-");
    int ok=width>0&&digit_eligible(d,r,id,text)&&(!watch||!digit_watch_fraction(d,watch));
    if(v){
        if(!ok){digit_finish(v,text);return;}
        /* One pending target, never an accumulating queue. */
        if(strcmp(v->target,text))strcpy(v->pending,text);else v->pending[0]=0;
        return;
    }
    const char *old=prior?prior:lv_label_get_text(label);
    if(ok&&bank->count<DIGIT_LIMIT&&old&&strcmp(old,text)&&strlen(old)<DIGIT_BYTES){
        v=calloc(1,sizeof(*v));
        if(v){
            v->renderer=r;v->label=label;v->width=width;
            v->clock_face=strstr(id,"time")!=NULL&&!strstr(id,"timer");v->forward=watch!=NULL;
            if(digit_prepare(v,old,text)&&lv_obj_add_event_cb(label,digit_draw,LV_EVENT_ALL,v)){
                lv_label_set_text_static(label,"");
                if(!bank->count)bank->next=0;
                bank->slots[bank->count++]=v;return;
            }
            free(v);
        }
    }
    lv_label_set_text(label,text);
}
static void digit_settle(DigitBank *bank,lv_obj_t *parent){
    for(int i=bank->count-1;i>=0;i--){
        DigitRoll *v=bank->slots[i];
        if(!parent||lv_obj_get_parent(v->label)==parent)digit_finish(v,*v->pending?v->pending:v->target);
    }
}
/* Reuse the previous scene only when a sensor/widget change rebuilt the
 * same page. First load, navigation, rotation and editing stay immediate. */
static const char *digit_previous(Desk *d,Renderer *r,const cJSON *node){
    const char *id=dj_str(node,"id","");
    if(!digit_eligible(d,r,id,dj_str(node,"text","")))return NULL;
    const cJSON *nodes=dj_get(r->previous_scene,"nodes");
    for(const cJSON *n=nodes?nodes->child:NULL;n;n=n->next)
        if(!strcmp(id,dj_str(n,"id",""))&&dj_num(n,"fontSize",20)==dj_num(node,"fontSize",20))return dj_str(n,"text",NULL);
    return NULL;
}
static int digit_advance(DigitBank *bank,uint64_t sample,int hz,int synced,int style){
    if(!bank->count||sample<bank->next)return 0;
    int painted=0;
    for(int i=bank->count-1;i>=0;i--){
        DigitRoll *v=bank->slots[i];
        if(v->start>=sample)continue;
        float u=(float)(sample-v->start)/motion_adjust_ms(DIGIT_MS,style,0);
        if(u>=1){
            painted=1;
            if(!*v->pending||!digit_prepare(v,v->target,v->pending)){
                digit_finish(v,*v->pending?v->pending:v->target);continue;
            }
            v->pending[0]=0;v->start=sample;lv_obj_invalidate(v->label);continue;
        }
        int off=(int)lroundf(v->travel*u*u*(3-2*u));
        if(off==v->offset)continue;
        v->offset=off;
        lv_area_t area;lv_obj_get_coords(v->label,&area);
        area.x2=area.x1+v->right;area.x1+=v->left;
        area.y2=LV_MIN(area.y2,area.y1+lv_obj_get_style_text_font(v->label,LV_PART_MAIN)->line_height-1);
        lv_obj_invalidate_area(v->label,&area);painted=1;
    }
    bank->next=motion_data_next(bank->start,sample,hz,synced);
    return painted;
}
