/* A parked renderer has no widgets or font cache. Use the existing display
 * lock and UI slot 3, leaving VI and the waiting/photo surface intact. */
#include "cast_draw.inc"
enum { CAST_LAYER_ID=0x113e2, CAST_LAYER_LEGACY_ID=0x113e1, CAST_LAYER_Z=21 };
/* Only while holding the native display lock. The receiver's transparent
 * bounds layer uses the old numeric tag on UI 1, never on the menu slot. */
static int cast_panel_layer(const Backend *b,const struct disp_layer_config2 *l){
    if(!l->enable||l->channel!=1||l->layer_id!=3)return 0;
    if(l->info.id==CAST_LAYER_ID)return 1;
    if(l->info.zorder!=CAST_LAYER_Z||l->info.mode!=LAYER_MODE_BUFFER)return 0;
    const struct disp_rect *w=&l->info.screen_win;
    const struct disp_fb_info2 *fb=&l->info.fb;
    /* An interrupted UI 3 handoff was observed with just z and the old
     * menu origin left over. It blocks the slot and raises a DE error on
     * every scan. Never reclaim a foreign buffer or a drawable rectangle. */
    if(!l->info.id&&!w->width&&!w->height&&!fb->fd&&!fb->size[0].width&&!fb->size[0].height&&
       !fb->crop.width&&!fb->crop.height&&!w->y&&w->x==(b->width-CAST_PANEL_W)/2)return 1;
    if(l->info.id!=CAST_LAYER_LEGACY_ID||fb->format!=DISP_FORMAT_RGB_565)return 0;
    for(int n=2;n<=5;n++){
        unsigned h=cast_panel_height(n);
        if((w->width==CAST_PANEL_W&&w->height==h)||(w->height==CAST_PANEL_W&&w->width==h))return 1;
    }
    return 0;
}
static int cast_hide_layer(Backend *b){
    for(int i=0;i<=2;i++){
        struct disp_layer_config2 l={.channel=1,.layer_id=3};
        if(layer_config(b,DISP_LAYER_GET_CONFIG2,&l))return 0;
        if(!cast_panel_layer(b,&l))return 1;
        if(i==2)return 0;
        /* GET_CONFIG2 may include the fd of a retired buffer. Only send
         * the slot and disable bit. Check the live slot before release. */
        l=(struct disp_layer_config2){.channel=1,.layer_id=3};
        if(layer_config(b,DISP_LAYER_SET_CONFIG2,&l))return 0;
    }
    return 0;
}
static void cast_release(Buffer *panel){
    if(panel->map){munmap(panel->map,panel->bytes);close(panel->fd);}
    *panel=(Buffer){.fd=-1};
}
int desk_g2d_cast_menu(void *backend,const Desk *d){
    Backend *b=backend;
    if(!b||!b->active)return 0;
    if(!d||!d->cast_menu.rows){
        if(!cast_hide_layer(b))return 0;
        cast_release(&b->cast_panel);return 1;
    }
    struct disp_layer_config2 layer={.channel=1,.layer_id=3};
    if(layer_config(b,DISP_LAYER_GET_CONFIG2,&layer))return 0;
    if((layer.enable&&!cast_panel_layer(b,&layer))||b->player_valid||b->overlay_owned)return 0;
    int angle=d->cast_menu.angle,side=angle==90||angle==270;
    int h=cast_panel_height(d->cast_menu.rows),pw=side?h:CAST_PANEL_W,ph=side?CAST_PANEL_W:h;
    if(pw>b->width||ph>b->height)return 0;
    Buffer panel={.fd=-1};int ion=open("/dev/ion",O_RDWR|O_CLOEXEC);
    if(ion<0)return 0;
    int ok=allocate(ion,&panel,(size_t)pw*ph*2);close(ion);if(!ok)return 0;
    cast_draw_panel(panel.map,d);
    __sync_synchronize();
    layer=b->base;layer.layer_id=3;layer.enable=1;layer.info.id=CAST_LAYER_ID;
    layer.info.zorder=CAST_LAYER_Z;layer.info.screen_win=(struct disp_rect){(b->width-pw)/2,(b->height-ph)/2,pw,ph};
    layer.info.fb.fd=panel.fd;
    for(int i=0;i<3;i++)layer.info.fb.size[i]=(struct disp_rectsz){pw,ph};
    layer.info.fb.crop=(struct disp_rect64){0,0,(int64_t)pw<<32,(int64_t)ph<<32};
    if(layer_config(b,DISP_LAYER_SET_CONFIG2,&layer)){cast_release(&panel);return 0;}
    cast_release(&b->cast_panel);b->cast_panel=panel;return 1;
}
