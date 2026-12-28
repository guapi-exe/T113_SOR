/* Shared with desktop/src/screenSkin.ts. Changing a preset leaves the photo,
 * shape and motion alone. The custom colors stay active until a preset is picked. */
static const struct {const char *name,*accent,*tint;} ui_palettes[]={
    {"原色","",""},{"松石","#57b89d","#307863"},{"深海","#659de2","#354f84"},
    {"陶土","#dc8a63","#93533d"},{"藤紫","#a68ada","#63547d"}
};
static const char *ui_motion_values[]={"fluid","quick","reduced"};
static void ui_skin_scene(Desk *d,SettingsUI *u,SettingsCanvas *v){
    const cJSON *a=dj_get(d->settings,"appearance");int selected=-1;
    const char *motion=dj_str(a,"motion","fluid");
    for(int i=0;i<5;i++)if(!strcmp(ui_palettes[i].accent,dj_str(a,"accent",""))&&!strcmp(ui_palettes[i].tint,dj_str(a,"tint","")))selected=i;
    ui_button(v,"skin-reset",(Box){802,12,194,48},u->confirm==5?"确认恢复":"恢复默认",u->confirm==5);
    rect(&v->c,(Box){28,84,968,ui_row_y(v,6)-84},16,v->panel);
    ui_row(v,0,"主页配色");
    int y=(ui_row_y(v,0)+ui_row_y(v,1))/2;
    if(selected<0)ui_text(v,"skin-custom",(Box){175,y-24,116,48},"自定义",18,v->ok);
    for(int i=0;i<5;i++){
        int x=296+i*136;char id[21];snprintf(id,sizeof(id),"skin-palette-%d",i);
        rect(&v->c,(Box){x,y-29,128,58},13,i==selected?v->fg:v->fill);
        rect(&v->c,(Box){x+17,y-10,20,20},10,i?ui_palettes[i].accent:v->muted);
        ui_label(&v->c,id,(Box){x+35,y-25,84,50},ui_palettes[i].name,19,i==selected?v->bg:v->fg,"center");
        ui_hit(v,id,(Box){x,y-32,128,64});
    }
    ui_options(v,1,"明暗模式","theme",!v->dark,2,(const char*[]){"深色","浅色"});
    ui_options(v,2,"卡片圆角","skin-radius",(int)dj_num(a,"radius",20)/10-1,3,(const char*[]){"小","中","大"});
    ui_options(v,3,"切换动画","skin-motion",!strcmp(motion,"quick")?1:!strcmp(motion,"reduced")?2:0,3,(const char*[]){"流畅","轻快","减少动效"});
    ui_row(v,4,"背景图片");y=(ui_row_y(v,4)+ui_row_y(v,5))/2;
    if(*desk_wall_id(d->settings)){
        ui_text(v,"skin-wall",(Box){259,y-24,422,48},"已保存在本屏",19,v->muted);
        ui_button(v,"skin-remove",(Box){756,y-26,212,52},u->confirm==6?"确认移除":"移除图片",u->confirm==6);
        ui_step(v,5,"背景遮罩","skin-shade",(int)dj_num(a,"shade",48),"%");
        int shade=(int)dj_num(a,"shade",48);y=(ui_row_y(v,5)+ui_row_y(v,6))/2;
        rect(&v->c,(Box){258,y-4,310,8},4,v->line);
        if(shade)rect(&v->c,(Box){258,y-4,310*shade/100,8},4,v->ok);
    }else{
        ui_label(&v->c,"skin-wall",(Box){296,y-24,672,48},"在电脑端「主页个性化」中选择图片",19,v->muted,"right");
        ui_row(v,5,"背景遮罩");y=(ui_row_y(v,5)+ui_row_y(v,6))/2;
        ui_label(&v->c,NULL,(Box){296,y-24,672,48},"添加背景图片后可调整",19,v->muted,"right");
    }
}
static void ui_skin_change(cJSON *next,const char *id,int n,int step){
    cJSON *a=dj_get(next,"appearance");if(!a)a=cJSON_AddObjectToObject(next,"appearance");
    if(!strcmp(id,"skin-remove"))dj_set(a,"wallpaper",cJSON_CreateString(""));
    else if(!strcmp(id,"skin-reset"))dj_set(next,"appearance",cJSON_CreateObject());
    else if(!strncmp(id,"skin-radius-",12))dj_set(a,"radius",cJSON_CreateNumber(10+n*10));
    else if(!strncmp(id,"skin-motion-",12))dj_set(a,"motion",cJSON_CreateString(ui_motion_values[n]));
    else if(!strncmp(id,"skin-shade-",11))dj_set(a,"shade",cJSON_CreateNumber(clamp((int)dj_num(a,"shade",48)+step*5,0,100)));
    else if(!strncmp(id,"skin-palette-",13)){
        int i=clamp(atoi(id+13),0,4);
        dj_set(a,"accent",cJSON_CreateString(ui_palettes[i].accent));dj_set(a,"tint",cJSON_CreateString(ui_palettes[i].tint));
    }
}
