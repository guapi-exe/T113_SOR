/* This snapshot only exists in RAM and is passed to the built-in task card. */
static int task_enabled(Desk *d){
    DeskCard *card=desk_find(d,"ai-tasks");
    return card && card->builtin && card->enabled;
}
static int task_text(const cJSON *v,size_t limit){
    if(!cJSON_IsString(v)||!v->valuestring||!*v->valuestring||strlen(v->valuestring)>limit)return 0;
    for(const unsigned char *s=(const unsigned char*)v->valuestring;*s;s++)if(*s<32||*s==127)return 0;
    return 1;
}
static int task_key(const char *s){return s&&strlen(s)==16&&strspn(s,"0123456789abcdef")==16;}
static int task_snapshot(Desk *d,const cJSON *v,uint64_t now){
    if(!task_enabled(d)||!cJSON_IsObject(v))return 0;
    const char *status=dj_str(v,"status","");
    if(strcmp(status,"ok")&&strcmp(status,"disabled")&&strcmp(status,"partial")&&strcmp(status,"unavailable"))return 0;
    cJSON *items=dj_get(v,"items"),*sources=dj_get(v,"sources"),*item;
    double stamp=dj_num(v,"now",0);
    if(!cJSON_IsArray(items)||cJSON_GetArraySize(items)>12||!cJSON_IsArray(sources)||cJSON_GetArraySize(sources)>8||stamp<0||stamp>4102444800.0)return 0;
    cJSON_ArrayForEach(item,sources)if(!task_text(item,32))return 0;
    cJSON_ArrayForEach(item,items){
        const char *phase=dj_str(item,"phase","");
        if(!cJSON_IsObject(item)||cJSON_GetArraySize(item)!=8||!task_key(dj_str(item,"id",""))||
           !task_text(dj_get(item,"agent"),32)||!task_text(dj_get(item,"title"),170)||!task_text(dj_get(item,"step"),42))return 0;
        if(strcmp(phase,"done")&&strcmp(phase,"stopped")&&strcmp(phase,"error")&&strcmp(phase,"unknown")&&strcmp(phase,"input")&&strcmp(phase,"running"))return 0;
        double start=dj_num(item,"start",-1),last=dj_num(item,"last",-1),at=dj_num(item,"changed",-1);
        if(start<0||last<start||last>stamp+5||at<start||at>stamp+5)return 0;
    }
    if(cJSON_GetArraySize(v)!=(dj_get(v,"now")?4:3))return 0;
    cJSON *fresh=dj_clone(v);if(!fresh)return 0;
    cJSON_Delete(d->agent_tasks);d->agent_tasks=fresh;d->agent_tasks_at=now;
    desk_card_invalidate_auto(d,"ai-tasks");return 1;
}
static int task_notice(Desk *d,const cJSON *v,uint64_t now){
    const char *title=dj_str(v,"title",""),*text=dj_str(v,"message",""),*tone=dj_str(v,"tone",""),*id=dj_str(v,"eventId","");
    if(!*title||strlen(title)>=80||strlen(text)>=256)return 0;
    int clip=DSC_TONE_NOTICE;
    if(*id){
        if(!task_key(id))return 0;
        for(unsigned i=0;i<32;i++)if(!strcmp(id,d->agent_events[i]))return 1;
        if(!strcmp(tone,"input"))clip=DSC_TONE_INPUT;
        else if(!strcmp(tone,"done"))clip=DSC_TONE_DONE;
        else if(!strcmp(tone,"error"))clip=DSC_TONE_FAILURE;
        else return 0;
    }
    if(d->hub_notice_at && now-d->hub_notice_at<800)return 0;
    if(*id)strcpy(d->agent_events[d->agent_event_next++%32],id);
    desk_notify_from(d,DSC_MSG_PC,title,text,clip);d->hub_notice_at=now;return 1;
}
