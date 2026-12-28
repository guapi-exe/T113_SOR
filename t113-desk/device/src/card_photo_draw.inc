/* Card backdrops are decoded and shaded once per presentation size. Draw into
 * the existing LVGL strip, clipping both the invalidated rectangle and corners. */
static void photo_drop(CardPhoto *p){
    free(p->pixels);free(p->cols);memset(p,0,sizeof(*p));
}
static size_t photo_bytes(const Renderer *r){
    size_t used=0;for(int i=0;i<PHOTO_SLOTS;i++)used+=r->photos[i].bytes;return used;
}
static void photo_trim(Renderer *r,int all){
    for(int i=0;i<PHOTO_SLOTS;i++)if(all||!r->photos[i].refs)photo_drop(r->photos+i);
}
static void photo_draw(lv_event_t *event){
    CardPhoto *p=lv_event_get_user_data(event);
    if(lv_event_get_code(event)==LV_EVENT_DELETE){if(p->refs)p->refs--;return;}
    if(lv_event_get_code(event)!=LV_EVENT_DRAW_MAIN||!p->pixels)return;
    lv_obj_t *obj=lv_event_get_target(event);lv_area_t box,part,clip;
    lv_obj_get_coords(obj,&box);lv_disp_draw_buf_t *buf=lv_disp_get_draw_buf(lv_obj_get_disp(obj));
    if(!buf||!buf->buf_act||lv_area_get_width(&box)!=p->wide||lv_area_get_height(&box)!=p->tall||
       !_lv_area_intersect(&part,&box,lv_event_get_param(event))||!_lv_area_intersect(&clip,&part,&buf->area))return;
    int pitch=lv_area_get_width(&buf->area);
    for(int y=clip.y1;y<=clip.y2;y++){
        int row=y-box.y1,edge=row<p->tall-1-row?row:p->tall-1-row,inset=0;
        if(edge<p->radius){int v=p->radius-edge;inset=p->radius-(int)sqrt((double)p->radius*p->radius-v*v);}
        int x0=clip.x1>box.x1+inset?clip.x1:box.x1+inset;
        int x1=clip.x2<box.x2-inset?clip.x2:box.x2-inset;
        if(x1<x0)continue;
        lv_color_t *to=(lv_color_t*)buf->buf_act+(size_t)(y-buf->area.y1)*pitch+x0-buf->area.x1;
        const uint16_t *src=p->pixels+(row*p->h/p->tall)*p->w,*cols=p->cols+x0-box.x1;
        for(int i=0;i<=x1-x0;i++)to[i].full=src[cols[i]];
    }
}

static void photo_attach(Desk *d,Renderer *r,lv_obj_t *obj,const cJSON *n,lv_color_t base,int wide,int tall,int radius){
    const char *id=dj_str(n,"cardPhoto",""),*owner=dj_str(n,"cardOwner","");
    DeskCard *card=desk_find(d,owner);char key[128];CardPhoto *p=NULL;
    if(!obj||!card||!card->builtin||strlen(id)!=64||strcmp(dj_str(card->settings,"dscBackground",""),id)||
       wide<1||tall<1||wide>4096||tall>4096)return;
    int shade=(int)fmax(30,fmin(90,dj_num(n,"cardShade",64)));
    radius=(int)fmax(0,fmin(radius,fmin(wide,tall)/2));
    snprintf(key,sizeof(key),"%.64s:%u:%d:%d:%d:%d",id,(unsigned)base.full,shade,wide,tall,radius);
    for(int i=0;i<PHOTO_SLOTS;i++)if(!strcmp(key,r->photos[i].key)){p=r->photos+i;break;}
    if(!p){
        int longest=wide>tall?wide:tall,cap=(wide==r->width&&tall==r->height)?576:384;
        int w=longest<=cap?wide:(wide*cap+longest-1)/longest;
        int h=longest<=cap?tall:(tall*cap+longest-1)/longest;
        size_t bytes=(size_t)(w*h+wide)*sizeof(uint16_t);
        for(;;){
            CardPhoto *old=NULL;
            for(int i=0;i<PHOTO_SLOTS;i++){
                CardPhoto *item=r->photos+i;
                if(!item->pixels)p=item;
                else if(!item->refs&&(!old||item->last_use<old->last_use))old=item;
            }
            if(p&&photo_bytes(r)+bytes<=PHOTO_LIMIT)break;
            if(!old)return;
            photo_drop(old);
        }
        size_t size=0;unsigned char *jpg=desk_card_photo(d,owner,id,&size);if(!jpg)return;
        p->pixels=desk_cover_decode(jpg,size,w,h);free(jpg);if(!p->pixels)return;
        p->cols=malloc((size_t)wide*sizeof(uint16_t));if(!p->cols){photo_drop(p);return;}
        for(int x=0;x<wide;x++)p->cols[x]=(uint16_t)(x*w/wide);
        unsigned b=base.full,t=(unsigned)shade,inv=100-t;
        for(int i=0;i<w*h;i++){
            unsigned a=p->pixels[i],red=((a>>11)*inv+(b>>11)*t+50)/100;
            unsigned green=(((a>>5)&63)*inv+((b>>5)&63)*t+50)/100;
            unsigned blue=((a&31)*inv+(b&31)*t+50)/100;
            p->pixels[i]=(uint16_t)((red<<11)|(green<<5)|blue);
        }
        strcpy(p->key,key);p->w=w;p->h=h;p->wide=wide;p->tall=tall;p->radius=radius;p->bytes=bytes;r->photo_decodes++;
    }
    p->last_use=desk_millis();
    if(lv_obj_add_event_cb(obj,photo_draw,LV_EVENT_ALL,p))p->refs++;
}
