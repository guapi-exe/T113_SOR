/* Fixed size, decoded RGB565 only. No path or URL is accepted by a scene. */
static void avatar_delete(lv_event_t *e){
    lv_img_dsc_t *image=lv_event_get_user_data(e);
    lv_img_cache_invalidate_src(image);lv_img_buf_free(image);
}
static void avatar_create(lv_obj_t *screen,const cJSON *n,int x,int y,int w,int h,int opacity){
    const cJSON *parts=dj_get(n,"palette");
    int side=w<h?w:h;if(side<1||side>4096||cJSON_GetArraySize(parts)!=4)return;
    lv_img_dsc_t *image=lv_img_buf_alloc(64,64,LV_IMG_CF_TRUE_COLOR_ALPHA);if(!image)return;
    for(int part=0;part<4;part++){
        const cJSON *row=cJSON_GetArrayItem(parts,part);
        if(!cJSON_IsString(row)||strlen(row->valuestring)!=4096){lv_img_buf_free(image);return;}
        const char *p=row->valuestring;
        for(int i=0;i<1024;i++){
            int px=i%64,py=part*16+i/64;unsigned rgb=0;
            for(int k=0;k<4;k++){
                unsigned v=(unsigned char)*p++;
                rgb=(rgb<<4)|(v<='9'?v-'0':(v|32)-'a'+10);
            }
            int dx=2*px-63,dy=2*py-63,edge=4096-dx*dx-dy*dy;
            lv_img_buf_set_px_color(image,px,py,lv_color_make((rgb>>11)*255/31,((rgb>>5)&63)*255/63,(rgb&31)*255/31));
            lv_img_buf_set_px_alpha(image,px,py,edge<=-128?0:edge>=127?255:edge+128);
        }
    }
    lv_obj_t *obj=lv_img_create(screen);
    lv_obj_add_event_cb(obj,avatar_delete,LV_EVENT_DELETE,image);
    lv_img_set_src(obj,image);lv_img_set_size_mode(obj,LV_IMG_SIZE_MODE_REAL);
    lv_img_set_antialias(obj,1);lv_img_set_zoom(obj,(uint16_t)(side*4));
    lv_obj_set_style_img_opa(obj,opacity,0);lv_obj_set_pos(obj,x+(w-side)/2,y+(h-side)/2);
}
