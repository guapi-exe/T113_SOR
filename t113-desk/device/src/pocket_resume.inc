/* Local checkpoints. v1 has a 160 byte header and an uncompressed core.
 * v2 has a checksummed prefix (frame/time/serial/size + LCD)
 * followed by bounded word runs. The LCD and core commit in one rename. */
#define PK_V1 160u
#define PK_HEADER 176u
#define PK_SHOT_BYTES (PK_SHOT_W*PK_SHOT_H*2u)
#define PK_PAYLOAD (PK_HEADER+PK_SHOT_BYTES)
static int pk_storage(const char *root,size_t bytes);
static int pk_state_path(Desk *d,const char *rom,int bank,char *path){
    static const char *names[]={"1","2","3","auto1","auto2"};
    return bank>=0&&bank<5&&strlen(rom)==64&&strspn(rom,"0123456789abcdef")==64&&
        snprintf(path,DESK_PATH,"%s/pocket/%s.%s.dss",d->state_dir,rom,names[bank])<DESK_PATH-8;
}
static int pocket_slot_path(Desk *d,char *path){
    DeskPocket *p=d->pocket;return p->slot<3&&pk_state_path(d,p->rom_id,p->slot,path);
}
/* Each control byte encodes 1..128 words, literal or repeated. Any final
 * partial word is literal. Never trust on-disk lengths for allocation. */
