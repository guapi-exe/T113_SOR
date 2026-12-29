/* Read only the battery worker's snapshot.  Do not operate the charger from
 * the renderer, including on touch/encoder brightness changes. */
static int ui_battery_changed(const DeskBatteryView *a,const DeskBatteryView *b,int detail){
    if(a->state!=b->state||a->source!=b->source||a->cell_state!=b->cell_state||
       a->brightness_effective!=b->brightness_effective||
       a->brightness_cap!=b->brightness_cap)return 1;
    if(!detail)return 0;
    return a->battery_mv!=b->battery_mv||a->percent!=b->percent||
           a->temperature_dc!=b->temperature_dc||a->temp_verified!=b->temp_verified||
           a->temp_estimated!=b->temp_estimated||a->input_limit_ma!=b->input_limit_ma||
           a->charge_limit_ma!=b->charge_limit_ma||
           a->charge_ma!=b->charge_ma||a->charge_mw!=b->charge_mw||a->input_mv!=b->input_mv||
           a->limit_reason!=b->limit_reason;
}
static const char *ui_power_source(DeskPowerSource source){
    switch(source){
        case DESK_POWER_BATTERY:return "电池供电";
        case DESK_POWER_DATA:return "仅 DATA";
        case DESK_POWER_POWER:return "POWER";
        case DESK_POWER_BOTH:return "DATA + POWER";
        default:return "待确认";
    }
}
static const char *ui_charge_state(const DeskBatteryView *b){
    if(b->cell_state==DESK_CELL_ABSENT&&b->state!=DESK_BATTERY_FAULT)return "外接供电";
    switch(b->state){
        case DESK_BATTERY_ONLY:
        case DESK_BATTERY_EXTERNAL:return "未在充电";
        case DESK_BATTERY_CHARGING:return "正在充电";
        case DESK_BATTERY_FULL:return "已充满";
        case DESK_BATTERY_FAULT:return "充电异常";
        default:return "等待读数";
    }
}
static const char *ui_power_note(const DeskBatteryView *b,char *buf,size_t size){
    const char *why=b->limit_reason?b->limit_reason:"unknown";
    if(!strcmp(why,"startup"))return "启动中，暂时降低亮度。";
    if(!strcmp(why,"sag"))return b->source==DESK_POWER_DATA?
        "DATA 供电电压下降，已进一步降低亮度。请连接 POWER 口。":
        "供电电压过低，请检查电源和连接线。";
    if(!strcmp(why,"critical-battery"))return "电池电压过低，请尽快连接 POWER 口。";
    if(!strcmp(why,"low-battery"))return "电池电压偏低，已降低亮度以节省电量。";
    if(!strcmp(why,"hot"))return "温度过高，已降低亮度。请让设备散热。";
    if(!strcmp(why,"warm"))return "温度偏高，已降低亮度。";
    if(!strcmp(why,"cold"))return "温度过低，已降低亮度。";
    if(!strcmp(why,"charger-fault"))return "充电异常，已限制亮度。请检查供电和电池连接。";
    if(!strcmp(why,"sensor-fault"))return "电池读数异常，暂时限制亮度。";
    if(!strcmp(why,"unknown"))return "供电状态未确认，暂时限制亮度。";
    int data=b->source==DESK_POWER_DATA||!strcmp(why,"data-only");
    if((data||!strcmp(why,"battery-only"))&&power_limited(b)){
        snprintf(buf,size,"%s亮度上限为 %d%%。连接 POWER 口可提高亮度。",
                 data?"仅使用 DATA 口时":"使用电池时",b->brightness_cap);
        return buf;
    }
    if(power_limited(b))return "供电保护已生效，屏幕亮度暂时受限。";
    if(b->cell_state==DESK_CELL_ABSENT)return "POWER 口直接供电，可使用全部亮度范围。";
    return "接入 POWER 口后，亮度上限为 100%。";
}
static void ui_power_setting(const SettingsUI *u,SettingsCanvas *v,int row,int requested){
    const DeskBatteryView *b=&u->battery;
    ui_step(v,row,"屏幕亮度","brightness",clamp(requested,5,power_limited(b)?b->brightness_cap:100),"%");
    if(b->state==DESK_BATTERY_NONE)return;
    int y=(ui_row_y(v,row)+ui_row_y(v,row+1))/2;
    ui_button(v,"battery",(Box){176,y-26,154,52},"电池管理  ›",0);
    if(power_limited(b)){
        char line[64];
        if(requested>b->brightness_cap)snprintf(line,sizeof line,"上限 %d%%  ·  已设 %d%%",b->brightness_cap,requested);
        else snprintf(line,sizeof line,"上限 %d%%",b->brightness_cap);
        ui_label(&v->c,"brightness-protection",(Box){339,y-24,274,48},line,17,v->muted,"center");
    }
}
static void ui_battery_scene(Desk *d,SettingsUI *u,SettingsCanvas *v){
    const DeskBatteryView *b=&u->battery;
    char text[144];
    const char *warn=v->dark?"#ECC183":"#87530D",*danger=v->dark?"#F0A4A0":"#A23C37";
    int charging=b->state==DESK_BATTERY_CHARGING,full=b->state==DESK_BATTERY_FULL;
    int fault=b->state==DESK_BATTERY_FAULT,known=power_percent(b,text);
    const char *state=fault?danger:charging||full?v->ok:v->muted;
    const char *level=fault?danger:charging||full?v->ok:!known?v->muted:b->percent<=15?warn:v->fg;
    ui_label(&v->c,"battery-status",(Box){684,12,304,48},ui_charge_state(b),21,state,"right");
    int tall=v->height>950,space=v->height-144;
    int y=84,h=space*(tall?24:30)/100;
    if(b->cell_state==DESK_CELL_ABSENT){
        /* Absence is a valid direct-power mode; no fictional pack telemetry. */
        h+=16+space*(tall?39:26)/100;
        rect(&v->c,(Box){28,y,968,h},18,v->panel);
        int top=y+h/4,mid=y+h/2,base=y+3*h/4;
        power_icon(&v->c,b,0,(Box){66,top-33,66,66},state);
        ui_text(v,"battery-pack",(Box){160,top-52,782,60},"未安装电池",34,v->fg);
        ui_text(v,"battery-direct",(Box){161,top+9,780,44},"屏幕由外接电源供电",21,v->muted);
        rect(&v->c,(Box){60,mid,904,1},0,v->line);
        rect(&v->c,(Box){512,base-h/8,1,h/4},0,v->line);
        ui_text(v,NULL,(Box){66,base-55,400,42},"供电来源",21,v->muted);
        ui_text(v,"battery-source",(Box){66,base-12,416,70},ui_power_source(b->source),33,v->fg);
        int data=b->source==DESK_POWER_DATA;
        ui_text(v,NULL,(Box){553,base-55,400,42},data?"POWER 口":"POWER 输入电压",21,v->muted);
        if(!data&&b->input_mv>0)snprintf(text,sizeof text,"%.2f V",b->input_mv/1000.);
        else strcpy(text,data?"未连接":"--");
        ui_text(v,"battery-input",(Box){553,base-12,410,70},text,33,v->fg);
    }else{
        rect(&v->c,(Box){28,y,968,h},18,v->panel);
        int cy=y+h/2;
        rect(&v->c,(Box){338,y+h/5,1,h*3/5},0,v->line);
        rect(&v->c,(Box){684,y+h/5,1,h*3/5},0,v->line);
        ui_text(v,"battery-percent-label",(Box){62,cy-63,250,38},"电池电量",20,v->muted);
        power_icon(&v->c,b,known,(Box){62,cy-7,56,56},level);
        ui_text(v,"battery-percent",(Box){135,cy-18,189,82},text,54,level);
        ui_text(v,NULL,(Box){376,cy-63,284,38},"供电来源",20,v->muted);
        ui_text(v,"battery-source",(Box){376,cy-11,295,66},ui_power_source(b->source),32,v->fg);
        ui_text(v,"battery-temp-label",(Box){720,cy-63,248,38},"电池温度",20,v->muted);
        svg_icon(&v->c,"thermometer",(Box){715,cy+4,36,36},v->muted);
        int valid=(b->temp_verified||b->temp_estimated)&&b->temperature_dc!=DESK_BATTERY_TEMP_UNKNOWN;
        if(valid)snprintf(text,sizeof text,"%.1f °C",b->temperature_dc/10.);
        else strcpy(text,"--");
        ui_text(v,"battery-temperature",(Box){761,cy-11,204,66},text,32,valid?v->fg:v->muted);
        y+=h+16;h=space*(tall?39:26)/100;
        rect(&v->c,(Box){28,y,968,h},18,v->panel);
        static const char *keys[]={"battery-voltage","battery-input","battery-current","battery-watts"};
        static const char *captions[]={"电池电压","充电口电压","充电电流","充电功率"};
        int cols=tall?2:4,w=968/cols,rh=tall?h/2:h;
        if(tall)rect(&v->c,(Box){60,y+rh,904,1},0,v->line);
        for(int i=0;i<4;i++){
            int x=28+i%cols*w,mid=y+i/cols*rh+rh/2;
            if(i%cols)rect(&v->c,(Box){x,mid-rh/4,1,rh/2},0,v->line);
            ui_text(v,NULL,(Box){x+34,mid-49,w-46,35},captions[i],19,v->muted);
            strcpy(text,"--");
            if(i==0&&b->battery_mv>0)snprintf(text,sizeof text,"%.2f V",b->battery_mv/1000.);
            if(i==1&&b->input_mv>0)snprintf(text,sizeof text,"%.2f V",b->input_mv/1000.);
            if(i==2&&charging&&b->charge_ma>=0)snprintf(text,sizeof text,"%d mA",b->charge_ma);
            if(i==3&&charging&&b->charge_mw>=0)snprintf(text,sizeof text,"%.2f W",b->charge_mw/1000.);
            ui_text(v,keys[i],(Box){x+34,mid-8,w-46,60},text,30,!strcmp(text,"--")?v->muted:v->fg);
        }
    }

    y+=h+16;h=v->height-y-28;
    rect(&v->c,(Box){28,y,968,h},18,v->panel);
    int requested=brightness(d),by=y+h/5;
    ui_text(v,NULL,(Box){60,by-26,422,52},"屏幕亮度",22,v->fg);
    ui_button(v,"brightness-minus",(Box){644,by-26,64,52},"−",0);
    snprintf(text,sizeof text,"%d%%",requested);
    ui_label(&v->c,"battery-requested",(Box){710,by-26,192,52},text,22,v->fg,"center");
    ui_button(v,"brightness-plus",(Box){904,by-26,64,52},"+",0);
    int actual=b->brightness_effective,cap=b->brightness_cap;
    by=y+h*44/100;
    if(actual>=0)snprintf(text,sizeof text,"实际亮度  %d%%",actual);else strcpy(text,"实际亮度  --");
    ui_text(v,"battery-effective",(Box){60,by-22,400,44},text,20,v->fg);
    if(cap>0)snprintf(text,sizeof text,"亮度上限  %d%%",cap);else strcpy(text,"亮度上限  --");
    ui_label(&v->c,"battery-limit",(Box){519,by-22,449,44},text,20,power_limited(b)?warn:v->muted,"right");
    by=y+h*59/100;
    cJSON *bar=node(&v->c,"progress","battery-output",(Box){60,by-5,908,10},v->fg);
    cJSON_AddStringToObject(bar,"background",v->fill);cJSON_AddNumberToObject(bar,"radius",5*v->c.scale);
    cJSON_AddNumberToObject(bar,"value",clamp(actual,0,100)/100.);
    if(power_limited(b))rect(&v->c,(Box){59+908*cap/100,by-11,3,22},1,warn);
    const char *note=ui_power_note(b,text,sizeof text);
    if(!fault && b->cell_state!=DESK_CELL_ABSENT && !power_limited(b) && b->charge_limit_ma>0 && b->input_limit_ma>0 &&
       b->limit_reason && !strcmp(b->limit_reason,"none")){
        snprintf(text,sizeof text,"充电上限  %d mA      ·      充电口输入上限  %d mA",b->charge_limit_ma,b->input_limit_ma);
        note=text;
    }
    ui_text(v,"battery-note",(Box){60,y+h*81/100-22,908,44},note,19,fault?danger:v->muted);
}
