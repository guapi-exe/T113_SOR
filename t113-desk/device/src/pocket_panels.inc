/* Use the same anchors in the scene and in pk_panel_hit. */
static const char *const pk_button_names[]={"向右","向左","向上","向下","A","B","SELECT","START","L","R"};
static void pk_sheet_head(Canvas *c,DeskPocket *p,const char *title,const char *detail){
    const HomePalette *a=c->palette;int focus=p->panel==PK_OPTIONS&&p->tool==15;
    rect(c,pk_back,25,focus?a->ink:a->paper);pk_glyph(c,"chevron-left",pk_back,25,focus?a->page:a->ink);
    pk_text(c,(Box){105,22,349,50},title,30,a->ink,"left");
    if(detail)pk_text(c,(Box){454,22,529,50},detail,20,a->muted,"right");
}
static void pk_tile(Canvas *c,DeskPocket *p,int tall,int i,const char *name,const char *value){
    const HomePalette *a=c->palette;Box b=pk_tool_box(p->panel,i,tall);
    int focused=p->tool==i;
    rect(c,b,16,focused?a->ink:a->paper);
    const char *fg=focused?a->page:a->ink,*muted=focused?a->page:a->muted;
    if(!value){pk_text(c,b,name,tall?27:22,fg,"center");return;}
    pk_text(c,(Box){b.x+26,b.y,203,b.h},name,tall?26:22,fg,"left");
    pk_text(c,(Box){b.x+218,b.y,b.w-244,b.h},value,tall?23:20,muted,"right");
}
static void pk_options(Canvas *c,Desk *d,int tall){
    const HomePalette *a=c->palette;DeskPocket *p=d->pocket;char title[192],slot[54],code[48];
    pk_name(p,p->selected,26,title);pk_sheet_head(c,p,"快捷设置",title);
    snprintf(slot,sizeof slot,"位置 %d    %s",p->slot+1,p->slot_used?"已有存档":"空");
    pk_tile(c,p,tall,0,slot,NULL);pk_tile(c,p,tall,1,p->confirm==PK_STORE?"确认覆盖":"即时存档",NULL);
    pk_tile(c,p,tall,2,p->confirm==PK_RECALL?"确认读取":"读取存档",NULL);
    for(int i=0;i<2;i++){
        int j=3+2*i;Box minus=pk_tool_box(p->panel,j,tall),plus=pk_tool_box(p->panel,j+1,tall);
        int h=tall?131:82;Box b={minus.x-16,minus.y-(h-56)/2,464,h};rect(c,b,16,a->paper);
        char text[60];int level=(int)dj_num(d->settings,i?"brightness":"speakerVolume",i?35:50);
        snprintf(text,sizeof text,"%s   %d%%",i?"亮度":"音量",level);
        pk_text(c,b,text,tall?26:22,a->ink,"center");
        for(int k=0;k<2;k++){
            Box x=k?plus:minus;int focus=p->tool==j+k;
            rect(c,x,16,focus?a->ink:a->page);pk_glyph(c,k?"plus":"minus",x,25,focus?a->page:a->ink);
        }
    }
    static const char *const filters[]={"原始像素","LCD 网格","CRT 扫描线"},*const ratios[]={"原始比例","4 : 3","铺满"};
    pk_tile(c,p,tall,7,"画面滤镜",filters[p->filter]);pk_tile(c,p,tall,8,"画面比例",ratios[p->aspect]);
    pk_tile(c,p,tall,9,"快进",p->fast?"2 倍速":"关闭");
    if(p->patch_count)snprintf(code,sizeof code,"%d 条 · %s",p->patch_count,p->cheats?"开启":"关闭");
    else snprintf(code,sizeof code,"未载入");
    pk_tile(c,p,tall,10,"金手指",code);pk_tile(c,p,tall,11,"虚拟手柄","编辑布局");
    pk_tile(c,p,tall,12,"手柄按键",p->pad.kind?"编辑映射":"未连接");
    pk_tile(c,p,tall,13,"手柄测试",p->pad.kind?"已连接":"待连接");
    pk_tile(c,p,tall,14,"性能诊断",p->perf.elapsed_ms>=500?"查看数据":"采样中");
    pk_text(c,(Box){38,tall?1239:688,948,56},*p->message?p->message:"轻点位置切换存档槽",20,a->muted,"center");
}
static void pk_mapping(Canvas *c,DeskPocket *p,int tall){
    const HomePalette *a=c->palette;char model[72];
    if(p->pad.kind==PK_XINPUT)snprintf(model,sizeof model,"XInput  ·  %u",p->pad.model);
    else if(p->pad.kind)snprintf(model,sizeof model,"USB  ·  %04X : %04X",p->pad.model>>16,p->pad.model&65535);
    else snprintf(model,sizeof model,"未连接");
    pk_sheet_head(c,p,"手柄按键",model);
    pk_tile(c,p,tall,12,"保存范围",p->edit_game?"仅本游戏":"所有游戏");
    pk_tile(c,p,tall,13,p->confirm==PK_INHERIT?"确认跟随通用映射":p->game_map?"取消独立映射":"跟随通用映射",NULL);
    for(int i=0;i<PK_KEYS;i++)pk_tile(c,p,tall,i,pk_button_names[i],p->bind==i+1?"请按手柄按键":pk_button_names[p->draft[i]]);
    pk_tile(c,p,tall,10,"恢复默认",NULL);pk_tile(c,p,tall,11,"保存映射",NULL);
    const char *hint=p->bind?"按下对应按键，返回取消。相同绑定将互换。":p->pad.kind?"选择左侧动作，再按手柄上的目标键。":"插入 USB 手柄后即可设置";
    pk_text(c,(Box){40,tall?1230:703,944,48},*p->message?p->message:hint,20,a->muted,"center");
}
static void pk_editor(Canvas *c,DeskPocket *p,int tall){
    const HomePalette *a=c->palette;PocketKey k=p->layout.keys[tall][p->group];
    static const char *const names[]={"方向键","B","A","SELECT","START","L","R"};
    pk_play(c,p,tall);rect(c,pk_back,25,a->paper);pk_glyph(c,"chevron-left",pk_back,26,a->ink);
    pk_text(c,(Box){92,20,122,54},*p->message?p->message:names[p->group],21,a->ink,"center");
    for(int i=0;i<6;i++){
        Box b=pk_tool_box(p->panel,i,tall);int on=i==p->tool;
        rect(c,b,14,on?a->ink:a->paper);
        if(i<4)pk_glyph(c,i%2?"plus":"minus",b,22,on?a->page:a->ink);
        else pk_text(c,b,i==4?"重置":"保存",20,on?a->page:a->ink,"center");
    }
    for(int i=0;i<2;i++){
        char str[32];snprintf(str,sizeof str,"%d%%",i?k.alpha:k.size);int x=i?575:279;
        pk_text(c,(Box){x,14,80,28},i?"不透明度":"大小",16,a->muted,"center");
        pk_text(c,(Box){x,40,80,34},str,20,a->ink,"center");
    }
}
static void pk_badges(Canvas *c,DeskPocket *p,int tall){
    const HomePalette *a=c->palette;static const int goals[]={5,10,20,50};
    uint64_t ms=0,runs=0;int games=0,unlocked=0;char text[90];
    for(int i=0;i<p->history_count;i++){
        const PocketHistory *h=p->history+i;ms+=h->elapsed_ms;runs+=h->runs;games+=h->runs>0;
    }
    for(int i=0;i<4;i++)for(int j=0;j<4;j++)unlocked+=p->games[i].best>=goals[j];
    snprintf(text,sizeof text,"已获得  %d / 16  枚徽章",unlocked);pk_sheet_head(c,p,"成就中心",text);
    int top=tall?144:106,h=tall?190:123;
    rect(c,(Box){36,top,952,h},20,a->paper);
    for(int i=0;i<3;i++){
        int x=36+317*i;
        if(!i)snprintf(text,sizeof text,"%llu 时 %llu 分",(unsigned long long)(ms/3600000),(unsigned long long)(ms/60000%60));
        if(i==1)snprintf(text,sizeof text,"%d 款",games);
        if(i==2)snprintf(text,sizeof text,"%llu 次",(unsigned long long)runs);
        if(i)segment(c,x,top+h/4,x,top+h*3/4,1,a->edge);
        pk_text(c,(Box){x,top+h/2-45,316,36},!i?"累计游玩":i==1?"玩过的游戏":"启动次数",20,a->muted,"center");
        pk_text(c,(Box){x,top+h/2-4,316,51},text,30,a->ink,"center");
    }
    top+=h+(tall?84:40);
    pk_text(c,(Box){39,top,405,42},"挑战徽章",26,a->ink,"left");
    pk_text(c,(Box){444,top,539,42},"内置游戏个人最高分",19,a->muted,"right");
    top+=tall?83:58;
    for(int i=0;i<4;i++){
        int y=top+i*(tall?202:105),height=tall?181:94,best=p->games[i].best;
        rect(c,(Box){36,y,952,height},16,a->paper);
        int mid=y+height/2;pk_artwork(c,p,i,(Box){54,mid-34,102,68},10,0);
        pk_text(c,(Box){178,y,95,height},p->games[i].name,24,a->ink,"left");
        if(best<0)snprintf(text,sizeof text,"暂无成绩");else snprintf(text,sizeof text,"%d 分",best);
        pk_text(c,(Box){268,y,146,height},text,21,a->muted,"left");
        for(int j=0;j<4;j++){
            int x=446+j*135,hit=best>=goals[j];const char *ink=hit?(a==&home_dark?"#FFD28F":"#904F00"):a->muted;
            svg_icon(c,"trophy",(Box){x,mid-13,25,26},hit?ink:a->edge);
            snprintf(text,sizeof text,"%d 分",goals[j]);pk_text(c,(Box){x+35,y,86,height},text,20,ink,"left");
        }
    }
}
#include "pocket_diagnostics.inc"
static void pk_panels(Canvas *c,Desk *d,int tall){
    DeskPocket *p=d->pocket;
    switch(p->panel){
        case PK_LAYOUT:pk_editor(c,p,tall);break;
        case PK_MAPPING:pk_mapping(c,p,tall);break;
        case PK_BADGES:pk_badges(c,p,tall);break;
        case PK_PAD_TEST:pk_pad_test(c,p,tall);break;
        case PK_PERF:pk_diagnostics(c,p,tall);break;
        default:pk_options(c,d,tall);break;
    }
}
