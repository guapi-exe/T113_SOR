/* Paired management only. Never accept a path, a save upload, or an executable
 * core. The state directory owns a single invisible staging file, not a ROM buffer. */
#ifdef _WIN32
#include <io.h>
#else
#include <sys/statvfs.h>
#endif
#define PK_BLOCK (128u*1024u)
#define PK_ARCHIVE_MAX 1080
static const char pk_hex[]="0123456789abcdef";
static struct {
    char name[256],hash[65],root[DESK_PATH];
    size_t length,received;DscSha256 digest;uint64_t deadline;
} pk_upload;
static int pk_directory(Desk *d,const char *dir,char *root){
    if(snprintf(root,DESK_PATH,"%s/%s",d->state_dir,dir)>=DESK_PATH-270||!desk_mkdir(root))return 0;
#ifdef _WIN32
    DWORD flags=GetFileAttributesA(root);
    return flags!=INVALID_FILE_ATTRIBUTES&&(flags&FILE_ATTRIBUTE_DIRECTORY)&&!(flags&FILE_ATTRIBUTE_REPARSE_POINT);
#else
    struct stat st;return !lstat(root,&st)&&S_ISDIR(st.st_mode);
#endif
}
static int pk_storage(const char *root,size_t bytes){
#ifdef _WIN32
    ULARGE_INTEGER left;if(!GetDiskFreeSpaceExA(root,&left,NULL,NULL))return 0;
    return left.QuadPart>=bytes+1024*1024;
#else
    struct statvfs st;
    return !statvfs(root,&st)&&(uint64_t)st.f_bavail*st.f_frsize>=bytes+1024*1024;
#endif
}
static int pk_save_name(const char *s){
    if(!strcmp(s,"library.json")||!strcmp(s,"controls.json"))return 1;
    if(!strncmp(s,"pad-",4)&&s[4]>='1'&&s[4]<='6'&&s[5]=='-'&&strspn(s+6,pk_hex)==8)
        return !strcmp(s+14,".json")||(s[14]=='-'&&strspn(s+15,pk_hex)==64&&!strcmp(s+79,".json"));
    if(strspn(s,pk_hex)!=64)return 0;
    return !strcmp(s+64,".sav")||!strcmp(s+64,".auto1.dss")||!strcmp(s+64,".auto2.dss")||!strcmp(s+64,".1.dss")||!strcmp(s+64,".2.dss")||!strcmp(s+64,".3.dss");
}
static int pk_name_type(const char *name){
    size_t len=strlen(name);if(len<4||len>238||strpbrk(name,":/\\*?\"<>|")||name[0]=='.'||name[0]==' ')return 0;
    const char *suffix=strrchr(name,'.');if(!suffix||suffix==name||suffix[-1]==' ')return 0;
    char stem[256];size_t n=(size_t)(suffix-name);memcpy(stem,name,n);strcpy(stem+n,".gb");
    if(!game_name(stem))return 0;
    if(game_name(name))return 1;
    if(!strcasecmp(suffix,".png")||!strcasecmp(suffix,".jpg")||!strcasecmp(suffix,".jpeg"))return 2;
    if(!strcasecmp(suffix,".cht"))return 3;
    return 0;
}
static int pk_file_row(cJSON *rows,const char *root,const char *name,int saves){
    if(saves?!pk_save_name(name):!pk_name_type(name))return 1;
    char path[DESK_PATH];snprintf(path,sizeof path,"%s/%s",root,name);FILE *f=regular(path);if(!f)return 1;
    long length=fseek(f,0,SEEK_END)?-1:ftell(f);fclose(f);if(length<1)return 1;
    if(cJSON_GetArraySize(rows)>=PK_ARCHIVE_MAX)return 0;
    cJSON *file=cJSON_CreateObject();if(!file)return 0;
    cJSON_AddItemToArray(rows,file);cJSON_AddStringToObject(file,"name",name);cJSON_AddNumberToObject(file,"size",length);return 1;
}
static int pk_files(cJSON *rows,const char *root,int saves){
    int ok=1;
#ifdef _WIN32
    wchar_t glob[DESK_PATH];WIN32_FIND_DATAW item;
    if(!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,root,-1,glob,DESK_PATH-3))return 0;
    wcscat(glob,L"/*");HANDLE h=FindFirstFileW(glob,&item);if(h==INVALID_HANDLE_VALUE)return GetLastError()==ERROR_FILE_NOT_FOUND;
    do{
        char name[256];if(item.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))continue;
        if(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,item.cFileName,-1,name,sizeof name,NULL,NULL))ok=pk_file_row(rows,root,name,saves);
    }while(ok&&FindNextFileW(h,&item));FindClose(h);
#else
    int fd=open(root,O_DIRECTORY|O_RDONLY|O_NOFOLLOW|O_CLOEXEC);if(fd<0)return 0;
    DIR *dir=fdopendir(fd);if(!dir){close(fd);return 0;}
    struct dirent *e;while(ok&&(e=readdir(dir)))ok=pk_file_row(rows,root,e->d_name,saves);closedir(dir);
