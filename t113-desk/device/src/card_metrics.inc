/* Per-card scene budget. A hit never counts as a new Lua render or a presented frame. */
static uint64_t card_period(const DeskCard *c){
    const char *choice=dj_str(c->settings,"dscEvery","auto");
    static const unsigned seconds[]={1,2,5,10,30,60,300};
    if(strcmp(choice,"auto")){
        char *end=NULL;unsigned long n=strtoul(choice,&end,10);
        if(end&&!*end)for(size_t i=0;i<sizeof seconds/sizeof *seconds;i++)if(n==seconds[i])return n*1000;
    }
    return (uint64_t)dj_num(c->manifest,"refreshMs",1000);
}
static void clear_preview(DeskCard *c){cJSON_Delete(c->preview_cache);c->preview_cache=NULL;c->preview_until=0;c->preview_bytes=0;}
/* Coarse refresh preferences limit samples, not connection changes. */
static void monitor_pc_phase(Desk *d,uint64_t now){
    int phase=desk_pc_phase(d,now);
    if(phase==d->computer_phase)return;
    d->computer_phase=phase;
    DeskCard *card=desk_find(d,"pc-monitor");
    if(card&&card->builtin){clear_preview(card);card->next_refresh=0;}
}
void desk_card_invalidate(Desk *d,const char *id){
    DeskCard *c=desk_find(d,id);if(c)clear_preview(c);
}
void desk_card_invalidate_auto(Desk *d,const char *id){
    DeskCard *c=desk_find(d,id);
    if(c&&!strcmp(dj_str(c->settings,"dscEvery","auto"),"auto"))clear_preview(c);
}
/* Default tab applies once per explicit open. Never reset a live editor or start a camera. */
void desk_card_open(Desk *d,DeskCard *c){
    (void)d;
    if(!c)return;
    clear_preview(c);
    if(!c->builtin||!strcmp(c->id,"pc-monitor")||dj_get(c->state,"editor"))return;
    const char *section=dj_str(c->settings,"dscStart","last");
    if(!strcmp(section,"last")||!*section)return;
    cJSON *defs=dj_get(c->manifest,"settings");
    for(cJSON *k=defs?defs->child:NULL;k;k=k->next)if(!strcmp(dj_str(k,"key",""),"dscStart")){
        const cJSON *opts=dj_get(k,"options");
        for(cJSON *v=opts?opts->child:NULL;v;v=v->next)if(cJSON_IsString(v)&&!strcmp(v->valuestring,section)){
            dj_set(c->state,"section",cJSON_CreateString(section));
            if(!strcmp(c->id,"ai-tasks")){
                cJSON_DeleteItemFromObjectCaseSensitive(c->state,"selected");
                cJSON_DeleteItemFromObjectCaseSensitive(c->state,"tab");
                dj_set(c->state,"page",cJSON_CreateNumber(1));
            }
            if(!strcmp(c->id,"notes")){
                cJSON_DeleteItemFromObjectCaseSensitive(c->state,"selected");
                dj_set(c->state,"listPage",cJSON_CreateNumber(1));
            }
            if(!strcmp(c->id,"printers"))cJSON_DeleteItemFromObjectCaseSensitive(c->state,"confirm");
            return;
        }
    }
}
/* Store the most recent observations; percentiles are sorted only on demand. */
static void card_time(DeskCardTimes *t,uint64_t index,uint64_t us){
    t->us[index%DESK_CARD_TIMES]=(uint32_t)(us>UINT32_MAX?UINT32_MAX:us);
}
static int time_compare(const void *l,const void *r){
    uint32_t a=*(const uint32_t*)l,b=*(const uint32_t*)r;return (a>b)-(a<b);
}
static unsigned card_p95(const DeskCardTimes *t,uint64_t count){
    if(!count)return 0;
    unsigned n=count>DESK_CARD_TIMES?DESK_CARD_TIMES:(unsigned)count;
    uint32_t sorted[DESK_CARD_TIMES];memcpy(sorted,t->us,n*sizeof(*sorted));
    qsort(sorted,n,sizeof(*sorted),time_compare);return sorted[(n*95-1)/100];
}
/* A composition includes context, script, validation and synchronous renderer
 * work. Shared cards all see the same cost; it is not a hardware scanout FPS. */
