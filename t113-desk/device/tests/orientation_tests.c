#include "desk.h"
#include <stdio.h>
#include <string.h>

#define REQUIRE(expr) do {if(!(expr)){fprintf(stderr,"Orientation: %s failed at line %d\n",#expr,__LINE__);return 1;}}while(0)
static uint64_t stamp=1000;
static int pose(Desk *d,int x,int y,int z,int samples){
    while(samples--){stamp+=100;desk_orientation_feed(&d->orientation,(DeskAccel){stamp,x,y,z});desk_orientation_poll(d,stamp);}
    return desk_rotation(d);
}
static int apply(Desk *d,const char *json){
    cJSON *body=dj_parse(json);char err[DESK_ERR]={0};int ok=desk_orientation_action(d,body,err);cJSON_Delete(body);return ok;
}
static int has_node(Desk *d,const char *id){
    const cJSON *nodes=dj_get(d->frame,"nodes");for(const cJSON *n=nodes?nodes->child:NULL;n;n=n->next)if(!strcmp(dj_str(n,"id",""),id))return 1;return 0;
}
int main(int argc,char **argv){
    Desk d;char path[DESK_PATH],err[DESK_ERR]={0};
    REQUIRE(argc==3&&desk_mkdir(argv[2]));snprintf(path,sizeof(path),"%s/orientation.json",argv[2]);
    /* Prior firmware could lock a screen to zero to suspend portrait. Respect that lock on upgrade. */
    cJSON *legacy=dj_parse("{\"automatic\":false,\"secondary\":true,\"locked\":0,\"reference\":180,\"sense\":-1,\"base\":0}");
    REQUIRE(desk_write_json(path,legacy,err));cJSON_Delete(legacy);REQUIRE(desk_init(&d,argv[1],argv[2],err));d.home.enabled=1;d.width=1024;d.height=768;
    REQUIRE(!d.orientation.enabled&&pose(&d,0,1000,0,8)==0);
    REQUIRE(apply(&d,"{\"automatic\":true,\"landscapeOnly\":true}"));
    REQUIRE(pose(&d,0,-1000,0,8)==0&&pose(&d,1000,0,0,8)==0);
    REQUIRE(pose(&d,0,1000,0,4)==0&&pose(&d,0,1000,0,4)==180);
    REQUIRE(pose(&d,-1000,0,0,8)==180);
    /* Enter/exit on the same stable side pose. A stale or flat sensor must
     * not start a quarter turn based on the previous orientation. */
    REQUIRE(desk_orientation_target(&d.orientation,1,stamp)==270);
    REQUIRE(desk_orientation_target(&d.orientation,0,stamp)==180);
    REQUIRE(desk_orientation_target(&d.orientation,1,stamp+1100)==180);
    REQUIRE(pose(&d,0,0,1000,8)==180&&desk_orientation_target(&d.orientation,1,stamp)==180);
    DeskOrientation held=d.orientation;held.applied=270;
    REQUIRE(desk_orientation_target(&held,1,stamp)==270&&desk_orientation_target(&held,0,stamp)==180);
    REQUIRE(pose(&d,1000,0,0,8)==180&&desk_orientation_target(&d.orientation,1,stamp)==90);
    REQUIRE(d.orientation.landscape_only&&d.orientation.last_horizontal==180);
    /* A live app stream can follow the side pose too. An open cast session
     * alone (e.g. JPEG) cannot relax the saved desktop filter. */
    d.cast_avc=1;
    REQUIRE(desk_orientation_poll(&d,stamp)&&desk_rotation(&d)==90);
    REQUIRE(!desk_orientation_poll(&d,stamp)&&d.orientation.last_horizontal==180);
    d.cast_avc=0;
    REQUIRE(desk_orientation_poll(&d,stamp)&&desk_rotation(&d)==180);
    /* Exercise a real homepage hit target through the physical 180-degree transform. */
    REQUIRE(desk_render(&d,err));const cJSON *nodes=dj_get(d.frame,"nodes"),*label=NULL;
    for(const cJSON *n=nodes->child;n;n=n->next)if(!strcmp(dj_str(n,"text",""),"亮度")){label=n;break;}
    REQUIRE(label);double u=1-(dj_num(label,"x",0)+dj_num(label,"width",0)/2)/d.width;
    double v=1-(dj_num(label,"y",0)+dj_num(label,"height",0)/2)/d.height;
    REQUIRE(desk_home_touch(&d,"down",u,v,err));REQUIRE(pose(&d,0,-1000,0,8)==180);
    REQUIRE(desk_home_touch(&d,"up",u,v,err)&&has_node(&d,"home-brightness-slider"));
    REQUIRE(desk_orientation_poll(&d,stamp)&&desk_rotation(&d)==0);
    /* Choose a manual portrait, then enable the horizontal filter while still side-on. */
    REQUIRE(pose(&d,0,1000,0,8)==180);REQUIRE(apply(&d,"{\"automatic\":false,\"locked\":90}"));
    REQUIRE(pose(&d,-1000,0,0,8)==90&&desk_orientation_target(&d.orientation,1,stamp)==90);REQUIRE(apply(&d,"{\"automatic\":true,\"landscapeOnly\":true}"));REQUIRE(desk_rotation(&d)==180);
    desk_orientation_init(&d);REQUIRE(d.orientation.enabled&&d.orientation.landscape_only&&d.orientation.secondary&&d.orientation.reference==180&&d.orientation.sense==-1);
    REQUIRE(pose(&d,-1000,0,0,8)==180&&pose(&d,0,-1000,0,8)==0);
    REQUIRE(apply(&d,"{\"landscapeOnly\":false}"));REQUIRE(pose(&d,-1000,0,0,8)==270&&pose(&d,1000,0,0,8)==90);
    REQUIRE(apply(&d,"{\"automatic\":false,\"locked\":0}"));desk_orientation_init(&d);REQUIRE(!d.orientation.enabled&&pose(&d,0,1000,0,8)==0);
    REQUIRE(!apply(&d,"{\"landscapeOnly\":\"false\"}"));
    /* A mounting with its X axis vertical must be filtered after calibration. */
    d.orientation.reference=90;REQUIRE(apply(&d,"{\"automatic\":true,\"landscapeOnly\":true}"));
    REQUIRE(pose(&d,1000,0,0,8)==0&&pose(&d,-1000,0,0,8)==180&&pose(&d,0,-1000,0,8)==180);
    desk_close(&d);puts("Passed: two-way gravity, both side holds, flat hold, debounce, rotated touch, reloading, manual and four-way modes.");return 0;
}