#endif
    return ok;
}
static cJSON *pk_fail(int *status,int code,const char *msg){
    *status=code;cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"error",msg);return v;
}
static cJSON *pk_backup(const char *path,size_t offset,size_t size,int *status){
    FILE *f=regular(path);if(!f)return pk_fail(status,404,"存档不存在");
    size_t n=size-offset;if(n>PK_BLOCK)n=PK_BLOCK;
    char *data=malloc(2*n+1);uint8_t *block=malloc(PK_BLOCK);int ok=0;char sum[65]="";
    if(!data||!block||size>4u*1024*1024||fseek(f,0,SEEK_END)||ftell(f)!=(long)size)goto done;
    if(!offset){
        DscSha256 sha;dsc_sha_init(&sha);unsigned char raw[32];rewind(f);
        for(size_t left=size;left;){size_t k=left>PK_BLOCK?PK_BLOCK:left;if(fread(block,1,k,f)!=k)goto done;dsc_sha_update(&sha,block,k);left-=k;}
        dsc_sha_final(&sha,raw);dsc_sha_hex(raw,sum);
    }
    if(fseek(f,(long)offset,SEEK_SET)||fread(block,1,n,f)!=n)goto done;
    for(size_t i=0;i<n;i++){data[2*i]=pk_hex[block[i]>>4];data[2*i+1]=pk_hex[block[i]&15];}
    data[2*n]=0;ok=1;
done:free(block);fclose(f);
    if(!ok){free(data);return pk_fail(status,409,"存档已变更，请刷新后重试");}
    cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"data",data);free(data);
    if(*sum)cJSON_AddStringToObject(v,"sha256",sum);
    return v;
}
static void pk_transfer_discard(void){
    if(*pk_upload.root){char temp[DESK_PATH];snprintf(temp,sizeof temp,"%s/.pocket-incoming",pk_upload.root);remove(temp);}
    memset(&pk_upload,0,sizeof pk_upload);
}
int desk_pocket_upload_busy(void){return *pk_upload.root!=0;}
void desk_pocket_transfer_poll(uint64_t now){if(pk_upload.deadline&&now>=pk_upload.deadline)pk_transfer_discard();}
static FILE *pk_stage(const char *temp,int first){
#ifdef _WIN32
    DWORD flags=GetFileAttributesA(temp);
    if(flags!=INVALID_FILE_ATTRIBUTES&&(flags&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))return NULL;
    return fopen(temp,first?"wb":"ab");
#else
    int fd=open(temp,O_WRONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK|(first?O_CREAT|O_EXCL:O_APPEND),0600);
    if(fd<0)return NULL;
    struct stat st;if(fstat(fd,&st)||st.st_nlink!=1||!S_ISREG(st.st_mode)){close(fd);return NULL;}
    FILE *f=fdopen(fd,first?"wb":"ab");if(!f)close(fd);return f;
#endif
}
static int pk_publish(const char *root,const char *temp,const char *path){
#ifdef _WIN32
    wchar_t a[DESK_PATH],b[DESK_PATH];
    return MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,temp,-1,a,DESK_PATH)&&
        MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,b,DESK_PATH)&&
        MoveFileExW(a,b,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH);
#else
    if(rename(temp,path))return 0;
    int fd=open(root,O_DIRECTORY|O_RDONLY|O_CLOEXEC);if(fd>=0){fsync(fd);close(fd);}return 1;