static size_t pk_pack(const uint8_t *src,size_t n,uint8_t *dst){
    size_t i=0,w=0;
    while(i+4<=n){
        size_t start=i;i+=4;
        if(i+4<=n&&!memcmp(src+start,src+i,4)){
            while(i+4<=n&&i-start<512&&!memcmp(src+start,src+i,4))i+=4;
            dst[w++]=(uint8_t)(128+(i-start)/4-1);memcpy(dst+w,src+start,4);w+=4;
        }else{
            while(i+4<=n&&i-start<512&&(i+8>n||memcmp(src+i,src+i+4,4)))i+=4;
            dst[w++]=(uint8_t)((i-start)/4-1);memcpy(dst+w,src+start,i-start);w+=i-start;
        }
    }
    memcpy(dst+w,src+i,n-i);return w+n-i;
}
static int pk_unpack(const uint8_t *src,size_t n,uint8_t *dst,size_t bytes){
    size_t i=0,w=0;
    while(w+4<=bytes){
        if(i==n)return 0;
        unsigned tag=src[i++];size_t run=((tag&127)+1)*4,need=tag&128?4:run;
        if(need>n-i||run>bytes-w)return 0;
        if(tag&128){for(size_t j=0;j<run;j+=4)memcpy(dst+w+j,src+i,4);}
        else memcpy(dst+w,src+i,run);
        i+=need;w+=run;
    }
    if(bytes-w!=n-i)return 0;
    memcpy(dst+w,src+i,bytes-w);return 1;
}
static void pk_capture(PocketCore *core,uint16_t *to){
    const uint32_t *lcd=pocket_lcd(core);int w=pocket_width(core),h=pocket_height(core);
    if(!lcd||w<=0||h<=0)return;
    int width=PK_SHOT_W,height=width*h/w;
    if(height>PK_SHOT_H){height=PK_SHOT_H;width=height*w/h;}
    for(int y=0;y<height;y++)for(int x=0;x<width;x++){
        uint32_t v=lcd[(y*h/height)*w+x*w/width];
        to[((PK_SHOT_H-height)/2+y)*PK_SHOT_W+(PK_SHOT_W-width)/2+x]=(uint16_t)(((v&248)<<8)|((v>>5)&2016)|((v>>19)&31));
    }
}
static int pk_version(const uint8_t *buf,const char *rom,PocketPlatform kind){
    if(buf[7]!=sizeof(void*)||buf[8]!=(uint8_t)kind||memcmp(buf+16,rom,64))return 0;
    return !memcmp(buf,"DSCST02",7)?2:!memcmp(buf,"DSCST01",7)?1:0;
}
/* Reading the shelf never instantiates a core or loads a ROM. */
static int pk_scan_shot(Desk *d,const char *rom,PocketPlatform kind,int bank,PocketShot *shot,int pixels){
    char path[DESK_PATH];uint8_t h[PK_HEADER];
    if(!pk_state_path(d,rom,bank,path))return 0;
    FILE *f=regular(path);if(!f)return errno==ENOENT?0:-1;
    size_t got=fread(h,1,sizeof h,f);int ver=got==sizeof h?pk_version(h,rom,kind):0;
    if(ver==1&&bank>=3)ver=0;
    if(ver==2){
        memcpy(&shot->stamp,h+152,8);memcpy(&shot->serial,h+160,8);
        if(pixels&&fread(shot->pixels,1,PK_SHOT_BYTES,f)!=PK_SHOT_BYTES)ver=0;
    }
    if(ver)memcpy(&shot->frames,h+144,8);
    fclose(f);return ver?ver:-1;
}
void pocket_previews(Desk *d){
    DeskPocket *p=d->pocket;if(!p||p->core||!p->visible)return;
    snprintf(p->shot_zone,sizeof p->shot_zone,"%s",dj_str(d->settings,"timeZone","UTC"));
    if(p->shot_game==p->selected&&p->shot_detail>=p->details)return;
    p->shot_game=p->selected;p->shot_detail=p->details;p->shot_revision++;
    memset(p->shots,0,sizeof p->shots);
    const PocketHistory *h=pocket_stats(p,p->selected);
    const PocketEntry *g=p->games+p->selected;const char *rom=g->root<0?g->id:h?h->rom:"";
    if(!*rom)return;
    PocketShot *b=p->shots;
    int first=pk_scan_shot(d,rom,g->kind,3,b,0),second=pk_scan_shot(d,rom,g->kind,4,b+1,0);
    int bank=second>0&&(first<=0||b[1].serial>b[0].serial)?4:3;
    memset(b+1,0,sizeof *b);
    if(first||second)b->valid=pk_scan_shot(d,rom,g->kind,bank,b,p->details);
    if(p->details)for(int i=1;i<=3;i++)b[i].valid=pk_scan_shot(d,rom,g->kind,i-1,b+i,1);
}
/* bank 0..2 = manual, 3..4 = rotating autos. Missing is distinct from broken. */
static int pk_checkpoint(Desk *d,int bank,int load,int validate_only){
    DeskPocket *p=d->pocket;char path[DESK_PATH],dir[DESK_PATH],why[DESK_ERR],hash[65];
    if(!pk_state_path(d,p->rom_id,bank,path))return -1;
    size_t bytes=pocket_state_size(p->core);if(!bytes||bytes>4u*1024*1024)return -1;
    size_t cap=PK_PAYLOAD+bytes+bytes/4+1;
    FILE *f=NULL;
    if(load){f=regular(path);if(!f)return errno==ENOENT?0:-1;}
    uint8_t *buf=calloc(1,cap),*raw=malloc(bytes);int result=-1;
    if(!buf||!raw){if(f)fclose(f);goto done;}
    if(load){
        size_t n=fread(buf,1,cap,f);int clean=feof(f)&&!ferror(f);fclose(f);
        int ver=pk_version(buf,p->rom_id,pocket_platform(p->core));
        if(!clean||!ver||(ver==1?(bank>=3||n!=PK_V1+bytes):n<=PK_PAYLOAD))goto done;
        pocket_digest(buf+144,n-144,hash);if(memcmp(buf+80,hash,64))goto done;
        if(ver==1)memcpy(raw,buf+PK_V1,bytes);
        else{
            uint64_t sz;memcpy(&sz,buf+168,8);
            if(sz!=bytes||!pk_unpack(buf+PK_PAYLOAD,n-PK_PAYLOAD,raw,bytes))goto done;
        }
        if(!validate_only){
            if(!pocket_state_io(p->core,raw,bytes,1))goto done;
            memcpy(&p->frames,buf+144,8);p->next_us=p->save_at=p->remainder=p->latched=p->held=p->keyboard=0;
            p->dirty=1;p->pad.neutral=p->pad.buttons=0;p->auto_dirty=bank<3;
        }
        if(bank>=3){p->auto_bank=bank;memcpy(&p->auto_serial,buf+160,8);}
    }else{
        if(snprintf(dir,sizeof dir,"%s/pocket",d->state_dir)>=DESK_PATH||!desk_mkdir(dir)||!pocket_state_io(p->core,raw,bytes,0))goto done;
        memcpy(buf,"DSCST02",7);buf[7]=sizeof(void*);buf[8]=(uint8_t)pocket_platform(p->core);memcpy(buf+16,p->rom_id,64);
        uint64_t stamp=(uint64_t)time(NULL),serial=bank>=3?p->auto_serial+1:0,sz=bytes;
        memcpy(buf+144,&p->frames,8);memcpy(buf+152,&stamp,8);memcpy(buf+160,&serial,8);memcpy(buf+168,&sz,8);
        pk_capture(p->core,(uint16_t*)(buf+PK_HEADER));
        size_t n=PK_PAYLOAD+pk_pack(raw,bytes,buf+PK_PAYLOAD);
        pocket_digest(buf+144,n-144,hash);memcpy(buf+80,hash,64);
        if(!pk_storage(dir,n)||!desk_write_bytes_atomic(path,buf,n,why))goto done;
        if(bank>=3){p->auto_bank=bank;p->auto_serial=serial;p->auto_dirty=0;}
        p->shot_game=-1;
    }
    result=1;
done:free(buf);free(raw);return result;
}
static int pk_auto_load(Desk *d,int validate_only){
    DeskPocket *p=d->pocket;PocketShot *b=p->shots;PocketPlatform kind=pocket_platform(p->core);
    int a=pk_scan_shot(d,p->rom_id,kind,3,b,0),z=pk_scan_shot(d,p->rom_id,kind,4,b+1,0);
    p->auto_serial=0;p->auto_bank=0;p->shot_game=-1;
    if(!a&&!z)return 0;
    int first=z>0&&(a<=0||b[1].serial>b[0].serial)?4:3;
    if(pk_checkpoint(d,first,1,validate_only)==1)return 1;
    if(pk_checkpoint(d,7-first,1,validate_only)==1){if(!validate_only)info(p,"已恢复上一份自动存档");return 1;}
    return -1;
}
int pocket_slot(Desk *d,int load){
    DeskPocket *p=d->pocket;
    if(!p||!p->paused||!p->core||p->fault||p->slot<0||p->slot>=3)return 0;
    int ok=pk_checkpoint(d,p->slot,load,0);
    if(ok==1)snprintf(p->message,sizeof p->message,"已%s位置 %d",load?"读取":"保存到",p->slot+1);
    else info(p,!ok?"此位置没有即时存档":load?"存档损坏或版本不匹配，已保留当前进度":"保存失败，请检查剩余空间");
    return ok==1;
}
