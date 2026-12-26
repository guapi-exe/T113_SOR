/* QR joins Wi-Fi only. A lease, DSC authentication, and playback are different states. */
static int ui_direct_busy(const Desk *d){
    DirectPhase phase=d->direct.phase;
    return phase==DIRECT_STARTING||phase==DIRECT_READY||phase==DIRECT_STOPPING;
}
static int ui_direct_stage(const DeskDirect *p,uint64_t now){
    if(p->phase!=DIRECT_READY)return 0;
    if(p->desktop_verified)return 3;
    if(p->app_verified)return 2;
    for(int i=0;i<DIRECT_POOL;i++)if(p->leases[i].bound&&p->leases[i].until>now)return 1;
    return 0;
}
static void ui_direct_choices(SettingsCanvas *v,int ready,int stage){
    const char *ids[]={"direct-desktop","direct-mobile","direct-tv"};
    const char *icons[]={"monitor","copy","circle-play"};
    const char *titles[]={"无线副屏","手机投屏","媒体投屏"};
    const char *hints[]={stage==3?"切换到扩展桌面":"在电脑端检测并连接","返回桌面，等待手机分享","用播放器发送视频或照片"};
    int count=desk_tv_supported()?3:2,portrait=v->height>1000;
    int width=(968-16*(count-1))/count;
    for(int i=0;i<count;i++){
        Box box=portrait?(Box){28,920+126*i,968,112}:(Box){28+(width+16)*i,560,width,178};
        rect(&v->c,box,18,v->panel);
        int x=box.x+22,y=box.y;
        svg_icon(&v->c,icons[i],(Box){x,y+(portrait?37:22),38,38},v->fg);
        if(ready)svg_icon(&v->c,"chevron-right",(Box){box.x+box.w-46,y+(portrait?42:27),25,25},v->muted);
        if(portrait)x+=64;
        int w=box.x+box.w-x-(portrait?56:14);
        ui_text(v,ready?ids[i]:NULL,(Box){x,y+(portrait?13:75),w,44},titles[i],portrait?27:24,v->fg);
        ui_text(v,NULL,(Box){x,y+(portrait?59:120),w,36},ready?hints[i]:(const char *[]){"扩展 Windows 桌面","分享手机画面","接收 DLNA 媒体"}[i],portrait?21:18,v->muted);
        if(ready)ui_hit(v,ids[i],box);
    }
}
static void ui_direct_panel(Desk *d,SettingsCanvas *v){
    const DeskDirect *p=&d->direct;SettingsUI *u=d->settings_ui;
    int ready=p->phase==DIRECT_READY,starting=p->phase==DIRECT_STARTING,stopping=p->phase==DIRECT_STOPPING;
    int portrait=v->height>1000,top=portrait?92:84,h=portrait?714:390;
    uint64_t now=desk_millis();int stage=ui_direct_stage(p,now);
    u->direct_stage=stage;
    rect(&v->c,(Box){28,top,968,h},20,v->panel);
    if(!ready){
        u->reveal_until=0;u->direct_hint=0;
        int y=top+(h-310)/2;
        const char *title=starting?"正在建立直连网络":stopping?"正在关闭直连":p->phase==DIRECT_FAILED?"未能建立直连":"让设备直接连接这块屏幕";
        const char *info=starting?"网络建好后，这里会显示连接二维码和密码。":stopping?"正在恢复原来的网络设置。":*p->message?p->message:"无需路由器。电脑或手机加入临时 Wi-Fi 即可使用。";
        svg_icon(&v->c,p->phase==DIRECT_FAILED?"info":"wifi",(Box){476,y+2,72,72},v->fg);
        ui_label(&v->c,"direct-status",(Box){44,y+86,936,62},title,portrait?37:32,v->fg,"center");
        ui_label(&v->c,"direct-description",(Box){44,y+151,936,54},info,portrait?24:21,v->muted,"center");
        if(!stopping)ui_button(v,starting?"direct-stop":"direct-start",(Box){362,y+230,300,66},starting?"取消":p->phase==DIRECT_FAILED?"重新开启":"开启直连",!starting);
    }else{
        if(stage==3)u->direct_hint=0;
        const char *status=stage>=2?"DSC 已验证":stage==1?"已分配网络地址":"等待设备加入";
        const char *tip=stage==3?"电脑已完成验证，可以切换到无线副屏。":stage==2?"应用已完成验证，选择下方用途继续。":stage==1?"在 DSC 中点「检测并连接」，或选择媒体投屏。":"加入此 Wi-Fi，提示无法上网时选择保持连接。";
        int q=portrait?320:246,qx=portrait?(1024-q)/2:710,qy=portrait?top+24:top+43;
        int y=portrait?top+412:top+29,x=portrait?80:62,w=portrait?864:590;
        ui_button(v,"direct-stop",(Box){828,12,168,48},"关闭直连",0);
        if(*p->matrix){
            cJSON *code=node(&v->c,"rect","direct-qr",(Box){qx,qy,q,q},"#FFFFFF");
            cJSON_AddNumberToObject(code,"radius",14*v->c.scale);cJSON_AddStringToObject(code,"modules",p->matrix);
        }else svg_icon(&v->c,"wifi",(Box){qx+q/2-52,qy+q/2-52,104,104},v->muted);
        ui_label(&v->c,"direct-caption",(Box){qx-34,qy+q+9,q+68,48},*p->matrix?"扫码加入 Wi-Fi":"请手动连接 Wi-Fi",portrait?23:19,v->muted,"center");
        if(!portrait)rect(&v->c,(Box){678,top+36,1,h-72},0,v->line);
        rect(&v->c,(Box){x,y+15,12,12},6,stage>=2?v->ok:v->muted);
        ui_text(v,"direct-status",(Box){x+23,y,w-23,42},status,21,stage>=2?v->ok:v->muted);
        ui_text(v,"direct-ssid",(Box){x,y+46,w,66},p->ssid,strlen(p->ssid)>22?22:34,v->fg);
        int visible=u->reveal_until>now;
        int split=visible&&strlen(p->key)>32;
        char first[33];snprintf(first,sizeof first,"%.32s",p->key);
        ui_text(v,NULL,(Box){x,y+127,110,62},"连接密码",21,v->muted);
        int pw=strlen(p->key)>20?16:strlen(p->key)>14?20:25;
        ui_text(v,"direct-password",(Box){x+118,y+127,w-215,split?31:62},visible?first:"••••••••",visible?pw:24,v->fg);
        if(split)ui_text(v,"direct-password-tail",(Box){x+118,y+158,w-215,31},p->key+32,pw,v->fg);
        ui_button(v,"direct-reveal",(Box){x+w-90,y+134,90,49},visible?"隐藏":"查看",0);
        rect(&v->c,(Box){x,y+201,w,1},0,v->line);
        ui_text(v,NULL,(Box){x,y+207,110,57},"屏幕地址",21,v->muted);
        ui_text(v,"direct-host",(Box){x+118,y+207,w-118,57},DIRECT_HOST,22,v->fg);
        if(!portrait)ui_text(v,"direct-tip",(Box){x,y+273,w,50},tip,19,v->muted);
    }
    const char *hint=!ready?"可用功能":u->direct_hint?"请在电脑的 DSC 中点「P2P 直连 → 检测并连接」":portrait?(stage>1?"选择用途":stage==1?"打开 DSC 检测并连接，或选择媒体投屏":"加入此 Wi-Fi 后，选择下方用途"):"选择用途";
    ui_text(v,"direct-next",(Box){34,portrait?836:492,958,52},hint,portrait?27:23,v->fg);
    ui_direct_choices(v,ready,stage);
}
static int ui_direct_action(Desk *d,SettingsUI *u,const char *id,char *err){
    if(!strcmp(id,"back")){
        if(u->direct_from==UI_STREAM)ui_page(d,UI_STREAM);
        else if(ui_direct_busy(d))desk_ui_close(d);
        else{ui_page(d,UI_WIFI);wifi_scan(&u->wifi);}
    }else if(!strcmp(id,"direct-start"))desk_direct_start(&d->direct);
    else if(!strcmp(id,"direct-stop"))desk_direct_stop(&d->direct);
    else if(d->direct.phase==DIRECT_READY){
        if(!strcmp(id,"direct-reveal")){
            uint64_t now=desk_millis();u->reveal_until=u->reveal_until>now?0:now+20000;
        }
        if(!strcmp(id,"direct-tv")&&desk_tv_supported()){
            desk_ui_close(d);return desk_tv_open(d,err);
        }
        if(!strcmp(id,"direct-desktop")){
            /* Starting the wireless receiver takes over the six-digit pairing screen. */
            if(!d->direct.desktop_verified){u->direct_hint=1;return desk_render(d,err);}
            if(save_field(d,"mode",cJSON_CreateString("wireless"),err))return 1;
            if(d->settings_ui==u)snprintf(u->message,sizeof u->message,"副屏接收器不可用");
        }
        if(!strcmp(id,"direct-mobile"))desk_ui_close(d);
    }
    return desk_render(d,err);
}
