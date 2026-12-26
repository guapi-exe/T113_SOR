#include "time_zones.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "time_zones_data.inc"
#define COUNT(a) ((int)(sizeof(a)/sizeof((a)[0])))

const DeskZone *desk_zone_find(const char *id){
    if(!id)return NULL;
    int low=0,high=COUNT(catalog);
    while(low<high){
        int mid=low+(high-low)/2,cmp=strcmp(id,catalog[mid].id);
        if(!cmp)return &catalog[mid];
        if(cmp<0)high=mid;else low=mid+1;
    }
    return NULL;
}
static int rule_index(const DeskZone *zone,int64_t utc){
    int a=rule_start[zone->rule],b=rule_start[zone->rule+1];
    while(a+1<b){
        int m=a+(b-a)/2;
        if((int64_t)utc_minutes[m]*60<=utc)a=m;else b=m;
    }
    return a;
}
int desk_zone_offset(const DeskZone *zone,int64_t utc){
    return zone?local_offsets[rule_index(zone,utc)]*60:0;
}
void desk_zone_suffix(int offset,char result[8]){
    if(!offset){strcpy(result,"Z");return;}
    int minutes=abs(offset/60);
    snprintf(result,8,"%c%02d:%02d",offset<0?'-':'+',minutes/60%100,minutes%60);
}
int64_t desk_zone_future(const DeskZone *zone,int64_t local,int64_t after){
    /* Every possible UTC instant is within 14 h of its local representation.
       A skipped minute has no solution; a repeated minute can have two. */
    if(!zone)return 0;
    int last=rule_index(zone,local+14*3600);
    for(int i=rule_index(zone,local-14*3600);i<=last;i++){
        int64_t utc=local-local_offsets[i]*60;
        if(utc>after&&rule_index(zone,utc)==i)return utc;
    }
    return 0;
}
int desk_zone_window(const DeskZone *zone,int64_t now,int *pairs,int capacity){
    if(!zone)return 0;
    const int span=400*86400;
    int n=0,last=rule_index(zone,now+span);
    for(int i=rule_index(zone,now-span);i<=last&&n+2<=capacity;i++){
        pairs[n++]=utc_minutes[i];pairs[n++]=local_offsets[i];
    }
    return n;
}
int desk_zone_group_count(void){return COUNT(groups);}
const char *desk_zone_group(int g){return g>=0&&g<COUNT(groups)?groups[g]:"";}
int desk_zone_count(int g){return g>=0&&g<COUNT(groups)?menu_start[g+1]-menu_start[g]:0;}
const DeskZone *desk_zone_item(int g,int i){
    return i>=0&&i<desk_zone_count(g)?&catalog[menu_items[menu_start[g]+i]]:NULL;
}
