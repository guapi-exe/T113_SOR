/* A wallpaper is staged separately from the small, frequently synced settings.
 * Each owner (the home screen or a built-in card) has two slots. Only the
 * committed image is readable. The file name never contains a supplied path. */
#include "asset_base64.h"
enum { WALL_LIMIT=96*1024 };
const char *desk_wall_id(const cJSON *settings){
    return dj_str(dj_get(settings,"appearance"),"wallpaper","");
}
static int wall_path(const Desk *d,const DeskCard *owner,int slot,char *path){
    if(!d->state_dir[0]||slot<0||slot>1)return 0;
    if(owner&&(!owner->builtin||!desk_id_valid(owner->id)))return 0;
    int n=owner?snprintf(path,DESK_PATH,"%s/card-wall-%s-%d.jpg",d->state_dir,owner->id,slot):
                snprintf(path,DESK_PATH,"%s/wallpaper-%d.jpg",d->state_dir,slot);
    return n>0&&n<DESK_PATH;
}
static void wall_digest(const unsigned char *bytes,size_t n,char out[65]){
    DscSha256 hash;unsigned char digest[32];
    dsc_sha_init(&hash);dsc_sha_update(&hash,bytes,n);dsc_sha_final(&hash,digest);dsc_sha_hex(digest,out);
}
static unsigned char *wall_find(const Desk *d,const DeskCard *owner,const char *id,size_t *length,int *found){
    char path[DESK_PATH],digest[65];*found=-1;*length=0;
    if(!id||strlen(id)!=64)return NULL;
    for(int i=0;i<2;i++){
        if(!wall_path(d,owner,i,path))continue;
        FILE *fp=fopen(path,"rb");if(!fp)continue;
        long n=0;
        if(fseek(fp,0,SEEK_END)||(n=ftell(fp))<46||n>WALL_LIMIT||fseek(fp,0,SEEK_SET)){fclose(fp);continue;}
        unsigned char *bytes=malloc((size_t)n);
        int ok=bytes&&fread(bytes,1,(size_t)n,fp)==(size_t)n;fclose(fp);
        if(ok){
            wall_digest(bytes,(size_t)n,digest);
            if(!strcmp(id,digest)){*length=(size_t)n;*found=i;return bytes;}
        }
        free(bytes);
    }
    return NULL;
}
unsigned char *desk_wall_load(const Desk *d,const char *id,size_t *length){
    int slot;return wall_find(d,NULL,id,length,&slot);
}
static int owner_slot(const Desk *d,const DeskCard *owner,const char *id){
    size_t n;int slot;free(wall_find(d,owner,id,&n,&slot));return slot;
}
static void owner_prune(Desk *d,const DeskCard *owner,int keep){
    char path[DESK_PATH];
    for(int i=0;i<2;i++)if(i!=keep&&wall_path(d,owner,i,path))remove(path);
}
int desk_wall_slot(const Desk *d,const char *id){return owner_slot(d,NULL,id);}
void desk_wall_prune(Desk *d,int keep){owner_prune(d,NULL,keep);}
static const char *photo_digest(const DeskCard *c){return dj_str(c->settings,"dscBackground","");}
unsigned char *desk_card_photo(Desk *d,const char *name,const char *id,size_t *n){
    DeskCard *c=desk_find(d,name);int slot;*n=0;
    if(!c||!c->builtin||!id||strcmp(photo_digest(c),id))return NULL;
    return wall_find(d,c,id,n,&slot);
}
static cJSON *wall_exchange(Desk *d,const DeskCard *owner,const cJSON *body,int *status,char *error){
    const char *active=owner?photo_digest(owner):desk_wall_id(d->settings);
    *status=400;size_t n=0;
    if(!body){
        cJSON *result=cJSON_CreateObject();
        int slot;unsigned char *bytes=wall_find(d,owner,active,&n,&slot);
        char *encoded=bytes?desk_encode64(bytes,n):NULL;free(bytes);
        cJSON_AddStringToObject(result,"id",active);
        if(encoded)cJSON_AddStringToObject(result,"jpeg",encoded);
        free(encoded);*status=200;return result;
    }
    const char *data=dj_str(body,"jpeg",NULL),*expected=dj_str(body,"sha256",NULL);
    unsigned char *bytes=desk_decode64(data,&n,46,WALL_LIMIT);
    if(!bytes||bytes[0]!=0xff||bytes[1]!=0xd8||bytes[n-2]!=0xff||bytes[n-1]!=0xd9){
        free(bytes);snprintf(error,DESK_ERR,"请使用不超过 96 KB 的 JPEG");return NULL;
    }
    char id[65];wall_digest(bytes,n,id);
    if(!expected||strcmp(expected,id)){
        free(bytes);snprintf(error,DESK_ERR,"图片校验失败，请重新选择");return NULL;
    }
    if(owner_slot(d,owner,id)<0){
        uint16_t *sample=desk_cover_decode(bytes,n,8,6);
        if(!sample){free(bytes);snprintf(error,DESK_ERR,"背景图片无法解码或尺寸过大");return NULL;}
        free(sample);
        int slot=owner_slot(d,owner,active)==0?1:0;char path[DESK_PATH];
        if(!wall_path(d,owner,slot,path)||!desk_write_bytes_atomic(path,bytes,n,error)||owner_slot(d,owner,id)!=slot){
            free(bytes);*status=500;snprintf(error,DESK_ERR,"图片保存失败，请检查可用空间");return NULL;
        }
    }
    free(bytes);cJSON *result=cJSON_CreateObject();cJSON_AddStringToObject(result,"id",id);
    cJSON_AddNumberToObject(result,"bytes",(double)n);*status=200;return result;
}

cJSON *desk_wall_exchange(Desk *d,const cJSON *body,int *status,char *error){
    return wall_exchange(d,NULL,body,status,error);
}
cJSON *desk_card_wall_exchange(Desk *d,const char *name,const cJSON *body,int *status,char *error){
    DeskCard *card=desk_find(d,name);const cJSON *it;
    if(card&&card->builtin)cJSON_ArrayForEach(it,dj_get(card->manifest,"settings")){
        if(!strcmp(dj_str(it,"key",""),"dscBackground")&&!strcmp(dj_str(it,"type",""),"string"))
            return wall_exchange(d,card,body,status,error);
    }
    *status=404;snprintf(error,DESK_ERR,"这张卡片不支持背景图");return NULL;
}
/* Only the host attaches image references; Lua never sees file names. */
void desk_card_decorate(const DeskCard *card,cJSON *node){
    if(!node)return;
    if(dj_get(node,"cardPhoto"))cJSON_DeleteItemFromObjectCaseSensitive(node,"cardPhoto");
    if(!card||!card->builtin)return;
    const char *id=photo_digest(card);
    if(strlen(id)!=64||strspn(id,"0123456789abcdef")!=64)return;
    dj_set(node,"cardOwner",cJSON_CreateString(card->id));
    dj_set(node,"cardPhoto",cJSON_CreateString(id));
    dj_set(node,"cardShade",cJSON_CreateNumber(fmax(30,fmin(90,dj_num(card->settings,"dscShade",64)))));
}
