/* DSC Pocket. One set of logical coordinates for the canvas and every input path. */
static const Box pk_back={36,22,50,50},pk_scan={848,21,140,52};
static const Box pk_hold={30,22,118,52},pk_zoom={876,22,118,52};
static const char *const pk_tips[]={"左右移动，接住星星","光点进入目标时按 A","左右换轨，躲开路障","按 A 或肩键跳跃"};
static const char *const pk_genre[]={"街机","节奏","竞速","跳跃"};
static Box pk_view(int list){return (Box){713+57*list,24,55,46};}
static int pk_shelf_size(DeskPocket *p){return clamp(p->visible-p->page*PK_SHELF,0,PK_SHELF);}
static int pk_compact_shelf(DeskPocket *p,int tall){return !tall&&pk_shelf_size(p)<=2;}
static Box pk_cover(DeskPocket *p,int i,int tall){
    if(tall)return (Box){36+486*(i%2),730+305*(i/2),466,236};
    int n=pk_shelf_size(p),stride=n?972/n:243;
    return (Box){36+stride*i,548,stride-20,n<=2?164:128};
}
static Box pk_pin_target(Box b){return (Box){b.x+b.w-51,b.y+2,49,49};}
static Box pk_hero(int tall){return (Box){36,tall?115:96,952,tall?515:362};}
static Box pk_pad_box(Box b,int pad){return (Box){b.x-pad,b.y-pad,b.w+pad*2,b.h+pad*2};}
static Box pk_row(int row,int tall){return (Box){32,(tall?175:146)+row*(tall?198:104),960,tall?182:94};}
static Box pk_page(int next,int tall,int list){return (Box){next?929:744,list?(tall?1242:673):(tall?651:474),59,52};}
static const Box pk_random={554,21,135,52},pk_alt_play={824,21,164,52};
static Box pk_primary(int tall,int action){
    Box h=pk_hero(tall);int size=tall?74:58,w=tall?210:176;
    int x=h.x+42,y=h.y+h.h-(tall?135:100);
    if(action==PK_PLAY)return (Box){x,y,w,size};
    return (Box){x+w+15+(action==PK_DETAILS?size+12:0),y,size,size};
}
static Box pk_save_box(int tall,int slot){
    if(tall)return (Box){36+486*(slot%2),570+365*(slot/2),466,310};
    return (Box){36+243*slot,458,223,149};
}
static Box pk_detail_button(int tall,int action){
    int x=action==PK_PLAY?70:action==PK_RESTART?277:469;
    return (Box){x,tall?288:236,action==PK_PLAY?193:action==PK_RESTART?178:56,56};
}
static int pk_tabs_top(DeskPocket *p,int tall){return p->list||!p->visible?(tall?99:84):pk_page(0,tall,0).y;}
static Box pk_tab(DeskPocket *p,int tall,int n){return (Box){36+165*n,pk_tabs_top(p,tall),153,52};}
static Box pk_filter_btn(DeskPocket *p,int tall){
    return (Box){!p->list&&p->visible>PK_SHELF?580:832,pk_tabs_top(p,tall)+3,156,46};
}
static Box pk_system_row(DeskPocket *p,int tall,int n){
    Box b=pk_filter_btn(p,tall);int y=b.y>400?b.y-319:b.y+b.h+20;
    return (Box){b.x+b.w-298,y+60*n,288,58};
}
static Box pk_clear_filter(int tall){return (Box){408,(tall?681:404)+68,208,58};}
static Box pk_row_tool(Box b,int fav){return (Box){b.x+b.w-(fav?142:72),b.y+b.h/2-28,56,56};}
static Box pk_option(int i,int tall){return tall?(Box){119,855+84*i,786,72}:(Box){566,284+78*i,408,66};}
static Box pk_fit(PocketCore *core,Box b){
    int w=pocket_width(core),h=pocket_height(core);
    if(w*b.h>h*b.w){int height=b.w*h/w;b.y+=(b.h-height)/2;b.h=height;}
    else{int width=b.h*w/h;b.x+=(b.w-width)/2;b.w=width;}
    return b;
}
static Box pk_screen(PocketPlatform type,int tall){
    if(type==PK_GBA)return tall?(Box){35,112,954,636}:(Box){224,162,576,384};
    if(type==PK_NES)return tall?(Box){112,114,800,750}:(Box){240,100,544,510};
    return tall?(Box){92,111,840,756}:(Box){232,103,560,504};
}
static int pk_key_count(const DeskPocket *p){return pocket_platform(p->core)==PK_GBA?10:8;}
static const int pk_buttons[]={PK_UP,PK_LEFT,PK_RIGHT,PK_DOWN,PK_B,PK_A,PK_SELECT,PK_START,PK_L,PK_R};
static Box pk_origin(int tall){return tall?(Box){161,999,106,106}:(Box){80,339,60,60};}
static Box pk_base_key(int i,int tall){
    Box center=pk_origin(tall);
    if(i<4){
        static const int dx[]={0,-1,1,0},dy[]={-1,0,0,1};
        center.x+=dx[i]*center.w;center.y+=dy[i]*center.h;return center;
    }
    if(i<6){int w=tall?142:86;return (Box){(tall?(i==4?708:878):(i==4?867:948))-w/2,
        center.y+center.h/2+(i==4?35:-35)-w/2,w,w};}
    if(i>=8)return (Box){i==8?36:840,tall?789:145,148,tall?74:60};
    return (Box){i==6?360:530,tall?1225:662,134,56};
}
static const Box pk_awards={482,21,54,52},pk_pin={307,21,157,52};
static int pk_group(int i){return i<4?0:i-3;}
static Box pk_control(DeskPocket *p,int g,int tall){
    Box b=g?pk_base_key(g+3,tall):pk_origin(tall);
    PocketKey v=p->layout.keys[tall][g];
    int cx=b.x+b.w/2+v.dx,cy=b.y+b.h/2+v.dy;
    b.w=clamp(b.w*v.size/100,44,300);b.h=clamp(b.h*v.size/100,44,300);
    int ext=g?0:b.w;
    b.x=clamp(cx-b.w/2,8+ext,1016-b.w-ext);
    b.y=clamp(cy-b.h/2,95+ext,(tall?1350:754)-b.h-ext);return b;
}
static Box pk_key(DeskPocket *p,int i,int tall){
    Box b=pk_control(p,pk_group(i),tall);
    if(i<4){b.x+=i==1?-b.w:i==2?b.w:0;b.y+=i==0?-b.h:i==3?b.h:0;}
    return b;
}
static Box pk_tool_box(int panel,int i,int tall){
    if(panel==PK_BADGES||panel==PK_PAD_TEST||panel==PK_PERF)return pk_back;
    if(panel==PK_LAYOUT){
        static const int xs[]={223,364,516,659,753,872};
        return (Box){xs[i],21,i<4?52:108,52};
    }
    if(panel==PK_MAPPING){
        if(i>=12)return (Box){44+(i-12)*476,tall?100:78,460,tall?92:51};
        if(i<10)return (Box){44+476*(i%2),(tall?220:139)+(tall?153:90)*(i/2),460,tall?128:76};
        return (Box){44+476*(i-10),tall?1116:628,460,tall?88:64};
    }
    if(i==15)return pk_back;
    if(i>=13)return (Box){40+(i-13)*480,tall?1090:591,464,tall?126:77};
    int h=tall?131:82,y=tall?140:111,step=tall?156:96;
    if(i<3)return (Box){40+320*i,y,304,h};
    if(i<7)return (Box){56+480*((i-3)/2)+((i-3)%2)*(464-88),y+step+(h-56)/2,56,56};
    return (Box){40+480*((i-7)%2),y+step*(2+(i-7)/2),464,h};
}
static int pk_panel_hit(DeskPocket *p,int tall,int x,int y){
    if(inside(pk_back,x,y))return PK_BACK;
    int tools[16],n=pocket_tools(p->panel,tools);
    for(int i=0;i<n;i++)if(inside(pk_tool_box(p->panel,i,tall),x,y))return PK_PANEL_ITEM-i;
    if(p->panel==PK_LAYOUT){
        for(int i=pk_key_count(p)-1;i>=0;i--)if(inside(pk_key(p,i,tall),x,y))return PK_GRAB-pk_group(i);
        if(inside(pk_control(p,0,tall),x,y))return PK_GRAB;
    }
    return PK_NONE;
}
/* Normalise a dragged key against the same constraints used by hit-testing. */
void pocket_place_key(DeskPocket *p,int g,int tall,int dx,int dy){
    Box b=pk_control(p,g,tall),origin=g?pk_base_key(g+3,tall):pk_origin(tall);
    PocketKey *v=&p->layout.keys[tall][g];
    v->dx=b.x+b.w/2+dx-origin.x-origin.w/2;v->dy=b.y+b.h/2+dy-origin.y-origin.h/2;
    b=pk_control(p,g,tall);v->dx=b.x+b.w/2-origin.x-origin.w/2;v->dy=b.y+b.h/2-origin.y-origin.h/2;
}
int pocket_hit(Desk *d,double x,double y,unsigned *keys){
    DeskPocket *p=d->pocket;*keys=0;
    if(!p||!(x>=0&&x<=1&&y>=0&&y<=1))return PK_NONE;
    int rotation=desk_rotation(d),tall=rotation%180!=0;
    desk_rotation_inverse(rotation,&x,&y);x*=1024;y*=tall?1365:768;
    if(p->panel)return pk_panel_hit(p,tall,(int)x,(int)y);
    if(!p->core){
        if(p->filter_open){
            for(int i=0;i<5;i++)if(inside(pk_system_row(p,tall,i),x,y))return PK_SYSTEM-i;
            return PK_BACK;
        }
        if(inside(pk_back,x,y))return PK_BACK;
        if(p->details){
            if(inside(pk_alt_play,x,y))return PK_ALT_PLAY;
            if(inside(pk_detail_button(tall,PK_FAVORITE),x,y))return PK_FAVORITE;
            if(inside(pk_detail_button(tall,PK_RESTART),x,y))return PK_RESTART;
            if(inside(pk_detail_button(tall,PK_PLAY),x,y))return PK_PLAY;
            for(int j=0;j<4;j++){Box b=pk_save_box(tall,j);b.h+=44;if(inside(b,x,y))return PK_LOAD-j;}
            return PK_NONE;
        }
        if(!p->list&&p->visible){
            if(inside(pk_primary(tall,PK_FAVORITE),x,y))return PK_FAVORITE;
            if(!p->details&&inside(pk_primary(tall,PK_DETAILS),x,y))return PK_DETAILS;
            if(inside(pk_hero(tall),x,y))return PK_PLAY;
        }
        if(p->pin_available&&inside(pk_pin,x,y))return PK_PIN;
        if(inside(pk_awards,x,y))return PK_AWARDS;
        if(inside(pk_scan,x,y))return PK_SCAN;
        if(p->visible>1&&inside(pk_random,x,y))return PK_SHUFFLE;
        for(int i=0;i<2;i++)if(inside(pk_view(i),x,y))return i?PK_LIST:PK_GALLERY;
        for(int i=0;i<3;i++)if(inside(pk_tab(p,tall,i),x,y))return PK_ALL-i;
        if(inside(pk_filter_btn(p,tall),x,y))return PK_FILTER;
        if(!p->visible)return inside(pk_clear_filter(tall),x,y)?PK_RESET:PK_NONE;
        int capacity=pocket_capacity(p),first=p->page*capacity;
        for(int i=0;i<capacity&&first+i<p->visible;i++){
            Box b=p->list?pk_row(i,tall):pk_cover(p,i,tall);
            if(!p->list){
                const PocketHistory *h=pocket_stats(p,p->order[first+i]);
                if((pk_compact_shelf(p,tall)||(h&&h->favorite))&&inside(pk_pin_target(b),x,y))return PK_ROW_FAV-i;
                if(!pk_compact_shelf(p,tall))b.h+=tall?61:54;
            }else if(inside(pk_row_tool(b,1),x,y))return PK_ROW_FAV-i;
            else if(inside(pk_row_tool(b,0),x,y))return PK_ROW_INFO-i;
            if(inside(b,x,y))return first+i;
        }
        if(p->visible>capacity)for(int i=0;i<2;i++)if(inside(pk_page(i,tall,p->list),x,y))return i?PK_NEXT:PK_PREV;
    }else if(p->paused){
        int list[PK_MENU_CAP],n=pocket_menu(p,list);
        for(int i=0;i<n;i++)if(inside(pk_option(i,tall),x,y))return list[i];
    }else{
        if(p->zoom)return p->pad.kind?PK_PAUSE:PK_ZOOM;
        if(inside(pk_zoom,x,y))return PK_ZOOM;
        if(inside(pk_hold,x,y))return PK_PAUSE;
        for(int i=4;i<pk_key_count(p);i++)if(inside(pk_key(p,i,tall),x,y))*keys=pk_buttons[i];
        if(*keys)return PK_NONE;
        Box b=pk_control(p,0,tall);double dx=x-b.x-b.w/2,dy=y-b.y-b.h/2,side=b.w*1.5+2;
        if(fabs(dx)<=side&&fabs(dy)<=side&&dx*dx+dy*dy>18*18){
            if(fabs(dx)>fabs(dy)*0.58)*keys|=dx>0?PK_RIGHT:PK_LEFT;
            if(fabs(dy)>fabs(dx)*0.58)*keys|=dy>0?PK_DOWN:PK_UP;
        }
    }
    return PK_NONE;
}
static void pk_marker(Canvas *c,const char *id,Box b,int radius,const char *color,int visible){
    cJSON *r=node(c,"rect",id,b,color);
    cJSON_AddNumberToObject(r,"radius",radius*c->scale);cJSON_AddStringToObject(r,"motion","selection");
    cJSON_AddNumberToObject(r,"opacity",visible?1:0);
}
static void pk_text(Canvas *c,Box b,const char *s,int size,const char *color,const char *align){
    b.y+=(b.h-size*14/10)/2;b.h=size*16/10;label(c,NULL,b,s,size,color,align);
}
static void pk_name(DeskPocket *p,int index,int cells,char name[192]){
    char raw[256];snprintf(raw,sizeof raw,"%s",p->games[index].name);
    char *ext=strrchr(raw,'.');if(index>=PK_DEMOS&&ext&&ext!=raw)*ext=0;
    preview_line(raw,cells,name);
}
static void pk_artwork(Canvas *c,DeskPocket *p,int index,Box b,int radius,int feature){
    cJSON *r=node(c,"rect",feature?"pocket-feature":NULL,b,"#10141B");
    cJSON_AddBoolToObject(r,"pocketArt",1);cJSON_AddBoolToObject(r,"feature",feature);
    cJSON_AddNumberToObject(r,"revision",index+256*p->generation);
    cJSON_AddNumberToObject(r,"radius",radius*c->scale);
}
static const char *const pk_systems[]={"Game Boy","Game Boy Color","Family Computer","Game Boy Advance"};
static const char *const pk_names[]={"全部平台","GB","GBC","FC","GBA"};
static void pk_glyph(Canvas *c,const char *id,Box b,int side,const char *color){
    svg_icon(c,id,(Box){b.x+(b.w-side)/2,b.y+(b.h-side)/2,side,side},color);
}
static void pk_duration(const DeskPocket *p,int index,char text[48]){
    const PocketHistory *h=pocket_stats(p,index);
    unsigned long long seconds=h?h->elapsed_ms/1000:0;
    if(!h||!h->runs)snprintf(text,48,"%s",p->games[index].best>=0?"暂无记录":"尚未游玩");
    else if(!seconds)snprintf(text,48,"不足 1 秒");
    else if(seconds<60)snprintf(text,48,"%llu 秒",seconds);
    else if(seconds<3600)snprintf(text,48,"%llu 分 %llu 秒",seconds/60,seconds%60);
    else snprintf(text,48,"%llu 小时 %llu 分",seconds/3600,seconds/60%60);
}
static void pk_header(Canvas *c,DeskPocket *p){
    const HomePalette *a=c->palette;
    rect(c,pk_back,25,p->toolbar==PK_BACK?a->ink:a->paper);
    pk_glyph(c,"chevron-left",pk_back,27,p->toolbar==PK_BACK?a->page:a->ink);
    pk_text(c,(Box){104,22,170,50},p->details?"游戏详情":"游戏库",30,a->ink,"left");
    if(p->pad.kind){
        int usb=p->pad.kind==PK_EVDEV_USB||p->pad.kind==PK_USB_HID||p->pad.kind==PK_USB_360;
        int x=p->details?568:p->pin_available?243:261;
        svg_icon(c,"gamepad-2",(Box){x,34,26,26},a->muted);
        if(p->details||!p->pin_available)pk_text(c,(Box){x+36,22,160,50},usb?"USB 手柄已连接":"手柄已连接",18,a->muted,"left");
    }
    if(p->details){
        int focus=p->toolbar==PK_ALT_PLAY;
        rect(c,pk_alt_play,15,focus?a->ink:a->paper);
        svg_icon(c,p->pad.kind?"gamepad-2":"maximize",(Box){845,36,22,22},focus?a->page:a->ink);
        pk_text(c,(Box){880,21,101,52},p->pad.kind?"触控启动":"全屏启动",20,focus?a->page:a->ink,"left");
        return;
    }
    if(p->pin_available){
        int selected=p->toolbar==PK_PIN;const char *ink=selected?a->page:a->ink;
        rect(c,pk_pin,15,selected?a->ink:a->paper);
        svg_icon(c,p->pinned?"check":"plus",(Box){323,36,22,22},ink);
        pk_text(c,(Box){353,21,110,52},p->pinned?"已在桌面":"添加到桌面",19,ink,"left");
    }
    rect(c,pk_awards,15,p->toolbar==PK_AWARDS?a->ink:a->paper);
    pk_glyph(c,"trophy",pk_awards,25,p->toolbar==PK_AWARDS?a->page:a->ink);
    if(p->visible>1){
        rect(c,pk_random,15,a->paper);
        svg_icon(c,"shuffle",(Box){pk_random.x+17,37,20,20},a->ink);
        pk_text(c,(Box){pk_random.x+48,21,83,52},"换一款",19,a->ink,"left");
    }
    Box views={709,20,120,54};
    rect(c,views,15,a->hairline);
    pk_marker(c,"pk-view",pk_view(p->list),12,a->paper,1);
    for(int i=0;i<2;i++)pk_glyph(c,i?"list":"layout-grid",pk_view(i),24,p->list==i?a->ink:a->muted);
    rect(c,pk_scan,14,a->paper);
    svg_icon(c,"refresh-cw",(Box){864,37,20,20},a->ink);
    pk_text(c,(Box){892,21,90,52},"重新扫描",19,a->ink,"left");
    Box focus=p->toolbar==PK_SCAN?pk_scan:p->toolbar==PK_SHUFFLE?pk_random:views;
    pk_marker(c,"pk-tools",(Box){focus.x+12,79,focus.w-24,4},2,a->ink,
        p->toolbar==PK_VIEW||p->toolbar==PK_SCAN||p->toolbar==PK_SHUFFLE);
}
static void pk_pager(Canvas *c,DeskPocket *p,int tall){
    const HomePalette *a=c->palette;char tmp[64];int cap=pocket_capacity(p),pages=(p->visible+cap-1)/cap;
    int y=pk_page(0,tall,p->list).y;
    if(p->list){
#ifdef _WIN32
        const char *hint="将游戏放入程序旁的 roms 文件夹后重新扫描";
#else
        const char *hint="将游戏放入 TF 卡的 roms 文件夹后重新扫描";
#endif
        pk_text(c,(Box){40,y,640,52},hint,18,a->muted,"left");
    }
    if(pages<=1)return;
    for(int i=0;i<2;i++){
        Box b=pk_page(i,tall,p->list);int enabled=i?p->page+1<pages:p->page>0;
        rect(c,b,14,a->paper);pk_glyph(c,i?"chevron-right":"chevron-left",b,26,enabled?a->ink:a->offline);
    }
    snprintf(tmp,sizeof tmp,"%d / %d",p->page+1,pages);
    pk_text(c,(Box){803,y,126,52},tmp,19,a->ink,"center");
}
static void pk_tabs(Canvas *c,DeskPocket *p,int tall){
    const HomePalette *a=c->palette;const char *titles[]={"全部游戏","最近游玩","我的收藏"};
    Box active=pk_tab(p,tall,p->tab);
    rect(c,(Box){36,active.y,483,52},16,a->paper);
    pk_marker(c,"pk-tab",(Box){active.x+3,active.y+3,147,46},14,a->ink,1);
    for(int i=0;i<3;i++){
        Box b=pk_tab(p,tall,i);const char *ink=p->tab==i?a->page:a->ink;char tab[56];
        snprintf(tab,sizeof tab,"%s  %d",titles[i],p->totals[i]);
        pk_text(c,b,tab,19,ink,"center");
        if(p->toolbar==PK_ALL-i)rect(c,(Box){b.x+47,b.y+54,59,3},1,a->ink);
    }
    Box b=pk_filter_btn(p,tall);int focus=p->toolbar==PK_FILTER;
    rect(c,b,14,focus?a->ink:p->system?a->selected:a->paper);
    pk_text(c,(Box){b.x+4,b.y,116,b.h},pk_names[p->system],19,focus?a->page:a->ink,"center");
    pk_glyph(c,"chevron-down",(Box){b.x+108,b.y,42,b.h},20,focus?a->page:a->ink);
}
static void pk_filter_menu(Canvas *c,DeskPocket *p,int tall){
    const HomePalette *a=c->palette;Box b=pk_system_row(p,tall,0);
    surface(c,(Box){b.x-10,b.y-10,b.w+20,318},22,a->paper,a->track);
    pk_marker(c,"pk-system",pk_system_row(p,tall,p->focus),13,a->selected,1);
    for(int i=0;i<5;i++){
        char count[18];b=pk_system_row(p,tall,i);
        if(i==p->system)pk_glyph(c,"check",(Box){b.x+7,b.y,36,b.h},22,a->ink);
        pk_text(c,(Box){b.x+54,b.y,148,b.h},pk_names[i],21,a->ink,"left");
        snprintf(count,sizeof count,"%d 款",p->platforms[i]);
        pk_text(c,(Box){b.x+188,b.y,78,b.h},count,18,a->muted,"right");
    }
}
static void pk_empty(Canvas *c,DeskPocket *p,int tall){
    const HomePalette *a=c->palette;Box b=pk_clear_filter(tall);int y=b.y-68;
    const char *title=p->system?"这个平台暂无匹配的游戏":p->tab==1?"最近还没玩过游戏":"还没有收藏游戏";
    const char *hint=p->system?"试试其他平台，或清除筛选条件":p->tab==1?"开始游戏后，这里会按游玩顺序排列":"点封面上的心形按钮，把喜欢的游戏放到这里";
    rect(c,(Box){471,y-163,82,82},41,a->paper);
    pk_glyph(c,p->system?"library":p->tab==1?"history":"heart",(Box){471,y-163,82,82},37,a->muted);
    pk_text(c,(Box){90,y-66,844,54},title,29,a->ink,"center");
    pk_text(c,(Box){90,y-4,844,38},hint,20,a->muted,"center");
    if(p->toolbar==PK_RESET)surface(c,pk_pad_box(b,6),35,a->page,a->ink);
    rect(c,b,29,a->ink);pk_text(c,b,"查看全部游戏",21,a->page,"center");
}
static void pk_stamp(DeskPocket *p,const PocketShot *shot,char text[56]){
    time_t t=(time_t)shot->stamp;struct tm local,*when=t>0&&desk_local_time(p->shot_zone,t,&local,NULL)?&local:NULL;
    if(when&&when->tm_year>=120&&when->tm_year<300&&strftime(text,56,"%Y-%m-%d  %H:%M",when))return;
    snprintf(text,56,"第 %llu 帧",(unsigned long long)shot->frames);
}
static void pk_feature(Canvas *c,DeskPocket *p,int tall){
    int i=p->selected;PocketEntry *g=&p->games[i];const PocketHistory *h=pocket_stats(p,i);
    Box hero=pk_hero(tall);int x=hero.x+42,y=hero.y;
    char name[192],line[72];pk_artwork(c,p,i,hero,23,1);
    Box system={x,y+(tall?68:34),tall?87:68,tall?40:32};
    rect(c,system,9,"#30374D");pk_text(c,system,pk_names[g->kind+1],tall?22:17,"#EDF0FA","center");
    pk_text(c,(Box){system.x+system.w+16,system.y,275,system.h},i<PK_DEMOS?pk_genre[i]:"本地游戏",tall?23:19,"#D3DAEA","left");
    pk_name(p,i,i<PK_DEMOS?14:16,name);
    pk_text(c,(Box){x-3,y+(tall?124:78),421,tall?98:77},name,i<PK_DEMOS?(tall?66:54):35,"#FFFFFF","left");
    pk_text(c,(Box){x,y+(tall?226:158),426,38},i<PK_DEMOS?pk_tips[i]:pk_systems[g->kind],tall?25:20,"#E3E8F4","left");
    int baseline=y+(tall?295:205);
    if(p->shots[0].valid>0){
        char stamp[56];pk_stamp(p,p->shots,stamp);snprintf(line,sizeof line,"上次游玩  %s",stamp);
    }else if(i<PK_DEMOS&&g->best>=0)snprintf(line,sizeof line,"最高分  %d",g->best);
    else pk_duration(p,i,line);
    svg_icon(c,"history",(Box){x,baseline+6,20,20},"#BFC9DB");
    pk_text(c,(Box){x+30,baseline,364,32},line,18,"#D3D9E9","left");
    Box play=pk_primary(tall,PK_PLAY);
    rect(c,play,play.h/2,"#FAFAFC");int side=tall?27:23;
    svg_icon(c,"play",(Box){x+(tall?33:26),play.y+(play.h-side)/2,side,side},"#15171D");
    pk_text(c,(Box){x+(tall?72:59),play.y,129,play.h},p->shots[0].valid>0?"继续游戏":p->pad.kind?"全屏启动":"开始游戏",tall?25:21,"#15171D","left");
    for(int k=0;k<(p->details?1:2);k++){
        int action=k?PK_DETAILS:PK_FAVORITE,fav=!k&&h&&h->favorite;
        Box b=pk_primary(tall,action);int focus=p->toolbar==action;
        if(focus)rect(c,pk_pad_box(b,4),b.h/2+4,"#FFFFFF");
        surface(c,b,b.h/2,fav?"#FADDE4":"#252C41",focus?"#121827":fav?"#FADDE4":"#4A5267");
        pk_glyph(c,k?"info":"heart",b,tall?32:25,fav?"#AA2343":"#FFFFFF");
    }
}
static void pk_wide_cover(Canvas *c,DeskPocket *p,int idx,Box b){
    const HomePalette *a=c->palette;PocketEntry *g=&p->games[idx];
    const PocketHistory *h=pocket_stats(p,idx);int fav=h&&h->favorite,single=pk_shelf_size(p)==1;
    char title[192],meta[124],duration[48];
    rect(c,b,13,a->paper);Box art={b.x+12,b.y+12,single?242:194,b.h-24};
    pk_artwork(c,p,idx,art,10,0);
    int x=art.x+art.w+22,w=b.x+b.w-x-14;
    pk_name(p,idx,single?30:11,title);pk_text(c,(Box){x,b.y+17,w-42,40},title,24,a->ink,"left");
    snprintf(meta,sizeof meta,"%s   ·   %s",pocket_label(g->kind),idx<PK_DEMOS?pk_genre[idx]:"本地游戏");
    pk_text(c,(Box){x,b.y+61,w,32},meta,18,a->muted,"left");
    pk_duration(p,idx,duration);
    if(single){
        pk_text(c,(Box){x,b.y+105,368,34},idx<PK_DEMOS?pk_tips[idx]:pk_systems[g->kind],19,a->muted,"left");
        pk_text(c,(Box){b.x+b.w-260,b.y+79,232,33},"游玩时长",18,a->muted,"right");
        pk_text(c,(Box){b.x+b.w-260,b.y+108,232,36},duration,20,a->ink,"right");
    }else{
        svg_icon(c,"clock",(Box){x,b.y+114,18,18},a->muted);
        pk_text(c,(Box){x+26,b.y+105,w-26,34},duration,18,a->ink,"left");
    }
    pk_glyph(c,"heart",pk_pin_target(b),22,fav?(a==&home_dark?"#FFA0B7":"#B92D50"):a->muted);
}
static void pk_gallery(Canvas *c,DeskPocket *p,int tall){
    const HomePalette *a=c->palette;char title[192];int first=p->page*PK_SHELF;
    pk_feature(c,p,tall);
    pk_marker(c,"pk-shelf",pk_pad_box(pk_cover(p,p->cursor-first,tall),7),18,a->ink,!p->toolbar);
    for(int k=0;k<PK_SHELF&&first+k<p->visible;k++){
        Box b=pk_cover(p,k,tall);int idx=p->order[first+k],cy=b.y+b.h+(tall?7:9),tag=tall?84:55;
        rect(c,pk_pad_box(b,4),15,a->page);
        if(pk_compact_shelf(p,tall)){pk_wide_cover(c,p,idx,b);continue;}
        pk_artwork(c,p,idx,b,12,0);
        const PocketHistory *h=pocket_stats(p,idx);
        if(h&&h->favorite){
            Box badge={b.x+b.w-42,b.y+10,32,32};rect(c,badge,16,"#171A24");
            pk_glyph(c,"heart",badge,18,"#FFA0B7");
        }
        pk_name(p,idx,tall?26:14,title);
        pk_text(c,(Box){b.x,cy,b.w-tag,45},title,tall?25:20,a->ink,"left");
        pk_text(c,(Box){b.x+b.w-tag,cy,tag,45},pocket_label(p->games[idx].kind),tall?21:16,a->muted,"right");
    }
}
static void pk_list_view(Canvas *c,DeskPocket *p,int tall){
    const HomePalette *a=c->palette;char name[192],summary[94];int first=p->page*PK_ROWS;
    int n=clamp(p->visible-first,0,PK_ROWS);
    pk_marker(c,"pk-row",pk_row(p->cursor-first,tall),16,a->selected,!p->toolbar);
    for(int i=0;i<n;i++){
        Box b=pk_row(i,tall);int k=p->order[first+i],cy=b.y+b.h/2;
        Box cover={b.x+14,b.y+12,tall?237:115,b.h-24};int x=cover.x+cover.w+23;
        const PocketHistory *h=pocket_stats(p,k);int fav=h&&h->favorite;
        pk_artwork(c,p,k,cover,10,0);
        pk_name(p,k,tall?22:32,name);
        pk_text(c,(Box){x,cy-(tall?49:35),598-x,tall?48:34},name,tall?26:23,a->ink,"left");
        const char *story=k<PK_DEMOS?pk_genre[k]:"本地游戏";
        snprintf(summary,sizeof summary,"%s   ·   %s",pocket_label(p->games[k].kind),story);
        pk_text(c,(Box){x,cy+(tall?6:4),598-x,tall?40:30},summary,tall?21:17,a->muted,"left");
        char played[48];pk_duration(p,k,played);
        if(h&&h->runs){
            snprintf(summary,sizeof summary,"玩过 %u 次",h->runs);
            pk_text(c,(Box){609,cy-35,210,34},summary,18,a->ink,"right");
        }
        pk_text(c,(Box){609,cy+(h&&h->runs?4:-17),210,34},played,17,a->muted,"right");
        for(int j=0;j<2;j++){
            Box tool=pk_row_tool(b,!j);
            int focus=k==p->selected&&p->toolbar==(j?PK_DETAILS:PK_FAVORITE);
            if(focus)rect(c,tool,28,a->ink);
            pk_glyph(c,j?"info":"heart",tool,25,focus?a->page:!j&&fav?(a==&home_dark?"#FFA0B7":"#B92D50"):a->muted);
        }
    }
    segment(c,36,tall?1212:664,988,tall?1212:664,1,a->edge);
}
static void pk_details(Canvas *c,DeskPocket *p,int tall){
    const HomePalette *a=c->palette;int i=p->selected;
    const PocketHistory *h=pocket_stats(p,i);PocketEntry *g=&p->games[i];
    char name[192],genre[80];pk_name(p,i,18,name);
    pk_artwork(c,p,i,(Box){36,94,952,tall?288:224},20,1);
    pk_text(c,(Box){70,tall?127:110,500,64},name,i<PK_DEMOS?45:34,"#FFFFFF","left");
    snprintf(genre,sizeof genre,"%s    /    %s",pocket_label(g->kind),i<PK_DEMOS?pk_genre[i]:"本地游戏");
    pk_text(c,(Box){72,tall?202:174,404,40},genre,21,"#E2E6F3","left");
    Box play=pk_detail_button(tall,PK_PLAY),reset=pk_detail_button(tall,PK_RESTART),fav=pk_detail_button(tall,PK_FAVORITE);
    rect(c,play,28,"#FAFAFC");svg_icon(c,"play",(Box){play.x+28,play.y+16,24,24},"#15171D");
    pk_text(c,(Box){play.x+62,play.y,126,56},p->shots[0].valid>0?"继续游戏":"开始游戏",22,"#15171D","left");
    surface(c,reset,28,"#1F2432","#EDEFF3");pk_text(c,reset,"重新开始",21,"#FFFFFF","center");
    surface(c,fav,28,"#1F2432","#A7B0C2");pk_glyph(c,"heart",fav,25,h&&h->favorite?"#FFA0B7":"#FFFFFF");
    if(p->toolbar==PK_RESTART||p->toolbar==PK_FAVORITE){
        Box b=pk_detail_button(tall,p->toolbar);rect(c,(Box){b.x+8,b.y+61,b.w-16,4},2,"#FFFFFF");
    }
    int top=tall?399:328,height=tall?88:66;
    rect(c,(Box){36,top,952,height},16,a->paper);
    char score[48],duration[48],runs[48];pk_duration(p,i,duration);
    if(i>=PK_DEMOS)snprintf(score,sizeof score,"%s",pocket_label(g->kind));
    else if(g->best>=0)snprintf(score,sizeof score,"%d 分",g->best);
    else snprintf(score,sizeof score,"暂无成绩");
    if((!h||!h->runs)&&g->best>=0)snprintf(runs,sizeof runs,"暂无记录");
    else snprintf(runs,sizeof runs,"%u 次",h?h->runs:0);
    const char *labels[]={i<PK_DEMOS?"最高分":"游戏平台","游玩时长","启动次数"};
    const char *icons[]={i<PK_DEMOS?"trophy":"library","clock","history"};
    const char *values[]={score,duration,runs};
    for(int j=0;j<3;j++){
        int x=36+j*317;
        if(j)segment(c,x,top+height/4,x,top+height*3/4,1,a->edge);
        svg_icon(c,icons[j],(Box){x+24,top+height/2-11,22,22},a->muted);
        pk_text(c,(Box){x+55,top,93,height},labels[j],18,a->muted,"left");
        pk_text(c,(Box){x+140,top,154,height},values[j],strlen(values[j])>14?17:21,a->ink,"right");
    }
    int headline=tall?505:400;
    pk_text(c,(Box){36,headline,360,48},"游戏存档",26,a->ink,"left");
    pk_text(c,(Box){405,headline,582,48},p->pad.kind?"方向键选择  ·  A 读取":"点选存档继续游戏",18,a->muted,"right");
    const char *labels2[]={"自动","位置 1","位置 2","位置 3"};
    for(int k=0;k<4;k++){
        Box b=pk_save_box(tall,k);PocketShot *shot=p->shots+k;
        int focus=p->toolbar==PK_LOAD-k||(!p->toolbar&&!k&&shot->valid>0);
        if(focus)rect(c,pk_pad_box(b,4),17,a->ink);
        surface(c,b,13,a->paper,a->edge);
        if(shot->valid==2){
            cJSON *r=node(c,"rect",NULL,b,"#10141B");cJSON_AddBoolToObject(r,"pocketArt",1);
            cJSON_AddNumberToObject(r,"snapshot",k+1);cJSON_AddNumberToObject(r,"revision",i+256*(4*p->shot_revision+k));
            cJSON_AddNumberToObject(r,"radius",13*c->scale);
        }else pk_text(c,b,shot->valid==1?"旧版存档":shot->valid?"不可用":"空",tall?29:21,a->muted,"center");
        Box tab={b.x+10,b.y+10,k?79:62,32};rect(c,tab,10,focus?"#FAFAFC":"#252B36");
        pk_text(c,tab,labels2[k],17,focus?"#15171D":"#F6F7FB","center");
        char stamp[56]="—";if(shot->valid>0)pk_stamp(p,shot,stamp);
        pk_text(c,(Box){b.x,b.y+b.h+6,b.w,38},stamp,tall?21:17,shot->valid>0?a->ink:a->muted,"center");
    }
    int y=tall?1301:687;
    segment(c,36,y-11,988,y-11,1,a->edge);
    pk_text(c,(Box){36,y,940,50},i<PK_DEMOS?pk_tips[i]:pk_systems[g->kind],20,a->ink,"left");
    pk_text(c,(Box){432,y,556,50},"暂停或退出时自动保存",18,a->muted,"right");
}
static void pk_library(Canvas *c,DeskPocket *p,int tall){
    pk_header(c,p);
    if(p->details)pk_details(c,p,tall);
    else{
        pk_tabs(c,p,tall);
        if(!p->visible)pk_empty(c,p,tall);
        else{
            if(p->list)pk_list_view(c,p,tall);else pk_gallery(c,p,tall);
            pk_pager(c,p,tall);
        }
        if(p->filter_open)pk_filter_menu(c,p,tall);
    }
    if(*p->message){
        const HomePalette *a=c->palette;char notice[192];preview_line(p->message,52,notice);
        int y=p->details?24:p->list?(tall?1241:673):tall?1314:729;
        int x=p->details?285:p->list?36:90;
        int w=p->details?(p->pad.kind?265:490):p->list?646:844;
        if(p->details&&p->pad.kind)preview_line(p->message,26,notice);
        rect(c,(Box){x,y,w,p->list||p->details?50:36},10,p->list||p->details?a->selected:a->page);
        pk_text(c,(Box){x+2,y,w-4,p->list||p->details?50:36},notice,18,a->ink,"center");
    }
}
static void pk_lcd(Canvas *c,Box b,int framed){
    if(framed)surface(c,pk_pad_box(b,9),15,"#101012",c->palette->edge);
    node(c,"rect","pocket-lcd",b,"#101012");
}
static void pk_pause_menu(Canvas *c,DeskPocket *p,int tall){
    const HomePalette *a=c->palette;int list[PK_MENU_CAP],n=pocket_menu(p,list);
    char name[192],status[100];pk_name(p,p->selected,tall?31:16,name);
    Box column=pk_option(0,tall);int x=column.x,y=column.y;
    Box frame=pk_fit(p->core,tall?(Box){112,42,800,658}:(Box){50,120,458,528});
    pk_lcd(c,frame,1);
    snprintf(status,sizeof status,"%s   ·   %s",pocket_label(p->games[p->selected].kind),p->fault?"已停止":p->pad.kind?"已暂停   ·   手柄已连接":"已暂停");
    pk_text(c,(Box){x,y-135,column.w,34},status,20,a->muted,"left");
    pk_text(c,(Box){x,y-96,column.w,68},name,tall?38:35,a->ink,"left");
    for(int i=0;i<n;i++)rect(c,pk_option(i,tall),16,a->paper);
    pk_marker(c,"pk-pause",pk_option(p->focus%n,tall),16,a==&home_dark?"#414349":"#DEE2E7",1);
    for(int i=0;i<n;i++){
        const char *caption=list[i]==PK_RESUME?"继续游戏":list[i]==PK_SOUND?"游戏声音":
            list[i]==PK_ZOOM?"全屏模式":list[i]==PK_QUICK?"快捷设置与存档":list[i]==PK_DISCARD?"放弃未保存进度并退出":p->save_error?"重试保存并返回游戏库":"返回游戏库";
        const char *glyph=list[i]==PK_RESUME?"play":list[i]==PK_SOUND?(p->muted?"volume-x":"volume-2"):
            list[i]==PK_ZOOM?"maximize":list[i]==PK_QUICK?"settings":list[i]==PK_DISCARD?"x":"library";
        const char *color=a->ink;
        Box b=pk_option(i,tall);
        svg_icon(c,glyph,(Box){b.x+24,b.y+b.h/2-13,26,26},color);
        pk_text(c,(Box){b.x+69,b.y,b.w-88,b.h},caption,tall?26:22,color,"left");
        if(list[i]==PK_SOUND||list[i]==PK_ZOOM){
            int on=list[i]==PK_SOUND?!p->muted:p->zoom;
            pk_text(c,(Box){b.x+b.w-96,b.y,68,b.h},on?"开":"关",21,color,"right");
        }
    }
    const char *hint=*p->message?p->message:p->audio_failed?"声音设备不可用，当前为静音":"";
    label(c,NULL,(Box){x,pk_option(n,tall).y+9,column.w,74},hint,18,a->muted,"left");
}
static Box pk_display(DeskPocket *p,int tall,int full){
    Box b=full?(Box){0,0,1024,tall?1365:768}:pk_screen(pocket_platform(p->core),tall);
    if(p->aspect==2){if(!full&&!tall)b=(Box){224,104,576,503};return b;}
    if(!p->aspect)return pk_fit(p->core,b);
    int w=b.w,h=w*3/4;if(h>b.h){h=b.h;w=h*4/3;}
    return (Box){b.x+(b.w-w)/2,b.y+(b.h-h)/2,w,h};
}
static void pk_opacity(Canvas *c,int alpha){
    if(alpha<100&&c->nodes->child)cJSON_AddNumberToObject(c->nodes->child->prev,"opacity",alpha/100.);
}
static void pk_play(Canvas *c,DeskPocket *p,int tall){
    const HomePalette *a=c->palette;int dark=a==&home_dark;
    int edit=p->panel==PK_LAYOUT;
    if(!edit&&p->zoom){pk_lcd(c,pk_display(p,tall,1),0);return;}
    if(!edit){
    char name[192];pk_name(p,p->selected,36,name);
    for(int i=0;i<2;i++){
        Box b=i?pk_zoom:pk_hold;
        rect(c,b,16,a->paper);
        svg_icon(c,i?"maximize":"pause",(Box){b.x+21,b.y+15,22,22},a->ink);
        pk_text(c,(Box){b.x+54,b.y,61,b.h},i?"全屏":"暂停",20,a->ink,"left");
    }
    pk_text(c,(Box){162,22,700,52},name,25,a->ink,"center");
    }
    pk_lcd(c,pk_display(p,tall,0),1);
    static const char *labels[]={"chevron-down","chevron-left","chevron-right","chevron-down","B","A","SELECT","START","L","R"};
    Box middle=pk_control(p,0,tall);int depth=tall?7:4;
    const char *face=dark?"#393B40":"#FFFFFF",*shadow=dark?"#101114":"#CFD1D6";
    /* Connected d-pad. The centre is a thumb rest, not a fifth button. */
    for(int i=0;i<pk_key_count(p);i++){
        Box b=pk_key(p,i,tall);b.y+=depth;
        int alpha=p->layout.keys[tall][pk_group(i)].alpha;
        if(alpha==100){rect(c,b,i<4?middle.w/5:b.h/2,shadow);}
        if(edit&&pk_group(i)==p->group){b.y-=depth;rect(c,pk_pad_box(b,4),i<4?middle.w/5:b.h/2+4,dark?"#7FD9C0":"#17634F");}
    }
    int inset=middle.w/5,opacity=p->layout.keys[tall][0].alpha;
    rect(c,(Box){middle.x-inset,middle.y,middle.w+2*inset,middle.h},0,face);pk_opacity(c,opacity);
    rect(c,(Box){middle.x,middle.y-inset,middle.w,middle.h+2*inset},0,face);pk_opacity(c,opacity);
    for(int i=0;i<pk_key_count(p);i++){
        Box key=pk_key(p,i,tall);char id[28];snprintf(id,sizeof id,"pocket-key-%d",i);
        const char *fill=i==5?a->ink:i==4?(dark?"#51545C":"#DFE1E5"):i<4?face:a->paper;
        const char *ink=i==5?a->page:a->ink;
        int alpha=p->layout.keys[tall][pk_group(i)].alpha;
        cJSON *button=node(c,"rect",id,key,fill);pk_opacity(c,alpha);
        cJSON_AddNumberToObject(button,"radius",(i<4?middle.w/5:key.h/2)*c->scale);
        cJSON_AddNumberToObject(button,"buttonMask",pk_buttons[i]);
        cJSON_AddStringToObject(button,"pressedColor",i==5?(dark?"#8ED8C0":"#155D50"):(dark?"#68757C":"#AACDC3"));
        if(i<4){
            int side=tall?46:29;
            cJSON *glyph=node(c,"icon",i?NULL:"pocket-up",(Box){key.x+(key.w-side)/2,key.y+(key.h-side)/2,side,side},ink);
            cJSON_AddStringToObject(glyph,"icon",labels[i]);
        }else pk_text(c,key,labels[i],i<=5?(tall?48:34):i>=8?24:17,ink,"center");
        pk_opacity(c,alpha);
    }
    int r=tall?19:11;
    rect(c,(Box){middle.x+middle.w/2-r,middle.y+middle.h/2-r,2*r,2*r},r,dark?"#303238":"#EEEFF2");pk_opacity(c,opacity);
}
#include "pocket_panels.inc"
cJSON *desk_pocket_scene(Desk *d){
    int tall=d->height>d->width;cJSON *scene=cJSON_CreateObject();DeskPocket *p=d->pocket;
    Canvas c={cJSON_AddArrayToObject(scene,"nodes"),d->width/1024.,d->height/(tall?1365.:768.),0,0,NULL};
    c.palette=!strcmp(dj_str(d->settings,"theme","dark"),"light")?&home_light:&home_dark;c.scale=fmin(c.sx,c.sy);
    cJSON_AddNumberToObject(scene,"width",d->width);cJSON_AddNumberToObject(scene,"height",d->height);
    cJSON_AddStringToObject(scene,"background",p->core&&!p->paused&&p->zoom?"#0D0E10":c.palette->page);
    cJSON_AddStringToObject(scene,"id",!p->core?(p->details?"pocket-details":"pocket-library"):p->paused?"pocket-paused":"pocket-game");
    if(!p->core)pocket_previews(d);
    if(p->panel)pk_panels(&c,d,tall);else if(!p->core)pk_library(&c,p,tall);else if(p->paused)pk_pause_menu(&c,p,tall);else pk_play(&c,p,tall);
    return scene;
}
