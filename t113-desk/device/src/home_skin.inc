/* Author a hue, not a foreground/background pair. Adapt its range to the
 * active light/dark canvas so even extreme colour picks remain legible. */
typedef struct {
    HomePalette p;
    char colour[9][8];
    int radius;
} HomeSkin;
static const char *home_mix(char out[8],const char *a,const char *b,int amount){
    unsigned x=(unsigned)strtoul(a+1,NULL,16),y=(unsigned)strtoul(b+1,NULL,16),v=0;
    for(int n=0;n<=16;n+=8)v|=((((x>>n)&255)*(100-amount)+((y>>n)&255)*amount+50)/100)<<n;
    snprintf(out,8,"#%06X",v&0xffffff);return out;
}
static const HomePalette *home_skin(const Desk *d,HomeSkin *skin){
    const cJSON *a=dj_get(d->settings,"appearance");
    const char *tint=dj_str(a,"tint",""),*accent=dj_str(a,"accent","");
    int light=!strcmp(dj_str(d->settings,"theme","dark"),"light");
    HomePalette *p=&skin->p;*p=light?home_light:home_dark;
    skin->radius=(int)dj_num(a,"radius",20);
    if(*tint){
        p->page=home_mix(skin->colour[0],p->page,tint,light?14:16);
        p->paper=home_mix(skin->colour[1],p->paper,tint,light?3:5);
        p->edge=home_mix(skin->colour[2],p->edge,tint,12);
        p->dock=home_mix(skin->colour[3],p->dock,tint,light?4:8);
        p->hairline=home_mix(skin->colour[4],p->hairline,tint,15);
    }
    if(!*accent)accent=light?"#217C70":"#8BD7C3";
    unsigned rgb=(unsigned)strtoul(accent+1,NULL,16);
    int luma=(int)(299*(rgb>>16)+587*((rgb>>8)&255)+114*(rgb&255))/1000;
    int amount=light?(luma>112?(luma-112)*100/luma:0):(luma<170?(170-luma)*100/(255-luma):0);
    p->focus=home_mix(skin->colour[5],accent,light?"#000000":"#FFFFFF",amount);
    p->selected=home_mix(skin->colour[6],p->dock,p->focus,light?13:17);
    p->dot=home_mix(skin->colour[7],p->page,p->ink,32);
    if(*desk_wall_id(d->settings))p->muted=home_mix(skin->colour[8],p->muted,p->ink,46);
    return p;
}
