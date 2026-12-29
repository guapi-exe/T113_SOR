#include "desk.h"
#ifdef __linux__
#include "touch_goodix.h"
#include "touch_shortcut.h"
#include "pocket.h"
#include "management.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

enum { MAX_CONTACTS=64, TOUCH_WINDOW=128 };
typedef struct {
    uint64_t last_at;
    int last_id,edge,period,trigger;
    unsigned reports,signaled,merged,errors,intervals,delivered;
    unsigned gap[TOUCH_WINDOW],bus[TOUCH_WINDOW],queue[TOUCH_WINDOW];
} TouchTiming;
typedef struct { int id,x,y; } Contact;
typedef struct {
    int fd,mt,count,slot,primary,tracking,blocked,dropped;
    int connected,trace,capacity,active,peak,forwarding,cast_contacts;
    unsigned multi_reports;
    DeskChord chord;
    DeskGoodix *goodix;
    TouchTiming timing;
    double last_x,last_y;
    struct input_absinfo ax,ay;
    Contact contacts[MAX_CONTACTS];
} Touch;
#define WORD_BITS ((int)(8*sizeof(unsigned long)))
#define BIT_BUFFER(last) ((last)/WORD_BITS+1)
static int bit(const unsigned long *mask,int code){return !!(mask[code/WORD_BITS]&(1ul<<(code%WORD_BITS)));}
static double normalized(int value,const struct input_absinfo *axis){
    double p=((double)value-axis->minimum)/((double)axis->maximum-axis->minimum);
    return p<0?0:p>1?1:p;
}
static int any_contact(const Touch *t){
    int i;for(i=0;i<t->count;i++)if(t->contacts[i].id>=0)return 1;return 0;
}
/* Discard any gesture already in progress when opening, or while resynchronizing
 * after an overrun. This prevents a stale release from selecting a control. */
static void resync(Touch *t){
    int i,j,values[MAX_CONTACTS+1],ok=1;
    if(t->mt){
        const int codes[]={ABS_MT_TRACKING_ID,ABS_MT_POSITION_X,ABS_MT_POSITION_Y};
        for(j=0;j<3;j++){
            values[0]=codes[j];
            if(ioctl(t->fd,EVIOCGMTSLOTS((t->count+1)*sizeof(int)),values)<0){ok=0;break;}
            for(i=0;i<t->count;i++){
                if(j==0)t->contacts[i].id=values[i+1];
                if(j==1)t->contacts[i].x=values[i+1];
                if(j==2)t->contacts[i].y=values[i+1];
            }
        }
        struct input_absinfo current;
        if(ioctl(t->fd,EVIOCGABS(ABS_MT_SLOT),&current)==0)t->slot=current.value;
    }else{
        unsigned long keys[BIT_BUFFER(KEY_MAX)]={0};
        ok=ioctl(t->fd,EVIOCGKEY(sizeof(keys)),keys)>=0;
        t->contacts[0].id=bit(keys,BTN_TOUCH)?0:-1;
        if(ioctl(t->fd,EVIOCGABS(ABS_X),&t->ax)==0)t->contacts[0].x=t->ax.value;
        if(ioctl(t->fd,EVIOCGABS(ABS_Y),&t->ay)==0)t->contacts[0].y=t->ay.value;
    }
    t->primary=-1;t->blocked=!ok||any_contact(t);
}
static Touch *open_touch(const char *path,int explicit_device){
    unsigned long axes[BIT_BUFFER(ABS_MAX)]={0},keys[BIT_BUFFER(KEY_MAX)]={0},props[BIT_BUFFER(INPUT_PROP_MAX)]={0};
    struct input_absinfo ax,ay,slot;int fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC),mt,count=1,i;
    if(fd<0)return NULL;
    if(ioctl(fd,EVIOCGBIT(EV_ABS,sizeof(axes)),axes)<0)goto reject;
    ioctl(fd,EVIOCGBIT(EV_KEY,sizeof(keys)),keys);ioctl(fd,EVIOCGPROP(sizeof(props)),props);
    if(!explicit_device&&(bit(props,INPUT_PROP_POINTER)||(!bit(props,INPUT_PROP_DIRECT)&&bit(keys,BTN_TOOL_FINGER))))goto reject;
    mt=bit(axes,ABS_MT_SLOT)&&bit(axes,ABS_MT_TRACKING_ID)&&bit(axes,ABS_MT_POSITION_X)&&bit(axes,ABS_MT_POSITION_Y);
    if(!mt&&!(bit(axes,ABS_X)&&bit(axes,ABS_Y)&&bit(keys,BTN_TOUCH)))goto reject;
    if(ioctl(fd,EVIOCGABS(mt?ABS_MT_POSITION_X:ABS_X),&ax)<0||ioctl(fd,EVIOCGABS(mt?ABS_MT_POSITION_Y:ABS_Y),&ay)<0||
       ax.maximum<=ax.minimum||ay.maximum<=ay.minimum)goto reject;
    if(mt){if(ioctl(fd,EVIOCGABS(ABS_MT_SLOT),&slot)<0||slot.minimum!=0||slot.maximum<0||slot.maximum>=MAX_CONTACTS)goto reject;count=slot.maximum+1;}
    Touch *t=calloc(1,sizeof(*t));if(!t)goto reject;
    t->fd=fd;t->mt=mt;t->capacity=t->count=count;t->ax=ax;t->ay=ay;t->connected=1;
    for(i=0;i<count;i++)t->contacts[i].id=-1;
    resync(t);return t;
