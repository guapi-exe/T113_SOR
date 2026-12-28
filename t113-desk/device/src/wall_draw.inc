/* Decode the home wallpaper once per image, tone or aspect. Paint only the
 * invalidated part of an LVGL strip. No per-frame JPEG work, scaling buffer,
 * or full 2048x1536 allocation. Theme labels have stronger shading at edges. */
static void wall_release(Renderer *r){
    free(r->wall_pixels);r->wall_pixels=NULL;r->wall_key[0]=0;
}
static void wall_paint(lv_event_t *event){
    Renderer *r=lv_event_get_user_data(event);
    if(!r->wall_pixels)return;
    lv_obj_t *obj=lv_event_get_target(event);lv_area_t box,part,clip;lv_obj_get_coords(obj,&box);
    lv_disp_draw_buf_t *buf=lv_disp_get_draw_buf(lv_obj_get_disp(obj));
    if(!buf||!buf->buf_act||!_lv_area_intersect(&part,&box,lv_event_get_param(event))||!_lv_area_intersect(&clip,&part,&buf->area))return;
    const int pitch=lv_area_get_width(&buf->area),height=lv_area_get_height(&box),span=lv_area_get_width(&clip);
    const uint16_t *xmap=r->wall_x+clip.x1-box.x1;int last=-1;
    if(height<1||lv_area_get_width(&box)!=r->wall_width)return;
    for(int y=clip.y1;y<=clip.y2;y++){
        lv_color_t *to=(lv_color_t*)buf->buf_act+(size_t)(y-buf->area.y1)*pitch+(clip.x1-buf->area.x1);
        int sy=(y-box.y1)*r->wall_h/height;
        if(last==sy){memcpy(to,to-pitch,(size_t)span*sizeof(*to));continue;}
        const uint16_t *row=r->wall_pixels+sy*r->wall_w;
        for(int x=0;x<span;x++)to[x].full=row[xmap[x]];
        last=sy;
    }
}
static void wall_attach(Desk *d,Renderer *r,lv_obj_t *screen,const cJSON *scene){
    const char *id=desk_wall_id(d->settings);
    if(!*id||r->width>4096||r->width<1||r->height<1){wall_release(r);return;}
    const char *bg=dj_str(scene,"background","#1A1A1D");
    int shade=(int)dj_num(dj_get(d->settings,"appearance"),"shade",48);
    char key[128];snprintf(key,sizeof(key),"%.64s:%.7s:%d:%d:%d",id,bg,shade,r->width,r->height);
    if(strcmp(key,r->wall_key)){
        wall_release(r);
        size_t n;unsigned char *jpg=desk_wall_load(d,id,&n);if(!jpg)return;
        int max=r->width>r->height?r->width:r->height;
        int w=r->wall_w=(r->width*768+max-1)/max,h=r->wall_h=(r->height*768+max-1)/max;
        r->wall_pixels=desk_cover_decode(jpg,n,w,h);free(jpg);if(!r->wall_pixels)return;
        r->wall_width=r->width;
        for(int x=0;x<r->width;x++)r->wall_x[x]=(uint16_t)(x*w/r->width);
        unsigned base=color(bg).full;
        for(int y=0;y<h;y++){
            int dist=(y<h-y?y:h-y)*100/h;
            int fade=dist<23?(23-dist)*90/23:0;
            unsigned t=shade+(100-shade)*fade/100,inv=100-t;
            for(int x=0;x<w;x++){
                uint16_t *p=&r->wall_pixels[y*w+x];unsigned a=*p;
                unsigned red=(((a>>11)*inv+(base>>11)*t+50)/100);
                unsigned green=((((a>>5)&63)*inv+((base>>5)&63)*t+50)/100);
                unsigned blue=(((a&31)*inv+(base&31)*t+50)/100);
                *p=(uint16_t)((red<<11)|(green<<5)|blue);
            }
        }
        strcpy(r->wall_key,key);r->wall_decodes++;
    }
    lv_obj_t *layer=lv_obj_create(screen);lv_obj_remove_style_all(layer);
    lv_obj_clear_flag(layer,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(layer,r->width,r->height);lv_obj_add_event_cb(layer,wall_paint,LV_EVENT_DRAW_MAIN,r);
}