static void card_frame(Desk *d,uint64_t mask,uint64_t us){
    unsigned fps=(unsigned)dj_num(d->settings,"fpsLimit",30);
    unsigned budget=1000000/(fps>=1&&fps<=240?fps:30);
    for(size_t i=0;mask&&i<d->card_count;i++,mask>>=1)if(mask&1){
        DeskCardPerf *p=&d->cards[i].perf;
        card_time(&p->frame_times,p->frames++,us);
        p->frame_last=us;p->frame_total+=us;p->frame_budget=budget;
        if(us>p->frame_peak)p->frame_peak=us;
        if(us>budget)p->slow_frames++;
    }
}
static void card_sample(DeskCard *c,uint64_t now,uint64_t us,size_t bytes,int preview,const cJSON *scene){
    DeskCardPerf *p=&c->perf;
    if(!p->renders)p->rate_at=now;
    card_time(&p->lua_times,p->renders,us);p->renders++;p->rate_count++;p->updated_ms=now;p->last_us=us;p->total_us+=us;
    if(!scene)p->failed++;
    p->preview=preview;p->nodes=(unsigned)cJSON_GetArraySize(dj_get(scene,"nodes"));p->heap=(unsigned)bytes;
    if(us>p->peak_us)p->peak_us=us;
    if(p->heap>p->heap_peak)p->heap_peak=p->heap;
    if(p->nodes>p->node_peak)p->node_peak=p->nodes;
    snprintf(p->status,sizeof(p->status),"%.18s",scene?dj_str(scene,"dataStatus","ready"):"error");
    if(now>p->rate_at){
        if(!p->hz||now-p->rate_at>=2000)p->hz=1000.*(p->rate_count-1)/(now-p->rate_at);
        if(now-p->rate_at>=2000){p->rate_at=now;p->rate_count=1;}
    }
}
/* Estimate the retained cJSON allocation, including the independent copies of
 * keys/strings. Size limits apply to the whole set, not just each card. */