reject:
    close(fd);return NULL;
}
static Touch *discover(void){
    const char *specified=getenv("T113_DESK_TOUCH");
    if(specified&&*specified)return open_touch(specified,1);
    DIR *dir=opendir("/dev/input");struct dirent *entry;Touch *t=NULL;
    while(dir&&!t&&(entry=readdir(dir))!=NULL)if(!strncmp(entry->d_name,"event",5)){
        char path[384];unsigned long capabilities=0;
        /* Opening the T113 audio-jack evdev starts codec detection and can
         * block for 80-100 ms. sysfs capabilities are available without opening
         * the device. Every supported touchscreen must advertise EV_ABS. */
        snprintf(path,sizeof(path),"/sys/class/input/%s/device/capabilities/ev",entry->d_name);
        FILE *file=fopen(path,"r");int known=file&&fscanf(file,"%lx",&capabilities)==1;
        if(file)fclose(file);
        if(known&&!(capabilities&(1ul<<EV_ABS)))continue;
        snprintf(path,sizeof(path),"/dev/input/%s",entry->d_name);t=open_touch(path,0);
    }
    if(dir)closedir(dir);
    if(!t){
        t=calloc(1,sizeof(*t));if(!t)return NULL;
        t->goodix=desk_goodix_open(&t->fd);
        if(!t->goodix){free(t);return NULL;}
        t->primary=-1;t->count=16;
        for(int i=0;i<t->count;i++)t->contacts[i].id=-1;
    }
    t->trace=getenv("T113_DESK_TOUCH_TRACE")&&strcmp(getenv("T113_DESK_TOUCH_TRACE"),"0");
    return t;
}
static void emit(Desk *d,const char *phase,double x,double y){
    if(desk_tv_mirroring(d)&&!strcmp(phase,"cancel")){
        desk_tv_contacts(d,NULL,-1);d->orientation_contact=0;
        Touch *reader=d->touch;if(reader)reader->cast_contacts=0;
        if(!d->cast_menu.rows)return;
    }
    if(d->cast_touch.connected&&!d->cast_menu.rows&&!strcmp(phase,"cancel")){
        cast_queue(&d->cast_touch,(DscCastReport){.at=desk_millis(),.count=DSC_TOUCH_CANCEL});
        d->cast_touch.blocked=d->orientation_contact=0;
        Touch *reader=d->touch;if(reader)reader->cast_contacts=0;
        return;
    }
    if(d->settings_ui&&!strcmp(phase,"cancel"))desk_ui_touch_frame(d,NULL,0,0);
    char error[DESK_ERR]={0};cJSON *event=cJSON_CreateObject();
    cJSON_AddStringToObject(event,"type","touch");cJSON_AddStringToObject(event,"phase",phase);
    cJSON_AddNumberToObject(event,"x",x);cJSON_AddNumberToObject(event,"y",y);
    Touch *t=d->touch;
    if(t&&t->trace&&strcmp(phase,"move"))fprintf(stderr,"Touch: %s x=%.4f y=%.4f\n",phase,x,y);
    if(!desk_local_event(d,event,error)&&*error)fprintf(stderr,"Touch: %s\n",error);cJSON_Delete(event);
}
/* The local datagram keeps the NUL-terminated legacy command first. Only
 * a paired multi-touch desktop asks for the trailing snapshot: count,
 * followed by big-endian tracking id and two normalized coordinates. */
