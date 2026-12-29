/* Mobile JPEG frames use a separate, expiring credential, never the PC's
 * paired TLS key. This code runs on the serialized device event loop. */
/* USB forwards originate on loopback. Require a configured physical gadget as
 * well: a LAN client cannot request or redeem a guest code. */
static int cast_usb_peer(const Desk *d,const Client *c){
    struct sockaddr_in peer;
#ifdef _WIN32
    int len=sizeof(peer);
#else
    socklen_t len=sizeof(peer);
#endif
    return dj_bool(dj_get(d->data,"system"),"usbConnected",0)&&
           !getpeername(c->fd,(struct sockaddr *)&peer,&len)&&peer.sin_family==AF_INET&&
           (ntohl(peer.sin_addr.s_addr)>>24)==127;
}
static int cast_owner(const Desk *d,const Client *c){
    if(!*d->cast_session||strlen(c->auth)!=73||memcmp(c->auth,"DSC-Cast ",9))return 0;
    unsigned diff=0;
    for(int i=0;i<64;i++)diff|=(unsigned char)d->cast_session[i]^(unsigned char)c->auth[i+9];
    return !diff&&(!d->cast_usb_only||cast_usb_peer(d,c));
}
static int cast_ready(Desk *d){
    int ready=d->renderer&&!d->renderer_suspended;
    /* The current video owner alone may keep streaming on a parked UI. */
    if(d->cast_avc&&d->cast_sequence&&d->tv_backend&&!d->tv)ready=1;
    return !d->display.standby&&desk_tv_idle(d)&&d->home.enabled&&ready&&
        !strcmp(dj_str(d->settings,"mode","cards"),"cards")&&!d->clock_notice_visible&&
        !d->pocket&&!d->screen_terminal&&!d->settings_ui&&!d->printer_editor;
}
static int cast_allowed(Desk *d){
    return cast_ready(d)&&!desk_management_pairing_active();
}
#ifdef DSC_PHONE_VIDEO
#include "mobile_avc.inc"
static void cast_video_limits(cJSON *dst){
    cJSON_AddNumberToObject(dst,"videoMaxLongEdge",2048);
    cJSON_AddNumberToObject(dst,"videoMaxPixels",2048*1536);
    /* Max area for a 60 Hz attempt; the ACK loop may still reduce load. */
    cJSON_AddNumberToObject(dst,"videoFastPixels",2048*1024);
}
#endif
#include "mobile_touch.inc"
static void cast_route(Desk *d,Client *c){
    if(c->origin){error_response(c,403,"Paired app only");return;}
    int frame=!strcmp(c->path,"/v1/cast/frame"),stop=!strcmp(c->path,"/v1/cast/stop");
    size_t length=c->expected-c->header;
    uint64_t now=desk_millis();
    if(*d->cast_session&&now>=d->cast_deadline)desk_cast_end(d);
    if(!strcmp(c->path,"/v1/cast/touch")){touch_start(d,c);return;}
    if(!strncmp(c->path,"/v1/cast/usb/",13)){
        if(!cast_usb_peer(d,c)){error_response(c,403,"USB required");return;}
        if(strcmp(c->method,"POST")||!c->json_body||length>512){error_response(c,400,"Expected small JSON request");return;}
        if(!cast_ready(d)||d->tv||d->headless||*d->cast_session){error_response(c,409,"Return to cards mode first");return;}
        cJSON *body=dj_parse(c->input+c->header);
        if(!cJSON_IsObject(body)){cJSON_Delete(body);error_response(c,400,"Expected object");return;}
        int status=200;
        cJSON *result=desk_usb_cast_pair(d,c->path+13,body,&status);
        cJSON_Delete(body);response(c,status,result);return;
    }
#ifdef DSC_PHONE_VIDEO
    if(!strcmp(c->path,"/v1/cast/avc")){avc_start(d,c,CAST_AVC);return;}
    if(!strcmp(c->path,"/v1/cast/hevc")){avc_start(d,c,CAST_HEVC);return;}
#endif
    if(frame){
        if(!cast_owner(d,c)){error_response(c,401,"Expired cast");return;}
        if(strcmp(c->method,"POST")||!c->jpeg||length<32||length>196608||!c->sequence){error_response(c,400,"Expected a bounded JPEG frame");return;}
        if(d->cast_avc||!cast_allowed(d)||c->sequence<=d->cast_sequence){error_response(c,409,"Display busy or late frame");return;}
        if(!d->cast_sequence){
            if(d->home.pressed||d->orientation_contact){error_response(c,409,"Display busy");return;}
            desk_renderer_interrupt(d);
        }
        if(!desk_cast_picture(d,(const unsigned char *)c->input+c->header,length)){error_response(c,400,"Invalid frame");return;}
        if(!d->cast_sequence)desk_providers_pause(d);
        /* Keep the last bounded compressed frame for a gravity change while
         * the phone is idle. No permanent decoded canvas. */
        unsigned char *saved=realloc(d->cast_jpeg,length);
        if(saved){d->cast_jpeg=saved;memcpy(saved,c->input+c->header,length);}
        d->cast_jpeg_bytes=saved?length:0;d->cast_angle=desk_rotation(d);
        d->cast_sequence=c->sequence;d->cast_deadline=desk_millis()+6000;
        desk_display_input_at(d,desk_millis(),time(NULL));
    }else{
        if(!(stop&&cast_owner(d,c))&&!authorized(d,c)){error_response(c,401,"Pair first");return;}
        const char *key=!strncmp(c->auth,"Bearer ",7)?desk_cast_touch_key(c->auth+7):NULL;
        if(!strcmp(c->method,"POST")&&stop){
            if(*d->cast_touch.key&&!cast_owner(d,c)&&(!key||memcmp(key,d->cast_touch.key,64))){
                error_response(c,403,"Different cast owner");return;
            }
            desk_cast_end(d);
        }
        else if(!strcmp(c->method,"POST")&&!strcmp(c->path,"/v1/cast/start")){
            if(length>512){error_response(c,400,"Invalid cast options");return;}
            cJSON *options=length?dj_parse(c->input+c->header):NULL;
            if(length&&!cJSON_IsObject(options)){cJSON_Delete(options);error_response(c,400,"Expected cast options");return;}
            int touch=dj_bool(options,"touch",0);cJSON_Delete(options);
            if(touch&&!key){error_response(c,403,"Pair for touch first");return;}
            if(touch&&!desk_touch_connected(d)){error_response(c,409,"No touchscreen");return;}
            if(!cast_allowed(d)){error_response(c,409,"Display busy");return;}
            /* Only a paired start may take over a completely idle receiver.
             * End discovery and invalidate its QR key before issuing a grant. */
            if(d->tv){
                char ignored[DESK_ERR];desk_tv_close(d);
                if(!d->tv)desk_render(d,ignored);
            }
            if(!desk_cast_begin(d)){error_response(c,409,"Display busy");return;}
            if(touch)memcpy(d->cast_touch.key,key,65);
            cJSON *r=cJSON_CreateObject();cJSON_AddStringToObject(r,"session",d->cast_session);
            cJSON_AddBoolToObject(r,"touch",touch);
#ifdef DSC_PHONE_VIDEO
            if(!d->headless){
                cast_video_limits(r);
                cJSON_AddBoolToObject(r,"h264",1);
                cJSON_AddBoolToObject(r,"h265",video_hevc_available());
            }
#endif
            cJSON_AddStringToObject(r,"deviceId",desk_management_id());response(c,200,r);return;
        }else if(strcmp(c->method,"GET")||strcmp(c->path,"/v1/cast")){error_response(c,404,"Unknown cast operation");return;}
    }
    cJSON *v=cJSON_CreateObject();
    int presented=d->cast_sequence!=0&&(!d->cast_avc||d->cast_touch.viewport.source_w>0);
    cJSON_AddBoolToObject(v,"active",presented);
    if(*d->cast_session)cJSON_AddBoolToObject(v,"usbOnly",d->cast_usb_only);
    cJSON_AddBoolToObject(v,"menuOpen",d->cast_sequence&&d->cast_menu.rows);
    cJSON_AddBoolToObject(v,"mediaBusy",d->tv&&!desk_tv_idle(d));
    cJSON_AddNumberToObject(v,"touchVersion",1);
    cJSON_AddBoolToObject(v,"touchAvailable",desk_touch_connected(d));
    cJSON_AddBoolToObject(v,"touchActive",d->cast_touch.connected&&presented);
    if(!strncmp(c->auth,"Bearer ",7)){
        const char *mine=desk_cast_touch_key(c->auth+7);
        cJSON_AddBoolToObject(v,"touchPaired",mine!=NULL);
        cJSON_AddBoolToObject(v,"touchOther",*d->cast_touch.key&&(!mine||memcmp(mine,d->cast_touch.key,64)));
    }
    cJSON_AddBoolToObject(v,"pending",*d->cast_session&&!presented);
    cJSON_AddNumberToObject(v,"sequence",d->cast_sequence);
    if(d->cast_sequence)cJSON_AddNumberToObject(v,"displayDegrees",d->cast_angle);
    cJSON_AddBoolToObject(v,"available",cast_allowed(d)&&!*d->cast_session);
#ifdef DSC_PHONE_VIDEO
    cJSON_AddBoolToObject(v,"h264",!d->headless);
    cJSON_AddBoolToObject(v,"h265",!d->headless&&video_hevc_available());
    if(!d->headless)cast_video_limits(v);
    if(d->cast_avc){
        cJSON_AddNumberToObject(v,"videoWidth",d->cast_touch.viewport.source_w);
        cJSON_AddNumberToObject(v,"videoHeight",d->cast_touch.viewport.source_h);
        const DscWfdProjection *p=&d->cast_touch.viewport.shown;
        cJSON_AddNumberToObject(v,"activeWidth",p->width-2*p->trim);
        cJSON_AddNumberToObject(v,"activeHeight",p->height-2*p->trim_y);
        cJSON_AddNumberToObject(v,"windowWidth",p->w);
        cJSON_AddNumberToObject(v,"windowHeight",p->h);
        cJSON_AddNumberToObject(v,"viewMode",video_phone_view());
        cJSON_AddBoolToObject(v,"followDisplay",!d->cast_turn);
        cJSON_AddBoolToObject(v,"desktopParked",d->tv_backend!=NULL);
        cJSON_AddNumberToObject(v,"presented",d->cast_presented);
        cJSON_AddNumberToObject(v,"recoveries",d->cast_recoveries);
        cJSON_AddNumberToObject(v,"rotationBackend",video_rotation_backend());
    }
#endif
    cJSON_AddStringToObject(v,"codec",d->cast_avc==CAST_HEVC?"h265":d->cast_avc?"h264":d->cast_sequence?"jpeg":"");
    response(c,200,v);
}
