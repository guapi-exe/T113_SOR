/* Deterministic control-socket transcripts. Never open the host's Wi-Fi. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define DSC_WIFI_TEST 1
#include "../include/desk_lan.h"
static uint64_t now;
static uint64_t desk_millis(void){return now;}
static int fake_request(const char*,char*,int,int*);
static int dhcp,releases,renews;
static const char *override_ip;
static int fake_lease(int release){
    if(!dhcp)return 0;
    if(release)releases++;else renews++;
    return 1;
}
static int event=1;
static int fake_event(void){return event;}
#include "../src/wifi_control.inc"
#define CHECK(x) do {if(!(x)){fprintf(stderr,"Wi-Fi test line %d: %s\n",__LINE__,#x);exit(1);}}while(0)
static const char legacy[]="ctrl_interface=/var/sockets\nupdate_config=0\n"
    "network={\n  ssid=\"managed elsewhere\"\n  priority=7\n}\n"
    "# DSC: 41\nnetwork={\n\tssid=41\n\tpsk=\"test-fixture\"\n\tpriority=10\n}\n# DSC end\n"
    "# DSC: 42\nnetwork={\n\tssid=42\n\tkey_mgmt=NONE\n\tpriority=10\n}\n# DSC end\n";
static char file[2048];
static int writes,saves,adds,scans,no_status,no_results,empty,fail_list,late,fail_select,selects,active=8,enable_id,top;
static int wifi_save_file(const Wifi *w,WifiPlan *plan){
    FILE *in=tmpfile(),*out=tmpfile();CHECK(in&&out);
    CHECK(fputs(file,in)>=0);rewind(in);
    int ok=wifi_plan(in,plan,w);
    if(ok&&plan->changed){
        CHECK(wifi_rewrite(in,out,plan,w));rewind(out);
        size_t n=fread(file,1,sizeof(file)-1,out);file[n]=0;writes++;
    }
    fclose(in);fclose(out);if(w)saves++;return ok;
}
static int fake_request(const char *cmd,char *out,int cap,int *monitor){
    int id=0,rank=0;const char *s="OK";
    if(!strcmp(cmd,"ATTACH"))*monitor=1;
    else if(!strcmp(cmd,"STATUS")){
        if(no_status){no_status--;return 0;}
        if(override_ip){
            snprintf(out,cap,"wpa_state=COMPLETED\nid=%d\nssid=%c\nip_address=%s",active,active==4?'A':'B',override_ip);
            return 1;
        }
        s=active==8?"wpa_state=COMPLETED\nid=8\nssid=B\nip_address=192.0.2.1":
          active==4?"wpa_state=COMPLETED\nid=4\nssid=A\nip_address=192.0.2.2":"wpa_state=ASSOCIATING";
    }else if(!strcmp(cmd,"LIST_NETWORKS")){
        if(fail_list){fail_list--;return 0;}
        s="network id / ssid / bssid / flags\n4\tA\tany\t[DISABLED]\n8\tB\tany\t[CURRENT]";
    }else if(!strcmp(cmd,"SCAN")){
        if(++scans==1){strcpy(out,"FAIL-BUSY");return 0;}
    }else if(!strcmp(cmd,"SCAN_RESULTS")){
        if(no_results){no_results--;return 0;}
        s=empty?"bssid / flags / ssid":"header\n00\t2422\t-40\t[WPA2-PSK][ESS]\tA\n01\t2422\t-55\t[ESS]\tB";
    }else if(sscanf(cmd,"SELECT_NETWORK %d",&id)==1){
        selects++;if(fail_select){fail_select--;return 0;}
        active=id;if(late){late=0;return 0;}
    }else if(sscanf(cmd,"SET_NETWORK %d priority %d",&id,&rank)==2){if(id==4)top=rank;}
    else if(sscanf(cmd,"ENABLE_NETWORK %d",&id)==1){CHECK(strstr(cmd," no-connect"));enable_id=id;}
    else if(!strcmp(cmd,"ADD_NETWORK")){adds++;s="12";}
    snprintf(out,cap,"%s",s);return 1;
}
static int tick(Wifi *w){now=w->next;return wifi_tick(w,now);}
static void until_ready(Wifi *w){for(int i=0;i<24&&(w->scan||w->joining);i++)tick(w);CHECK(!w->scan&&!w->joining);}
int main(void){
    strcpy(file,legacy);CHECK(wifi_prefer(NULL));CHECK(writes==1&&enable_id==4&&selects==0);
    CHECK(strstr(file,"priority=11")&&strstr(file,"priority=7")&&strstr(file,"test-fixture"));
    CHECK(wifi_prefer(NULL)&&writes==1);
    Wifi w={.temporary=-1,.current_id=-1};no_status=1;no_results=1;fail_list=1;
    wifi_scan(&w);until_ready(&w);CHECK(w.count==2&&w.list[0].saved==4&&w.current_id==8);
    empty=1;wifi_scan(&w);for(int i=0;i<6;i++)tick(&w);
    CHECK(w.waiting_scan==2&&w.count==2);empty=0;until_ready(&w);
    w.target=w.list[0];w.target.saved=99;late=1;wifi_join(&w);until_ready(&w);
    CHECK(active==4&&selects==1&&adds==0&&saves==1&&top==12&&strstr(file,"priority=12"));
    CHECK(enable_id==8&&strstr(file,"test-fixture"));
    w.target=w.list[1];no_status=1;fail_select=1;wifi_join(&w);until_ready(&w);
    CHECK(active==8&&selects==3&&saves==2&&strstr(file,"priority=13"));
    w.target=w.list[0];wifi_join(&w);wifi_restore(&w);CHECK(selects==3&&active==8);
    wifi_join(&w);tick(&w);CHECK(w.joining&&active==4);now=w.deadline;wifi_tick(&w,now);
    CHECK(active==8&&!w.joining&&writes==3&&saves==2);
    w.target=(Network){.name="C",.saved=-1};w.temporary=12;WifiPlan plan;
    CHECK(wifi_save_file(&w,&plan)&&plan.preferred==14&&strstr(file,"ssid=43"));
    CHECK(wifi_prefer(NULL)&&writes==4);
    /* A late deconfig must not turn an address from B into a successful join
     * on A. Two different networks can then lease the same address. */
    dhcp=1;override_ip="10.54.48.157";w.target=w.list[0];wifi_join(&w);
    tick(&w);tick(&w);CHECK(active==4&&releases==1&&renews==0);
    tick(&w);tick(&w);CHECK(renews==0&&w.joining&&saves==3);
    override_ip="0.0.0.0";tick(&w);CHECK(renews==1&&w.joining);
    tick(&w);CHECK(w.joining&&saves==3);
    override_ip="10.54.48.157";CHECK(tick(&w)==2&&!w.joining&&saves==4);
    DeskLan pc={0};desk_lan_observe(&pc,"A","192.168.1.137");
    desk_lan_contact(&pc,"127.0.0.1",1);CHECK(!pc.seen);
    desk_lan_contact(&pc,"192.168.1.137",10);CHECK(desk_lan_recent(&pc,"192.168.1.137",20));
    desk_lan_observe(&pc,"B","192.168.1.137");CHECK(!desk_lan_recent(&pc,"192.168.1.137",25));
    CHECK(!strcmp(pc.last_good,"A"));desk_lan_observe(&pc,"B","10.54.48.157");
    desk_lan_contact(&pc,"192.168.1.137",30);CHECK(!pc.seen);
    desk_lan_contact(&pc,"10.54.48.157",45);CHECK(desk_lan_recent(&pc,"10.54.48.157",46));
    CHECK(!desk_lan_recent(&pc,"10.54.48.157",12045));
    desk_lan_reset(&pc);CHECK(!pc.seen&&!strcmp(pc.last_good,"B"));
    strcat(file,"# DSC: 44\nnetwork={\n");CHECK(!wifi_prefer(NULL)&&writes==5);
    puts("Wi-Fi: migration, scan recovery, stale IDs, late responses, fallback and rollback passed");return 0;
}
