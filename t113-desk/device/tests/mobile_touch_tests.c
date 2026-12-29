/* Compile the real HTTP parser and upgrade path with a simulated touch reader.
 * No test inputs are exposed by the runtime. */
#include "desk.h"
#include "management.h"
static int attached=1;
static int test_connected(const Desk *d){(void)d;return attached;}
#define desk_touch_connected test_connected
#include "../src/http.c"
#include "../src/tv_file.h"
#include "../src/wfd_prompt.h"
#include "../src/cast_draw.inc"
#define CHECK(x) do {if(!(x)){fprintf(stderr,"touch test %d: %s\n",__LINE__,#x);exit(1);}}while(0)
static Desk screen;
static int menu(const char *json,int rows){
    cJSON *event=dj_parse(json);CHECK(event);
    int result=desk_cast_menu_input(&screen,event,rows,0);cJSON_Delete(event);return result;
}
static int prompt(WfdPrompt *state,const char *phase,double x,double y,uint64_t until){
    /* Logical frame -> physical touch, independently of the inverse in production. */
    int angle=screen.orientation.applied;double u=x,v=y;
    if(angle==90){u=1-y;v=x;}
    if(angle==180){u=1-x;v=1-y;}
    if(angle==270){u=y;v=1-x;}
    cJSON *e=cJSON_CreateObject();cJSON_AddStringToObject(e,"phase",phase);
    cJSON_AddNumberToObject(e,"x",u);cJSON_AddNumberToObject(e,"y",v);
    int result=state?wfd_prompt_input(state,&screen,e,"touch",until,1020):tv_options_hit(&screen,e);
    cJSON_Delete(e);return result;
}
static void prompt_tests(void){
    screen.orientation.initialized=1;screen.width=2048;screen.height=1536;screen.physical_input=1;
    for(int angle=0;angle<360;angle+=90){
        /* Scaled scene rectangles, not label baselines. In portrait the logical
         * height is 1365; a physical Goodix release has no sample timestamp. */
        int tall=angle==90||angle==270;
        screen.orientation.applied=angle;
        screen.frame=dj_parse(tall?
            "{\"width\":1536,\"height\":2048,\"nodes\":[{\"id\":\"mirror-no-box\",\"x\":333,\"y\":1092,\"width\":414,\"height\":120,\"radius\":33},{\"id\":\"mirror-yes-box\",\"x\":789,\"y\":1092,\"width\":414,\"height\":120,\"radius\":33}]}":
            "{\"width\":2048,\"height\":1536,\"nodes\":[{\"id\":\"mirror-no-box\",\"x\":444,\"y\":892,\"width\":552,\"height\":160,\"radius\":44},{\"id\":\"mirror-yes-box\",\"x\":1052,\"y\":892,\"width\":552,\"height\":160,\"radius\":44}]}");
        CHECK(screen.frame);cJSON_AddNumberToObject(screen.frame,"mirrorPromptAngle",angle);
        cJSON_AddNumberToObject(screen.frame,"mirrorPromptAt",1000);
        WfdPrompt p={0};double yes=664./1024,no=360./1024,y=tall?1152./2048:972./1536;
        const uint64_t end=16000;
        CHECK(prompt(&p,"up",yes,y,end)==WFD_PROMPT_IGNORE);
        screen.touch_sample_at=1010;
        CHECK(prompt(&p,"down",yes,y,end)==WFD_PROMPT_IGNORE&&p.down==2);
        CHECK(prompt(&p,"move",yes+.01,y,end)==WFD_PROMPT_IGNORE&&p.down==2);
        screen.touch_sample_at=0;
        CHECK(prompt(&p,"up",yes,y,end)==WFD_PROMPT_YES);
        CHECK(prompt(&p,"up",yes,y,end)==WFD_PROMPT_IGNORE);
        CHECK(prompt(&p,"down",no,y,end)==WFD_PROMPT_IGNORE&&prompt(&p,"up",no,y,end)==WFD_PROMPT_NO);
        CHECK(prompt(&p,"down",yes,1-y,end)==WFD_PROMPT_IGNORE&&!p.down);
        CHECK(prompt(&p,"down",527./1024,tall?1093./2048:893./1536,end)==WFD_PROMPT_IGNORE&&!p.down);
        CHECK(prompt(&p,"down",.5,y,end)==WFD_PROMPT_IGNORE&&prompt(&p,"up",yes,y,end)==WFD_PROMPT_IGNORE);
        CHECK(prompt(&p,"down",yes,y,end)==WFD_PROMPT_IGNORE&&prompt(&p,"up",no,y,end)==WFD_PROMPT_IGNORE);
        CHECK(prompt(&p,"down",yes,y,end)==WFD_PROMPT_IGNORE&&prompt(&p,"move",.5,y,end)==WFD_PROMPT_IGNORE);
        CHECK(prompt(&p,"up",yes,y,end)==WFD_PROMPT_IGNORE);
        CHECK(prompt(&p,"down",yes,y,end)==WFD_PROMPT_IGNORE&&prompt(&p,"cancel",yes,y,end)==WFD_PROMPT_IGNORE);
        CHECK(prompt(&p,"up",yes,y,end)==WFD_PROMPT_IGNORE);
        CHECK(prompt(&p,"down",yes,y,end)==WFD_PROMPT_IGNORE&&prompt(&p,"up",yes,y,end+1)==WFD_PROMPT_IGNORE);
        CHECK(prompt(&p,"down",yes,y,end)==WFD_PROMPT_IGNORE&&prompt(&p,"up",yes,y,1020)==WFD_PROMPT_NO);
        p=(WfdPrompt){0};screen.touch_sample_at=999;
        CHECK(prompt(&p,"down",yes,y,end)==WFD_PROMPT_IGNORE&&!p.down);screen.touch_sample_at=0;
        screen.physical_input=0;
        CHECK(prompt(&p,"down",yes,y,end)==WFD_PROMPT_IGNORE&&prompt(&p,"up",yes,y,end)==WFD_PROMPT_IGNORE);
        CHECK(wfd_prompt_input(&p,&screen,NULL,"click",end,1020)==WFD_PROMPT_IGNORE);
        screen.physical_input=1;
        CHECK(wfd_prompt_input(&p,&screen,NULL,"click",end,1020)==WFD_PROMPT_NO);
        CHECK(prompt(&p,"down",yes,y,end)==WFD_PROMPT_IGNORE);
        cJSON *wheel=dj_parse("{\"delta\":1}");
        CHECK(wfd_prompt_input(&p,&screen,wheel,"rotate",end,1020)==WFD_PROMPT_PAINT&&!p.down);
        CHECK(wfd_prompt_input(&p,&screen,NULL,"click",end,1020)==WFD_PROMPT_YES);
        CHECK(wfd_prompt_input(&p,&screen,NULL,"back",end,1020)==WFD_PROMPT_NO);
        cJSON_Delete(wheel);
        CHECK(prompt(&p,"down",yes,y,end)==WFD_PROMPT_IGNORE);
        screen.orientation.applied=(angle+180)%360;
        CHECK(prompt(&p,"up",yes,y,end)==WFD_PROMPT_IGNORE&&!p.down);
        cJSON_Delete(screen.frame);screen.frame=NULL;
        /* Exercise the actual idle scene. Runtime swaps geometry for drawing
         * only; physical input then arrives in the original panel orientation. */
        screen.orientation.applied=angle;
        screen.width=tall?1536:2048;screen.height=tall?2048:1536;
        screen.frame=desk_tv_scene(&screen);CHECK(screen.frame);
        screen.width=2048;screen.height=1536;
        double menu_y=1.-60./(tall?1365.:768.);
        CHECK(prompt(NULL,"down",888./1024,menu_y,end));
        CHECK(!prompt(NULL,"down",888./1024,1-menu_y,end));
        CHECK(!prompt(NULL,"down",790./1024,menu_y,end));
        cJSON_Delete(screen.frame);screen.frame=NULL;
    }
    screen.physical_input=0;screen.orientation.applied=0;
}
static void menu_tests(void){
    const char *press="{\"type\":\"click\"}",*next="{\"type\":\"rotate\",\"delta\":1}";
    const char *down="{\"type\":\"touch\",\"phase\":\"down\",\"x\":0.5,\"y\":0.556}";
    const char *up="{\"type\":\"touch\",\"phase\":\"up\",\"x\":0.5,\"y\":0.556}";
    screen.width=2048;screen.height=1536;screen.orientation.initialized=1;
    screen.orientation.applied=0;
    CHECK(!menu(down,2)&&!menu(up,2)&&!screen.cast_menu.rows);
    CHECK(!menu(press,2)&&screen.cast_menu.rows==2&&!screen.cast_menu.focus);
    CHECK(!menu(press,2)&&!screen.cast_menu.rows);
    CHECK(!menu(press,2)&&!menu(next,2)&&menu(press,2)==CAST_EXIT);
    CHECK(!menu(press,2)&&!menu(down,2)&&menu(up,2)==CAST_EXIT);
    CHECK(!menu(press,2)&&!menu(down,2)&&!menu("{\"type\":\"rotate\",\"delta\":2}",2));
    CHECK(!menu(up,2)&&screen.cast_menu.rows==2&&!menu(press,2));
    CHECK(!menu(press,2)&&!menu(down,2)&&!menu("{\"type\":\"touch\",\"phase\":\"cancel\"}",2));
    CHECK(!menu(up,2)&&screen.cast_menu.rows==2&&!menu(press,2));
    CHECK(!menu(press,4)&&!menu(next,4)&&menu(press,4)==CAST_PAUSE);
    CHECK(!menu(press,3)&&!menu(next,3)&&menu(press,3)==CAST_STOP);
    CHECK(!menu(press,4)&&!menu(next,4)&&!menu(press,2)&&!screen.cast_menu.focus);
    desk_cast_menu_refresh(&screen,2,0,screen.cast_menu.until);CHECK(!screen.cast_menu.rows);
    int w=CAST_PANEL_W,h=cast_panel_height(2);
    uint16_t *ref=malloc(w*h*2),*rotated=malloc(w*h*2);CHECK(ref&&rotated);
    CHECK(!menu(press,2));cast_draw_panel(ref,&screen);
    CHECK(ref[143*w+45]!=ref[239*w+45]);
    screen.orientation.applied=90;desk_cast_menu_refresh(&screen,2,0,desk_millis());
    cast_draw_panel(rotated,&screen);
    for(int y=0;y<h;y++)for(int x=0;x<w;x++)CHECK(rotated[x*h+h-y-1]==ref[y*w+x]);
    CHECK(!menu("{\"type\":\"touch\",\"phase\":\"down\",\"x\":0.458,\"y\":0.5}",2));
    CHECK(menu("{\"type\":\"touch\",\"phase\":\"up\",\"x\":0.458,\"y\":0.5}",2)==CAST_EXIT);
    screen.orientation.applied=0;free(ref);free(rotated);
    /* Mobile and native WFD have different transport actions below the two
     * picture controls. A turn must not leak to the next session or desktop. */
    for(int rows=CAST_PHONE_ROWS;rows<=CAST_MIRROR_ROWS;rows+=2){
        screen.cast_avc=rows==CAST_PHONE_ROWS;
        CHECK(!menu(press,rows)&&screen.cast_menu.has_view);
        CHECK(cast_menu_action(&screen.cast_menu,1)==CAST_VIEW);
        CHECK(cast_menu_action(&screen.cast_menu,2)==CAST_TURN);
        CHECK(cast_menu_action(&screen.cast_menu,rows-1)==CAST_EXIT);
        if(rows==CAST_MIRROR_ROWS){
            CHECK(cast_menu_action(&screen.cast_menu,3)==CAST_PAUSE);
            CHECK(cast_menu_action(&screen.cast_menu,4)==CAST_STOP);
        }
        CHECK(!menu(next,rows)&&!menu(next,rows));
        for(int turn=1;turn<=5;turn++){
            CHECK(!menu(press,rows)&&screen.cast_menu.focus==2);
            CHECK(screen.cast_turn==turn%5&&screen.cast_menu.angle==(turn%5%4)*90);
            CHECK(desk_rotation(&screen)==0);
        }
        CHECK(!menu(press,rows)&&screen.cast_menu.angle==90);
        CHECK(!menu("{\"type\":\"back\"}",rows)&&!screen.cast_menu.rows);
        CHECK(desk_cast_rotation(&screen)==90&&desk_rotation(&screen)==0);
        CHECK(!menu(press,rows)&&screen.cast_menu.angle==90);
        CHECK(!menu("{\"type\":\"rotate\",\"delta\":-1}",rows)&&menu(press,rows)==CAST_EXIT);
        desk_cast_end(&screen);CHECK(!screen.cast_turn&&!desk_cast_rotation(&screen));
    }
}
static void file_tests(void){
    int64_t a,b,total=6000000000LL;
    CHECK(tv_file_range("",total,&a,&b)&&a==0&&b==total);
    CHECK(tv_file_range("-48",total,&a,&b)&&a==total-48&&b==total);
    CHECK(tv_file_range("5100000000-",total,&a,&b)&&a==5100000000LL&&b==total);
    CHECK(tv_file_range("1024-4095",total,&a,&b)&&a==1024&&b==4096);
    CHECK(!tv_file_range("0-12,15-19",total,&a,&b)&&!tv_file_range("30-10",total,&a,&b));
    CHECK(!tv_file_range("6000000000-",total,&a,&b)&&!tv_file_range("-",total,&a,&b));
    CHECK(tv_file_valid((TVFileRead){total-3,3},total)&&!tv_file_valid((TVFileRead){total-2,3},total));
    CHECK(!tv_file_valid((TVFileRead){0,TV_FILE_BLOCK+1},total)&&!tv_file_valid((TVFileRead){INT64_MAX,4},total));
}
static char key[65],access_a[65],access_b[65];
static void request(Client *c,const char *auth,const char *path,const char *json,int upgrade,int status){
    c->fd=BAD_SOCKET;
    c->input=calloc(1,1024);c->capacity=1024;
    c->used=snprintf(c->input,1024,"POST /v1/cast/%s HTTP/1.1\r\nAuthorization: %s\r\nContent-Type: application/json\r\n%sContent-Length: %zu\r\n\r\n%s",path,auth,upgrade?"Connection: Upgrade\r\nUpgrade: DSC-Touch/1\r\n":"",strlen(json),json);
    CHECK(parse_headers(c)==1&&c->expected==c->used);
    route(&screen,c);
    CHECK(c->output&&atoi(c->output+9)==status);
    if(!c->touch_stream)client_close(c);
}
static void projection_tests(void){
    DscCastViewport jpeg={2048,1536,592,0,864,1536,450,800};
    for(int a=0;a<=270;a+=90){
        double x[]={.25,.359375,.75,.640625},y[]={.75,.25,.25,.75};
        DscCastReport r={0};
        CHECK(cast_point(&r,NULL,1,a,9,x[a/90],y[a/90]));
        CHECK(r.points[0].x==16384&&r.points[0].y==49151);
        CHECK(cast_point(&r,&jpeg,0,a,7,.5,.5));
        CHECK(r.points[1].x==32768&&r.points[1].y==32768);
        CHECK(!cast_point(&r,&jpeg,0,a,1,.5,.5));
    }
    DscCastReport r={0};
    CHECK(!cast_point(&r,&jpeg,0,0,1,.1,.5));
    CHECK(!cast_point(&r,NULL,1,90,1,.1,.5));
}
int main(int argc,char **argv){
    projection_tests();prompt_tests();
    const int source[][2]={{928,2048},{2048,928},{2048,1536},{1536,2048},{1280,960}};
    for(int i=0;i<5;i++)for(int quarter=0;quarter<4;quarter++){
        DscCastViewport vp={.source_w=source[i][0],.source_h=source[i][1]};
        DscWfdProjection fit=dsc_wfd_layout(vp.source_w,vp.source_h,90*quarter,0);
        DscCastReport sample={0};
        CHECK(cast_point(&sample,&vp,1,quarter*90,2,(fit.x+.25*fit.w)/2048.,(fit.y+.75*fit.h)/1536.));
        CHECK(sample.width==vp.source_w&&sample.height==vp.source_h);
        CHECK(sample.points[0].x==(quarter==0||quarter==3?16384:49151));
        CHECK(sample.points[0].y==(quarter<2?49151:16384));
        if(fit.x>0)CHECK(!cast_point(&sample,&vp,1,quarter*90,3,(fit.x-1)/2048.,.5));
        if(fit.y>0)CHECK(!cast_point(&sample,&vp,1,quarter*90,3,.5,(fit.y-1)/1536.));
    }
    CHECK(argc==2);
    char path[DESK_PATH],error[DESK_ERR],json[1024];
    snprintf(screen.state_dir,sizeof(screen.state_dir),"%s",argv[1]);desk_mkdir(screen.state_dir);
    snprintf(path,sizeof(path),"%s/pairing.json",argv[1]);
    memset(key,'a',64);memset(access_a,'b',64);memset(access_b,'c',64);
    snprintf(json,sizeof(json),"{\"deviceId\":\"dsc-test\",\"clients\":[{\"id\":\"%032d\",\"token\":\"%s\",\"touchKey\":\"%s\"},{\"id\":\"%032d\",\"token\":\"%s\"}]}",1,access_a,key,2,access_b);
    cJSON *fixture=dj_parse(json);CHECK(fixture&&desk_write_json(path,fixture,error));cJSON_Delete(fixture);
    screen.settings=dj_parse("{}");screen.home.enabled=1;screen.renderer=&screen;screen.headless=1;
    menu_tests();file_tests();
    desk_management_init(&screen);
    char a[90],b[90],session[90];snprintf(a,sizeof(a),"Bearer %s",access_a);snprintf(b,sizeof(b),"Bearer %s",access_b);
    const char *nonce="{\"nonce\":\"0123456789abcdef0123456789abcdef\"}",*start="{\"touch\":true}";
    Client ctrl={0},c={0};
    request(&c,b,"start",start,0,403);
    attached=0;request(&c,a,"start",start,0,409);attached=1;
    request(&c,a,"start",start,0,200);
    CHECK(strlen(screen.cast_session)==64);
    /* A deterministic fixture for the Android protocol decoder, no real keys. */
    memset(screen.cast_session,'d',64);snprintf(session,sizeof(session),"DSC-Cast %s",screen.cast_session);
    request(&c,a,"touch",nonce,1,401);
    request(&c,b,"stop","{}",0,403);
    request(&c,session,"touch","{}",1,400);
    request(&ctrl,session,"touch",nonce,1,101);
    request(&c,session,"touch",nonce,1,409);
    free(ctrl.output);ctrl.output=NULL;
    DscCastTouch *t=&screen.cast_touch;
    screen.cast_sequence=10;
    cJSON *remote=dj_parse("{\"type\":\"touch\",\"phase\":\"up\",\"x\":0.3,\"y\":0.4}");
    CHECK(desk_event(&screen,remote,error)&&screen.cast_sequence==10&&t->size==0);cJSON_Delete(remote);
    DscCastReport r={0};r.at=ctrl.touch_start+10;r.frame=10;
    CHECK(cast_point(&r,NULL,1,0,7,.45,.5));cast_queue(t,r);
    r.at+=10;CHECK(cast_point(&r,NULL,1,0,12,.55,.5));cast_queue(t,r);
    for(int i=0;i<20;i++){r.at++;r.points[1].x+=120;cast_queue(t,r);}
    r.count=1;r.at+=10;cast_queue(t,r);r.count=0;r.at+=10;cast_queue(t,r);
    CHECK(t->size==5);
    snprintf(path,sizeof(path),"%s/test-touch.bin",argv[1]);
    FILE *f=fopen(path,"wb");CHECK(f);
    while(t->size){
        CHECK(touch_pump(&screen,&ctrl,r.at)&&ctrl.output_length==64&&fwrite(ctrl.output,64,1,f)==1);
        free(ctrl.output);ctrl.output=NULL;
    }
    fclose(f);
    r.count=1;cast_queue(t,r);
    cJSON *click=dj_parse("{\"type\":\"click\"}");
    CHECK(desk_local_event(&screen,click,error)&&screen.cast_sequence==10&&screen.cast_menu.rows==2);
    CHECK(t->size==1&&t->reports[t->head].count==DSC_TOUCH_CANCEL&&t->connected);
    CHECK(touch_pump(&screen,&ctrl,desk_millis())&&(unsigned char)ctrl.output[12]==DSC_TOUCH_CANCEL);
    free(ctrl.output);ctrl.output=NULL;
    remote=dj_parse("{\"type\":\"touch\",\"phase\":\"down\",\"x\":0.5,\"y\":0.556}");
    CHECK(desk_event(&screen,remote,error)&&!screen.cast_menu.down&&!t->size);cJSON_Delete(remote);
    CHECK(desk_local_event(&screen,click,error)&&!screen.cast_menu.rows&&screen.cast_sequence==10&&!t->blocked);
    cJSON_Delete(click);
    attached=0;CHECK(!touch_pump(&screen,&ctrl,r.at));attached=1;
    r.count=1;cast_queue(t,r);CHECK(!touch_pump(&screen,&ctrl,r.at+251));
    screen.cast_sequence=0;touch_close(&screen,&ctrl);CHECK(!*t->key&&!t->size&&!t->connected);
    request(&c,session,"touch",nonce,1,401);
    request(&c,b,"start","{}",0,200);
    snprintf(session,sizeof(session),"DSC-Cast %s",screen.cast_session);
    request(&c,session,"touch",nonce,1,401);request(&c,b,"stop","{}",0,200);
    desk_management_close();cJSON_Delete(screen.settings);
    puts("Cast touch: projection, isolation, two contacts, expiry and legacy cast OK");return 0;
}
