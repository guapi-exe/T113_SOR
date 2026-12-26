/* Only metadata lives here. Never parse an external cartridge's save to infer scores. */
static void pocket_digest(const void *bytes,size_t length,char key[65]){
    DscSha256 sha;unsigned char digest[32];
    dsc_sha_init(&sha);dsc_sha_update(&sha,bytes,length);dsc_sha_final(&sha,digest);dsc_sha_hex(digest,key);
}
static int history_path(Desk *d,char path[DESK_PATH],int create){
    char dir[DESK_PATH];
    return snprintf(dir,sizeof dir,"%s/pocket",d->state_dir)<DESK_PATH&&(!create||desk_mkdir(dir))&&
           snprintf(path,DESK_PATH,"%s/library.json",dir)<DESK_PATH-4;
}
static int history_lookup(const DeskPocket *p,const char *id){
    for(int i=0;i<p->history_count;i++)if(!strcmp(p->history[i].id,id))return i;
    return -1;
}
static void history_load(Desk *d){
    DeskPocket *p=d->pocket;char path[DESK_PATH];p->history_error=1;
    if(!history_path(d,path,0))return;
    errno=0;char *text=desk_read(path,131072);
    if(!text){p->history_error=errno!=ENOENT;return;}
    cJSON *doc=dj_parse(text);free(text);
    cJSON *rows=dj_get(doc,"games");
    if(dj_num(doc,"version",0)!=1||!cJSON_IsArray(rows)||cJSON_GetArraySize(rows)>PK_HISTORY)goto done;
    for(cJSON *r=rows->child;r;r=r->next){
        const char *id=dj_str(r,"id","");
        double last=dj_num(r,"last",-1),elapsed=dj_num(r,"ms",-1),runs=dj_num(r,"runs",-1);
        if(strlen(id)!=64||strspn(id,"0123456789abcdef")!=64||history_lookup(p,id)>=0||
           last<0||last>1e15||floor(last)!=last||elapsed<0||elapsed>1e15||floor(elapsed)!=elapsed||
           runs<0||runs>1e9||floor(runs)!=runs||((runs>0)!=(last>0))||!cJSON_IsBool(dj_get(r,"favorite")))goto done;
        PocketHistory *h=&p->history[p->history_count++];
        const char *rom=dj_str(r,"rom","");
        if(strlen(rom)==64&&strspn(rom,"0123456789abcdef")==64)memcpy(h->rom,rom,65);
        memcpy(h->id,id,65);h->last=(uint64_t)last;h->elapsed_ms=(uint64_t)elapsed;
        double score=dj_num(r,"recordScore",-1);h->record_score=score>=0&&score<=255?(int)score:-1;
        h->runs=(unsigned)runs;h->favorite=dj_bool(r,"favorite",0);
        if(h->last>p->sequence)p->sequence=h->last;
    }
    p->history_error=0;
done:
    cJSON_Delete(doc);
    if(p->history_error){p->history_count=0;p->sequence=0;}
}
static int history_write(Desk *d){
    DeskPocket *p=d->pocket;char path[DESK_PATH],why[DESK_ERR];
    if(!p->history_dirty)return 1;
    if(p->history_error||!history_path(d,path,1))return 0;
    int ok=0;cJSON *doc=cJSON_CreateObject(),*rows=NULL;
    if(!doc||!cJSON_AddNumberToObject(doc,"version",1)||!(rows=cJSON_AddArrayToObject(doc,"games")))goto done;
    for(int i=0;i<p->history_count;i++){
        const PocketHistory *h=&p->history[i];if(!h->favorite&&!h->runs)continue;
        cJSON *row=cJSON_CreateObject();if(!row)goto done;
        cJSON_AddItemToArray(rows,row);
        if((*h->rom&&!cJSON_AddStringToObject(row,"rom",h->rom))||!cJSON_AddStringToObject(row,"id",h->id)||!cJSON_AddBoolToObject(row,"favorite",h->favorite)||
           !cJSON_AddNumberToObject(row,"last",(double)h->last)||!cJSON_AddNumberToObject(row,"runs",h->runs)||
           !cJSON_AddNumberToObject(row,"recordScore",h->record_score)||!cJSON_AddNumberToObject(row,"ms",(double)h->elapsed_ms))goto done;
    }
    ok=desk_write_json(path,doc,why);if(ok)p->history_dirty=0;
done:
    cJSON_Delete(doc);return ok;
}
/* Keep records when a TF card is removed. Recycle only older unpinned entries
 * that are no longer in the library. The order does not depend on the RTC. */
