/* Synchronous on-demand checks. Only anonymous, bounded, locally generated
 * strings belong in this report; it also goes to paired desktops. */
static int stage_enabled(const char *name){const char *s=getenv(name);return s&&!strcmp(s,"1");}
static void check_add(cJSON *list,const char *id,const char *name,const char *status,const char *detail){
    cJSON *item=cJSON_CreateObject();cJSON_AddItemToArray(list,item);
    cJSON_AddStringToObject(item,"id",id);cJSON_AddStringToObject(item,"name",name);
    cJSON_AddStringToObject(item,"status",status);cJSON_AddStringToObject(item,"detail",detail);
}
static int check_memory(void){
    const unsigned words=65536;
    volatile uint32_t *a=malloc(words*sizeof(*a));if(!a)return -1;
    int ok=1;
    for(unsigned pass=0;pass<2&&ok;pass++){
        uint32_t seed=pass?0x55555555u:0xaaaaaaaau;
        for(unsigned i=0;i<words;i++)a[i]=seed^(i*0x9e3779b9u);
        for(unsigned i=0;i<words;i++)if(a[i]!=(seed^(i*0x9e3779b9u))){ok=0;break;}
    }
    free((void *)a);return ok;
}
static int check_node(const char *path){
#ifdef __linux__
    return access(path,F_OK)==0;
#else
    (void)path;return 0;
#endif
}
static int check_text(const char *path,const char *match){
    FILE *f=fopen(path,"r");if(!f)return -1;
    char line[384];int found=0;
    for(int i=0;i<160&&fgets(line,sizeof(line),f);i++)if(strstr(line,match))found=1;
    fclose(f);return found;
}
cJSON *desk_diagnostics(Desk *d){
    cJSON *out=cJSON_CreateObject(),*boot=cJSON_AddObjectToObject(out,"boot"),*list=cJSON_AddArrayToObject(out,"checks");
    const cJSON *sys=dj_get(d->data,"system");char msg[144];
    int safe=stage_enabled("DSC_SAFE_MODE"),managed=stage_enabled("DSC_SUPERVISED");
    const char *tries=getenv("DSC_BOOT_FAILURES");int failures=tries?clamp(atoi(tries),0,99):0;
    cJSON_AddNumberToObject(out,"schema",1);cJSON_AddStringToObject(out,"version",DESK_VERSION);
    cJSON_AddNumberToObject(out,"uptimeSeconds",(int)dj_num(sys,"uptimeSeconds",0));
    cJSON_AddBoolToObject(boot,"safeMode",safe);cJSON_AddBoolToObject(boot,"supervised",managed);
    cJSON_AddNumberToObject(boot,"failures",failures);
    check_add(list,"boot","启动状态",safe||failures?"warning":managed?"ok":"manual",safe?"正在使用内置程序，原数据已保留":failures?"上次启动未完成，已重新启动":managed?"启动保护已启用":"当前环境未启用启动保护");
    double mhz=dj_num(sys,"cpuFrequencyMhz",0),temp=dj_num(sys,"temperatureC",-100);
    if(mhz>0){snprintf(msg,sizeof(msg),"%.0f MHz",mhz);if(temp>=-40)snprintf(msg+strlen(msg),60,"   ·   %.1f °C",temp);}
    check_add(list,"cpu","处理器",mhz>0?"ok":"manual",mhz>0?msg:"未读取到频率");
    int mem=check_memory();
    check_add(list,"memory","内存抽检",mem==1?"ok":mem==0?"failed":"warning",mem==1?"256 KiB 双轮读写一致":mem==0?"写入与读回不一致":"可用内存不足，未执行");
    double total=dj_num(sys,"dataTotalMiB",0),used=dj_num(sys,"dataUsedMiB",-1);
    int ro=check_text("/sys/class/ubi/ubi0/ro_mode","1"),measured=total>0&&used>=0&&used<=total&&!safe;
    if(measured)snprintf(msg,sizeof(msg),"可用 %.1f / %.1f MiB",total-used,total);
    check_add(list,"storage","数据分区",ro==1?"failed":!measured?"manual":total-used<1?"warning":"ok",ro==1?"闪存处于只读状态":measured?msg:"未获取到持久分区容量");
    int link=check_text("/tmp/t113-side-link.log","LINK_VERIFIED=1");double hz=dj_num(sys,"refreshHz",0);
    int lcd_fault=dj_bool(sys,"lcdOutputFault",0);
    if(dj_bool(sys,"lcdIntermittent",0))snprintf(msg,sizeof(msg),"间歇性显示异常 · %.0f 次采样出现错误",dj_num(sys,"lcdAffectedSamples",0));
    else if(lcd_fault)snprintf(msg,sizeof(msg),"显示输出异常（%.0f / %.0f），%s",dj_num(sys,"lcdErrorDelta",0),dj_num(sys,"lcdIrqDelta",0),dj_num(sys,"lcdRecoveryAttempts",0)>0?"请检查屏幕链路":"正在复核");
    else if(hz>0&&dj_bool(sys,"lcdLastRecoveryOk",0))snprintf(msg,sizeof(msg),"%d × %d   ·   %.1f Hz   ·   已恢复显示输出",d->width,d->height,hz);
    else if(hz>0)snprintf(msg,sizeof(msg),"%d × %d   ·   %.1f Hz",d->width,d->height,hz);
    check_add(list,"panel","屏幕链路",d->headless?"manual":link==1&&hz>0&&!lcd_fault?"ok":"warning",d->headless?"无屏运行，未检测面板":lcd_fault?msg:link!=1?"未取得桥接芯片锁定记录":hz>0?msg:"已锁定，刷新率未知");
    int light=d->backlight_owned&&d->backlight_writes>0;
    check_add(list,"light","背光控制",light?"ok":"manual",light?"已下发亮度，请目视确认":"当前未接管背光");
    int touch=desk_touch_connected(d);
    check_add(list,"touch","触摸屏",touch?"ok":"manual",touch?"触摸控制器在线":"未检测到触摸，请使用滚轮");
    check_add(list,"dial","旋钮",d->gpio_fd>=0?"ok":"manual",d->gpio_fd>=0?"已打开输入设备，请转动或按下":"未打开输入设备");
    check_add(list,"motion","重力传感器",d->orientation.valid?"ok":"manual",d->orientation.valid?"已收到加速度数据":"暂无有效采样");
    int play=check_node("/dev/snd/pcmC0D0p"),record=check_node("/dev/snd/pcmC0D0c");
    check_add(list,"audio","声音",play&&record?"manual":"warning",play&&record?"录放音设备就绪，音质需试听":play?"未发现录音设备":"未发现播放设备");
    int wifi=check_text("/sys/class/net/wlan0/carrier","0")!=1&&!strcmp(dj_str(sys,"connectionType",""),"wifi")&&*dj_str(sys,"ipAddress","");
    int rssi=(int)dj_num(sys,"wifiRssiDbm",0);if(rssi<0)snprintf(msg,sizeof(msg),"已获取地址   ·   %d dBm",rssi);
    check_add(list,"wifi","无线网络",wifi?"ok":"warning",wifi?(rssi<0?msg:"已获取局域网地址"):"未连接，可离线使用");
    int usb=dj_bool(sys,"usbConnected",0);
    check_add(list,"usb","USB 数据",usb?"ok":"manual",usb?"数据线已连接":"未检测到 USB 主机");
    return out;
}