int desk_touch_snapshot(const Desk *d,unsigned char *out,int size){
    const Touch *t=d->touch;
    if(!t||!t->forwarding||size<1)return 0;
    int n=0;
    for(int i=0;i<t->count;i++)if(t->contacts[i].id>=0){
        if(n==10||size<1+6*(n+1))return -1;
        const Contact *c=t->contacts+i;
        double x=normalized(c->x,&t->ax),y=normalized(c->y,&t->ay);
        unsigned fields[3]={(unsigned)c->id,(unsigned)((t->goodix?1.-x:x)*65535.+.5),
                             (unsigned)((t->goodix?1.-y:y)*65535.+.5)};
        for(int j=0;j<3;j++){
            out[1+6*n+2*j]=(unsigned char)(fields[j]>>8);
            out[2+6*n+2*j]=(unsigned char)fields[j];
        }
        n++;
    }
    out[0]=(unsigned char)n;return 1+6*n;
}
/* Match tracking IDs, not slot order. Consume releases after a chord. */
static int shortcut(Desk *d,Touch *t){
    if(!t->chord.state){
        if(t->active<2||!d->home.enabled||d->focused||d->settings_ui||desk_home_dragging_slider(d)||d->pocket||d->screen_terminal||
           d->tv||d->cast_sequence||d->clock_notice_visible||desk_management_pairing_active()||
           d->display.state!=DESK_DISPLAY_ACTIVE||strcmp(dj_str(d->settings,"mode","cards"),"cards"))return 0;
        if(t->primary>=0){t->primary=-1;emit(d,"cancel",t->last_x,t->last_y);if(d->touch!=t)return 1;}
        d->orientation_contact=1;
    }
    DeskTouchPoint points[3];int n=0;
    if(!t->active)d->orientation_contact=0;
    if(t->active==3)for(int i=0;i<t->count&&n<3;i++){
        Contact *c=t->contacts+i;if(c->id<0)continue;
        double x=normalized(c->x,&t->ax),y=normalized(c->y,&t->ay);
        if(t->goodix){x=1-x;y=1-y;}desk_rotation_inverse(desk_rotation(d),&x,&y);
        points[n++]=(DeskTouchPoint){c->id,x,y};
    }
    if(desk_chord_feed(&t->chord,points,t->active,desk_millis())&&!desk_management_pairing_active()){
        char error[DESK_ERR]={0};desk_home_control(d,error);
    }
    return 1;
}
static void report(Desk *d,Touch *t){
    int i;
    t->active=0;
    for(i=0;i<t->count;i++)t->active+=t->contacts[i].id>=0;
    if(t->active>t->peak)t->peak=t->active;
    if(t->active>1)t->multi_reports++;
    if(t->blocked){
        if(!any_contact(t)){
            t->blocked=t->cast_contacts=d->orientation_contact=0;
            if(desk_tv_mirroring(d))desk_tv_contacts(d,NULL,0);
        }
        return;
    }
    /* A second finger or a tracking-ID swap is never an activation. Consume
     * the rest of this gesture locally, even if the wheel closes the panel. */
    int local_panel=d->cast_menu.rows||(d->tv&&dj_num(d->frame,"mirrorPromptAngle",-1)>=0);
    if(local_panel&&(t->active>1||(t->active&&t->primary>=0&&t->contacts[t->primary].id!=t->tracking))){
        t->primary=-1;t->cast_contacts=0;t->blocked=1;
        emit(d,"cancel",t->last_x,t->last_y);return;
    }
    if(!local_panel&&desk_tv_mirroring(d)&&d->display.state==DESK_DISPLAY_ACTIVE&&
       !d->clock_notice_visible&&!desk_management_pairing_active()){
        DeskTouchPoint points[MAX_CONTACTS];int n=0;
        for(i=0;i<t->count;i++)if(t->contacts[i].id>=0){
            const Contact *c=&t->contacts[i];
            double x=normalized(c->x,&t->ax),y=normalized(c->y,&t->ay);
            points[n++]=(DeskTouchPoint){c->id,t->goodix?1.-x:x,t->goodix?1.-y:y};
        }
        if(t->primary>=0&&n){t->blocked=1;desk_tv_contacts(d,NULL,-1);}
        else desk_tv_contacts(d,points,n);
        t->primary=-1;t->cast_contacts=t->active;d->orientation_contact=!!t->active;return;
    }
    if(d->cast_sequence&&*d->cast_touch.key&&!d->cast_menu.rows){
        DscCastTouch *cast=&d->cast_touch;
        t->primary=-1;t->cast_contacts=t->active;d->orientation_contact=!!t->active;
        if(!cast->connected||(d->cast_avc&&(!d->cast_presented||!cast->viewport.source_w))){
            cast->blocked=!!t->active;return;
        }
        DscCastReport r={.at=desk_millis(),.frame=d->cast_sequence,.quarter=(unsigned char)(d->cast_angle/90)};
        if(!cast->blocked)for(i=0;i<t->count;i++)if(t->contacts[i].id>=0){
            const Contact *c=&t->contacts[i];
            double x=normalized(c->x,&t->ax),y=normalized(c->y,&t->ay);
            if(!cast_point(&r,&cast->viewport,d->cast_avc,d->cast_angle,c->id,
                           t->goodix?1-x:x,t->goodix?1-y:y)){
                r.count=DSC_TOUCH_CANCEL;break;
            }
        }
        if(!cast->blocked||!t->active)cast_queue(cast,r);
        return;
    }
    if(t->cast_contacts){
        t->cast_contacts=t->active;d->orientation_contact=!!t->active;
        if(!t->active){
            d->cast_touch.blocked=0;
            if(desk_tv_mirroring(d))desk_tv_contacts(d,NULL,0);
        }
        return;
    }
    if(shortcut(d,t))return;
    if(d->settings_ui&&d->display.state==DESK_DISPLAY_ACTIVE&&!d->clock_notice_visible&&!desk_management_pairing_active()){
        DeskTouchPoint points[MAX_CONTACTS];int n=0;
        for(i=0;i<t->count;i++)if(t->contacts[i].id>=0){
            double x=normalized(t->contacts[i].x,&t->ax),y=normalized(t->contacts[i].y,&t->ay);
            points[n++]=(DeskTouchPoint){t->contacts[i].id,t->goodix?1-x:x,t->goodix?1-y:y};
        }
        if(desk_ui_touch_frame(d,points,n,t->capacity)){t->primary=-1;return;}
    }
    if(desk_pocket_playing(d)&&d->display.state==DESK_DISPLAY_ACTIVE&&!d->clock_notice_visible&&!desk_management_pairing_active()){
        double xy[MAX_CONTACTS][2];int n=0;t->primary=-1;
        for(i=0;i<t->count;i++)if(t->contacts[i].id>=0){
            double x=normalized(t->contacts[i].x,&t->ax),y=normalized(t->contacts[i].y,&t->ay);
            xy[n][0]=t->goodix?1.-x:x;xy[n][1]=t->goodix?1.-y:y;n++;
        }
        desk_pocket_contacts(d,xy,n);return;
    }
    /* Keep the same gesture until the last finger, even if the first lifts.
     * The local menu and unnegotiated peers retain primary-only capture. */
    if(t->primary>=0&&t->forwarding&&d->home.pressed&&d->home.gesture==3&&t->active){
        if(t->contacts[t->primary].id!=t->tracking){
            for(i=0;i<t->count;i++)if(t->contacts[i].id>=0){t->primary=i;break;}
        }
    }else if(t->primary>=0 && t->contacts[t->primary].id!=t->tracking){
        /* An incidental second contact must not steal a captured slider.
         * Slot order can change on an evdev reader; follow the original ID.
         * A replacement finger alone is not a release or a new press. */
        if(desk_home_dragging_slider(d)&&t->active){
            for(i=0;i<t->count;i++)if(t->contacts[i].id==t->tracking)break;
            if(i<t->count)t->primary=i;
            else{t->primary=-1;t->blocked=1;emit(d,"cancel",t->last_x,t->last_y);return;}
        }else{
            double x=t->last_x,y=t->last_y;t->primary=-1;t->blocked=any_contact(t);
            emit(d,"up",x,y);return;
        }
    }
    int fresh=t->primary<0;
    if(fresh){for(i=0;i<t->count;i++)if(t->contacts[i].id>=0){t->primary=i;break;}}
    if(t->primary>=0){
        Contact *c=&t->contacts[t->primary];double x=normalized(c->x,&t->ax),y=normalized(c->y,&t->ay);
        /* The GT928 on this board is mounted 180 degrees from the panel. */
        if(t->goodix){x=1.0-x;y=1.0-y;}
        if(fresh)t->forwarding=d->legacy_multi&&strcmp(dj_str(d->settings,"mode","cards"),"cards");
        int changed=fresh||x!=t->last_x||y!=t->last_y||
                    (t->forwarding&&d->home.pressed&&d->home.gesture==3);
        t->tracking=c->id;t->last_x=x;t->last_y=y;
        /* Dispatch may switch display modes and close this touch reader. */
        if(changed)emit(d,fresh?"down":"move",x,y);
    }
}
static void consume(Desk *d,Touch *t,const struct input_event *e){
    if(e->type==EV_SYN&&e->code==SYN_DROPPED){t->active=0;t->chord.state=0;t->dropped=1;emit(d,"cancel",0,0);return;}
    if(t->dropped){if(e->type==EV_SYN&&e->code==SYN_REPORT){resync(t);t->dropped=0;}return;}
    if(e->type==EV_SYN&&e->code==SYN_REPORT){report(d,t);return;}
    if(t->mt&&e->type==EV_ABS&&e->code==ABS_MT_SLOT){t->slot=e->value;return;}
    if(t->slot<0||t->slot>=t->count)return;
    Contact *p=&t->contacts[t->slot];
    if(t->mt&&e->type==EV_ABS&&e->code==ABS_MT_TRACKING_ID)p->id=e->value;
    if(!t->mt&&e->type==EV_KEY&&e->code==BTN_TOUCH)p->id=e->value?0:-1;
    if(e->type==EV_ABS&&e->code==(t->mt?ABS_MT_POSITION_X:ABS_X))p->x=e->value;
    if(e->type==EV_ABS&&e->code==(t->mt?ABS_MT_POSITION_Y:ABS_Y))p->y=e->value;
}
int desk_touch_accel(const Desk *d,DeskAccel *a){
    Touch *t=d->touch;return t&&t->goodix&&desk_goodix_accel(t->goodix,a);
}
/* Count raw single-contact reports before coalescing, including holds.
 * Only aggregate timing is exposed, never coordinates or timestamps. */