static PocketHistory *history_entry(DeskPocket *p,int index){
    PocketEntry *g=&p->games[index];
    if(g->record>=0)return &p->history[g->record];
    int slot=p->history_count;
    if(slot<PK_HISTORY)p->history_count++;
    else{
        slot=-1;
        for(int i=0;i<PK_HISTORY;i++){
            PocketHistory *h=&p->history[i];if(h->favorite)continue;
            if(!h->runs){slot=i;break;}
            int j=0;while(j<p->count&&p->games[j].record!=i)j++;
            if(j==p->count&&(slot<0||h->last<p->history[slot].last))slot=i;
        }
        if(slot<0)return NULL;
        for(int i=0;i<p->count;i++)if(p->games[i].record==slot)p->games[i].record=-1;
    }
    PocketHistory *h=&p->history[slot];memset(h,0,sizeof *h);
    h->record_score=g->best;memcpy(h->id,g->id,sizeof h->id);g->record=slot;return h;
}
static void select_visible(DeskPocket *p,int pos){
    p->cursor=p->visible&&pos>=0&&pos<p->visible?pos:0;
    p->selected=p->visible?p->order[p->cursor]:-1;
    p->page=p->cursor/pocket_capacity(p);p->toolbar=0;cover_page(p);
}
static void library_filter(DeskPocket *p,int keep){
    p->visible=0;memset(p->totals,0,sizeof p->totals);memset(p->platforms,0,sizeof p->platforms);
    for(int i=0;i<p->count;i++){
        const PocketHistory *h=pocket_stats(p,i);
        int match[]={1,h&&h->runs,h&&h->favorite},system=1+p->games[i].kind;
        if(match[p->tab]){p->platforms[0]++;p->platforms[system]++;}
        if(p->system&&system!=p->system)continue;
        for(int j=0;j<3;j++)p->totals[j]+=match[j];
        if(!match[p->tab])continue;
        int pos=p->visible++;
        if(p->tab==1)while(pos>0&&pocket_stats(p,p->order[pos-1])->last<h->last){
            p->order[pos]=p->order[pos-1];pos--;
        }
        p->order[pos]=i;
    }
    int pos=0;while(pos<p->visible&&p->order[pos]!=keep)pos++;
    if(pos==p->visible)pos=keep<0?0:p->cursor<p->visible?p->cursor:p->visible-1;
    select_visible(p,pos);
}
static void read_best(Desk *d,int index){
    DeskPocket *p=d->pocket;PocketEntry *g=p->games+index;
    const PocketHistory *previous=pocket_stats(p,index);g->best=previous?previous->record_score:-1;
    char path[DESK_PATH];if(snprintf(path,sizeof path,"%s/pocket/%s.sav",d->state_dir,g->id)>=DESK_PATH)return;
    FILE *f=regular(path);if(!f)return;
    if(!fseek(f,0,SEEK_END)&&ftell(f)==(index==PK_GBA?32768:8192)&&!fseek(f,0,SEEK_SET)){
        int score=fgetc(f);
        /* The two Game Boy demos use packed decimal digits (DAA). */
        if(index==PK_GB||index==PK_GBC){
            if(score>=0&&score<=0x99&&(score&15)<=9)g->best=10*(score>>4)+(score&15);
        }else if(score>=0&&(index!=PK_GBA||score!=255))g->best=score;
    }
    fclose(f);
    if(previous&&previous->record_score>g->best)g->best=previous->record_score;
    if(previous&&g->best>previous->record_score){p->history[g->record].record_score=g->best;p->history_dirty=1;}
}
static void library_index(Desk *d){
    DeskPocket *p=d->pocket;
    for(int i=0;i<p->count;i++){
        PocketEntry *g=&p->games[i];g->best=-1;
        if(i<PK_DEMOS){
            size_t size;uint8_t *rom=pocket_builtin(i,&size);
            if(rom){pocket_digest(rom,size,g->id);free(rom);}
        }else{
            /* Scanning must not read up to 128 x 32 MiB of cartridge data. */
            char name[DESK_PATH];snprintf(name,sizeof name,"%s/%s",p->path[g->root],g->name);
            pocket_digest(name,strlen(name),g->id);
        }
        g->record=history_lookup(p,g->id);if(i<PK_DEMOS)read_best(d,i);
    }
    library_filter(p,p->selected);
}
static void toggle_favorite(Desk *d,int index){
    DeskPocket *p=d->pocket;
    if(p->history_error){info(p,"无法读取游戏记录，原文件已保留");return;}
    PocketHistory *h=history_entry(p,index);
    if(!h){info(p,"收藏已满，请先取消其他收藏");return;}
    h->favorite=!h->favorite;p->history_dirty=1;
    if(!history_write(d)){
        h->favorite=!h->favorite;info(p,"收藏未保存，请检查存储空间");return;
    }
    int removed=(p->tab==2&&!h->favorite);
    if(removed)p->details=0;
    info(p,"");library_filter(p,index);
}
static void session_begin(DeskPocket *p){
    PocketHistory *h=history_entry(p,p->selected);if(!h)return;
    memcpy(h->rom,p->rom_id,65);
    if(h->runs<1000000000u)h->runs++;
    h->last=++p->sequence;p->started=desk_millis();p->history_dirty=1;
}
/* Count only active play, never paused time or menu navigation. */
static void session_stop(DeskPocket *p){
    if(!p->core||p->paused)return;
    int slot=p->games[p->selected].record;uint64_t now=desk_millis();
    if(slot>=0&&now>p->started){
        p->history[slot].elapsed_ms+=now-p->started;p->history_dirty=1;
    }
    p->started=0;
}
static void library_return(Desk *d){
    DeskPocket *p=d->pocket;
    if(p->selected<PK_DEMOS)read_best(d,p->selected);
    if(p->rescan_pending)scan(d);else library_filter(p,p->selected);
    if(p->history_error)info(p,"游戏记录不可用，原文件已保留");
    else if(p->games[p->selected].record<0)info(p,"游戏记录已满");
    else if(!history_write(d))info(p,"游玩记录未保存，请检查存储空间");
    else info(p,"");
}
