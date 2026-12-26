/* Compile the real HTTP parser and upgrade path with a simulated touch reader.
 * No test inputs are exposed by the runtime. */
#include "desk.h"
#include "management.h"
static int attached=1;
static int test_connected(const Desk *d){(void)d;return attached;}
#define desk_touch_connected test_connected
#include "../src/http.c"
#define CHECK(x) do {if(!(x)){fprintf(stderr,"touch test %d: %s\n",__LINE__,#x);exit(1);}}while(0)
static Desk screen;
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
        CHECK(cast_point(&r,&jpeg,1,a,9,x[a/90],y[a/90]));
        CHECK(r.points[0].x==16384&&r.points[0].y==49151);
        CHECK(cast_point(&r,&jpeg,0,a,7,.5,.5));
        CHECK(r.points[1].x==32768&&r.points[1].y==32768);
        CHECK(!cast_point(&r,&jpeg,0,a,1,.5,.5));
    }
    DscCastReport r={0};
    CHECK(!cast_point(&r,&jpeg,0,0,1,.1,.5));
    CHECK(!cast_point(&r,&jpeg,1,90,1,.1,.5));
}
int main(int argc,char **argv){
    projection_tests();
    CHECK(argc==2);
    char path[DESK_PATH],error[DESK_ERR],json[1024];
    snprintf(screen.state_dir,sizeof(screen.state_dir),"%s",argv[1]);desk_mkdir(screen.state_dir);
    snprintf(path,sizeof(path),"%s/pairing.json",argv[1]);
    memset(key,'a',64);memset(access_a,'b',64);memset(access_b,'c',64);
    snprintf(json,sizeof(json),"{\"deviceId\":\"dsc-test\",\"clients\":[{\"id\":\"%032d\",\"token\":\"%s\",\"touchKey\":\"%s\"},{\"id\":\"%032d\",\"token\":\"%s\"}]}",1,access_a,key,2,access_b);
    cJSON *fixture=dj_parse(json);CHECK(fixture&&desk_write_json(path,fixture,error));cJSON_Delete(fixture);
    screen.settings=dj_parse("{}");screen.home.enabled=1;screen.renderer=&screen;screen.headless=1;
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
