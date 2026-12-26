/* Bambu push_status is a stream of deltas. Keep only UI data; RFID tags,
 * device identifiers inside AMS records and diagnostic dumps stay private. */
static int numeric_flag(const cJSON *value,int base,uint64_t *out);
static int farm_uint(const cJSON *o,const char *k,int max){
    uint64_t n;
    return numeric_flag(dj_get(o,k),10,&n)&&n<=(unsigned)max?(int)n:-1;
}
static void ams_merge(cJSON *to,const cJSON *patch){
    if(!cJSON_IsObject(patch))return;
    cJSON *a=dj_get(to,"ams");
    if(!a)a=cJSON_AddObjectToObject(to,"ams");
    const char *keys[]={"tray_now","tray_exist_bits","ams_exist_bits"};
    for(unsigned i=0;i<3;i++)if(dj_get(patch,keys[i]))dj_set(a,keys[i],dj_clone(dj_get(patch,keys[i])));
    const cJSON *units=dj_get(patch,"ams");
    cJSON *saved=dj_get(a,"ams");
    /* Never restore old color or weight when an empty slot is reused. */
    uint64_t connected=0,present=0;
    int units_known=numeric_flag(dj_get(patch,"ams_exist_bits"),16,&connected);
    int slots_known=numeric_flag(dj_get(patch,"tray_exist_bits"),16,&present);
    for(int i=cJSON_GetArraySize(saved)-1;i>=0;i--){
        cJSON *unit=cJSON_GetArrayItem(saved,i);int id=farm_uint(unit,"id",3);
        if(id<0)continue;
        if(units_known&&!(connected&(1u<<id))){cJSON_DeleteItemFromArray(saved,i);continue;}
        cJSON *trays=dj_get(unit,"tray");
        for(int j=0;slots_known&&j<4&&j<cJSON_GetArraySize(trays);j++)
            if(!(present&(1u<<(4*id+j)))&&cJSON_GetArraySize(cJSON_GetArrayItem(trays,j)))
                cJSON_ReplaceItemInArray(trays,j,cJSON_CreateObject());
    }
    if(!cJSON_IsArray(units))return;
    if(!saved||!units->child){dj_set(a,"ams",cJSON_CreateArray());saved=dj_get(a,"ams");}
    for(const cJSON *u=units->child;u;u=u->next){
        int id=farm_uint(u,"id",255);if(id<0)continue;
        cJSON *unit=saved->child;
        while(unit&&farm_uint(unit,"id",255)!=id)unit=unit->next;
        if(!unit){
            if(cJSON_GetArraySize(saved)>=8)break;
            unit=cJSON_CreateObject();cJSON_AddItemToArray(saved,unit);
            cJSON_AddNumberToObject(unit,"id",id);cJSON_AddArrayToObject(unit,"tray");
        }
        if(dj_get(u,"humidity"))dj_set(unit,"humidity",dj_clone(dj_get(u,"humidity")));
        if(dj_get(u,"humidity_raw"))dj_set(unit,"humidity_raw",dj_clone(dj_get(u,"humidity_raw")));
        cJSON *trays=dj_get(unit,"tray");const cJSON *slots=dj_get(u,"tray");
        for(const cJSON *t=slots?slots->child:NULL;t;t=t->next){
            int slot=farm_uint(t,"id",3);if(slot<0)continue;
            while(cJSON_GetArraySize(trays)<=slot)cJSON_AddItemToArray(trays,cJSON_CreateObject());
            cJSON *v=cJSON_GetArrayItem(trays,slot);
            if(cJSON_GetArraySize(t)==1){cJSON_ReplaceItemInArray(trays,slot,cJSON_CreateObject());continue;}
            const char *f[]={"tray_type","tray_color","remain"};
            for(unsigned j=0;j<3;j++)if(dj_get(t,f[j]))dj_set(v,f[j],dj_clone(dj_get(t,f[j])));
        }
    }
}
static void ams_report(cJSON *s,const cJSON *a){
    const cJSON *units=dj_get(a,"ams");if(!cJSON_IsArray(units))return;
    cJSON *out=cJSON_AddArrayToObject(s,"ams");
    int active=farm_uint(a,"tray_now",255);
    uint64_t bits=0,unit_bits=0;
    int known=numeric_flag(dj_get(a,"tray_exist_bits"),16,&bits),has_units=numeric_flag(dj_get(a,"ams_exist_bits"),16,&unit_bits);
    for(const cJSON *u=units->child;u;u=u->next){
        int id=farm_uint(u,"id",255);if(id<0||(id<4&&has_units&&!(unit_bits&(1u<<id))))continue;
        cJSON *unit=cJSON_CreateObject();cJSON_AddItemToArray(out,unit);
        cJSON_AddNumberToObject(unit,"id",id+1);
        int humidity=farm_uint(u,"humidity",5),raw=farm_uint(u,"humidity_raw",100);
        if(humidity>0)cJSON_AddNumberToObject(unit,"humidity",humidity);
        if(raw>0)cJSON_AddNumberToObject(unit,"humidityPercent",raw);
        cJSON *slots=cJSON_AddArrayToObject(unit,"slots");
        for(int i=0;i<4;i++){
            int slot=id*4+i;
            const cJSON *v=cJSON_GetArrayItem(dj_get(u,"tray"),i);
            cJSON *tray=cJSON_CreateObject();cJSON_AddItemToArray(slots,tray);
            if(known&&id<4&&!(bits&(1u<<slot))){cJSON_AddTrueToObject(tray,"empty");continue;}
            if(active==slot&&id<4)cJSON_AddTrueToObject(tray,"active");
            const char *color=dj_str(v,"tray_color",""),*type=dj_str(v,"tray_type","");
            int remain=farm_uint(v,"remain",100);
            if(*type&&clean(type,48))text(tray,"material",type);
            if((strlen(color)==8||strlen(color)==6)&&strspn(color,"0123456789ABCDEFabcdef")==strlen(color)){
                char rgb[8];snprintf(rgb,sizeof(rgb),"#%.6s",color);text(tray,"color",rgb);
            }
            if(remain>=0)cJSON_AddNumberToObject(tray,"remaining",remain);
        }
    }
}
static void farm_telemetry(cJSON *s,const cJSON *raw){
    ams_report(s,dj_get(raw,"ams"));
    const char *state=dj_str(s,"state","");
    int stage=farm_uint(raw,"stg_cur",65535);
    uint64_t error=0,task=0;
    numeric_flag(dj_get(raw,"print_error"),10,&error);
    if(numeric_flag(dj_get(raw,"task_id"),10,&task)&&task&&task<9007199254740992ULL)
        cJSON_AddNumberToObject(s,"taskId",(double)task);
    if(numeric_flag(dj_get(raw,"subtask_id"),10,&task)&&task&&task<9007199254740992ULL)
        cJSON_AddNumberToObject(s,"subtaskId",(double)task);
    int plate=farm_uint(raw,"plate_idx",99);
    if(plate<=0){
        const char *file=dj_str(raw,"gcode_file","");
        const char *leaf=strrchr(file,'/');unsigned index=0;int end=0;
        if(sscanf(leaf?leaf+1:file,"plate_%2u.gcode%n",&index,&end)==1&&end>0&&!(leaf?leaf+1:file)[end])plate=(int)index;
    }
    if(plate>0)cJSON_AddNumberToObject(s,"plateIndex",plate);
    if(!strcmp(dj_str(raw,"print_type",""),"local"))cJSON_AddTrueToObject(s,"localTask");
    if((!strcmp(state,"paused")||!strcmp(state,"printing"))&&stage==6)text(s,"issue","断料");
    else if(error||!strcmp(state,"error"))text(s,"issue","故障");
    else if(!strcmp(state,"paused"))text(s,"issue","暂停");
    else if(dj_bool(raw,"hmsFault",0))text(s,"issue","故障");
    number(s,"startEpoch",dj_get(raw,"gcode_start_time"),1,1577836800,4102444800.0);
    number(s,"filamentGrams",dj_get(raw,"total_weight"),1,0,100000);
}