static void observe_report(TouchTiming *s,const DeskGoodixFrame *f){
    s->edge=f->edge_mode;s->trigger=f->trigger;s->period=f->refresh;
    if(!f->connected)s->errors++;
    if(f->resync||!f->connected||f->count!=1){s->last_at=0;return;}
    if(s->last_at&&s->last_id==f->points[0].id&&f->sampled>=s->last_at)
        s->gap[s->intervals++%TOUCH_WINDOW]=(unsigned)(f->sampled-s->last_at);
    s->last_at=f->sampled;s->last_id=f->points[0].id;
    s->bus[s->reports++%TOUCH_WINDOW]=f->read_us;
    s->signaled+=f->signaled;
}
static int timing_cmp(const void *a,const void *b){
    unsigned x=*(const unsigned *)a,y=*(const unsigned *)b;return (x>y)-(x<y);
}
static unsigned timing_p95(const unsigned *samples,unsigned n){
    unsigned window[TOUCH_WINDOW];
    if(!n)return 0;
    if(n>TOUCH_WINDOW)n=TOUCH_WINDOW;
    memcpy(window,samples,n*sizeof(*samples));qsort(window,n,sizeof(*samples),timing_cmp);
    return window[(95*n-1)/100];
}
int desk_touch_capacity(const Desk *d){
    const Touch *t=d->touch;
    return t&&t->connected?t->capacity:0;
}
int desk_touch_rate(const Desk *d){
    const Touch *t=d->touch;
    if(!t||!t->goodix||!t->connected)return 0;
    const TouchTiming *s=&t->timing;
    unsigned n=s->intervals>32?32:s->intervals;
    if(n<4||!s->last_at||desk_millis()-s->last_at>250)return 0;
    uint64_t sum=0;
    for(unsigned i=1;i<=n;i++)sum+=s->gap[(s->intervals-i)%TOUCH_WINDOW];
    return sum?(int)((1000u*n+sum/2)/sum):0;
}
void desk_touch_timing(const Desk *d,cJSON *status){
    const Touch *t=d->touch;if(!t||!status)return;
    const TouchTiming *s=&t->timing;
    cJSON *v=cJSON_AddObjectToObject(status,"touchTiming");if(!v)return;
    cJSON_AddStringToObject(v,"source",t->goodix?"GT928":t->mt?"evdev-mt":"evdev-single");
    cJSON_AddNumberToObject(v,"maxContacts",t->capacity);
    cJSON_AddNumberToObject(v,"activeContacts",t->active);
    cJSON_AddNumberToObject(v,"peakContacts",t->peak);
    cJSON_AddNumberToObject(v,"multiReports",t->multi_reports);
    if(!t->goodix)return;
    cJSON_AddBoolToObject(v,"edgeWake",s->edge);
    cJSON_AddNumberToObject(v,"trigger",s->trigger);
    cJSON_AddNumberToObject(v,"configuredMs",s->period);
    cJSON_AddNumberToObject(v,"reports",s->reports);
    cJSON_AddNumberToObject(v,"signaled",s->signaled);
    cJSON_AddNumberToObject(v,"coalesced",s->merged);
    cJSON_AddNumberToObject(v,"errors",s->errors);
    unsigned n=s->intervals<TOUCH_WINDOW?s->intervals:TOUCH_WINDOW;
    cJSON_AddNumberToObject(v,"intervals",n);
    if(n){
        uint64_t sum=0;for(unsigned i=0;i<n;i++)sum+=s->gap[i];
        if(sum)cJSON_AddNumberToObject(v,"reportHz",1000.*n/sum);
        cJSON_AddNumberToObject(v,"gapP95Ms",timing_p95(s->gap,n));
    }
    if(s->reports)cJSON_AddNumberToObject(v,"busP95Us",timing_p95(s->bus,s->reports));
    if(s->delivered)cJSON_AddNumberToObject(v,"queueP95Ms",timing_p95(s->queue,s->delivered));
}
static int tracked_contact(const Touch *t,const DeskGoodixFrame *frame){
    return !t->blocked&&t->primary>=0&&frame->connected&&!frame->resync&&
           frame->count==1&&frame->points[0].id==t->tracking;
}
static void consume_goodix(Desk *d,Touch *t,const DeskGoodixFrame *frame){
    int i;
    t->connected=frame->connected;t->capacity=frame->capacity;
    /* An established drag can finish even when painting delayed delivery.
     * Keep the stale-input guard for new taps, other contacts and lost sync. */
    int captured=desk_home_dragging_slider(d)&&t->primary>=0&&!frame->resync&&
                 (!frame->count||tracked_contact(t,frame));
    if(!frame->connected||(!captured&&desk_millis()-frame->sampled>250)){
        t->primary=-1;t->active=0;t->blocked=1;emit(d,"cancel",0,0);return;
    }
    t->ax.maximum=frame->width;t->ay.maximum=frame->height;
    for(i=0;i<t->count;i++)t->contacts[i].id=-1;
    for(i=0;i<frame->count;i++){
        const DeskGoodixPoint *point=frame->points+i;
        t->contacts[point->id]=(Contact){point->id,point->x,point->y};
    }
    if(frame->resync){
        t->primary=-1;t->active=0;t->blocked=any_contact(t);emit(d,"cancel",0,0);return;
    }
    report(d,t);
}
void desk_touch_close(Desk *d){
    Touch *t=d->touch;d->orientation_contact=0;
    if(desk_tv_mirroring(d))desk_tv_contacts(d,NULL,0);
    if(desk_pocket_playing(d))desk_pocket_contacts(d,NULL,-1);
    if(t){
        if(t->goodix)desk_goodix_close(t->goodix);else close(t->fd);
        free(t);d->touch=NULL;
    }
}
int desk_touch_connected(const Desk *d){
    const Touch *t=d->touch;return t&&t->connected;
}
int desk_touch_notify_fd(const Desk *d){
    const Touch *t=d->touch;return t?t->fd:-1;
}
void desk_touch_poll(Desk *d){
    Touch *t;struct input_event events[64];ssize_t n;int i;
    if(!d->home.enabled||d->headless)return;
    if(!d->touch){
        if(desk_renderer_animating(d))return;
        uint64_t now=desk_millis();if(now<d->touch_retry)return;
        d->touch_retry=now+2000;d->touch=discover();if(!d->touch)return;
    }
    t=d->touch;
    if(t->goodix){
        DeskGoodixFrame frames[24];n=read(t->fd,frames,sizeof(frames));
        if(n>0){
            int count=n/(ssize_t)sizeof(*frames);
            for(i=0;i<count;i++)observe_report(&t->timing,&frames[i]);
            for(i=0;i<count&&d->touch==t;i++){
                /* Paint the newest queued position for this finger. Always
                 * dispatch the press, release, contact changes and cancel. */
                if((desk_home_dragging_slider(d)||(d->home.pressed&&(d->home.gesture==4||d->home.gesture==DESK_DRAG_SCROLL||d->home.gesture==3)))&&
                   tracked_contact(t,&frames[i]))
                    while(i+1<count&&tracked_contact(t,&frames[i+1])){i++;t->timing.merged++;}
                if(frames[i].connected&&frames[i].count==1&&!frames[i].resync)
                    t->timing.queue[t->timing.delivered++%TOUCH_WINDOW]=(unsigned)(desk_millis()-frames[i].sampled);
                d->touch_sample_at=frames[i].count==1?frames[i].sampled:0;
                consume_goodix(d,t,&frames[i]);
                d->touch_sample_at=0;
            }
            return;
        }
    }else{
        n=read(t->fd,events,sizeof(events));
        if(n>0){for(i=0;i<n/(ssize_t)sizeof(*events)&&d->touch==t;i++)consume(d,t,&events[i]);return;}
    }
    if(n==0||(errno!=EAGAIN&&errno!=EWOULDBLOCK&&errno!=EINTR)){emit(d,"cancel",0,0);desk_touch_close(d);}
}
#else
int desk_touch_accel(const Desk *d,DeskAccel *a){(void)d;(void)a;return 0;}
void desk_touch_poll(Desk *d){(void)d;}
int desk_touch_capacity(const Desk *d){(void)d;return 0;}
int desk_touch_rate(const Desk *d){(void)d;return 0;}
void desk_touch_timing(const Desk *d,cJSON *status){(void)d;(void)status;}
void desk_touch_close(Desk *d){(void)d;}
int desk_touch_connected(const Desk *d){(void)d;return 0;}
int desk_touch_notify_fd(const Desk *d){(void)d;return -1;}
#endif