#endif
}
static int pk_upload_valid(const char *temp,int type,size_t size,const char *name){
    FILE *f=regular(temp);if(!f)return 0;
    if(type==2){
        uint8_t *bytes=malloc(size);uint16_t *image=NULL;
        if(read_all(f,bytes,size))image=desk_cover_decode(bytes,size,4,4);
        free(bytes);int ok=image!=NULL;free(image);return ok;
    }
    if(type==3){fclose(f);return 1;}
    uint8_t hdr[336];size_t n=fread(hdr,1,sizeof hdr,f);fclose(f);
    PocketPlatform kind=file_type(name);
    if(kind==PK_NES)return n>=16&&!memcmp(hdr,"NES\x1a",4)&&hdr[4]&&size==16u+hdr[4]*16384u+hdr[5]*8192u;
    if(kind==PK_GBA){
        if(n<0xc8||hdr[0xb2]!=0x96||(size&3))return 0;
        unsigned sum=0x19;for(int i=0xa0;i<=0xbd;i++)sum+=hdr[i];return !(sum&255);
    }
    if(n<0x150||hdr[0x148]>8||size!=(32768u<<hdr[0x148]))return 0;
    unsigned sum=0;for(int i=0x134;i<=0x14c;i++)sum-=hdr[i]+1;
    return (sum&255)==hdr[0x14d];
}
static cJSON *pk_import(Desk *d,const char *root,const char *name,size_t size,size_t offset,const cJSON *body,int *status){
    const char *sum=dj_str(body,"sha256",""),*hex=dj_str(body,"data","");size_t n=strlen(hex);
    int type=pk_name_type(name);char temp[DESK_PATH],path[DESK_PATH];
    size_t limit=type==3?8192:type==2?1048576:file_type(name)==PK_GBA?POCKET_GBA_MAX:POCKET_ROM_MAX;
    if(!type||size>limit||strlen(sum)!=64||strspn(sum,pk_hex)!=64||!n||(n&1)||n>2*PK_BLOCK||
        strspn(hex,pk_hex)!=n||offset+n/2>size)return pk_fail(status,400,"导入参数无效");
    snprintf(temp,sizeof temp,"%s/.pocket-incoming",root);snprintf(path,sizeof path,"%s/%s",root,name);
    if(!offset){
        FILE *prior=regular(path);if(prior){fclose(prior);if(!dj_bool(body,"replace",0))return pk_fail(status,409,"存在同名文件");}
        pk_transfer_discard();remove(temp);
        if(!pk_storage(root,size))return pk_fail(status,507,"设备剩余空间不足");
        strcpy(pk_upload.name,name);strcpy(pk_upload.root,root);strcpy(pk_upload.hash,sum);
        pk_upload.length=size;dsc_sha_init(&pk_upload.digest);
    }
    if(offset!=pk_upload.received||pk_upload.length!=size||strcmp(root,pk_upload.root)||strcmp(name,pk_upload.name)||strcmp(sum,pk_upload.hash))
        return pk_fail(status,409,"传输已中断，请重新导入");
    uint8_t *block=malloc(n/2);if(!block){pk_transfer_discard();return pk_fail(status,503,"内存不足");}
    for(size_t i=0;i<n/2;i++)block[i]=(uint8_t)(((strchr(pk_hex,hex[i*2])-pk_hex)<<4)|(strchr(pk_hex,hex[i*2+1])-pk_hex));
    FILE *f=pk_stage(temp,!offset);int ok=f&&fwrite(block,1,n/2,f)==n/2&&!fflush(f);
    int last=offset+n/2==size;
    if(ok&&last){
#ifdef _WIN32
        ok=_commit(_fileno(f))==0;
#else
        ok=fsync(fileno(f))==0;
#endif
    }
    if(f&&fclose(f))ok=0;
    if(ok)dsc_sha_update(&pk_upload.digest,block,n/2);
    free(block);
    if(!ok){pk_transfer_discard();return pk_fail(status,507,"无法写入设备");}
    pk_upload.received+=n/2;pk_upload.deadline=desk_millis()+60000;
    if(last){
        unsigned char raw[32];char digest[65];dsc_sha_final(&pk_upload.digest,raw);dsc_sha_hex(raw,digest);
        if(strcmp(sum,digest)||!pk_upload_valid(temp,type,size,name)){
            pk_transfer_discard();return pk_fail(status,422,"文件校验失败，原文件未更改");
        }
        if(!pk_publish(root,temp,path)){pk_transfer_discard();return pk_fail(status,500,"文件保存失败");}
        memset(&pk_upload,0,sizeof pk_upload);
        if(d->pocket)d->pocket->rescan_pending=1;
        if(d->pocket&&!d->pocket->core&&!d->pocket->panel&&!d->pocket->filter_open){
            char why[DESK_ERR];d->pocket->pressed=0;scan(d);desk_render(d,why);
        }
    }
    cJSON *v=cJSON_CreateObject();cJSON_AddNumberToObject(v,"received",offset+n/2);cJSON_AddBoolToObject(v,"complete",last);return v;
}
cJSON *desk_pocket_transfer(Desk *d,const cJSON *body,int *status){
    char roms[DESK_PATH],saves[DESK_PATH];*status=200;
    if(!pk_directory(d,"roms",roms)||!pk_directory(d,"pocket",saves))return pk_fail(status,500,"游戏目录不可用");
    if(!body){
        cJSON *v=cJSON_CreateObject(),*files=cJSON_AddArrayToObject(v,"files"),*backups=cJSON_AddArrayToObject(v,"saves");
        if(!files||!backups||!pk_files(files,roms,0)||!pk_files(backups,saves,1)){
            cJSON_Delete(v);return pk_fail(status,503,"无法完整读取游戏清单");
        }
        cJSON_AddBoolToObject(v,"playing",desk_pocket_playing(d));return v;
    }
    const char *action=dj_str(body,"action",""),*name=dj_str(body,"name","");
    double n=dj_num(body,"size",-1),offset=dj_num(body,"offset",-1);
    if(n<1||n>POCKET_GBA_MAX||offset<0||offset>=n||n!=floor(n)||offset!=floor(offset))return pk_fail(status,400,"无效文件范围");
    if(!strcmp(action,"import"))return pk_import(d,roms,name,(size_t)n,(size_t)offset,body,status);
    if(!strcmp(action,"backup")&&pk_save_name(name)){
        if(desk_pocket_playing(d))return pk_fail(status,409,"请先暂停游戏");
        char path[DESK_PATH];snprintf(path,sizeof path,"%s/%s",saves,name);return pk_backup(path,(size_t)offset,(size_t)n,status);
    }
    return pk_fail(status,400,"操作不支持");
}