enum { PREVIEW_LIMIT=384*1024, PREVIEW_ITEM=96*1024, PREVIEW_COUNT=6 };
static unsigned scene_bytes(const cJSON *j){
    if(!j)return 0;
    unsigned bytes=sizeof(*j)+16;
    if(j->string)bytes+=(unsigned)strlen(j->string)+17;
    if(j->valuestring)bytes+=(unsigned)strlen(j->valuestring)+17;
    for(const cJSON *a=j->child;a;a=a->next){
        bytes+=scene_bytes(a);if(bytes>PREVIEW_ITEM)break;
    }
    return bytes;
}
static void card_cache(Desk *d,DeskCard *c,const cJSON *scene,uint64_t now,int light){
    unsigned size=scene_bytes(scene);if(size>PREVIEW_ITEM)return;
    for(;;){
        DeskCard *first=NULL;unsigned count=0,total=0;
        for(size_t i=0;i<d->card_count;i++){
            DeskCard *v=&d->cards[i];if(!v->preview_cache)continue;
            if(v->preview_until<=now){clear_preview(v);continue;}
            count++;total+=v->preview_bytes;
            if(!first||first->preview_used>v->preview_used)first=v;
        }
        if(!first||(count<PREVIEW_COUNT&&total+size<=PREVIEW_LIMIT))break;
        clear_preview(first);
    }
    c->preview_cache=dj_clone(scene);if(!c->preview_cache)return;
    c->preview_bytes=size;c->preview_light=light;c->preview_focus=d->home.option;
    c->preview_used=now;c->preview_second=time(NULL);
    c->preview_until=now+card_period(c);
    if(c->next_refresh>now&&c->next_refresh<c->preview_until)c->preview_until=c->next_refresh;
}
cJSON *desk_card_scene(Desk *d,DeskCard *c){
    char error[DESK_ERR]={0};size_t heap=0;
    if(!c)return error_scene(d->width,d->height,"DSC","Install or enable a card in the desktop manager.");
    uint64_t now=desk_millis();
    int preview=d->home.enabled&&!d->focused,light=!strcmp(dj_str(d->settings,"theme",""),"light");
    int automatic=!strcmp(dj_str(c->settings,"dscEvery","auto"),"auto");
    int cache=preview&&c->builtin;
    for(size_t i=0;i<d->card_count;i++)if(c==&d->cards[i]){d->frame_cards|=UINT64_C(1)<<i;break;}
    if(cache&&!strcmp(c->id,"pc-monitor"))monitor_pc_phase(d,now);
    if(cache&&c->preview_cache&&c->preview_until>now&&c->preview_light==light&&c->preview_focus==d->home.option&&
       (!automatic||strcmp(c->id,"clock")||c->preview_second==time(NULL))&&
       dj_num(c->preview_cache,"width",0)==d->width&&dj_num(c->preview_cache,"height",0)==d->height){
        cJSON *copy=dj_clone(c->preview_cache);if(copy){c->perf.hits++;c->preview_used=now;return copy;}
    }
    if(cache)c->perf.misses++;
    clear_preview(c);
    uint64_t start=desk_micros();cJSON *ctx=desk_context(d,c);
    uint64_t call_start=desk_micros();
    cJSON *scene=desk_run_card(d,c,"render",ctx,NULL,error,&heap);
    uint64_t elapsed=desk_micros()-call_start;cJSON_Delete(ctx);
    if(!scene||!desk_scene_valid(scene,error)){
        cJSON_Delete(scene);c->perf.scene_last=desk_micros()-start;card_sample(c,now,elapsed,heap,preview,NULL);
        snprintf(c->error,sizeof(c->error),"%s",error);
        return error_scene(d->width,d->height,dj_str(c->manifest,"name",c->id),error);
    }
    if(!dj_get(scene,"dataStatus"))cJSON_AddStringToObject(scene,"dataStatus","ready");
    *c->error=0;c->perf.scene_last=desk_micros()-start;card_sample(c,now,elapsed,heap,preview,scene);
    if(cache)card_cache(d,c,scene,now,light);
    return scene;
}
cJSON *desk_card_metrics(Desk *d){
    uint64_t now=desk_millis();cJSON *root=cJSON_CreateObject(),*rows=cJSON_AddObjectToObject(root,"cards");
    cJSON_AddNumberToObject(root,"window",DESK_CARD_TIMES);
    cJSON_AddNumberToObject(root,"sharedLuaBytes",(double)d->kit_chunk.size);
    for(size_t i=0;i<d->card_count;i++){
        DeskCard *c=&d->cards[i];DeskCardPerf *p=&c->perf;
        cJSON *v=cJSON_AddObjectToObject(rows,c->id);
        DscSha256 h;unsigned char sum[32];char hex[65];dsc_sha_init(&h);dsc_sha_update(&h,c->source,strlen(c->source));dsc_sha_final(&h,sum);dsc_sha_hex(sum,hex);
        cJSON_AddStringToObject(v,"sourceHash",hex);
        cJSON_AddStringToObject(v,"version",dj_str(c->manifest,"version",""));
        cJSON_AddNumberToObject(v,"refreshMs",(double)card_period(c));
        cJSON_AddNumberToObject(v,"samples",(double)p->renders);
        if(!p->renders)continue;
        cJSON_AddNumberToObject(v,"cacheMisses",(double)p->misses);
        if(p->hits+p->misses)cJSON_AddNumberToObject(v,"cacheHitRate",100.*p->hits/(p->hits+p->misses));
        else cJSON_AddNullToObject(v,"cacheHitRate");
        cJSON_AddNumberToObject(v,"cacheBytes",c->preview_bytes);
        cJSON_AddNumberToObject(v,"compiledBytes",(double)c->chunk.size);
        cJSON_AddNumberToObject(v,"sceneLastUs",(double)p->scene_last);
        cJSON_AddNumberToObject(v,"luaP95Us",card_p95(&p->lua_times,p->renders));
        cJSON_AddNumberToObject(v,"frameSamples",(double)p->frames);
        if(p->frames){
            cJSON_AddNumberToObject(v,"frameLastUs",(double)p->frame_last);
            cJSON_AddNumberToObject(v,"frameAvgUs",(double)p->frame_total/p->frames);
            cJSON_AddNumberToObject(v,"frameP95Us",card_p95(&p->frame_times,p->frames));
            cJSON_AddNumberToObject(v,"framePeakUs",(double)p->frame_peak);
            cJSON_AddNumberToObject(v,"frameBudgetUs",p->frame_budget);
            cJSON_AddNumberToObject(v,"slowFrames",(double)p->slow_frames);
        }
        cJSON_AddStringToObject(v,"status",p->status);cJSON_AddBoolToObject(v,"preview",p->preview);
        cJSON_AddNumberToObject(v,"failures",(double)p->failed);cJSON_AddNumberToObject(v,"cacheHits",(double)p->hits);
        cJSON_AddNumberToObject(v,"nodes",p->nodes);cJSON_AddNumberToObject(v,"maxNodes",p->node_peak);
        cJSON_AddNumberToObject(v,"nodeBudget",p->preview&&!strcmp(dj_str(d->settings,"layout","single"),"grid")?48:256);
        cJSON_AddNumberToObject(v,"heapBytes",p->heap);cJSON_AddNumberToObject(v,"peakHeapBytes",p->heap_peak);
        cJSON_AddNumberToObject(v,"heapBudget",4*1024*1024);
        cJSON_AddNumberToObject(v,"lastUs",(double)p->last_us);cJSON_AddNumberToObject(v,"peakUs",(double)p->peak_us);
        cJSON_AddNumberToObject(v,"avgUs",(double)p->total_us/p->renders);
        cJSON_AddNumberToObject(v,"ageMs",(double)(now-p->updated_ms));
        if(p->renders>1&&p->hz>0)cJSON_AddNumberToObject(v,"hz",now-p->updated_ms>card_period(c)*2+500?0:p->hz);
    }
    return root;
}
