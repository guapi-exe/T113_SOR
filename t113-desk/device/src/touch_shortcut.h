#pragma once
#include "desk.h"
/* Match contacts by tracking ID. A cancelled chord stays consumed until release. */
typedef struct {int state;uint64_t at;DeskTouchPoint start[3];} DeskChord;
static int desk_chord_feed(DeskChord *s,const DeskTouchPoint *p,int count,uint64_t now){
    if(!count){s->state=0;return 0;}
    if(!s->state){if(count<2)return 0;s->state=1;s->at=now;}
    if(s->state==3)return 0;
    if(count>3||now-s->at>1050||(s->state==2&&count!=3)){s->state=3;return 0;}
    if(count!=3)return 0;
    if(s->state==1){
        for(int i=0;i<3;i++)s->start[i]=p[i];
        s->state=2;return 0;
    }
    int seen=0,hits=0;
    for(int i=0;i<3;i++){
        int j=0;while(j<3&&s->start[j].id!=p[i].id)j++;
        if(j==3||(seen&(1<<j))){s->state=3;return 0;}
        seen|=1<<j;
        double dy=p[i].y-s->start[j].y,dx=p[i].x-s->start[j].x;
        if(dy>.10&&dx<dy&&dx>-dy)hits++;
    }
    if(hits!=3)return 0;
    s->state=3;return 1;
}
