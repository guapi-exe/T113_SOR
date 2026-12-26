/* Only native controls receive the account and verification code. The card
 * and its persistent selection state never see either field. */
static void cloud_step(Desk *d,PrinterEditor *e,int step){
    wipe(e->secret,sizeof(e->secret));e->step=step;e->keyboard=LOWER;
    e->notice[0]=0;e->exit_confirm=0;e->hide_error=1;d->home.option=1;
}
static int cloud_editor_action(Desk *d,PrinterEditor *e,const char *id,char *error){
    cJSON *v=desk_cloud_view(d);int busy=dj_bool(v,"busy",0),logged=dj_bool(v,"loggedIn",0);
    cJSON_Delete(v);e->notice[0]=0;
    if(!strcmp(id,"back")){
        if(e->exit_confirm)e->exit_confirm=0;
        else if(e->step&&!logged&&!busy)cloud_step(d,e,0);
        else if(e->parent&&!logged&&!busy){
            PrinterEditor *parent=e->parent;e->parent=NULL;
            desk_printer_editor_close(d);d->printer_editor=parent;
            d->home.option=parent->quick?1:0;
        }else desk_printer_editor_close(d);
    }else if(!busy){
        if(logged&&!strcmp(id,"cloud-return")){
            DeskCard *card=desk_find(d,"printers");
            if(card){
                cJSON *next=dj_parse("{\"section\":\"fleet\",\"fleetPage\":1}");
                const cJSON *alerts=dj_get(card->state,"alerts");
                if(cJSON_IsObject(alerts))dj_set(next,"alerts",dj_clone(alerts));
                const char *prefs[]={"groups","cool"};
                for(size_t i=0;i<2;i++)if(cJSON_IsObject(dj_get(card->state,prefs[i])))
                    dj_set(next,prefs[i],dj_clone(dj_get(card->state,prefs[i])));
                if(!desk_store_card_state(d,card,next,error))return 0;
            }
            desk_printer_editor_close(d);
        }
        else if(logged){
            if(!strcmp(id,"cloud-exit"))e->exit_confirm=1;
            if(!strcmp(id,"cloud-stay"))e->exit_confirm=0;
            if(!strcmp(id,"cloud-refresh")||(!strcmp(id,"cloud-logout")&&e->exit_confirm)){
                desk_cloud_request(d,e->exit_confirm?"logout":"refresh",0,NULL,NULL,0,NULL,e->notice);
                e->exit_confirm=0;e->hide_error=0;
            }
        }else if(!strncmp(id,"cloud-region-",13)&&id[13]>='0'&&id[13]<='2'&&!id[14]){
            if(e->region!=id[13]-'0'){
                e->region=id[13]-'0';wipe(e->address,sizeof(e->address));cloud_step(d,e,0);
            }
        }else if(!strcmp(id,"cloud-change"))cloud_step(d,e,0);
        else if(!strcmp(id,"cloud-remember"))e->remember=!e->remember;
        else if(!strcmp(id,"cloud-send")||!strcmp(id,"cloud-login")){
            int login=!strcmp(id,"cloud-login");
            if(e->region==0&&(strlen(e->address)!=11||e->address[0]!='1'||e->address[1]<'3'))
                strcpy(e->notice,"请输入 11 位中国大陆手机号");
            else if(e->region&&(!strchr(e->address,'@')||!strchr(e->address,'.')))strcpy(e->notice,"请输入有效邮箱");
            else if(login&&strlen(e->secret)<4)strcpy(e->notice,"请输入完整验证码");
            else{
                e->hide_error=0;
                if(desk_cloud_request(d,login?"login":"send",e->region==2,e->address,e->secret,e->remember,NULL,e->notice)){
                    e->waiting=login?2:1;wipe(e->secret,sizeof(e->secret));d->home.option=0;
                }
            }
        }else if(!strcmp(id,"cloud-abc")){e->keyboard=e->keyboard==LOWER?UPPER:LOWER;d->home.option=1;}
        else if(!strcmp(id,"cloud-symbol")){e->keyboard=e->keyboard==NUMERIC?LOWER:NUMERIC;d->home.option=1;}
        else{
            int numeric=e->step||!e->region;char *s=e->step?e->secret:e->address;
            size_t n=strlen(s),max=e->step?8:e->region?160:11;
            if(!strcmp(id,"cloud-erase")){if(n)s[n-1]=0;}
            else if(!strcmp(id,"cloud-clear"))wipe(s,e->step?sizeof(e->secret):sizeof(e->address));
            else if(!strncmp(id,"cloud-key-",10)&&id[10]&&!id[11]&&n<max){
                char ch=id[10];if((ch>='0'&&ch<='9')||!numeric){s[n]=ch;s[n+1]=0;}
            }
            e->hide_error=1;
        }
    }
    d->home.detail_revision++;return desk_render(d,error);
}
static void cloud_keys(EditorScene *ui,PrinterEditor *e){
    if(e->step||!e->region){
        for(int i=0;i<12;i++){
            int k=i==10?0:i+1;char id[32],value[4];
            snprintf(id,sizeof(id),"cloud-key-%d",k);snprintf(value,sizeof(value),"%d",k);
            button(ui,i==9?"cloud-clear":i==11?"cloud-erase":id,i==9?"清空":i==11?"退格":value,0,
                547+137*(i%3),211+94*(i/3),125,82);
        }
        return;
    }
    static const char *keys[][3]={{"qwertyuiop","asdfghjkl@","zxcvbnm._-"},
        {"QWERTYUIOP","ASDFGHJKL@","ZXCVBNM._-"},{"1234567890","@._-+%#&=!",""}};
    for(int row=0;row<3;row++){
        const char *s=keys[e->keyboard][row];
        for(int i=0;s[i];i++){
            char id[24],caption[2]={s[i],0};snprintf(id,sizeof(id),"cloud-key-%c",s[i]);
            button(ui,id,caption,0,72+i*89,301+69*row,79,59);
        }
    }
    button(ui,"cloud-abc",e->keyboard==LOWER?"大写":"小写",0,72,513,184,58);
    button(ui,"cloud-symbol",e->keyboard==NUMERIC?"ABC":"123",0,270,513,182,58);
    button(ui,"cloud-clear","清空",0,466,513,230,58);
    button(ui,"cloud-erase","退格",0,710,513,242,58);
}
static void cloud_editor_draw(Desk *d,EditorScene *ui,PrinterEditor *e,int light){
    cJSON *v=desk_cloud_view(d);int logged=dj_bool(v,"loggedIn",0),busy=dj_bool(v,"busy",0);
    uint64_t at=(uint64_t)dj_num(v,"codeAt",0),now=desk_millis();
    int remaining=at&&now>=at&&now-at<60000?(int)(60-(now-at)/1000):0;
    const char *err=light?"#A23C37":"#F0A4A0";
    if(!dj_bool(v,"available",0)){
        label(ui,"cloud-missing","当前设备固件未启用云连接",ui->muted,22,1,80,340,864,44);cJSON_Delete(v);return;
    }
    if(e->last_logged!=logged){
        e->last_logged=logged;wipe(e->address,sizeof(e->address));cloud_step(d,e,0);
        e->region=0;e->remember=1;e->hide_error=0;
    }
    if(!busy&&e->waiting){
        if(e->waiting==1&&at&&at!=e->last_code)cloud_step(d,e,1);
        e->waiting=0;e->hide_error=0;d->home.option=1;
    }
    e->last_code=at;
    const char *msg=*e->notice?e->notice:e->hide_error?"":dj_str(v,"message","");
    if(logged){
        int count=cJSON_GetArraySize(dj_get(v,"devices"));char heading[96];
        snprintf(heading,sizeof(heading),"%s  ·  %d 台打印机",dj_bool(v,"global",0)?"国际区":"中国大陆",count);
        label(ui,"cloud-connected",heading,ui->text,34,0,94,171,818,56);
        label(ui,"cloud-save-status",dj_bool(v,"remembered",0)?"已在本屏幕记住登录":"本次登录有效，重启后需要重新登录",ui->muted,20,0,94,244,830,42);
        label(ui,"cloud-subscription",busy?"正在处理…":*msg?msg:dj_bool(v,"live",0)?"已订阅实时状态":"等待云端连接",dj_bool(v,"blocked",0)?err:ui->muted,20,0,94,300,838,68);
        if(dj_bool(v,"limited",0))label(ui,"cloud-limit","本屏幕最多显示前 16 台云打印机",ui->muted,19,0,94,382,815,38);
        if(e->exit_confirm){
            label(ui,"cloud-confirm","退出本屏幕的拓竹云账号？",ui->text,23,0,94,459,800,42);
            button(ui,"cloud-stay","保留登录",0,480,550,190,66);button(ui,"cloud-logout","确认退出",2,690,550,230,66);
        }else if(!busy){
            button(ui,"cloud-return","查看打印机",2,671,550,249,66);
            button(ui,"cloud-refresh","刷新列表",0,456,550,197,66);button(ui,"cloud-exit","退出账号",0,94,550,180,66);
        }
        cJSON_Delete(v);return;
    }
    int phone=!e->region,numeric=phone||e->step;
    if(!e->step){
        static const char *modes[]={"大陆手机号","大陆邮箱","国际邮箱"};
        for(int i=0;i<3;i++){
            char id[32];snprintf(id,sizeof(id),"cloud-region-%d",i);
            button(ui,id,modes[i],i==e->region?2:0,72+i*175,108,164,54);
        }
    }else{
        char to[150];
        if(phone)snprintf(to,sizeof(to),"已发至 +86 %.3s **** %.4s",e->address,e->address+7);
        else snprintf(to,sizeof(to),"已发至 %.1s***@%.50s",e->address,strchr(e->address,'@')?strchr(e->address,'@')+1:"");
        label(ui,"cloud-recipient",to,ui->muted,20,0,74,114,649,43);
        if(!busy)button(ui,"cloud-change","更换账号",0,770,108,182,54);
    }
    char buf[64];const char *value=e->address;int w=numeric?421:880;
    if(e->step){size_t n=strlen(e->secret);memset(buf,'*',n);buf[n]=0;value=buf;}
    else if(!phone&&strlen(value)>46)value+=strlen(value)-46;
    label(ui,"cloud-field",e->step?(phone?"短信验证码":"邮箱验证码"):phone?"中国大陆手机号  +86":"拓竹账号邮箱",ui->muted,20,0,73,numeric?214:166,w,34);
    int y=numeric?269:205;
    cJSON_AddNumberToObject(node(ui,"cloud-entry","rect",ui->surface,72,y,w,73),"radius",11*ui->scale);
    label(ui,"cloud-value",*value?value:e->step?"输入验证码":phone?"输入 11 位手机号":"输入邮箱地址",*value?ui->text:ui->muted,numeric?27:22,0,91,y+15,w-35,44);
    if(!busy)cloud_keys(ui,e);
    if(numeric&&e->step){
        if(remaining){char t[48];snprintf(t,sizeof(t),"%d 秒后可重发",remaining);label(ui,"cloud-wait",t,ui->muted,19,0,74,358,417,44);}
        else if(!busy)button(ui,"cloud-send","重新发送",0,72,358,157,50);
    }
    int sy=numeric?446:627;
    if(!busy){
        button(ui,"cloud-remember",e->remember?"已选 · 在本屏记住登录":"在本屏记住登录",e->remember?1:0,72,sy,numeric?421:345,55);
        if(!e->step&&remaining){char t[48];snprintf(t,sizeof(t),"%d 秒后可重发",remaining);label(ui,"cloud-cooldown",t,ui->muted,21,1,numeric?72:604,numeric?520:627,numeric?421:348,56);}
        else button(ui,e->step?"cloud-login":"cloud-send",e->step?"登录并加载打印机":phone?"获取短信验证码":"获取邮箱验证码",2,numeric?72:604,numeric?520:627,numeric?421:348,60);
    }else label(ui,"cloud-busy",e->waiting==2?"正在验证…":"正在发送…",ui->muted,22,0,74,sy,w,52);
    if(*msg&&!busy)label(ui,"cloud-message",msg,err,19,0,73,numeric?610:580,875,numeric?60:39);
    cJSON_Delete(v);
}
