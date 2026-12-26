/* Build with the device core flags and its static archive on Linux (DESK_WITH_CURL).
 * Simulates reports and split TLS payloads only. No external devices or network. */
#include "../src/printers.c"
#define CHECK(x) do { if(!(x)){printf("FAIL: %d\n",__LINE__);return 1;} }while(0)
static int inject(Printer *r,const char *v){cJSON *x=dj_parse(v);int ok=cloud_report(r,x);cJSON_Delete(x);return ok;}
int main(int argc,char **argv){
    static Printers p; static DeskCloud c;
    pthread_mutex_init(&p.mutex,NULL);c.owner=&p;p.cloud=&c;
    CHECK(!cloud_valid_account("12",0)&&!cloud_valid_account("13900000000",1)&&cloud_valid_account("13900000000",0));
    cJSON *v=dj_parse("{\"devices\":[{\"dev_id\":\"DSCTEST123\",\"name\":\"P1S\",\"dev_access_code\":\"omit-me\"},{\"dev_id\":\"dsctest123\"},{\"dev_id\":\"DSCTEST456\",\"online\":false}]}");
    CHECK(cloud_list(&c,v)&&c.count==2);cJSON_Delete(v);
    Printer *r=&c.devices[0];
    CHECK(!strcmp(dj_str(r->status,"connection",""),"connecting"));
    CHECK(inject(r,"{\"print\":{\"command\":\"push_status\",\"gcode_state\":\"RUNNING\",\"mc_percent\":36,\"lights_report\":[{\"node\":\"chamber_light\",\"mode\":\"off\"}]}}"));
    CHECK(!strcmp(dj_str(r->status,"state",""),"printing")&&capable(r->status,"lightOn")&&!capable(r->status,"pause"));
    CHECK(inject(r,"{\"print\":{\"command\":\"push_status\",\"lights_report\":[{\"node\":\"chamber_light\",\"mode\":\"on\"}]}}"));
    CHECK(!capable(r->status,"lightOn")&&capable(r->status,"lightOff")&&dj_num(r->status,"progress",-1)==36);
    CHECK(inject(r,"{\"print\":{\"gcode_state\":\"FINISH\"}}")&&r->completion_pending);
    cloud_publish(&c,0);char *s=cJSON_PrintUnformatted(c.public_view);CHECK(!strstr(s,"omit-me")&&p.completed_count==1);free(s);
    r->completion_pending=1;queue_completion(&p,r,0);CHECK(p.completed_count==1);
    CHECK(inject(r,"{\"event\":{\"event\":\"client.disconnected\"}}"));
    CHECK(dj_bool(r->status,"stale",0)&&!capable(r->status,"lightOff")&&!r->mqtt_last);
    puts("ARM fixtures: region, bindings, dedup, delta progress, light state, completion, redaction, offline OK");
    cloud_clear_rows(&c);cJSON_Delete(c.public_view);
    Printer unit={0};
    unit.pair=dj_parse("{\"profile\":{\"id\":\"test\",\"kind\":\"bambu\",\"allowControl\":true}}");
    cJSON *raw=dj_parse("{\"fun\":\"0\",\"gcode_state\":\"RUNNING\",\"subtask_name\":\"fixture\",\"spd_lvl\":2,\"spd_mag\":100,\"cooling_fan_speed\":\"8\",\"big_fan1_speed\":0,\"big_fan2_speed\":\"15\",\"wifi_signal\":\"-52dBm\"}");
    fresh(&unit,bambu_status(raw),bambu_control_allowed(raw));
    cJSON *s1=unit.status; char payload[224];
    CHECK(dj_num(s1,"fanPart",-1)==53&&dj_num(s1,"signalDbm",0)==-52&&dj_num(s1,"fanAux",-1)==0);
    for(int i=0;i<4;i++)CHECK(capable(s1,adjustments[i]));
    p.published=dj_parse("{\"printers\":[{\"profile\":{\"id\":\"p0\"},\"status\":{\"connection\":\"online\",\"stale\":false,\"state\":\"printing\"}}]}");
    PrinterMedia player={0};p.media=&player;
    cJSON *view=dj_parse("{\"section\":\"camera\",\"selected\":\"p0\"}");
    printer_media_select(&p,view,0);CHECK(!*player.request.id);
    printer_media_select(&p,view,1);CHECK(!strcmp(player.request.id,"p0"));
    unsigned epoch=player.request.epoch;
    printer_media_select(&p,view,0);CHECK(player.request.epoch==epoch);
    text(view,"section","ams");printer_media_select(&p,view,0);
    CHECK(!*player.request.id&&player.request.epoch!=epoch);
    text(view,"section","camera");printer_media_select(&p,view,0);CHECK(!*player.request.id);
    dj_set(view,"cover",cJSON_CreateTrue());printer_media_select(&p,view,0);
    CHECK(*player.request.id&&player.request.cover);
    dj_set(view,"cover",cJSON_CreateFalse());printer_media_select(&p,view,0);CHECK(!*player.request.id);
    printer_media_select(&p,view,1);printer_media_select(&p,NULL,0);CHECK(!*player.request.id);
    printer_media_select(&p,view,1);
    cJSON *active=dj_get(dj_get(p.published,"printers")->child,"status");
    dj_set(active,"stale",cJSON_CreateTrue());printer_media_select(&p,view,0);CHECK(!*player.request.id);
    dj_set(active,"stale",cJSON_CreateFalse());printer_media_select(&p,view,0);CHECK(!*player.request.id);
    cJSON_Delete(view);p.media=NULL;
    cJSON_Delete(p.published);p.published=NULL;
    CHECK(adjustment_payload(payload,sizeof(payload),"1",0,3)&&strstr(payload,"print_speed"));
    CHECK(adjustment_payload(payload,sizeof(payload),"2",2,50)&&strstr(payload,"M106 P2 S128"));
    CHECK(!adjustment_payload(payload,sizeof(payload),"3",1,42)&&!adjustment_payload(payload,sizeof(payload),"1",0,5));
    CHECK(adjustment_observed(1,50,raw,s1)&&!adjustment_observed(1,50,NULL,s1)&&!adjustment_observed(1,25,raw,s1));
    cJSON *delta=dj_parse("{\"flag3\":65536,\"big_fan2_speed\":\"16\"}");merge(raw,delta);cJSON_Delete(delta);
    fresh(&unit,bambu_status(raw),bambu_control_allowed(raw));
    CHECK(capable(unit.status,"speed")&&capable(unit.status,"pause")&&!dj_get(unit.status,"fanChamber"));
    text(raw,"fun","20000000");dj_set(raw,"flag3",cJSON_CreateNumber(0));CHECK(!bambu_control_allowed(raw));
    text(raw,"fun","  ");CHECK(bambu_control_allowed(raw));
    text(raw,"fun","invalid");CHECK(!bambu_control_allowed(raw));
    cJSON_DeleteItemFromObjectCaseSensitive(raw,"fun");dj_set(raw,"flag3",cJSON_CreateNumber(65536));
    CHECK(!bambu_control_allowed(raw));
    dj_set(raw,"lights_report",dj_parse("[{\"node\":\"chamber_light\",\"mode\":\"on\"}]"));
    fresh(&unit,bambu_status(raw),bambu_control_allowed(raw));
    CHECK(!capable(unit.status,"cancel")&&!capable(unit.status,"pause")&&!capable(unit.status,"fanPart"));
    CHECK(capable(unit.status,"lightOff")&&!capable(unit.status,"lightOn"));
    dj_set(dj_get(unit.pair,"profile"),"allowControl",cJSON_CreateFalse());
    fresh(&unit,bambu_status(raw),bambu_control_allowed(raw));
    CHECK(!capable(unit.status,"lightOff"));
    dj_set(dj_get(unit.pair,"profile"),"allowControl",cJSON_CreateTrue());
    dj_set(raw,"flag3",cJSON_CreateNumber(0));text(raw,"gcode_state","FINISH");
    fresh(&unit,bambu_status(raw),bambu_control_allowed(raw));
    CHECK(!capable(unit.status,"speed")&&unit.completion_pending);
    CHECK(!strcmp(p.completed_key[0],"b-dsctest123"));
    cJSON_Delete(raw);cJSON_Delete(unit.status);cJSON_Delete(unit.pair);
    puts("ARM adjustment fixtures: permission, 4 reports, quantization, matching, job end, payload limits OK");
    {
    Printer sample={0};sample.pair=dj_parse("{\"profile\":{\"id\":\"test\",\"kind\":\"bambu\"}}");
    CHECK(inject(&sample,"{\"print\":{\"command\":\"push_status\",\"msg\":0,\"gcode_state\":\"PAUSE\",\"stg_cur\":6,\"task_id\":\"456\",\"subtask_name\":\"ABC\",\"bed_temper\":62,\"ams\":{\"tray_now\":\"0\",\"tray_exist_bits\":\"5\",\"ams_exist_bits\":\"1\",\"ams\":[{\"id\":\"0\",\"humidity\":\"3\",\"humidity_raw\":\"41\",\"tray\":[{\"id\":\"0\",\"tray_color\":\"AABCFFFF\",\"tray_type\":\"PLA\",\"remain\":0,\"tag_uid\":\"ignore\"},{\"id\":\"1\"},{\"id\":\"2\",\"tray_type\":\"PETG\",\"remain\":-1}]}]}}}"));
    cJSON *ams=cJSON_GetArrayItem(dj_get(sample.status,"ams"),0),*trays=dj_get(ams,"slots");
    CHECK(dj_num(ams,"humidityPercent",0)==41&&dj_num(ams,"humidity",0)==3&&cJSON_GetArraySize(trays)==4);
    CHECK(dj_num(trays->child,"remaining",-1)==0&&dj_bool(trays->child,"active",0)&&!strcmp(dj_str(trays->child,"color",""),"#AABCFF"));
    CHECK(dj_bool(trays->child->next,"empty",0)&&!dj_get(cJSON_GetArrayItem(trays,2),"remaining"));
    CHECK(!dj_get(cJSON_GetArrayItem(dj_get(cJSON_GetArrayItem(dj_get(dj_get(sample.mqtt_state,"ams"),"ams"),0),"tray"),0),"tag_uid"));
    Farm *f=&p.farm;f->history=cJSON_CreateArray();FarmMachine *u=farm_find(f,"b-test");time_t now=1797100000;
    CHECK(!strcmp(farm_step(f,u,sample.status,now,40,"UTC"),"打印机断料"));
    CHECK(!farm_step(f,u,sample.status,now+1,40,"UTC"));
    CHECK(inject(&sample,"{\"print\":{\"command\":\"push_status\",\"gcode_state\":\"RUNNING\",\"stg_cur\":0,\"ams\":{\"tray_now\":\"2\"}}}"));
    CHECK(cJSON_GetArraySize(dj_get(sample.status,"ams"))==1&&!dj_get(sample.status,"issue"));
    CHECK(!farm_step(f,u,sample.status,now+5,40,"UTC"));
    CHECK(inject(&sample,"{\"print\":{\"command\":\"push_status\",\"gcode_file\":\"Metadata/plate_3.gcode\",\"ams\":{\"tray_exist_bits\":\"4\"}}}"));
    CHECK(inject(&sample,"{\"print\":{\"command\":\"push_status\",\"ams\":{\"tray_exist_bits\":\"5\"}}}"));
    CHECK(dj_num(sample.status,"plateIndex",0)==3);
    CHECK(!dj_get(dj_get(dj_get(sample.status,"ams")->child,"slots")->child,"color"));
    CHECK(inject(&sample,"{\"print\":{\"gcode_state\":\"FINISH\",\"bed_temper\":58,\"total_weight\":28.6}}"));
    CHECK(!farm_step(f,u,sample.status,now+3600,40,"UTC"));
    CHECK(cJSON_GetArraySize(f->history)==1&&dj_num(f->history->child,"grams",0)>28&&dj_num(f->history->child,"elapsed",0)==3600);
    dj_set(dj_get(sample.status,"bed"),"actual",cJSON_CreateNumber(40));
    CHECK(!strcmp(farm_step(f,u,sample.status,now+3650,40,"UTC"),"热床已冷却，可取件"));
    CHECK(!farm_step(f,u,sample.status,now+3651,40,"UTC"));
    text(sample.status,"state","printing");farm_step(f,u,sample.status,now+3900,40,"UTC");
    text(sample.status,"state","paused");CHECK(!strcmp(farm_step(f,u,sample.status,now+3960,40,"UTC"),"打印已暂停"));
    text(sample.status,"state","error");CHECK(!strcmp(farm_step(f,u,sample.status,now+4000,40,"UTC"),"打印故障中止"));
    CHECK(!farm_step(f,u,sample.status,now+4010,40,"UTC")&&cJSON_GetArraySize(f->history)==2&&!dj_bool(f->history->child,"success",1));
    CHECK(cover_host("https://store.bblmw.cn/a.png")&&!cover_host("https://bblmw.cn.other.test/1.png")&&!cover_host("https://fakebblmw.cn/1"));
    cJSON *hits=dj_parse("{\"hits\":[{\"id\":456,\"deviceId\":\"AAAA\",\"weight\":22.5,\"cover\":\"https://store.bblmw.cn/test.png\"}]}");
    c.tasks=task_list(hits);p.cloud=&c;CHECK(cloud_task(&p,"AAAA",sample.status)&&!cloud_task(&p,"BBBB",sample.status));
    dj_set(sample.status,"taskId",cJSON_CreateNumber(1000));CHECK(!cloud_task(&p,"AAAA",sample.status));
    cJSON_Delete(hits);cJSON_Delete(c.tasks);c.tasks=NULL;
    /* Use an isolated scratch state, never the private device profile. */
    char scratch[]="/tmp/dsc-farm-XXXXXX";
    CHECK(mkdtemp(scratch));
    static DeskCloud saved,reloaded; saved.owner=reloaded.owner=&p;
    snprintf(saved.file,sizeof(saved.file),"%s/mock.json",scratch);strcpy(reloaded.file,saved.file);
    strcpy(saved.token,"offline-test-only");strcpy(saved.user,"u_12");saved.global=0;
    CHECK(cloud_save(&saved));struct stat sb;
    CHECK(!stat(saved.file,&sb)&&(sb.st_mode&0777)==0600);
    cloud_load(&reloaded);
    CHECK(reloaded.saved&&reloaded.need_list&&!reloaded.global&&!strcmp(reloaded.user,"u_12"));
    cloud_logout(&reloaded);CHECK(!reloaded.saved&&!*reloaded.token&&access(saved.file,F_OK)<0);
    static Printers reopened;reopened.writable=1;
    snprintf(f->path,sizeof(f->path),"%s/print-log.json",scratch);
    f->pending=dj_clone(f->history);farm_flush(&p);CHECK(!f->failed);
    farm_load(&reopened,scratch);
    CHECK(cJSON_GetArraySize(reopened.farm.history)==2&&dj_num(reopened.farm.history->child->next,"grams",0)>28);
    cJSON_Delete(reopened.farm.history);CHECK(!unlink(f->path)&&!rmdir(scratch));
    puts("ARM OK: private opt-in save, fresh state restore, sign-out, history reload");
    cJSON_Delete(sample.pair);cJSON_Delete(sample.status);cJSON_Delete(sample.mqtt_state);cJSON_Delete(f->history);
    puts("ARM OK: empty vs 0%, AMS delta, faults, debounce, cooling once, history, cover task/device isolation");
    }
    {
    /* Synthetic 3x1 RGB plate 2 and a slice_info entry, method DEFLATE. */
    static const unsigned char fragment[]={80,75,3,4,20,0,0,0,8,0,29,150,140,93,245,182,167,11,67,0,0,0,71,0,0,
        0,20,0,0,0,77,101,116,97,100,97,116,97,47,112,108,97,116,101,95,50,46,112,110,103,
        235,12,240,115,231,229,146,226,98,96,96,224,245,244,112,9,2,210,204,64,204,200,193,4,36,
        167,52,53,63,6,82,124,158,46,142,33,21,115,146,127,156,63,112,128,225,24,3,223,111,166,
        127,156,50,98,38,64,25,6,79,87,63,151,117,78,9,77,0,80,75,3,4,20,0,0,0,
        8,0,29,150,140,93,75,212,236,100,72,0,0,0,97,0,0,0,26,0,0,0,77,101,116,
        97,100,97,116,97,47,115,108,105,99,101,95,105,110,102,111,46,99,111,110,102,105,103,179,41,
        200,73,44,73,181,179,201,77,45,73,76,73,44,73,84,200,78,173,180,85,202,204,75,73,173,
        80,82,40,75,204,41,77,181,85,50,82,210,183,179,73,203,204,73,204,77,205,43,81,40,45,
        78,77,137,79,183,85,50,180,212,179,192,46,161,7,214,160,15,49,25,0,80,75,1,2,20,
        0,20,0,0,0,8,0,29,150,140,93,245,182,167,11,67,0,0,0,71,0,0,0,20,0,
        0,0,0,0,0,0,0,0,0,0,128,1,0,0,0,0,77,101,116,97,100,97,116,97,47,
        112,108,97,116,101,95,50,46,112,110,103,80,75,1,2,20,0,20,0,0,0,8,0,29,150,
        140,93,75,212,236,100,72,0,0,0,97,0,0,0,26,0,0,0,0,0,0,0,0,0,0,
        0,128,1,117,0,0,0,77,101,116,97,100,97,116,97,47,115,108,105,99,101,95,105,110,102,
        111,46,99,111,110,102,105,103,80,75,5,6,0,0,0,0,2,0,2,0,138,0,0,0,245,
        0,0,0,0,0};
    PrinterMedia film={0};p.media=&film;p.stop=0;
    PlateReader ar={.owner=&p,.epoch=0,.index=2,.header=30,.grams=-1};
    for(unsigned i=0;i<sizeof(fragment);i++)if(!plate_receive((char*)fragment+i,1,1,&ar))break;
    CHECK(ar.finished&&ar.grams>20.99&&ar.grams<21.01&&ar.image.width==3&&ar.image.height==1);
    CHECK(ar.image.data[0]==0xf800&&ar.image.data[1]==0x07e0&&ar.image.data[2]==31);
    free(ar.image.data);p.media=NULL;
    /* Stream the same fixture without sizes in local headers. Check both
     * variants of the data descriptor across single-byte boundaries. */
    for(int mode=0;mode<3;mode++){
        PlateReader stream={.owner=&p,.index=2,.header=30,.grams=-1};p.media=&film;
        size_t off=0;
        for(unsigned i=0;i<2;i++){
            unsigned char block[1024];const unsigned char *h=fragment+off;
            size_t len=30+plate_u16(h+26)+plate_u16(h+28)+plate_u32(h+18);
            CHECK(off+len<=sizeof(fragment)&&len+20<sizeof(block));
            memcpy(block,h,len);off+=len;block[6]|=8;memset(block+14,0,12);
            if(mode!=1){memcpy(block+len,"PK\007\010",4);len+=4;}
            memcpy(block+len,h+14,12);if(mode==2&&!i)block[len]^=1;len+=12;
            if(i) {memcpy(block+len,"PK\001\002",4);len+=4;}
            for(size_t j=0;j<len;j++)if(!plate_receive((char*)block+j,1,1,&stream))break;
        }
        CHECK((stream.image.data!=NULL)==(mode!=2)&&stream.grams>20.99);
        free(stream.image.data);free(stream.payload);p.media=NULL;
    }
    puts("ARM OK: fragmented 3MF, deflate, CRC, exact plate PNG, RGB565 and summed filament");
    }
    return 0;
}
