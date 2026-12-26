/* Coordinates are in the orientation-corrected 0..65535 display space. */
#ifndef DSC_MENU_GESTURE_H
#define DSC_MENU_GESTURE_H
struct menu_gesture {int captured, fired; unsigned id[3],x[3],y[3]; long long start;};
static int menu_swipe(struct menu_gesture *g,const struct touch_packet *p,long long now){
    if(p->phase==1)*g=(struct menu_gesture){0};
    if(p->phase>=3){*g=(struct menu_gesture){0};return 0;}
    if(p->n!=3||g->fired)return g->captured;
    int moved=0;
    for(int i=0;i<3;i++){
        const uint8_t *s=p->points+i*6;
        unsigned id=s[0]*256u+s[1],x=s[2]*256u+s[3],y=s[4]*256u+s[5];
        if(!g->captured){
            if(y>16384)return 0;
            g->id[i]=id;g->x[i]=x;g->y[i]=y;
        }else{
            int j=0;while(j<3&&g->id[j]!=id)j++;
            if(j==3||abs((int)x-(int)g->x[j])>7800||now-g->start>950){g->fired=1;return 1;}
            if(y>=g->y[j]+8800)moved++;
        }
    }
    if(!g->captured){g->captured=1;g->start=now;}
    if(moved==3){g->fired=1;return 2;}
    return 1;
}
#endif
