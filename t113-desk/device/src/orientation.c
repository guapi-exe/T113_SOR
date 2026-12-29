#include "desk.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int angle(int n){return n==0||n==90||n==180||n==270;}
static int horizontal(int n){return n==0||n==180;}
static int wrap(int n){return (n%360+360)%360;}
static int base(const Desk *d){return (int)dj_num(d->settings,"rotation",0);}
/* Gravity must project well into the display plane; a diagonal has no
 * unambiguous top edge. A gap breaks the consecutive-sample requirement. */
int desk_orientation_feed(DeskOrientation *o,DeskAccel a){
    if(!a.at||a.at<=o->sample.at)return 0;
    int gap=!o->sample.at||a.at-o->sample.at>320;
    o->sample=a;int x=abs(a.x),y=abs(a.y),z=abs(a.z),m=x>y?x:y,n=x>y?y:x;
    int64_t g2=(int64_t)x*x+(int64_t)y*y+(int64_t)z*z;
    if(g2<760*760||g2>1250*1250||m<560||z>780||m*10<n*15){o->samples=0;return 0;}
    int q=x>y?(a.x>0?90:270):(a.y>0?0:180);
    if(gap||!o->samples||q!=o->candidate){o->candidate=q;o->samples=1;o->since=a.at;return 0;}
    if(o->samples<20)o->samples++;
    if(o->samples<5||a.at-o->since<500)return 0;
    o->stable=q;o->valid=1;return 1;
}
int desk_rotation(const Desk *d){return d->orientation.initialized?d->orientation.applied:base(d);}
void desk_rotation_inverse(int deg,double *x,double *y){double u=*x,v=*y;
    if(deg==90){*x=v;*y=1-u;}else if(deg==180){*x=1-u;*y=1-v;}else if(deg==270){*x=1-v;*y=u;}
}
static int stable_pose(const DeskOrientation *o,uint64_t now){
    return o->valid&&o->samples>=5&&o->candidate==o->stable&&o->sample.at-o->since>=500&&
           now>=o->sample.at&&now-o->sample.at<1000;
}
int desk_orientation_target(const DeskOrientation *o,int mirroring,uint64_t now){
    if(!o->enabled)return o->locked;
    int candidate=o->valid?wrap(o->sense*(o->stable-o->reference)):o->locked;
    if(!o->landscape_only)return candidate;
    if(!o->valid)return o->last_horizontal;
    if(horizontal(candidate))return candidate;
    /* A quarter turn never changes the saved desktop preference. Require
     * fresh gravity when starting a mirror: an old side pose may have been
     * followed by a flat rest. Hold the applied angle during movement. */
    if(!mirroring)return o->last_horizontal;
    return stable_pose(o,now)?candidate:o->applied;
}
static cJSON *prefs(const DeskOrientation *o){cJSON *v=cJSON_CreateObject();
    cJSON_AddBoolToObject(v,"automatic",o->enabled);cJSON_AddBoolToObject(v,"landscapeOnly",o->landscape_only);cJSON_AddBoolToObject(v,"secondary",o->secondary);
    cJSON_AddNumberToObject(v,"locked",o->locked);cJSON_AddNumberToObject(v,"reference",o->reference);
    cJSON_AddNumberToObject(v,"sense",o->sense);cJSON_AddNumberToObject(v,"base",o->saved_base);return v;
}
static int save(const Desk *d,const DeskOrientation *o,char *err){char path[DESK_PATH];snprintf(path,sizeof(path),"%s/orientation.json",d->state_dir);
    cJSON *v=prefs(o);int ok=desk_write_json(path,v,err);cJSON_Delete(v);return ok;
}
void desk_orientation_init(Desk *d){
    DeskOrientation *o=&d->orientation;int b=base(d);
    *o=(DeskOrientation){.initialized=1,.enabled=b==0,.landscape_only=1,.last_horizontal=b==180?180:0,.secondary=1,.locked=b,.applied=b,.saved_base=b,.reference=180,.sense=-1};
    char path[DESK_PATH];snprintf(path,sizeof(path),"%s/orientation.json",d->state_dir);
    char *raw=desk_read(path,2048);if(!raw)return;cJSON *v=dj_parse(raw);free(raw);
    int l=(int)dj_num(v,"locked",-1),r=(int)dj_num(v,"reference",-1),s=(int)dj_num(v,"sense",0);
    if(angle(l)&&angle(r)&&(s==1||s==-1)&&cJSON_IsBool(dj_get(v,"automatic"))&&cJSON_IsBool(dj_get(v,"secondary"))){
        o->reference=r;o->sense=s;o->secondary=dj_bool(v,"secondary",1);
        /* Existing profiles without the filter retain their original four-way or fixed policy. */
        o->landscape_only=dj_bool(v,"landscapeOnly",0);
        if(b==(int)dj_num(v,"base",-1)){
            o->enabled=dj_bool(v,"automatic",1);o->last_horizontal=l==180?180:0;
            o->locked=o->applied=o->enabled&&o->landscape_only?o->last_horizontal:l;
        }else o->enabled=0;
    }cJSON_Delete(v);
}
int desk_orientation_poll(Desk *d,uint64_t now){
    DeskOrientation *o=&d->orientation;if(!o->initialized)return 0;
    if(o->saved_base!=base(d)){o->enabled=0;o->locked=o->saved_base=base(d);char err[DESK_ERR];if(!save(d,o,err))fprintf(stderr,"Orientation: %s\n",err);}
    DeskAccel a;if(!d->headless&&now>=o->last){o->last=now+50;
        if(desk_touch_accel(d,&a)&&a.at<=now&&now-a.at<=320)desk_orientation_feed(o,a);
    }
    int next=desk_orientation_target(o,d->cast_avc||desk_tv_mirroring(d),now);
    if(o->applied==next||d->orientation_contact||d->home.pressed)return 0;
    o->applied=next;if(horizontal(next))o->last_horizontal=next;
    /* Rebuild the logical canvas; the bounded raster cache is keyed by angle. */
    desk_renderer_interrupt(d);return 1;
}
cJSON *desk_orientation_status(const Desk *d){const DeskOrientation *o=&d->orientation;uint64_t now=desk_millis();
    cJSON *v=prefs(o);int fresh=o->sample.at&&now>=o->sample.at&&now-o->sample.at<1000;
    cJSON_AddNumberToObject(v,"degrees",desk_rotation(d));cJSON_AddBoolToObject(v,"available",fresh);
    cJSON_AddBoolToObject(v,"stable",stable_pose(o,now));
    if(fresh){int xyz[]={o->sample.x,o->sample.y,o->sample.z};cJSON_AddItemToObject(v,"accelMg",cJSON_CreateIntArray(xyz,3));}
    return v;
}
int desk_orientation_action(Desk *d,const cJSON *body,char *err){
    DeskOrientation n=d->orientation;const cJSON *v,*automatic=dj_get(body,"automatic"),*filter=dj_get(body,"landscapeOnly"),*secondary=dj_get(body,"secondary"),*degrees=dj_get(body,"locked"),*cal=dj_get(body,"calibrate");
    if(!cJSON_IsObject(body)||(!automatic&&!filter&&!secondary&&!degrees&&!cal)||(automatic&&!cJSON_IsBool(automatic))||(filter&&!cJSON_IsBool(filter))||(secondary&&!cJSON_IsBool(secondary))||
       (degrees&&(!cJSON_IsNumber(degrees)||!angle(degrees->valueint)||degrees->valuedouble!=degrees->valueint))||(cal&&!cJSON_IsString(cal)))goto bad;
    for(v=body->child;v;v=v->next)if(v!=automatic&&v!=filter&&v!=secondary&&v!=cal&&v!=degrees)goto bad;
    if(automatic){n.enabled=cJSON_IsTrue(automatic);if(!n.enabled)n.locked=n.applied;}
    if(filter)n.landscape_only=cJSON_IsTrue(filter);
    if(n.enabled&&n.landscape_only&&(!d->orientation.enabled||!d->orientation.landscape_only))n.locked=n.last_horizontal;
    if(degrees){if(n.enabled)goto bad;n.locked=degrees->valueint;}
    if(secondary)n.secondary=cJSON_IsTrue(secondary);
    if(cal&&!strcmp(cal->valuestring,"reverse")){n.sense=-n.sense;}
    else if(cal){uint64_t now=desk_millis();if(!n.valid||n.samples<5||n.candidate!=n.stable||n.sample.at-n.since<500||now-n.sample.at>500){snprintf(err,DESK_ERR,"请将屏幕立起并保持半秒");return 0;}
        if(!strcmp(cal->valuestring,"upright")){n.reference=n.stable;n.locked=0;}
        else if(!strcmp(cal->valuestring,"clockwise")){int diff=wrap(n.stable-n.reference);if(diff!=90&&diff!=270){snprintf(err,DESK_ERR,"请从横屏顺时针转 90° 后再试");return 0;}n.sense=diff==90?-1:1;}
        else goto bad;
    }
    n.saved_base=base(d);
    if((n.enabled!=d->orientation.enabled||n.landscape_only!=d->orientation.landscape_only||n.secondary!=d->orientation.secondary||n.locked!=d->orientation.locked||n.reference!=d->orientation.reference||n.sense!=d->orientation.sense)&&!save(d,&n,err))return 0;
    d->orientation=n;desk_orientation_poll(d,desk_millis());return desk_render(d,err);
bad:snprintf(err,DESK_ERR,"Invalid orientation preference");return 0;
}
