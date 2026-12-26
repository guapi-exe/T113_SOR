/* Only report physical bits delivered by the controller backend. */
static void pk_pad_test(Canvas *c,DeskPocket *p,int tall){
    const HomePalette *a=c->palette;
    static const char *const kinds[]={"未连接","XInput","Windows","evdev","USB evdev","USB HID","USB Xbox"};
    char subtitle[96];unsigned kind=(unsigned)p->pad.kind;
    unsigned seen=0;for(int i=0;i<12;i++)seen+=!!(p->test_seen&(1u<<i));
    if(kind>0&&kind<sizeof kinds/sizeof *kinds)snprintf(subtitle,sizeof subtitle,"%s    %08X    ·    已检测 %u / 12",kinds[kind],p->pad.model,seen);
    else snprintf(subtitle,sizeof subtitle,"等待连接手柄");
    pk_sheet_head(c,p,"手柄测试",subtitle);
    int top=tall?179:133,step=tall?223:123;
    pk_text(c,(Box){42,top-48,942,34},"按下时高亮，松开后保留检测标记",19,a->muted,"left");
    for(int i=0;i<12;i++){
        int active=!!(p->test_raw&(1u<<i));int j=0;
        while(j<PK_KEYS&&p->map[j]!=i)j++;
        Box b={40+239*(i%4),top+(i/4)*step,226,step-14};
        const char *fg=active?a->page:a->ink;
        const char *name=i<10?pk_button_names[i]:i==10?"Y":"X";
        rect(c,b,18,active?a->ink:a->paper);
        if(p->test_seen&(1u<<i))pk_glyph(c,"check",(Box){b.x+182,b.y+10,31,31},20,active?fg:a==&home_dark?"#8DE1BC":"#167054");
        const char *mapped=i==10?"暂停":i==11?"全屏":j!=i&&j<PK_KEYS?pk_button_names[j]:NULL;
        pk_text(c,(Box){b.x,b.y+b.h/2-(mapped?42:25),b.w,51},name,tall?33:28,fg,"center");
        if(mapped)pk_text(c,(Box){b.x,b.y+b.h/2+8,b.w,38},mapped,18,active?fg:a->muted,"center");
    }
    int y=tall?912:531;
    pk_text(c,(Box){44,y,936,44},"游戏快捷键",24,a->ink,"left");
    const char *keys[]={"SELECT + START","SELECT + L","SELECT + R"};
    const char *labels[]={"暂停 / 退出测试","存档确认","读档确认"};
    for(int i=0;i<3;i++){
        int oy=y+(tall?89:51)+i*(tall?96:48);
        segment(c,44,oy,980,oy,1,a->edge);
        pk_text(c,(Box){47,oy,420,tall?82:46},keys[i],20,a->ink,"left");
        pk_text(c,(Box){538,oy,440,tall?82:46},labels[i],20,a->muted,"right");
    }
}
static unsigned pk_percentile(const DeskPocket *p){
    unsigned sorted[120];if(!p->perf.count)return 0;
    for(unsigned i=0;i<p->perf.count;i++){
        unsigned v=p->perf.gaps[i],j=i;
        while(j&&sorted[j-1]>v){sorted[j]=sorted[j-1];j--;}
        sorted[j]=v;
    }
    return sorted[(p->perf.count*95+99)/100-1];
}
static void pk_diagnostics(Canvas *c,DeskPocket *p,int tall){
    const HomePalette *a=c->palette;char heading[192];pk_name(p,p->selected,28,heading);
    pk_sheet_head(c,p,"性能诊断",heading);
    const double elapsed=p->perf.elapsed_ms/1000.;unsigned rem=0;
    const unsigned budget=pocket_frame_us(p->core,&rem);
    char values[3][48]={"—","—","—"};
    if(elapsed>=.5){
        snprintf(values[0],48,"%.1f FPS",p->perf.timed_frames/elapsed);
        snprintf(values[1],48,"%.1f FPS",p->perf.timed_draws/elapsed);
    }
    if(p->perf.count)snprintf(values[2],48,"%u ms",pk_percentile(p));
    const char *titles[]={"核心模拟","画面提交","提交间隔 P95"};
    const char *accent=a==&home_dark?"#98C7F6":"#235A93";
    int y=tall?145:104,h=tall?185:104;
    for(int i=0;i<3;i++){
        int x=40+i*319;rect(c,(Box){x,y,306,h},17,a->paper);
        pk_text(c,(Box){x+20,y+h/2-39,266,30},titles[i],19,a->muted,"left");
        pk_text(c,(Box){x+20,y+h/2-5,270,52},values[i],tall?34:31,i==1?accent:a->ink,"left");
    }
    int plot=y+h+(tall?25:15),ph=tall?295:161;
    rect(c,(Box){40,plot,944,ph},17,a->paper);
    char note[108];snprintf(note,sizeof note,"最近 %u 次提交间隔",p->perf.count);
    pk_text(c,(Box){64,plot+10,430,40},note,20,a->ink,"left");
    snprintf(note,sizeof note,"峰值 %u ms    ·    ≥ 50 ms   %llu 次",p->perf.peak_ms,(unsigned long long)p->perf.stalls);
    pk_text(c,(Box){495,plot+10,466,40},note,18,a->muted,"right");
    int base=plot+ph-19,span=ph-77;
    segment(c,65,base,960,base,1,a->edge);
    for(unsigned i=0;i<p->perf.count;i++){
        unsigned v=p->perf.gaps[(p->perf.cursor+120-p->perf.count+i)%120];
        int height=clamp((int)v*span/67,2,span);
        rect(c,(Box){65+(int)i*895/120,base-height,5,height},2,v>=50?(a==&home_dark?"#F2AB74":"#A44714"):accent);
    }
    char details[8][64];const char *labels[]={"核心耗时 / 帧","渲染耗时 / 次","跳过提交","时钟重置","音频欠载 / 丢块","手柄断开","自动存档耗时","目标帧率"};
    for(int k=0;k<8;k++)strcpy(details[k],"—");
    if(p->perf.frames)snprintf(details[0],64,"%.2f ms",(double)p->perf.core_ms/p->perf.frames);
    if(p->perf.drawn)snprintf(details[1],64,"%.2f ms",(double)p->perf.render_ms/p->perf.drawn);
    snprintf(details[2],64,"%llu 次",(unsigned long long)p->perf.skipped);
    snprintf(details[3],64,"%llu 次",(unsigned long long)p->perf.late);
#if defined(DESK_WITH_ALSA) && defined(__linux__)
    snprintf(details[4],64,"%llu / %llu",(unsigned long long)p->perf.underruns,(unsigned long long)p->perf.drops);
#else
    snprintf(details[4],64,"仅设备端");
#endif
    snprintf(details[5],64,"%llu 次",(unsigned long long)p->perf.disconnects);
    if(p->auto_bank)snprintf(details[6],64,"%llu ms",(unsigned long long)p->perf.save_ms);
    if(budget)snprintf(details[7],64,"%.2f FPS",1000000./budget);
    int list=plot+ph+(tall?35:17),row=tall?132:65;
    for(int i=0;i<8;i++){
        int x=44+(i%2)*488,oy=list+(i/2)*row;
        if(i>=2)segment(c,x,oy,x+448,oy,1,a->edge);
        pk_text(c,(Box){x,oy,235,row},labels[i],tall?24:20,a->muted,"left");
        pk_text(c,(Box){x+239,oy,207,row},details[i],tall?24:21,a->ink,"right");
    }
    pk_text(c,(Box){40,tall?1250:693,944,51},elapsed<.5?"继续游玩后查看采样结果":"统计本次游玩，暂停时间不计入帧率",19,a->muted,"center");
}
