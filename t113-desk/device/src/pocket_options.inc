/* Panel order is also the wheel / controller navigation order. */
int pocket_tools(int panel,int *tools){
    static const int options[]={PK_SLOT,PK_STORE,PK_RECALL,PK_VOL_DOWN,PK_VOL_UP,PK_DIM,PK_LIGHT,
        PK_FILTER_MODE,PK_ASPECT,PK_TURBO,PK_CODES,PK_ARRANGE,PK_REBIND,PK_PAD_LIVE,PK_STATS,PK_DONE};
    static const int layout[]={PK_SMALLER,PK_LARGER,PK_FADE,PK_SOLID,PK_DEFAULT,PK_APPLY};
    int n=0;
    if(panel==PK_OPTIONS){n=sizeof options/sizeof *options;memcpy(tools,options,sizeof options);}
    else if(panel==PK_LAYOUT){n=sizeof layout/sizeof *layout;memcpy(tools,layout,sizeof layout);}
    else if(panel==PK_MAPPING){for(;n<PK_KEYS;n++)tools[n]=PK_BIND;tools[n++]=PK_DEFAULT;tools[n++]=PK_APPLY;tools[n++]=PK_SCOPE;tools[n++]=PK_INHERIT;}
    else tools[n++]=PK_DONE;
    return n;
}
static int pk_bound(int v,int lo,int hi){return v<lo?lo:v>hi?hi:v;}
static void layout_reset(PocketKey *row){
    for(int j=0;j<PK_GROUPS;j++)row[j]=(PocketKey){0,0,100,100};
}
static int preference_path(Desk *d,char *path,int mapping){
    char dir[DESK_PATH];DeskPocket *p=d->pocket;
    if(snprintf(dir,sizeof dir,"%s/pocket",d->state_dir)>=DESK_PATH||!desk_mkdir(dir))return 0;
    int n=mapping==2?snprintf(path,DESK_PATH,"%s/pad-%d-%08x-%s.json",dir,p->map_kind,p->map_model,p->rom_id):
        mapping?snprintf(path,DESK_PATH,"%s/pad-%d-%08x.json",dir,p->map_kind,p->map_model):
        snprintf(path,DESK_PATH,"%s/controls.json",dir);
    return n>0&&n<DESK_PATH-8;
}
static int preference_write(Desk *d,int mapping){
    DeskPocket *p=d->pocket;char path[DESK_PATH],err[DESK_ERR];int ok=0;
    if(!preference_path(d,path,mapping))return 0;
    cJSON *doc=cJSON_CreateObject(),*rows;if(!doc)return 0;
    if(!cJSON_AddNumberToObject(doc,"version",1)||!(rows=cJSON_AddArrayToObject(doc,"keys")))goto done;
    if(mapping){
        for(int i=0;i<PK_KEYS;i++)if(!cJSON_AddItemToArray(rows,cJSON_CreateNumber(p->draft[i])))goto done;
    }else{
        if(!cJSON_AddNumberToObject(doc,"filter",p->filter)||!cJSON_AddNumberToObject(doc,"aspect",p->aspect)||
           !cJSON_AddNumberToObject(doc,"slot",p->slot))goto done;
        for(int t=0;t<2;t++)for(int i=0;i<PK_GROUPS;i++){
            PocketKey *k=&p->layout.keys[t][i];int values[]={k->dx,k->dy,k->size,k->alpha};
            if(!cJSON_AddItemToArray(rows,cJSON_CreateIntArray(values,4)))goto done;
        }
    }
    ok=desk_write_json(path,doc,err);
done:cJSON_Delete(doc);return ok;
}
static int pref_int(cJSON *arr,int index,int lo,int hi,int def){
    cJSON *v=cJSON_GetArrayItem(arr,index);return cJSON_IsNumber(v)&&v->valuedouble==v->valueint&&v->valueint>=lo&&v->valueint<=hi?v->valueint:def;
}
static void preference_read(Desk *d,int mapping){
    DeskPocket *p=d->pocket;char path[DESK_PATH];
    if(mapping==1){
        p->game_map=0;p->map_kind=p->pad.kind;p->map_model=p->pad.model;
        for(int i=0;i<PK_KEYS;i++)p->map[i]=i;
    }else if(!mapping){layout_reset(p->layout.keys[0]);layout_reset(p->layout.keys[1]);}
    if(!preference_path(d,path,mapping))return;
    char *text=desk_read(path,4096);if(!text)return;
    cJSON *doc=dj_parse(text);free(text);if(!doc)return;
    cJSON *rows=dj_get(doc,"keys");
    if(dj_num(doc,"version",0)!=1||!cJSON_IsArray(rows))goto done;
    if(mapping){
        int values[PK_KEYS],bits=0;
        for(int i=0;i<PK_KEYS;i++){
            int v=pref_int(rows,i,0,PK_KEYS-1,-1);if(v<0||(bits&(1<<v)))goto done;
            values[i]=v;bits|=1<<v;
        }
        memcpy(p->map,values,sizeof values);p->game_map=mapping==2;
    }else{
        p->filter=pk_bound(dj_num(doc,"filter",0),0,2);p->aspect=pk_bound(dj_num(doc,"aspect",0),0,2);
        p->slot=pk_bound(dj_num(doc,"slot",0),0,2);
        for(int t=0;t<2;t++)for(int i=0;i<PK_GROUPS;i++){
            cJSON *row=cJSON_GetArrayItem(rows,t*PK_GROUPS+i);
            p->layout.keys[t][i]=(PocketKey){pref_int(row,0,-1024,1024,0),pref_int(row,1,-1365,1365,0),
                pref_int(row,2,75,150,100),pref_int(row,3,20,100,100)};
        }
    }
done:cJSON_Delete(doc);
}
static void profile_load(Desk *d){
    DeskPocket *p=d->pocket;preference_read(d,1);
    memcpy(p->global_map,p->map,sizeof p->map);
    if(p->core&&p->pad.kind&&*p->rom_id)preference_read(d,2);
}
static void slot_check(Desk *d){
    char path[DESK_PATH];FILE *f=pocket_slot_path(d,path)?regular(path):NULL;
    d->pocket->slot_used=f!=NULL;if(f)fclose(f);
}
static void panel_open(Desk *d,int panel){
    DeskPocket *p=d->pocket;p->tool=p->confirm=p->drag=p->bind=p->pressed=p->swipe=0;
    p->tapped=PK_NONE;p->panel=panel;p->pad.neutral=p->pad.buttons=0;info(p,"");
    if(panel==PK_LAYOUT){p->prior=p->layout;p->group=0;}
    if(panel==PK_MAPPING){p->edit_game=p->game_map;memcpy(p->draft,p->map,sizeof p->map);}
    if(panel==PK_PAD_TEST)p->test_raw=p->test_seen=0;
    if(panel==PK_OPTIONS)slot_check(d);
    if(!panel)p->focus=p->toolbar=0;
}
static void panel_action(Desk *d,int action){
    DeskPocket *p=d->pocket;int tools[16],n=pocket_tools(p->panel,tools),t=desk_rotation(d)%180!=0;
    if(action==PK_BACK||action==PK_RESUME){
        if(p->bind){p->bind=0;return;}
        if(p->panel==PK_LAYOUT)p->layout=p->prior;
        panel_open(d,p->panel==PK_MAPPING||p->panel==PK_LAYOUT||p->panel==PK_PAD_TEST||p->panel==PK_PERF?PK_OPTIONS:PK_MAIN);return;
    }
    if(action>PK_PANEL_ITEM||action<=PK_PANEL_ITEM-n)return;
    p->tool=PK_PANEL_ITEM-action;int tool=tools[p->tool],confirmed=p->confirm==tool;
    p->confirm=0;info(p,"");
    if(tool==PK_DONE){panel_open(d,p->panel==PK_PAD_TEST||p->panel==PK_PERF?PK_OPTIONS:PK_MAIN);return;}
    if(tool==PK_PAD_LIVE||tool==PK_STATS){panel_open(d,tool==PK_PAD_LIVE?PK_PAD_TEST:PK_PERF);return;}
    if(p->panel==PK_LAYOUT){
        PocketKey *k=&p->layout.keys[t][p->group];
        if(tool==PK_DEFAULT)layout_reset(p->layout.keys[t]);
        if(tool==PK_SMALLER||tool==PK_LARGER)k->size=pk_bound(k->size+(tool==PK_SMALLER?-5:5),75,150);
        if(tool==PK_FADE||tool==PK_SOLID)k->alpha=pk_bound(k->alpha+(tool==PK_FADE?-10:10),20,100);
        if(tool==PK_APPLY){
            if(!preference_write(d,0)){info(p,"保存失败");return;}
            panel_open(d,PK_OPTIONS);info(p,"已保存虚拟按键布局");
        }
        return;
    }
    if(p->panel==PK_MAPPING){
        p->bind=0;
        if(tool==PK_DEFAULT){for(int i=0;i<PK_KEYS;i++)p->draft[i]=i;return;}
        if(!p->pad.kind){info(p,"请先连接手柄");return;}
        if(tool==PK_SCOPE){
            int changed=memcmp(p->draft,p->edit_game?p->map:p->global_map,sizeof p->draft)!=0;
            p->edit_game=!p->edit_game;
            if(!changed)memcpy(p->draft,p->edit_game?p->map:p->global_map,sizeof p->draft);
            return;
        }
        if(tool==PK_INHERIT){
            if(!p->game_map){info(p,"本游戏正在使用通用映射");return;}
            if(!confirmed){p->confirm=tool;info(p,"再按一次取消本游戏的独立映射");return;}
            char path[DESK_PATH],err[DESK_ERR];
            if(!preference_path(d,path,2)||!desk_write_atomic(path,"{\"version\":1,\"inherit\":true}",err)){info(p,"保存失败");return;}
            profile_load(d);panel_open(d,PK_OPTIONS);info(p,"已跟随通用映射");return;
        }
        if(tool==PK_BIND){p->bind=p->tool+1;p->pad.neutral=0;return;}
        if(tool==PK_APPLY){
            if(!preference_write(d,p->edit_game?2:1)){info(p,"保存失败");return;}
            profile_load(d);panel_open(d,PK_OPTIONS);
            info(p,p->edit_game?"已保存本游戏映射":p->game_map?"已保存通用映射，本游戏仍使用独立映射":"已保存通用映射");
        }
        return;
    }
    if(tool==PK_STORE||tool==PK_RECALL){
        if(p->slot_used&&!confirmed){p->confirm=tool;info(p,tool==PK_STORE?"再按一次覆盖此存档":"再按一次读取，当前进度将被替换");return;}
        pocket_slot(d,tool==PK_RECALL);slot_check(d);return;
    }
    if(tool==PK_REBIND){panel_open(d,PK_MAPPING);return;}
    if(tool==PK_ARRANGE){panel_open(d,PK_LAYOUT);return;}
    if(tool==PK_TURBO){p->fast=!p->fast;if(p->fast)info(p,"快进期间暂停声音");return;}
    if(tool==PK_CODES){
        if(!p->patch_count)info(p,"未找到有效的同名 .cht 文件");else p->cheats=!p->cheats;
        return;
    }
    if(tool>=PK_VOL_DOWN&&tool<=PK_LIGHT){
        int volume=tool<=PK_VOL_UP;const char *key=volume?"speakerVolume":"brightness";
        int step=(tool==PK_VOL_UP||tool==PK_LIGHT)?5:-5;
        int level=pk_bound((int)dj_num(d->settings,key,volume?50:35)+step,volume?0:5,100);
        cJSON *cfg=dj_clone(d->settings);char why[DESK_ERR];
        if(cfg)dj_set(cfg,key,cJSON_CreateNumber(level));
        if(!cfg||!desk_save_settings(d,cfg,why))info(p,"设置未保存");
        else if(volume&&level)p->muted=0;
        cJSON_Delete(cfg);return;
    }
    int *setting=tool==PK_SLOT?&p->slot:tool==PK_FILTER_MODE?&p->filter:&p->aspect;
    int old=*setting;*setting=(old+1)%3;
    if(!preference_write(d,0)){*setting=old;info(p,"设置未保存");}
    if(tool==PK_SLOT)slot_check(d);
}
static unsigned remap(const DeskPocket *p,unsigned raw){
    unsigned keys=raw&(PK_MENU|PK_VIEW_KEY);
    for(int i=0;i<PK_KEYS;i++)if(raw&(1u<<p->map[i]))keys|=1u<<i;
    return keys;
}
