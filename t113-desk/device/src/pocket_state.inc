#include "pocket_resume.inc"
/* Sidecars are plain hexadecimal address=value pairs. No host addresses,
 * scripting or I/O registers. A malformed line disables the entire list. */
static void pocket_patches(Desk *d){
    DeskPocket *p=d->pocket;char path[DESK_PATH],line[100];PocketEntry *g=&p->games[p->selected];
    p->patch_count=p->cheats=p->fast=0;
    if(g->root<0){if(snprintf(path,sizeof path,"%s/roms/%s.cht",d->state_dir,g->name)>=DESK_PATH)return;}
    else{if(snprintf(path,sizeof path,"%s/%s",p->path[g->root],g->name)>=DESK_PATH-4)return;strcpy(strrchr(path,'.'),".cht");}
    FILE *f=regular(path);if(!f)return;
    int count=0,lines=0;while(fgets(line,sizeof line,f)){
        if(++lines>128||(!strchr(line,'\n')&&!feof(f)))goto done;
        char *t=line+strspn(line," \t\r\n");if(!*t||*t=='#')continue;
        unsigned addr,value;char extra;
        if(count>=32||sscanf(t,"%8x = %2x %c",&addr,&value,&extra)!=2||!pocket_patch_byte(p->core,addr,(uint8_t)value,0))goto done;
        p->patch[count].addr=addr;p->patch[count++].value=(uint8_t)value;
    }
    if(!ferror(f))p->patch_count=count;
done:fclose(f);
}
