#include "desk.h"
#include "../src/pocket_internal.h"
#include "../src/pocket_builtin.h"
#include "../src/pocket_hid.h"
#include "../src/touch_goodix.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
static char error[DESK_ERR];
#define REQUIRE(cond) do{if(!(cond)){fprintf(stderr,"line %d: %s: %s\n",__LINE__,#cond,error);exit(1);}}while(0)
static unsigned audio_frames,peak;
static void audio(void *ctx,const uint8_t *b,size_t frames){
    (void)ctx;audio_frames+=(unsigned)frames;
    for(size_t i=0;i<2*frames;i++)if(b[i]>peak)peak=b[i];
}
static uint8_t *cart(int color){
    uint8_t *buf=calloc(1,32768);REQUIRE(buf);
    memcpy(buf,color?demo_pulse:demo_star,color?sizeof demo_pulse:sizeof demo_star);return buf;
}
static void hardware(void){
    const char *why=NULL;uint8_t *mem=cart(0);mem[0x14d]^=1;REQUIRE(!pocket_load(mem,32768,&why)&&why);
    REQUIRE(!pocket_load(cart(0),0,&why));mem=cart(1);mem[0x100]=0xd3;
    PocketCore *e=pocket_load(mem,32768,&why);REQUIRE(e&&!pocket_step(e,0,NULL,NULL));pocket_free(e);
    for(int c=0;c<2;c++){
        e=pocket_load(cart(c),32768,&why);REQUIRE(e&&pocket_color(e)==c);size_t n;
        uint8_t *ram=pocket_battery(e,&n);REQUIRE(ram&&n==8192);peak=audio_frames=0;
        for(int t=0;t<271;t++){
            unsigned key=t==12||(c&&t==71)?PK_A:(!c&&t>12&&t<=32)?PK_RIGHT:0;
            REQUIRE(pocket_step(e,key,audio,NULL));
            if(t==10){REQUIRE(*ram==0);pocket_changed(e);}
        }
        printf("%s score=%u audio frames=%u peak=%u\n",c?"GBC":"GB",*ram,audio_frames,peak);
        REQUIRE(*ram==1&&pocket_changed(e)&&peak>0&&audio_frames>217000&&audio_frames<218000);
        pocket_free(e);
    }
}
static int wave_min,wave_max;
static void wave(void *ud,const uint8_t *buf,size_t frames){
    REQUIRE(frames<=PK_AUDIO_FRAMES);audio_frames+=(unsigned)frames;
    for(size_t i=0;i<frames*2;i++){if(buf[i]<wave_min)wave_min=buf[i];if(buf[i]>wave_max)wave_max=buf[i];}
}
static void extra_systems(void){
    for(int kind=PK_NES;kind<=PK_GBA;kind++){
        size_t size,length;const char *why=NULL;
        uint8_t *rom=pocket_builtin(kind,&size);REQUIRE(rom);
        rom[kind==PK_NES?4:0xbd]^=1;
        REQUIRE(!pocket_load_as((PocketPlatform)kind,rom,size,&why)&&why);
        rom=pocket_builtin(kind,&size);
        PocketCore *c=pocket_load_as((PocketPlatform)kind,rom,size,&why);REQUIRE(c);
        REQUIRE(pocket_width(c)==(kind==PK_GBA?240:256)&&pocket_height(c)==(kind==PK_GBA?160:240));
        uint8_t *ram=pocket_battery(c,&length);REQUIRE(ram&&length==(kind==PK_NES?8192:32768));
        wave_min=255;wave_max=audio_frames=0;unsigned rem=0,elapsed=0;
        for(int i=0;i<122;i++){
            unsigned pad=kind==PK_GBA&&i==50?PK_L:0;
            REQUIRE(pocket_step(c,pad,wave,NULL));elapsed+=pocket_frame_us(c,&rem);
        }
        printf("%s: best=%u samples=%u range=%d..%d time=%u us\n",pocket_label((PocketPlatform)kind),ram[0],audio_frames,wave_min,wave_max,elapsed);
        REQUIRE(elapsed>2020000&&elapsed<2050000);
        REQUIRE(ram[0]==1&&audio_frames>93000&&audio_frames<99000&&wave_max>wave_min+3);
        pocket_free(c);
    }
}
static void event(Desk *d,const char *json){
    cJSON *e=dj_parse(json);REQUIRE(e&&desk_event(d,e,error));cJSON_Delete(e);
}
static void tap(Desk *d,int x,int y){
    char buf[164];for(int i=0;i<2;i++){
        snprintf(buf,sizeof buf,"{\"type\":\"touch\",\"phase\":\"%s\",\"x\":%.9f,\"y\":%.9f}",i?"up":"down",x/1024.,y/768.);event(d,buf);
    }
}
static void image(Desk *d,const char *base,const char *name){
    REQUIRE(desk_scene_valid(d->frame,error));if(!base)return;
    char path[DESK_PATH];snprintf(path,sizeof path,"%s/%s.ppm",base,name);REQUIRE(desk_renderer_ppm(d,path,error));
}
static void game_file(const char *dir,const char *name,int bad){
    char path[DESK_PATH];snprintf(path,sizeof path,"%s/%s",dir,name);uint8_t *buf=cart(0);if(bad)buf[0x134]^=1;
    REQUIRE(desk_write_bytes_atomic(path,buf,32768,error));free(buf);
}
static void press(Desk *d){event(d,"{\"type\":\"click\"}");}
static void back(Desk *d){event(d,"{\"type\":\"back\"}");}
static void turn(Desk *d){event(d,"{\"type\":\"rotate\",\"delta\":1}");}
static void leave_game(Desk *d){
    if(desk_pocket_playing(d))back(d);
    REQUIRE(d->pocket->paused);turn(d);if(!d->pocket->audio_failed)turn(d);press(d);
    REQUIRE(!d->pocket->core);
}
static void usb_reports(void){
    /* Report #7: two signed sticks, one hat nibble + padding and ten switches. */
    uint8_t descriptor[]={0x05,1,0x09,5,0xa1,1,0x85,7,0x09,0x30,0x09,0x31,0x15,0x81,0x25,0x7f,
        0x75,8,0x95,2,0x81,2,0x09,0x39,0x15,0,0x25,7,0x75,4,0x95,1,0x81,0x42,0x81,1,
        0x05,9,0x19,1,0x29,10,0x15,0,0x25,1,0x75,1,0x95,10,0x81,2,0x75,6,0x95,1,0x81,1,0xc0};
    PocketHid pad;unsigned keys=0;
    REQUIRE(pocket_hid_parse(&pad,descriptor,sizeof descriptor));
    uint8_t data[]={7,5,0xfd,8,0,0};
    REQUIRE(pocket_hid_report(&pad,data,sizeof data,&keys)==1&&!keys);
    data[1]=127;data[2]=0x81;data[4]=0x33;data[5]=3;
    REQUIRE(pocket_hid_report(&pad,data,sizeof data,&keys)==1);
    REQUIRE(keys==(PK_RIGHT|PK_UP|PK_A|PK_B|PK_L|PK_R|PK_START|PK_SELECT));
    data[1]=data[2]=data[4]=data[5]=0;data[3]=5;
    REQUIRE(pocket_hid_report(&pad,data,sizeof data,&keys)==1&&keys==(PK_DOWN|PK_LEFT));
    REQUIRE(pocket_hid_report(&pad,data,4,&keys)==-1);
    data[0]=9;REQUIRE(!pocket_hid_report(&pad,data,sizeof data,&keys));
    REQUIRE(!pocket_hid_parse(&pad,descriptor,sizeof descriptor-1));
    descriptor[3]=6;REQUIRE(!pocket_hid_parse(&pad,descriptor,sizeof descriptor)); /* keyboard */
    uint8_t retro[]={5,1,9,4,0xa1,1,9,0x30,9,0x31,0x15,0,0x26,255,0,0x75,8,0x95,2,0x81,2,
        5,9,0x19,1,0x29,8,0x15,0,0x25,1,0x75,1,0x95,8,0x81,2,0xc0};
    uint8_t state[]={0,128,0x81};
    REQUIRE(pocket_hid_parse(&pad,retro,sizeof retro)&&pocket_hid_report(&pad,state,sizeof state,&keys)==1);
    REQUIRE(keys==(PK_LEFT|PK_A|PK_START));
    REQUIRE(pocket_button_bits(12,4)==(PK_SELECT|PK_START));
    REQUIRE(!pocket_directions(PK_LEFT|PK_RIGHT|PK_UP|PK_DOWN));
    uint8_t wired[20]={0,20,0x18,0x31,0,0,0,0,0xff,0x7f};
    REQUIRE(pocket_wired_360(0x045e,0x028e)&&pocket_wired_360(0x046d,0xc21d));
    REQUIRE(!pocket_wired_360(0x045e,0x0719)&&!pocket_wired_360(0x0000,0x028e));
    REQUIRE(pocket_360_report(wired,20,&keys)==1&&keys==(PK_UP|PK_RIGHT|PK_START|PK_L|PK_A|PK_B));
    REQUIRE(pocket_360_report(wired,12,&keys)<0);
    wired[0]=1;REQUIRE(pocket_360_report(wired,20,&keys)==0);
    puts("USB HID and wired XUSB: joystick, hat, diagonal, signed axes, buttons, short and unrelated reports passed");
}
static void finger(Desk *d,int id,const char *phase,int x,int y){
    char event_json[164];
    snprintf(event_json,sizeof event_json,"{\"type\":\"touch\",\"phase\":\"%s\",\"id\":%d,\"x\":%.9f,\"y\":%.9f}",phase,id,x/1024.,y/768.);
    event(d,event_json);
}
static void goodix_frames(void){
    DeskGoodixFrame f={0};f.width=2048;f.height=1536;f.capacity=10;
    uint8_t packet[81]={0x8a};
    for(int i=0;i<10;i++){
        uint8_t *v=packet+1+i*8;v[0]=15-i;v[1]=41+i;v[2]=1;v[3]=98-i;v[4]=2;
    }
    REQUIRE(desk_goodix_decode(&f,packet,78)&&f.count==10&&f.points[9].id==6&&f.points[9].y==601);
    REQUIRE(!desk_goodix_decode(&f,packet,77));
    packet[0]=0x82;packet[1]=3;packet[9]=11;
    REQUIRE(desk_goodix_decode(&f,packet,14)&&f.points[1].id==11&&f.points[1].x==298);
    packet[1]=11;REQUIRE(!desk_goodix_decode(&f,packet,14));
    packet[0]=0x81;REQUIRE(desk_goodix_decode(&f,packet,6)&&f.count==1&&f.points[0].id==11);
    packet[0]=0x80;REQUIRE(desk_goodix_decode(&f,packet,1)&&!f.count);
    packet[0]=0x8b;REQUIRE(!desk_goodix_decode(&f,packet,81));
    f.capacity=5;packet[0]=0x86;REQUIRE(!desk_goodix_decode(&f,packet,81));
    puts("GT928: ten contacts, sparse IDs, malformed and truncated reports passed");
}
static void finger_chords(Desk *d,const char *out){
    DeskPocket *p=d->pocket;
    finger(d,800,"down",170,369);finger(d,3,"down",948,334);finger(d,7,"down",867,404);
    REQUIRE(pocket_pressed(p)==(PK_RIGHT|PK_A|PK_B)&&p->pressed==3);
    desk_renderer_pocket(d);image(d,out,"chord");
    finger(d,3,"up",948,334);REQUIRE(pocket_pressed(p)==(PK_RIGHT|PK_B)&&d->orientation_contact);
    finger(d,800,"move",50,369);REQUIRE(pocket_pressed(p)==(PK_LEFT|PK_B));
    finger(d,7,"up",867,404);REQUIRE(pocket_pressed(p)==PK_LEFT&&d->orientation_contact);
    finger(d,800,"up",50,369);REQUIRE(!pocket_pressed(p)&&!d->orientation_contact);
    finger(d,3,"down",68,46);finger(d,7,"down",948,334);
    finger(d,7,"up",948,334);finger(d,3,"up",68,46);REQUIRE(!p->paused);
    finger(d,7,"down",948,334);pocket_pad_apply(d,1,PK_RIGHT,2490);
    REQUIRE(pocket_pressed(p)==(PK_RIGHT|PK_A));
    finger(d,7,"cancel",0,0);REQUIRE(pocket_pressed(p)==PK_RIGHT&&!p->finger_count);
    pocket_pad_apply(d,1,0,2491);REQUIRE(!pocket_pressed(p));
    desk_renderer_pocket(d);REQUIRE(!p->visual);
    puts("Input: three contacts, independent release, direction change, cancel, touch + controller passed");
}
static void check_full_frame(Desk *d){
    REQUIRE(desk_pocket_playing(d)&&d->pocket->zoom);
    cJSON *nodes=dj_get(d->frame,"nodes");REQUIRE(cJSON_GetArraySize(nodes)==1);
    cJSON *lcd=nodes->child;REQUIRE(!strcmp(dj_str(lcd,"id",""),"pocket-lcd"));
    int w=dj_num(lcd,"width",0),h=dj_num(lcd,"height",0);
    int tall=desk_rotation(d)%180!=0,sw=tall?d->height:d->width,sh=tall?d->width:d->height;
    REQUIRE(w>0&&h>0&&w<=sw&&h<=sh&&(w==sw||h==sh));
    REQUIRE(abs((int)dj_num(lcd,"x",0)*2+w-sw)<=2&&abs((int)dj_num(lcd,"y",0)*2+h-sh)<=2);
    unsigned keys=0;REQUIRE(pocket_hit(d,948./1024,334./768,&keys)==PK_PAUSE&&!keys);
}
static void extended_library(Desk *d,const char *out,const char *dir){
    DeskPocket *p=d->pocket;REQUIRE(p&&p->count==4);image(d,out,"grid");
    /* A swipe must never launch a game or activate the toolbar at wrap. */
    event(d,"{\"type\":\"touch\",\"phase\":\"down\",\"x\":0.2,\"y\":0.5}");
    event(d,"{\"type\":\"touch\",\"phase\":\"up\",\"x\":0.7,\"y\":0.5}");
    REQUIRE(!p->core&&p->selected==3&&!p->toolbar);
    tap(d,800,48);REQUIRE(p->list&&p->selected==3);tap(d,740,48);REQUIRE(!p->list&&p->selected==3);
    tap(d,335,600);REQUIRE(p->selected==1&&!p->core);image(d,out,"pulse-library");
    /* Ignore Confirm held at attach and the initial repeat interval. */
    REQUIRE(!pocket_pad_apply(d,1,PK_A,900)&&!p->core);
    p->pad.kind=PK_USB_HID;
    pocket_pad_apply(d,1,0,901);REQUIRE(pocket_pad_apply(d,1,PK_RIGHT,902)&&p->selected==2);
    REQUIRE(!pocket_pad_apply(d,1,PK_RIGHT,949)&&p->selected==2);
    image(d,out,"rail-library");
    pocket_pad_apply(d,1,0,960);REQUIRE(pocket_pad_apply(d,1,PK_A,985)&&p->core);
    REQUIRE(pocket_platform(p->core)==PK_NES&&!pocket_pressed(p));check_full_frame(d);
    pocket_pad_apply(d,1,0,991);
    for(int t=0;t<83;t++){
        desk_pocket_update(d,1000+(t*16640+999)/1000);
        if(t==49)image(d,out,"rail");
    }
    size_t length;REQUIRE(*pocket_battery(p->core,&length)==1);
    /* A controller launch is fullscreen. Swipes do not show the controls. */
    finger(d,7,"down",948,334);finger(d,7,"move",550,410);finger(d,7,"up",550,410);
    check_full_frame(d);REQUIRE(!pocket_pressed(p));
    tap(d,948,334);REQUIRE(p->paused&&p->zoom);image(d,out,"controller-pause");
    int toggle=p->audio_failed?550:628;
    tap(d,710,toggle);REQUIRE(p->paused&&!p->zoom);
    tap(d,710,toggle);REQUIRE(p->paused&&p->zoom);
    press(d);check_full_frame(d);
    pocket_pad_apply(d,1,0,2484);REQUIRE(pocket_pad_apply(d,1,PK_VIEW_KEY,2485)&&!p->zoom);
    pocket_pad_apply(d,1,0,2486);finger_chords(d,out);p->pad.kind=PK_NO_PAD;
    pocket_pad_apply(d,1,PK_RIGHT|PK_B,2500);REQUIRE(pocket_pressed(p)==(PK_RIGHT|PK_B));
    REQUIRE(pocket_pad_apply(d,0,0,2508)&&p->paused&&!pocket_pressed(p)&&!p->latched);
    REQUIRE(!p->zoom);p->pad.kind=PK_USB_HID;pocket_pad_attached(d);
    REQUIRE(!pocket_pad_apply(d,1,PK_A,2516)&&p->paused&&p->zoom);
    pocket_pad_apply(d,1,0,2524);REQUIRE(pocket_pad_apply(d,1,PK_A,2532)&&!p->paused);
    check_full_frame(d);
    pocket_pad_apply(d,1,0,2540);REQUIRE(pocket_pad_apply(d,1,PK_MENU,2548)&&p->paused);
    leave_game(d);pocket_pad_close(&p->pad);tap(d,820,606);REQUIRE(!p->core&&p->selected==3);image(d,out,"ridge-library");
    d->orientation.applied=90;REQUIRE(desk_render(d,error));image(d,out,"grid-portrait");
    d->orientation.applied=0;
    cJSON_ReplaceItemInObject(d->settings,"theme",cJSON_CreateString("light"));REQUIRE(desk_render(d,error));image(d,out,"light");
    cJSON_ReplaceItemInObject(d->settings,"theme",cJSON_CreateString("dark"));REQUIRE(desk_render(d,error));
    tap(d,132,380);REQUIRE(p->core&&pocket_platform(p->core)==PK_GBA);
    for(int t=0;t<110;t++){
        if(t==50)tap(d,134,172);
        desk_pocket_update(d,3000+(t*16743+999)/1000);
        if(t==65){
            image(d,out,"ridge");
            finger(d,8,"down",948,334);REQUIRE(p->held==PK_A);
            p->pad.kind=PK_USB_HID;pocket_pad_attached(d);REQUIRE(desk_render(d,error));
            finger(d,8,"up",948,334);REQUIRE(!p->latched&&!p->held&&!d->orientation_contact);
            check_full_frame(d);image(d,out,"controller-full");
            d->orientation.applied=90;REQUIRE(desk_render(d,error));check_full_frame(d);image(d,out,"controller-portrait");
            d->orientation.applied=0;REQUIRE(desk_render(d,error));
            pocket_pad_close(&p->pad);REQUIRE(pocket_pad_apply(d,0,0,4110)&&p->paused&&!p->zoom);
            press(d);REQUIRE(desk_pocket_playing(d)&&!p->zoom);
            tap(d,930,47);REQUIRE(p->zoom&&!p->held);image(d,out,"fullscreen");
            tap(d,512,260);REQUIRE(!p->zoom&&!p->held&&!p->latched);
        }
    }
    REQUIRE(*pocket_battery(p->core,&length)==1);
    double both[2][2]={{134./1024,172./768},{870./1024,172./768}};
    desk_pocket_contacts(d,both,2);REQUIRE(p->held==(PK_L|PK_R));desk_pocket_contacts(d,NULL,0);
    d->orientation.applied=90;REQUIRE(desk_render(d,error));image(d,out,"ridge-vertical");
    double keys[2][2]={{1-820./1365,870./1024},{1-1017./1365,878./1024}};
    desk_pocket_contacts(d,keys,2);REQUIRE(p->held==(PK_A|PK_R));desk_pocket_contacts(d,NULL,0);
    d->orientation.applied=0;REQUIRE(desk_render(d,error));leave_game(d);
    char file[2][DESK_PATH];
    for(int i=0;i<2;i++){
        snprintf(file[i],DESK_PATH,"%s/%s",dir,i?"z-test.GbA":"a-test.NES");
        size_t size;uint8_t *rom=pocket_builtin(i+2,&size);REQUIRE(rom&&desk_write_bytes_atomic(file[i],rom,size,error));free(rom);
    }
    tap(d,876,47);REQUIRE(p->count==6&&p->selected==3);
    tap(d,961,505);REQUIRE(p->page==1&&p->selected==4);image(d,out,"external");
    tap(d,477,572);REQUIRE(!p->core&&p->games[4].record>=0&&pocket_stats(p,4)->favorite);
    tap(d,477,572);REQUIRE(!p->core&&!pocket_stats(p,4)->favorite);
    tap(d,800,47);REQUIRE(p->list&&p->selected==4&&p->page==0);
    tap(d,876,47);REQUIRE(p->selected==4&&p->list);image(d,out,"list");
    pocket_pad_apply(d,1,0,5201);REQUIRE(pocket_pad_apply(d,1,PK_VIEW_KEY,5202)&&!p->list&&p->page==1);
    pocket_pad_apply(d,1,0,5203);REQUIRE(pocket_pad_apply(d,1,PK_VIEW_KEY,5204)&&p->list&&!p->page);
    tap(d,146,572);REQUIRE(p->core&&pocket_platform(p->core)==PK_NES&&*pocket_battery(p->core,&length)==1);leave_game(d);
    tap(d,942,696);tap(d,220,155);REQUIRE(p->core&&pocket_platform(p->core)==PK_GBA&&*pocket_battery(p->core,&length)==1);leave_game(d);
    for(int i=0;i<2;i++)remove(file[i]);
    puts("Pocket: controller fullscreen, switching, touch cancel, hotplug, pause and reconnect passed");
    puts("Pocket: gamepad handoff, GBA shoulders, NES and GBA external ROM and save round trips passed");
}
/* Use a separate test profile, including when CTest reuses its build directory. */
static void library_features(Desk *d,const char *out,const char *dir){
    char normal[DESK_PATH],profile[DESK_PATH],catalog[DESK_PATH],save[DESK_PATH];
    snprintf(normal,sizeof normal,"%s",d->state_dir);REQUIRE(desk_pocket_close(d,0,error));
    snprintf(d->state_dir,sizeof d->state_dir,"%s",dir);
    snprintf(profile,sizeof profile,"%s/pocket",dir);REQUIRE(desk_mkdir(profile));
    snprintf(catalog,sizeof catalog,"%s/library.json",profile);
    REQUIRE(desk_write_atomic(catalog,"{\"version\":1,\"games\":[]}",error));
    REQUIRE(desk_pocket_open(d,error));DeskPocket *p=d->pocket;
    REQUIRE(!p->history_error&&p->visible==4);
    tap(d,416,500);REQUIRE(p->tab==2&&!p->visible&&p->selected==-1);image(d,out,"empty");
    event(d,"{\"type\":\"touch\",\"phase\":\"down\",\"x\":0.2,\"y\":0.5}");
    event(d,"{\"type\":\"touch\",\"phase\":\"up\",\"x\":0.7,\"y\":0.5}");
    REQUIRE(!p->core&&!p->visible);tap(d,512,495);REQUIRE(!p->tab&&p->visible==4);
    /* Test known packed-decimal scores and verify that this operation never writes the save. */
    unsigned char bcd[8192]={0x12};
    snprintf(save,sizeof save,"%s/%s.sav",profile,p->games[0].id);
    REQUIRE(desk_write_bytes_atomic(save,bcd,sizeof bcd,error));
    tap(d,880,49);REQUIRE(p->games[0].best==12);
    tap(d,296,385);REQUIRE(pocket_stats(p,0)&&pocket_stats(p,0)->favorite&&!p->core);
    tap(d,363,390);REQUIRE(p->details);image(d,out,"star-details");
    tap(d,912,49);REQUIRE(desk_pocket_playing(d)&&p->zoom&&pocket_platform(p->core)==PK_GB);
    tap(d,522,297);REQUIRE(!p->zoom);leave_game(d);
    char *original=desk_read(save,sizeof bcd);REQUIRE(original&&!memcmp(bcd,original,sizeof bcd));free(original);
    tap(d,871,607);REQUIRE(p->selected==3);
    pocket_pad_apply(d,1,0,6100);REQUIRE(pocket_pad_apply(d,1,PK_L,6101));
    REQUIRE(pocket_stats(p,3)&&pocket_stats(p,3)->favorite);
    pocket_pad_apply(d,1,0,6102);REQUIRE(pocket_pad_apply(d,1,PK_R,6103)&&p->details);
    pocket_pad_apply(d,1,0,6104);REQUIRE(pocket_pad_apply(d,1,PK_B,6105)&&!p->details);
    tap(d,135,386);REQUIRE(p->core&&pocket_platform(p->core)==PK_GBA);
    for(int t=0;t<110;t++){
        if(t==50)tap(d,134,172);
        desk_pocket_update(d,6500+(t*16743+999)/1000);
    }
    /* Model one minute of play without sleeping. A pause must not extend it. */
    uint64_t now=desk_millis();if(now>=65000)p->started=now-65000;
    back(d);REQUIRE(p->paused);uint64_t elapsed=pocket_stats(p,3)->elapsed_ms;
    REQUIRE(now<65000||elapsed>=65000);
    desk_pocket_update(d,9999999);leave_game(d);
    REQUIRE(pocket_stats(p,3)->elapsed_ms==elapsed&&p->games[3].best==1);
    image(d,out,"collection");tap(d,962,575);REQUIRE(!p->core&&!pocket_stats(p,3)->favorite);
    tap(d,297,385);REQUIRE(pocket_stats(p,3)->favorite);tap(d,365,388);REQUIRE(p->details);image(d,out,"details");
    d->orientation.applied=90;REQUIRE(desk_render(d,error));image(d,out,"details-portrait");
    d->orientation.applied=0;back(d);REQUIRE(!p->details&&p->selected==3);
    tap(d,905,505);REQUIRE(p->filter_open);image(d,out,"platform");
    tap(d,139,382);REQUIRE(!p->filter_open&&!p->core);
    tap(d,902,505);tap(d,806,428);REQUIRE(p->system==4&&p->visible==1&&p->selected==3);
    image(d,out,"one-game");tap(d,414,505);REQUIRE(p->visible==1&&p->tab==2);
    tap(d,292,384);REQUIRE(p->visible==0);tap(d,512,495);REQUIRE(!p->tab&&!p->system);
    REQUIRE(desk_pocket_close(d,0,error)&&desk_pocket_open(d,error));p=d->pocket;
    REQUIRE(p->totals[1]==2&&p->totals[2]==1&&pocket_stats(p,0)->favorite&&!pocket_stats(p,3)->favorite);
    tap(d,250,498);REQUIRE(p->tab==1&&p->visible==2&&p->order[0]==3&&p->order[1]==0);
    image(d,out,"recent");tap(d,615,53);REQUIRE(!p->core&&p->selected==0);
    press(d);REQUIRE(p->core&&pocket_platform(p->core)==PK_GB);leave_game(d);
    REQUIRE(p->order[0]==0&&p->cursor==0&&pocket_stats(p,0)->runs==2);
    tap(d,789,53);REQUIRE(p->list);tap(d,872,290);REQUIRE(pocket_stats(p,3)->favorite&&!p->core);
    tap(d,442,110);REQUIRE(p->visible==2&&p->tab==2&&p->selected==3);
    image(d,out,"favorites-list");tap(d,949,287);REQUIRE(p->details&&p->selected==3);back(d);
    tap(d,745,43);REQUIRE(!p->list);image(d,out,"favorites");
    pocket_pad_apply(d,1,0,13110);REQUIRE(pocket_pad_apply(d,1,PK_SELECT,13111)&&p->filter_open);
    turn(d);press(d);REQUIRE(!p->filter_open&&p->system==1&&p->visible==1&&p->selected==0);
    REQUIRE(desk_pocket_close(d,0,error));
    char long_file[DESK_PATH];const char *name="Multiplayer_Adventure_Test_Collection_2026_LongFilename.GB";
    static const unsigned char red_png[]={137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,0,0,0,1,0,0,0,1,8,2,0,0,0,144,119,83,222,0,0,0,9,112,72,89,115,0,0,3,232,0,0,3,232,1,181,123,82,107,0,0,0,12,73,68,65,84,8,153,99,248,207,192,0,0,3,1,1,0,156,227,191,89,0,0,0,0,73,69,78,68,174,66,96,130};
    char art[DESK_PATH],codes[DESK_PATH];
    snprintf(art,sizeof art,"%s/%s",dir,name);strcpy(strrchr(art,'.'),".png");
    snprintf(codes,sizeof codes,"%s/%s",dir,name);strcpy(strrchr(codes,'.'),".cht");
    REQUIRE(desk_write_bytes_atomic(art,red_png,sizeof red_png,error));
    REQUIRE(desk_write_atomic(codes,"# WRAM\nC000=01\n",error));
    game_file(dir,name,0);REQUIRE(desk_pocket_open(d,error));tap(d,951,504);
    p=d->pocket;REQUIRE(p->selected==4&&p->covers[0].game==4&&p->covers[0].pixels&&p->covers[0].pixels[100]==0xf800);
    press(d);REQUIRE(p->core&&p->patch_count==1&&!p->cheats);
    REQUIRE(!pocket_patch_byte(p->core,0xff00,0,0));
    back(d);tap(d,611,p->audio_failed?481:566);REQUIRE(p->panel==PK_OPTIONS);
    tap(d,713,435);REQUIRE(p->cheats);back(d);back(d);REQUIRE(desk_pocket_playing(d));
    desk_pocket_update(d,15220);leave_game(d);
    REQUIRE(desk_write_atomic(art,"truncated",error)&&desk_write_atomic(codes,"C000=01\nFFFF=FF\n",error));
    tap(d,889,42);REQUIRE(p->selected==4&&!p->covers[0].pixels);
    press(d);REQUIRE(p->core&&!p->patch_count&&!p->cheats);leave_game(d);
    remove(art);remove(codes);image(d,out,"long-title");
    REQUIRE(desk_pocket_close(d,0,error));snprintf(long_file,sizeof long_file,"%s/%s",dir,name);remove(long_file);
    /* A preview profile owned by this fixture. Exercise the real touch dispatch. */
    char prefs[DESK_PATH];snprintf(prefs,sizeof prefs,"%s/controls.json",profile);remove(prefs);
    char padfile[DESK_PATH];snprintf(padfile,sizeof padfile,"%s/pad-%d-00010002.json",profile,PK_USB_HID);remove(padfile);
    REQUIRE(desk_pocket_open(d,error));p=d->pocket;tap(d,506,46);REQUIRE(p->panel==PK_BADGES);
    image(d,out,"achievements");back(d);tap(d,851,612);tap(d,130,390);REQUIRE(p->core);
    for(int t=0;t<58;t++)desk_pocket_update(d,15000+(t*16743+999)/1000);
    back(d);image(d,out,"pause-menu");tap(d,611,p->audio_failed?481:566);REQUIRE(p->panel==PK_OPTIONS);
    tap(d,449,152);if(p->confirm)tap(d,449,152);REQUIRE(p->slot_used);
    tap(d,750,150);REQUIRE(p->confirm==PK_RECALL);tap(d,750,150);REQUIRE(strstr(p->message,"读取位置"));
    image(d,out,"quick");d->orientation.applied=90;REQUIRE(desk_render(d,error));image(d,out,"quick-portrait");
    d->orientation.applied=0;REQUIRE(desk_render(d,error));tap(d,321,334);REQUIRE(p->filter==1);
    tap(d,356,535);REQUIRE(p->panel==PK_LAYOUT);
    finger(d,1,"down",948,334);finger(d,1,"move",860,260);finger(d,1,"up",860,260);
    REQUIRE(p->group==2&&p->layout.keys[0][2].dx==-88);tap(d,390,45);tap(d,542,45);
    REQUIRE(p->layout.keys[0][2].size==105&&p->layout.keys[0][2].alpha==90);
    image(d,out,"editor");tap(d,924,42);REQUIRE(p->panel==PK_OPTIONS);
    p->pad.kind=PK_USB_HID;p->pad.model=65538;pocket_pad_attached(d);pocket_pad_apply(d,1,0,17000);
    tap(d,800,538);REQUIRE(p->panel==PK_MAPPING);tap(d,157,348);REQUIRE(p->bind==5);
    pocket_pad_apply(d,1,0,17001);REQUIRE(pocket_pad_apply(d,1,PK_B,17002));
    REQUIRE(!p->bind&&p->draft[4]==5&&p->draft[5]==4);image(d,out,"mapping");tap(d,700,668);
    tap(d,142,432);REQUIRE(p->fast);back(d);back(d);REQUIRE(desk_pocket_playing(d));
    uint64_t prior=p->frames;desk_pocket_update(d,17400);REQUIRE(p->frames==prior+2);
    pocket_pad_apply(d,1,0,17410);pocket_pad_apply(d,1,PK_B,17411);REQUIRE(pocket_pressed(p)==PK_A);
    check_full_frame(d);
    pocket_pad_apply(d,1,0,17412);REQUIRE(pocket_pad_apply(d,1,PK_VIEW_KEY,17413)&&!p->zoom);
    unsigned mask=0;pocket_hit(d,860./1024,260./768,&mask);REQUIRE(mask==PK_A);
    image(d,out,"lcd");leave_game(d);REQUIRE(desk_pocket_close(d,0,error));
    REQUIRE(desk_pocket_open(d,error));p=d->pocket;REQUIRE(p->filter==1&&p->layout.keys[0][2].dx==-88&&p->layout.keys[1][2].dx==0);
    p->pad.kind=PK_USB_HID;p->pad.model=65538;pocket_pad_apply(d,1,0,18001);REQUIRE(p->map[4]==5);
    p->pad.model=65539;pocket_pad_apply(d,1,0,18002);REQUIRE(p->map[4]==4);
    REQUIRE(desk_pocket_close(d,0,error));remove(prefs);remove(padfile);
    puts("Pocket: touch layout, filters, snapshot slots, 2x, two controller profiles, achievements passed");
    /* A future or unreadable profile must not be silently replaced by the older reader. */
    REQUIRE(desk_write_atomic(catalog,"{\"version\":9}",error));
    REQUIRE(desk_pocket_open(d,error));tap(d,295,382);REQUIRE(d->pocket->history_error&&*d->pocket->message);
    press(d);REQUIRE(desk_pocket_playing(d));leave_game(d);REQUIRE(desk_pocket_close(d,0,error));
    char *preserved=desk_read(catalog,100);REQUIRE(preserved&&!strcmp(preserved,"{\"version\":9}"));free(preserved);
    snprintf(d->state_dir,sizeof d->state_dir,"%s",normal);
    REQUIRE(desk_pocket_open(d,error));tap(d,800,48);REQUIRE(d->pocket->list);
    puts("Pocket: filters, persistent favorites, recents, BCD scores, fullscreen, modal input and future profile passed");
}
static uint32_t frame_hash(PocketCore *c){
    uint32_t h=2166136261u;const uint32_t *pix=pocket_lcd(c);
    for(int i=0;i<pocket_width(c)*pocket_height(c);i++)h=(h^pix[i])*16777619u;
    return h;
}
static int restart_test(const char *dir,int load){
    Desk d={0};DeskPocket p={0};d.pocket=&p;p.paused=1;
    snprintf(d.state_dir,sizeof d.state_dir,"%s",dir);REQUIRE(desk_mkdir(dir));
    for(int i=0;i<4;i++){
        size_t n=0;const char *why;uint8_t *rom=pocket_builtin(i,&n);
        p.core=pocket_load_as((PocketPlatform)i,rom,n,&why);REQUIRE(p.core);
        snprintf(p.rom_id,65,"%064x",i+1);p.slot=i%3;
        if(load){REQUIRE(pocket_slot(&d,1)&&p.frames==47);}
        else{
            for(p.frames=0;p.frames<47;p.frames++)REQUIRE(pocket_step(p.core,p.frames==12?PK_A:p.frames<35?PK_LEFT:0,audio,NULL));
            REQUIRE(pocket_slot(&d,0));
            /* A torn or corrupted snapshot must not touch the running game. */
            char path[DESK_PATH];snprintf(path,sizeof path,"%s/pocket/%s.%d.dss",dir,p.rom_id,p.slot+1);
            FILE *f=fopen(path,"rb+");REQUIRE(f&&fseek(f,-1,SEEK_END)==0);int byte=fgetc(f);
            REQUIRE(byte!=EOF&&fseek(f,-1,SEEK_END)==0&&fputc(byte^1,f)!=EOF&&!fclose(f));
            uint32_t before=frame_hash(p.core);REQUIRE(!pocket_slot(&d,1)&&p.frames==47&&frame_hash(p.core)==before);
            REQUIRE(pocket_slot(&d,0));
        }
        printf("%s ",pocket_label((PocketPlatform)i));
        for(int j=0;j<91;j++){
            if(!(j%10))printf("%08x ",frame_hash(p.core));
            REQUIRE(pocket_step(p.core,i==PK_GBA&&j==3?PK_L:j==14?PK_A:j<60?PK_RIGHT:PK_LEFT,audio,NULL));
        }
        printf("\n");pocket_free(p.core);
    }
    return 0;
}
static void resume_workflow(Desk *d,const char *out){
    cJSON *original=dj_clone(d->settings);
    REQUIRE(desk_pocket_open(d,error));DeskPocket *p=d->pocket;
    tap(d,858,615);tap(d,368,385);REQUIRE(p->details&&p->selected==3);
    tap(d,344,254);REQUIRE(p->core&&!p->frames);
    for(int t=0;t<100;t++){
        if(t==32||t==83)press(d);
        desk_pocket_update(d,22000+(t*16743+999)/1000+(t>=67?70:0));
    }
    uint32_t first=frame_hash(p->core);uint64_t early=p->frames;
    p->pad.kind=PK_USB_HID;p->pad.model=0x11667788;pocket_pad_attached(d);
    pocket_pad_apply(d,1,0,25550);REQUIRE(pocket_pad_apply(d,1,PK_SELECT|PK_L,25551));
    REQUIRE(p->panel==PK_OPTIONS&&p->paused&&p->confirm==PK_STORE&&p->auto_bank);
    pocket_pad_apply(d,1,0,25552);REQUIRE(pocket_pad_apply(d,1,PK_A,25553)&&p->slot_used);
    tap(d,738,632);REQUIRE(p->panel==PK_PERF&&p->perf.timed_frames&&p->perf.late==1);
    REQUIRE(p->perf.frames==early&&p->perf.drawn+p->perf.skipped==p->perf.updates);
    image(d,out,"performance");back(d);tap(d,150,630);REQUIRE(p->panel==PK_PAD_TEST);
    unsigned held=PK_LEFT|PK_UP|PK_A|PK_R;
    REQUIRE(pocket_pad_apply(d,1,held,25560)&&p->test_raw==held&&!pocket_pressed(p));image(d,out,"pad-test");
    REQUIRE(pocket_pad_apply(d,1,0,25570)&&p->test_seen==held&&!p->test_raw);
    REQUIRE(pocket_pad_apply(d,1,PK_START|PK_SELECT,25580)&&p->panel==PK_OPTIONS);
    tap(d,781,536);tap(d,160,93);REQUIRE(p->panel==PK_MAPPING&&p->edit_game);
    tap(d,120,345);pocket_pad_apply(d,1,0,25590);REQUIRE(pocket_pad_apply(d,1,PK_B,25591));
    image(d,out,"game-map");tap(d,807,657);REQUIRE(p->panel==PK_OPTIONS&&p->game_map&&p->map[4]==5);
    back(d);back(d);REQUIRE(desk_pocket_playing(d));
    for(int i=0;i<40;i++){
        if(i==32)press(d);
        desk_pocket_update(d,26000+17*i);
    }
    pocket_pad_apply(d,1,0,26800);REQUIRE(pocket_pad_apply(d,1,PK_SELECT|PK_R,26801));
    REQUIRE(p->panel==PK_OPTIONS&&p->confirm==PK_RECALL&&p->frames>early);
    uint64_t newer=p->frames;int bank=p->auto_bank;
    char latest[DESK_PATH];snprintf(latest,sizeof latest,"%s/pocket/%s.auto%d.dss",d->state_dir,p->rom_id,bank-2);
    tap(d,145,151);tap(d,430,151);REQUIRE(p->slot_used&&p->slot==1);
    back(d);leave_game(d);tap(d,360,389);
    REQUIRE(p->details&&p->shots[0].valid==2&&p->shots[1].frames==early&&p->shots[2].frames==newer);
    image(d,out,"save-browser");tap(d,365,532);REQUIRE(p->frames==early&&p->core&&p->game_map);
    REQUIRE(frame_hash(p->core)==first);leave_game(d);
    tap(d,150,603);press(d);REQUIRE(p->core&&!p->game_map&&p->map[4]==4);leave_game(d);
    tap(d,844,600);tap(d,360,389);tap(d,622,530);REQUIRE(p->core&&p->game_map&&p->frames==newer);
    leave_game(d);REQUIRE(p->auto_bank==bank);REQUIRE(desk_pocket_close(d,0,error));
    /* Simulate a torn most recent snapshot. The previous bank must survive. */
    REQUIRE(desk_write_atomic(latest,"partial",error));
    DeskCard *card=desk_find(d,"pocket");REQUIRE(card&&card->builtin&&dj_bool(card->state,"resume",0));
    REQUIRE(desk_pocket_open(d,error));tap(d,370,50);REQUIRE(card->enabled&&d->pocket->pinned);back(d);
    dj_set(d->settings,"activeCardId",cJSON_CreateString("pocket"));
    dj_set(d->settings,"cardOrder",dj_parse("[\"pocket\",\"clock\",\"system\",\"ai-usage\"]"));
    dj_set(d->settings,"layout",cJSON_CreateString("grid"));
    REQUIRE(desk_render(d,error)&&!*card->error);image(d,out,"pocket-grid");
    tap(d,116,284);p=d->pocket;REQUIRE(p&&p->core&&p->selected==3&&p->frames==early&&frame_hash(p->core)==first);
    REQUIRE(p->auto_bank!=bank);desk_pocket_update(d,27010);REQUIRE(desk_pocket_close(d,0,error));
    dj_set(d->settings,"layout",cJSON_CreateString("single"));REQUIRE(desk_render(d,error));image(d,out,"pocket-home");
    press(d);REQUIRE(d->pocket&&!d->pocket->core&&d->pocket->selected==3);press(d);
    REQUIRE(d->pocket->core&&d->pocket->frames==early+1);REQUIRE(desk_pocket_close(d,0,error));
    card->enabled=0;cJSON_Delete(d->settings);d->settings=original;REQUIRE(desk_render(d,error));
    puts("Pocket: autosave rollback, manual thumbnail loads, new game, controller chords, per-game mapping, diagnostics, grid and wheel resume passed");
}
int main(int argc,char **argv){
    if(argc==3&&(!strcmp(argv[1],"--resume")||!strcmp(argv[1],"--snapshot")))return restart_test(argv[2],!strcmp(argv[1],"--resume"));
    goodix_frames();usb_reports();hardware();extra_systems();Desk d;
    /* A new profile on every run; restart cases below deliberately reuse it. */
    char testroot[DESK_PATH];REQUIRE(argc>=3&&desk_mkdir(argv[2]));
    snprintf(testroot,sizeof testroot,"%s/run-%llu",argv[2],(unsigned long long)desk_millis());
    REQUIRE(desk_init(&d,argv[1],testroot,error));
    /* Production discovery must ignore a leftover game bundle. Explicitly
     * add the fixture here only, to keep exercising saved-game recovery and
     * its optional grid shortcut without making either an entry point. */
    REQUIRE(!desk_find(&d,"pocket") && d.card_count<DESK_MAX_CARDS);
    DeskCard *fixture=&d.cards[d.card_count++];char fixture_path[DESK_PATH];
    strcpy(fixture->id,"pocket");fixture->builtin=1;
    snprintf(fixture_path,sizeof fixture_path,"%s/pocket/manifest.json",argv[1]);
    char *manifest=desk_read(fixture_path,65536);REQUIRE(manifest);
    fixture->manifest=dj_parse(manifest);free(manifest);
    snprintf(fixture_path,sizeof fixture_path,"%s/pocket/card.lua",argv[1]);
    fixture->source=desk_read(fixture_path,DESK_MAX_SOURCE);
    fixture->settings=cJSON_CreateObject();fixture->state=cJSON_CreateObject();
    REQUIRE(fixture->manifest&&fixture->source&&fixture->settings&&fixture->state);
    const char *output=argc>=5?argv[4]:NULL;
    d.home.enabled=1;d.width=output?2048:1024;d.height=output?1536:768;d.orientation.initialized=1;d.orientation.applied=0;
    if(argc>=4)snprintf(d.font_path,sizeof d.font_path,"%s",argv[3]);
    char path[DESK_PATH];snprintf(path,sizeof path,"%s/pocket-test-fixtures",d.state_dir);REQUIRE(desk_mkdir(path));
#ifdef _WIN32
    _putenv_s("DSC_ROM_DIR",path);
#else
    setenv("DSC_ROM_DIR",path,1);
#endif
    const char *temp_files[]={"broken.gb","star test.GB","skipped.zip","extra.gb","new.GBc","a-test.NES","z-test.GbA"};
    for(unsigned i=0;i<sizeof temp_files/sizeof temp_files[0];i++){
        char file[DESK_PATH];snprintf(file,sizeof file,"%s/%s",path,temp_files[i]);remove(file);
    }
    REQUIRE(desk_renderer_init(&d,NULL,error));REQUIRE(desk_render(&d,error));
    REQUIRE(desk_pocket_open(&d,error));
    extended_library(&d,output,path);
    library_features(&d,output,path);
    game_file(path,"broken.gb",1);game_file(path,"star test.GB",0);game_file(path,"skipped.zip",0);tap(&d,869,55);
    DeskPocket *p=d.pocket;REQUIRE(p&&p->count==6);image(&d,output,"library");
    tap(&d,165,572);REQUIRE(!p->core&&*p->message);tap(&d,869,55);REQUIRE(*p->message);
    tap(&d,165,150);REQUIRE(desk_pocket_playing(&d)&&p->selected==0);
    uint64_t t0=3000;
    for(int t=0;t<101;t++){
        if(t==12)tap(&d,948,334);
        if(t==13){double xy[2][2]={{166./1024,369./768},{834./1024,404./768}};desk_pocket_contacts(&d,xy,2);REQUIRE(p->held==(PK_RIGHT|PK_B));}
        if(t==33)desk_pocket_contacts(&d,NULL,0);
        REQUIRE(!desk_pocket_update(&d,t0+((uint64_t)t*16743+999)/1000));
        if(t==10)image(&d,output,"star-ready");if(t==50)image(&d,output,"star");
    }
    size_t size;REQUIRE(*pocket_battery(p->core,&size)==1&&p->frames==101);
    /* Make the .new target impossible: a load failure must leave the game open for retry. */
    char good[DESK_PATH];snprintf(good,sizeof good,"%s",p->save);
    snprintf(p->save,sizeof p->save,"%s/skipped.zip/bad.sav",path);
    tap(&d,70,48);REQUIRE(p->paused&&!p->held&&p->save_error);
    REQUIRE(!desk_pocket_prepare_switch(&d,error)&&d.pocket==p&&p->core);
    snprintf(p->save,sizeof p->save,"%s",good);error[0]=0;
    REQUIRE(desk_pocket_prepare_switch(&d,error)&&!p->save_error&&p->core);REQUIRE(desk_render(&d,error));image(&d,output,"paused");
    uint32_t pixels=frame_hash(p->core);uint64_t before=p->frames;desk_pocket_update(&d,99999);REQUIRE(p->frames==before);
    char save[DESK_PATH];snprintf(save,sizeof save,"%s",p->save);turn(&d);if(!p->audio_failed)turn(&d);press(&d);REQUIRE(!p->core);
    tap(&d,942,696);tap(&d,220,155);REQUIRE(p->core&&!strcmp(save,p->save)&&*pocket_battery(p->core,&size)==1);
    REQUIRE(p->frames==before&&pixels==frame_hash(p->core));
    back(&d);back(&d);REQUIRE(desk_pocket_playing(&d));desk_pocket_update(&d,321000);REQUIRE(p->frames==before+1);
    desk_pocket_suspend(&d);REQUIRE(!desk_pocket_playing(&d));REQUIRE(desk_render(&d,error));
    turn(&d);if(!p->audio_failed)turn(&d);press(&d);REQUIRE(!p->core);
    tap(&d,766,697);tap(&d,253,263);REQUIRE(p->core&&pocket_color(p->core)&&strcmp(save,p->save));
    for(int t=0;t<75;t++){
        if(t==12||t==71)press(&d);desk_pocket_update(&d,t0+((uint64_t)t*16743+999)/1000);
        if(t==64)image(&d,output,"pulse");
    }
    REQUIRE(*pocket_battery(p->core,&size)==1);d.orientation.applied=180;REQUIRE(desk_render(&d,error));
    double inv[1][2]={{1-948./1024,1-334./768}};desk_pocket_contacts(&d,inv,1);REQUIRE(p->held==PK_A);
    desk_pocket_contacts(&d,NULL,-1);REQUIRE(!p->held&&!p->latched&&!d.orientation_contact);
    d.orientation.applied=90;REQUIRE(desk_render(&d,error));desk_pocket_update(&d,4800);image(&d,output,"portrait");
    double rot[1][2]={{1-1017./1365,878./1024}};desk_pocket_contacts(&d,rot,1);REQUIRE(p->held==PK_A);
    desk_pocket_contacts(&d,NULL,0);d.orientation.applied=270;REQUIRE(desk_render(&d,error));
    double left[1][2]={{1017./1365,1-878./1024}};desk_pocket_contacts(&d,left,1);REQUIRE(p->held==PK_A);
    desk_pocket_contacts(&d,NULL,0);d.orientation.applied=0;
    REQUIRE(desk_pocket_close(&d,0,error));REQUIRE(desk_render(&d,error));
    REQUIRE(desk_write_atomic(save,"short",error));REQUIRE(desk_pocket_open(&d,error));press(&d);
    REQUIRE(!d.pocket->core&&*d.pocket->message);char *saved=desk_read(save,16);REQUIRE(saved&&!strcmp(saved,"short"));free(saved);remove(save);
    game_file(path,"extra.gb",0);game_file(path,"new.GBc",0);tap(&d,889,42);REQUIRE(d.pocket->count==8);tap(&d,800,47);REQUIRE(d.pocket->list);
    tap(&d,942,696);REQUIRE(d.pocket->page==1&&d.pocket->selected==5);tap(&d,766,697);REQUIRE(!d.pocket->page);
    char tmp[DESK_PATH];snprintf(tmp,sizeof tmp,"%s/extra.gb",path);remove(tmp);snprintf(tmp,sizeof tmp,"%s/new.GBc",path);remove(tmp);
    back(&d);REQUIRE(!d.pocket&&desk_scene_valid(d.frame,error));
    resume_workflow(&d,output);
    tap(&d,925,695);REQUIRE(d.settings_ui&&desk_ui_action(&d,"hw-check",error));image(&d,output,"self-test");
    tap(&d,532,725);DeskTouchPoint points[]={{3,.25,.60},{5,.72,.41},{9,.46,.32}};
    REQUIRE(desk_ui_touch_frame(&d,points,3,5)&&d.orientation_contact);
    REQUIRE(desk_render(&d,error));image(&d,output,"touch-test");
    REQUIRE(desk_ui_touch_frame(&d,points+1,1,5)&&d.orientation_contact);
    REQUIRE(desk_ui_touch_frame(&d,NULL,0,5)&&!d.orientation_contact);
    REQUIRE(desk_render(&d,error));image(&d,output,"touch-end");
    tap(&d,60,30);REQUIRE(!desk_ui_touch_frame(&d,points,3,5));desk_close(&d);
    puts("Pocket: library, inputs, display, save round-trip, corrupted files, pause and exit passed");return 0;
}
