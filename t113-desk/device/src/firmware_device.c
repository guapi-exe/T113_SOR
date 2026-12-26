#define _GNU_SOURCE
#include "firmware_device.h"
#include "update_sha256.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <direct.h>
#include <sys/stat.h>
#define fw_read _read
#define fw_seek _lseeki64
#else
#include <dirent.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/vfs.h>
#endif
#define fw_read read
#define fw_seek lseek
#endif

static int fail(char *error,const char *message){if(error&&error!=message)snprintf(error,FW_ERROR_BYTES,"%s",message);return 0;}
static const cJSON *get(const cJSON *o,const char *key){return cJSON_GetObjectItemCaseSensitive(o,key);}
static const char *str(const cJSON *o,const char *key){const cJSON *v=get(o,key);return cJSON_IsString(v)&&v->valuestring?v->valuestring:"";}
static int natural(const cJSON *o,const char *key,uint64_t limit,uint64_t *out){const cJSON *v=get(o,key);if(!cJSON_IsNumber(v)||!isfinite(v->valuedouble)||v->valuedouble<0||v->valuedouble>(double)limit||floor(v->valuedouble)!=v->valuedouble)return 0;*out=(uint64_t)v->valuedouble;return 1;}
static int lower_hex(const char *s,size_t n){size_t i;if(!s||strlen(s)!=n)return 0;for(i=0;i<n;i++)if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')))return 0;return 1;}
int fw_id_valid(const char *s){return lower_hex(s,32);}
int fw_version_valid(const char *s){size_t i,n=s?strlen(s):0;if(!n||n>48||!strcmp(s,".")||!strcmp(s,".."))return 0;for(i=0;i<n;i++)if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='z')||(s[i]>='A'&&s[i]<='Z')||strchr("._+-",s[i])))return 0;return 1;}
int fw_path_valid(const char *path){
    const char *end;size_t n,i;if(!path)return 0;if(!strcmp(path,"bin/t113-desk"))return 1;
    if(strncmp(path,"cards/",6))return 0;path+=6;end=strchr(path,'/');if(!end)return 0;n=(size_t)(end-path);
    if(n<2||n>48||path[0]<'a'||path[0]>'z')return 0;
    for(i=1;i<n;i++)if(!((path[i]>='a'&&path[i]<='z')||(path[i]>='0'&&path[i]<='9')||path[i]=='-'))return 0;
    return !strcmp(end,"/card.lua")||!strcmp(end,"/manifest.json");
}
int fw_join(char out[FW_PATH_BYTES],const char *base,const char *relative){int n;if(!base||!relative)return 0;n=snprintf(out,FW_PATH_BYTES,"%s/%s",base,relative);return n>0&&n<FW_PATH_BYTES;}
static int component_valid(const char *s){return *s&&strcmp(s,".")&&strcmp(s,"..")&&!strchr(s,'/')&&!strchr(s,'\\')&&!strchr(s,':');}
#ifndef _WIN32
static int parent_open(const char *absolute,char leaf[FW_PATH_BYTES],char *error){
    char copy[FW_PATH_BYTES],*p,*slash;int fd,next;
    if(!absolute||absolute[0]!='/'||strlen(absolute)>=sizeof(copy)||strstr(absolute,"//")){fail(error,"Expected a strict absolute path");return -1;}
    strcpy(copy,absolute+1);fd=open("/",O_RDONLY|O_DIRECTORY|O_CLOEXEC);if(fd<0)return -1;p=copy;
    while((slash=strchr(p,'/'))){*slash=0;if(!component_valid(p)){close(fd);fail(error,"Invalid path component");return -1;}next=openat(fd,p,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);close(fd);if(next<0){fail(error,"Directory missing or symbolic link rejected");return -1;}fd=next;p=slash+1;}
    if(!component_valid(p)){close(fd);fail(error,"Invalid path leaf");return -1;}strcpy(leaf,p);return fd;
}
static int directory_fd(const char *path,char *error){char leaf[FW_PATH_BYTES];int parent=parent_open(path,leaf,error),fd;if(parent<0)return -1;fd=openat(parent,leaf,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);close(parent);if(fd<0)fail(error,"Directory missing or symbolic link rejected");return fd;}
#else
static int win_safe_path(const char *path,int allow_missing,char *error){
    char copy[FW_PATH_BYTES];size_t i,n;DWORD attrs;
    if(!path||strlen(path)>=sizeof(copy)||!(path[0]&&path[1]==':'&&(path[2]=='/'||path[2]=='\\')))return fail(error,"Expected a local absolute simulator path");
    strcpy(copy,path);n=strlen(copy);
    for(i=3;i<=n;i++)if(!copy[i]||copy[i]=='/'||copy[i]=='\\'){
        char saved=copy[i];copy[i]=0;attrs=GetFileAttributesA(copy);copy[i]=saved;
        if(attrs==INVALID_FILE_ATTRIBUTES){if(i==n&&allow_missing&&GetLastError()==ERROR_FILE_NOT_FOUND)return 1;return fail(error,"Path does not exist");}
        if(attrs&FILE_ATTRIBUTE_REPARSE_POINT)return fail(error,"Reparse points are not allowed in update paths");
        if(i<n&&!(attrs&FILE_ATTRIBUTE_DIRECTORY))return fail(error,"Update parent is not a directory");
    }return 1;
}
#endif
int fw_absolute_directory(const char *path,char result[FW_PATH_BYTES],char *error){
#ifdef _WIN32
    char absolute[FW_PATH_BYTES];DWORD n=GetFullPathNameA(path,FW_PATH_BYTES,absolute,NULL);size_t i;
    if(!n||n>=FW_PATH_BYTES||!win_safe_path(absolute,0,error))return fail(error,"Invalid state directory");
    for(i=0;i<n;i++)if(absolute[i]=='\\')absolute[i]='/';if(n>3&&absolute[n-1]=='/')absolute[--n]=0;strcpy(result,absolute);return 1;
#else
    char absolute[FW_PATH_BYTES],cwd[FW_PATH_BYTES];int fd;
    if(!path||!*path)return fail(error,"Empty state directory");
    if(*path=='/'){if(strlen(path)>=sizeof(absolute))return fail(error,"State path too long");strcpy(absolute,path);}
    else{if(!getcwd(cwd,sizeof(cwd))||!fw_join(absolute,cwd,path))return fail(error,"State path too long");}
    {size_t n=strlen(absolute);if(n>1&&absolute[n-1]=='/')absolute[n-1]=0;}
    fd=directory_fd(absolute,error);if(fd<0)return 0;close(fd);strcpy(result,absolute);return 1;
#endif
}
int fw_directory(const char *absolute,int create,int private_directory,char *error){
#ifdef _WIN32
    char copy[FW_PATH_BYTES];size_t i,n;if(!absolute||strlen(absolute)>=sizeof(copy))return fail(error,"Directory path too long");strcpy(copy,absolute);n=strlen(copy);
    for(i=3;i<=n;i++)if(!copy[i]||copy[i]=='/'){char save=copy[i];copy[i]=0;if(create&&!CreateDirectoryA(copy,NULL)&&GetLastError()!=ERROR_ALREADY_EXISTS){copy[i]=save;return fail(error,"Cannot create update directory");}if(!win_safe_path(copy,0,error)){copy[i]=save;return 0;}copy[i]=save;}
    (void)private_directory;return 1;
#else
    char leaf[FW_PATH_BYTES];int parent=parent_open(absolute,leaf,error),fd;struct stat st;
    if(parent<0)return 0;
    if(create){int made=mkdirat(parent,leaf,private_directory?0700:0755);if(made&&errno!=EEXIST){close(parent);return fail(error,"Cannot create update directory");}if(!made&&fsync(parent)){close(parent);return fail(error,"Cannot persist update directory entry");}}
    fd=openat(parent,leaf,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);close(parent);
    if(fd<0)return fail(error,"Directory missing or symlink rejected");
    if(fstat(fd,&st)||(private_directory&&(st.st_uid!=geteuid()||(st.st_mode&0077)))){close(fd);return fail(error,"Update directory must be private and owned by runtime");}
    close(fd);return 1;
#endif
}
int fw_open_regular(const char *absolute,int writing,int exclusive,int private_file,char *error){
#ifdef _WIN32
    HANDLE h;BY_HANDLE_FILE_INFORMATION info;int fd;
    if(!win_safe_path(absolute,writing,error))return -1;
    h=CreateFileA(absolute,writing?(GENERIC_READ|GENERIC_WRITE):GENERIC_READ,FILE_SHARE_READ,NULL,exclusive?CREATE_NEW:writing?OPEN_ALWAYS:OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);
    if(h==INVALID_HANDLE_VALUE){fail(error,"Cannot open update file");return -1;}
    if(!GetFileInformationByHandle(h,&info)||(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))||GetFileType(h)!=FILE_TYPE_DISK){CloseHandle(h);fail(error,"Update file is not a regular file");return -1;}
    fd=_open_osfhandle((intptr_t)h,_O_BINARY|(writing?_O_RDWR:_O_RDONLY));if(fd<0)CloseHandle(h);(void)private_file;return fd;
#else
    char leaf[FW_PATH_BYTES];int parent=parent_open(absolute,leaf,error),fd;struct stat st;if(parent<0)return -1;
    fd=openat(parent,leaf,(writing?O_RDWR|O_CREAT:O_RDONLY)|O_NOFOLLOW|O_CLOEXEC|(exclusive?O_EXCL:0),0600);close(parent);
    if(fd<0){fail(error,"Cannot open regular update file");return -1;}
    if(fstat(fd,&st)||!S_ISREG(st.st_mode)||(private_file&&(st.st_uid!=geteuid()||(st.st_mode&0077)||st.st_nlink!=1))){close(fd);fail(error,"Private update file is unsafe or linked");return -1;}return fd;
#endif
}
int fw_close_file(int fd){
#ifdef _WIN32
    return _close(fd)==0;
#else
    return close(fd)==0;
#endif
}
int fw_sync_file(int fd){
#ifdef _WIN32
    return _commit(fd)==0;
#else
    return fsync(fd)==0;
#endif
}
int fw_write_all(int fd,const void *data,size_t bytes){const unsigned char *p=data;while(bytes){
#ifdef _WIN32
    int n=_write(fd,p,(unsigned)bytes);
#else
    ssize_t n=write(fd,p,bytes);
#endif
    if(n<0&&errno==EINTR)continue;if(n<=0)return 0;p+=n;bytes-=(size_t)n;}return 1;
}
int fw_regular_size(const char *absolute,uint64_t *size,int allow_missing,char *error){
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA info;if(!win_safe_path(absolute,allow_missing,error))return 0;
    if(!GetFileAttributesExA(absolute,GetFileExInfoStandard,&info)){if(allow_missing&&GetLastError()==ERROR_FILE_NOT_FOUND){*size=0;return 2;}return fail(error,"Cannot stat update file");}
    if(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))return fail(error,"Regular file required");*size=((uint64_t)info.nFileSizeHigh<<32)|info.nFileSizeLow;return 1;
#else
    char leaf[FW_PATH_BYTES];int parent=parent_open(absolute,leaf,error),rc;struct stat st;if(parent<0)return 0;rc=fstatat(parent,leaf,&st,AT_SYMLINK_NOFOLLOW);close(parent);
    if(rc){if(allow_missing&&errno==ENOENT){*size=0;return 2;}return fail(error,"Cannot stat update target");}
    if(!S_ISREG(st.st_mode)||st.st_size<0)return fail(error,"Non-regular target or symbolic link rejected");*size=(uint64_t)st.st_size;return 1;
#endif
}
int fw_safe_remove(const char *absolute,char *error){uint64_t size;int kind=fw_regular_size(absolute,&size,1,error);if(kind==2)return 1;if(!kind)return 0;
#ifdef _WIN32
    return DeleteFileA(absolute)?1:fail(error,"Cannot remove update file");
#else
    char leaf[FW_PATH_BYTES];int parent=parent_open(absolute,leaf,error),ok;if(parent<0)return 0;ok=!unlinkat(parent,leaf,0)&&!fsync(parent);close(parent);return ok?1:fail(error,"Cannot remove update file");
#endif
}
int fw_safe_rename(const char *source,const char *target,char *error){uint64_t bytes;if(!fw_regular_size(source,&bytes,0,error)||!fw_regular_size(target,&bytes,1,error))return 0;
#ifdef _WIN32
    return MoveFileExA(source,target,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)?1:fail(error,"Atomic update rename failed");
#else
    char a[FW_PATH_BYTES],b[FW_PATH_BYTES];int fa=parent_open(source,a,error),fb=parent_open(target,b,error),ok=0;if(fa>=0&&fb>=0)ok=!renameat(fa,a,fb,b)&&!fsync(fb);if(fa>=0)close(fa);if(fb>=0)close(fb);return ok?1:fail(error,"Atomic update rename failed");
#endif
}
int fw_atomic_json(const char *directory,const char *name,const cJSON *value,char *error){
    char destination[FW_PATH_BYTES],temporary[FW_PATH_BYTES],leaf[128],*text;int fd,ok;
    if(!component_valid(name)||strlen(name)>80||!fw_join(destination,directory,name))return fail(error,"Unsafe metadata name");
    snprintf(leaf,sizeof(leaf),".%s.new",name);if(!fw_join(temporary,directory,leaf))return fail(error,"Metadata path too long");
    /* O_EXCL keeps an unexpected pre-existing scratch file from being opened.
     * Only a verified private regular leftover is removed under our lock. */
    {uint64_t size;int kind=fw_regular_size(temporary,&size,1,error);if(!kind)return 0;if(kind==1){int old=fw_open_regular(temporary,0,0,1,error);if(old<0)return 0;fw_close_file(old);if(!fw_safe_remove(temporary,error))return 0;}}
    text=cJSON_PrintUnformatted(value);if(!text)return fail(error,"Cannot serialize metadata");fd=fw_open_regular(temporary,1,1,1,error);if(fd<0){free(text);return 0;}ok=fw_write_all(fd,text,strlen(text))&&fw_sync_file(fd);if(!fw_close_file(fd))ok=0;free(text);if(!ok)return fail(error,"Cannot persist update metadata");return fw_safe_rename(temporary,destination,error);
}
cJSON *fw_read_json(const char *absolute,size_t limit,char *error){
    int fd;uint64_t size;char *text;cJSON *value;size_t used=0;
    fd=fw_open_regular(absolute,0,0,1,error);if(fd<0)return NULL;
#ifdef _WIN32
    {struct _stat64 info;if(_fstat64(fd,&info)||info.st_size<0){fw_close_file(fd);return NULL;}size=(uint64_t)info.st_size;}
#else
    {struct stat info;if(fstat(fd,&info)||info.st_size<0){fw_close_file(fd);return NULL;}size=(uint64_t)info.st_size;}
#endif
    if(!size||size>limit){fw_close_file(fd);fail(error,"Metadata length exceeds its limit");return NULL;}
    text=malloc((size_t)size+1);if(!text){fw_close_file(fd);return NULL;}
    while(used<(size_t)size){size_t remaining=(size_t)size-used;unsigned request=(unsigned)(remaining>8192?8192:remaining);int n=(int)fw_read(fd,text+used,request);if(n<0&&errno==EINTR)continue;if(n<=0)break;used+=(size_t)n;}fw_close_file(fd);text[used]=0;
    if(used!=(size_t)size||memchr(text,0,used)){free(text);fail(error,"Invalid metadata file");return NULL;}
    value=cJSON_ParseWithOpts(text,NULL,1);free(text);if(!value)fail(error,"Invalid JSON metadata");return value;
}
#ifdef DSC_STABLE_OTA
/* Release images use canonical numeric triples. Do not accept a signed older
 * version as an upgrade, or infer ordering from lexical comparison. */
static int stable_version(const char *s,uint64_t *value){
    uint64_t v=0;
    for(int i=0;i<3;i++){
        const char *start=s;unsigned part=0;
        while(*s>='0'&&*s<='9'){
            if(s-start>=6)return 0;
            part=part*10+(unsigned)(*s++-'0');
        }
        if(s==start||(s-start>1&&*start=='0')||*s!=(i<2?'.':0))return 0;
        v=v*1000000+part;if(i<2)s++;
    }
    *value=v;return 1;
}
#endif
int fw_manifest_parse(const cJSON *body,FwManifest *m,char *error){
    const cJSON *files,*file;uint64_t n;unsigned i,j;int binary=0;memset(m,0,sizeof(*m));
    if(!cJSON_IsObject(body)||!fw_id_valid(str(body,"jobId"))||!fw_version_valid(str(body,"version"))||!fw_version_valid(str(body,"baseVersion")))return fail(error,"Invalid job ID or version");
    if(get(body,"targetModel")&&strcmp(str(body,"targetModel"),"t113-s3"))return fail(error,"Package model is not t113-s3");
    if(!natural(body,"archiveBytes",FW_MAX_BYTES,&m->archive_bytes)||!m->archive_bytes)return fail(error,"archiveBytes must be 1..8 MiB");
    files=get(body,"files");if(!cJSON_IsArray(files)||cJSON_GetArraySize(files)<1||cJSON_GetArraySize(files)>FW_MAX_FILES)return fail(error,"Package requires 1..64 files");
    snprintf(m->job_id,sizeof(m->job_id),"%s",str(body,"jobId"));snprintf(m->version,sizeof(m->version),"%s",str(body,"version"));snprintf(m->base_version,sizeof(m->base_version),"%s",str(body,"baseVersion"));
    i=0;for(file=files->child;file;file=file->next,i++){
        if(!fw_path_valid(str(file,"path"))||!lower_hex(str(file,"sha256"),64)||!natural(file,"bytes",FW_MAX_BYTES,&n)||!n||n>FW_MAX_BYTES-m->total_bytes)return fail(error,"Invalid file path, size or SHA-256 (maximum expanded size 8 MiB)");
        for(j=0;j<i;j++)if(!strcmp(m->files[j].path,str(file,"path")))return fail(error,"Duplicate package path");
        snprintf(m->files[i].path,sizeof(m->files[i].path),"%s",str(file,"path"));snprintf(m->files[i].sha256,sizeof(m->files[i].sha256),"%s",str(file,"sha256"));m->files[i].bytes=n;m->total_bytes+=n;if(!strcmp(m->files[i].path,"bin/t113-desk"))binary=1;
    }m->count=i;
#ifdef DSC_STABLE_OTA
    if(binary){uint64_t base,target;
        if(!stable_version(m->base_version,&base)||!stable_version(m->version,&target)||target<=base)
            return fail(error,"A newer stable core version is required");
    }
#endif
#ifdef DSC_PROTECTED_CORE
    if(binary&&(m->count!=1||!strcmp(m->version,m->base_version)))return fail(error,"Protected core requires a separate, versioned update");
#endif
    if(!binary&&strcmp(m->version,m->base_version))return fail(error,"A card-only package cannot change runtimeVersion");return 1;
}
cJSON *fw_manifest_json(const FwManifest *m){cJSON *v=cJSON_CreateObject(),*files=cJSON_AddArrayToObject(v,"files");unsigned i;cJSON_AddNumberToObject(v,"schemaVersion",1);cJSON_AddStringToObject(v,"jobId",m->job_id);cJSON_AddStringToObject(v,"targetModel","t113-s3");cJSON_AddStringToObject(v,"version",m->version);cJSON_AddStringToObject(v,"baseVersion",m->base_version);cJSON_AddStringToObject(v,"deviceId",m->device_id);cJSON_AddStringToObject(v,"root",m->root);cJSON_AddStringToObject(v,"stateRoot",m->state_root);cJSON_AddNumberToObject(v,"archiveBytes",(double)m->archive_bytes);cJSON_AddNumberToObject(v,"rollbackBytes",(double)m->rollback_bytes);for(i=0;i<m->count;i++){cJSON *file=cJSON_CreateObject();cJSON_AddStringToObject(file,"path",m->files[i].path);cJSON_AddNumberToObject(file,"bytes",(double)m->files[i].bytes);cJSON_AddStringToObject(file,"sha256",m->files[i].sha256);cJSON_AddItemToArray(files,file);}return v;}
int fw_manifest_load(const char *stage,FwManifest *m,char *error){
    char file[FW_PATH_BYTES],expected[FW_PATH_BYTES],updates[FW_PATH_BYTES];cJSON *v;int ok;
    if(!fw_directory(stage,0,1,error)||!fw_join(file,stage,"manifest.json"))return 0;v=fw_read_json(file,32768,error);if(!v)return 0;ok=fw_manifest_parse(v,m,error);
    if(ok){const char *root=str(v,"root"),*state=str(v,"stateRoot"),*id=str(v,"deviceId");if(strlen(root)>=sizeof(m->root)||strlen(state)>=sizeof(m->state_root)||strlen(id)<1||strlen(id)>80){ok=fail(error,"Invalid private manifest identity");}else{strcpy(m->root,root);strcpy(m->state_root,state);strcpy(m->device_id,id);strcpy(m->stage,stage);natural(v,"rollbackBytes",UINT64_MAX/2,&m->rollback_bytes);if(!fw_join(updates,state,"updates")||!fw_join(expected,updates,m->job_id)||strcmp(expected,stage))ok=fail(error,"Manifest stage location does not match its private state root");}}
    cJSON_Delete(v);return ok;
}
int fw_status_write(const FwManifest *m,const char *state,int progress,const char *message,char *error){cJSON *v=cJSON_CreateObject();int ok;if(progress<0)progress=0;if(progress>100)progress=100;cJSON_AddStringToObject(v,"jobId",m->job_id);cJSON_AddStringToObject(v,"state",state);cJSON_AddNumberToObject(v,"progress",progress);cJSON_AddStringToObject(v,"message",message);cJSON_AddStringToObject(v,"version",m->version);cJSON_AddNumberToObject(v,"updatedAtEpoch",(double)time(NULL));ok=fw_atomic_json(m->stage,"status.json",v,error);cJSON_Delete(v);return ok;}
cJSON *fw_status_read(const FwManifest *m,char *error){char path[FW_PATH_BYTES];cJSON *v;if(!fw_join(path,m->stage,"status.json"))return NULL;v=fw_read_json(path,8192,error);if(v&&strcmp(str(v,"jobId"),m->job_id)){cJSON_Delete(v);return NULL;}return v;}
static uint16_t le16(const unsigned char *p){return (uint16_t)(p[0]|(unsigned)p[1]<<8);}
static uint32_t le32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static int arm_elf(const unsigned char *header,size_t header_used,uint64_t expected,char *error){
    uint64_t end;if(header_used!=52||memcmp(header,"\177ELF",4)||header[4]!=1||header[5]!=1||header[6]!=1||(le16(header+16)!=2&&le16(header+16)!=3)||le16(header+18)!=40||le32(header+20)!=1||le16(header+40)!=52||le16(header+42)!=32||!le16(header+44)||le16(header+44)>128)return fail(error,"Runtime must be a little-endian ARM32 executable ELF");end=(uint64_t)le32(header+28)+(uint64_t)le16(header+42)*le16(header+44);if(le32(header+28)<52||end>expected)return fail(error,"Runtime ELF program table is outside the file");
    return 1;
}
int fw_file_hash(const char *path,uint64_t expected,char digest[65],int elf,char *error){
    unsigned char block[8192],header[52],raw[32];uint64_t total=0,size;DscSha256 hash;int fd,n;size_t header_used=0;
    {static int tested;if(!tested){tested=dsc_sha256_selftest()?1:-1;}if(tested<0)return fail(error,"SHA-256 self-test failed");}if(!fw_regular_size(path,&size,0,error)||size!=expected)return fail(error,"Staged file length does not match manifest");
    fd=fw_open_regular(path,0,0,0,error);if(fd<0)return 0;dsc_sha_init(&hash);
    while((n=(int)fw_read(fd,block,sizeof(block)))!=0){if(n<0){if(errno==EINTR)continue;fw_close_file(fd);return fail(error,"Cannot read staged file");}if((uint64_t)n>expected-total){fw_close_file(fd);return fail(error,"Staged file changed while verifying");}if(header_used<sizeof(header)){size_t copy=sizeof(header)-header_used;if(copy>(size_t)n)copy=(size_t)n;memcpy(header+header_used,block,copy);header_used+=copy;}dsc_sha_update(&hash,block,(size_t)n);total+=(unsigned)n;}
    fw_close_file(fd);if(total!=expected)return fail(error,"Staged file changed while verifying");dsc_sha_final(&hash,raw);dsc_sha_hex(raw,digest);
    if(elf)return arm_elf(header,header_used,expected,error);
    return 1;
}
#ifdef DSC_PROTECTED_CORE
#include "sealed_core.h"
#include <openssl/crypto.h>
static int read_private(const char *path,unsigned char *buf,size_t size,char *error){
    int fd=fw_open_regular(path,0,0,1,error);size_t cursor=0;unsigned char extra;
    if(fd<0)return 0;
    while(cursor<size){ssize_t n=read(fd,buf+cursor,size-cursor);if(n<0&&errno==EINTR)continue;
        if(n<=0)break;cursor+=(size_t)n;}
    int ok=cursor==size&&read(fd,&extra,1)==0;fw_close_file(fd);return ok;
}
static int provisioned_key(unsigned char key[32],char *error){
    if(!fw_directory("/etc/dsc",0,1,error)||!read_private("/etc/dsc/core.key",key,32,error))return 0;
    unsigned diff=0;for(int i=1;i<32;i++)diff|=key[i]^key[0];
    return diff!=0;
}
static int device_provisioned(void){
    unsigned char key[32];char error[FW_ERROR_BYTES];
    int present=provisioned_key(key,error);OPENSSL_cleanse(key,sizeof key);return present;
}
#ifdef __linux__
int fw_compact_core(const FwManifest *m){
    struct stat a,b;
    return m->count==1&&!strcmp(m->files[0].path,"bin/t113-desk")&&*m->root&&
           !stat(m->root,&a)&&!stat(m->state_root,&b)&&a.st_dev==b.st_dev;
}
int fw_link_backup(const char *source,const char *backup,char *error){
    char a[FW_PATH_BYTES],b[FW_PATH_BYTES];struct stat before,after;
    int from=parent_open(source,a,error),to=parent_open(backup,b,error),ok=0;
    if(from>=0&&to>=0&&!fstatat(from,a,&before,AT_SYMLINK_NOFOLLOW)&&
       S_ISREG(before.st_mode)&&before.st_uid==geteuid()&&!(before.st_mode&0022)&&
       before.st_nlink==1&&!linkat(from,a,to,b,0)){
        ok=!fstatat(to,b,&after,AT_SYMLINK_NOFOLLOW)&&after.st_ino==before.st_ino&&
           after.st_dev==before.st_dev&&after.st_nlink==2&&!fsync(to);
        if(!ok)unlinkat(to,b,0);
    }
    if(from>=0)close(from);
    if(to>=0)close(to);
    return ok?1:fail(error,"Cannot secure a same-volume rollback link");
}
#endif
int fw_open_sealed(const FwManifest *m,const char *source,const char *destination,char *error){
    const FwFile *file=&m->files[0];const char *hex=DSC_RELEASE_PUBLIC_KEY_HEX;
    unsigned char vendor[32],key[32],raw[32],*image=NULL;
    char sum[65];DscSha256 hash;int ok=0;size_t size=(size_t)file->bytes;
    if(m->count!=1||strcmp(file->path,"bin/t113-desk")||size<DSC_CORE_OVERHEAD+84||
       file->bytes>FW_MAX_BYTES||strlen(hex)!=64)return fail(error,"Invalid protected core envelope");
    for(int i=0;i<32;i++){unsigned b;if(sscanf(hex+2*i,"%2x",&b)!=1)return fail(error,"Invalid pinned key");vendor[i]=(unsigned char)b;}
    image=malloc(size);if(!image)return fail(error,"Not enough memory to verify core");
    if(!read_private(source,image,size,error)||!provisioned_key(key,error))goto end;
    dsc_sha_init(&hash);dsc_sha_update(&hash,image,size);dsc_sha_final(&hash,raw);dsc_sha_hex(raw,sum);
    if(strcmp(sum,file->sha256)||!dsc_open_core(image,size,m->base_version,m->version,vendor,key)||
       !arm_elf(image+20,52,size-DSC_CORE_OVERHEAD,error))goto end;
    if(destination){
#ifdef __linux__
        /* Only the helper consumes the encrypted file, after authentication.
         * The original program is still at its old path at this point. */
        if(fw_compact_core(m)&&!fw_safe_remove(source,error))goto end;
#endif
        int fd=fw_open_regular(destination,1,1,1,error);if(fd<0)goto end;
        size_t plain=size-DSC_CORE_OVERHEAD;
        int written=fw_write_all(fd,image+20,plain)&&fw_sync_file(fd);
        if(!fw_close_file(fd))written=0;
        dsc_sha_init(&hash);dsc_sha_update(&hash,image+20,plain);dsc_sha_final(&hash,raw);dsc_sha_hex(raw,sum);
        char check[65];
        if(!written||!fw_file_hash(destination,plain,check,1,error)||strcmp(check,sum)){
            fw_safe_remove(destination,NULL);goto end;
        }
    }
    ok=1;
end:
    OPENSSL_cleanse(key,sizeof key);OPENSSL_cleanse(image,size);free(image);
    return ok?1:fail(error,"Encrypted core rejected: check publisher, version, device key and ARM image");
}
#endif
int fw_verify_files(const FwManifest *m,char *error){
    unsigned i;char payload[FW_PATH_BYTES],path[FW_PATH_BYTES],hash[65];
    if(!fw_join(payload,m->stage,"payload")||!fw_directory(payload,0,1,error))return 0;
    for(i=0;i<m->count;i++){
        int fd,core=!strcmp(m->files[i].path,"bin/t113-desk");
        if(!fw_join(path,payload,m->files[i].path))return 0;
#ifdef DSC_PROTECTED_CORE
        if(core)return fw_open_sealed(m,path,NULL,error);
#endif
        fd=fw_open_regular(path,0,0,1,error);if(fd<0)return 0;fw_close_file(fd);
        if(!fw_file_hash(path,m->files[i].bytes,hash,core,error))return 0;
        if(strcmp(hash,m->files[i].sha256))return fail(error,"SHA-256 mismatch; package is not ready");
    }
    return 1;
}
uint64_t fw_free_bytes(const char *directory){
#ifdef _WIN32
    ULARGE_INTEGER free;if(!GetDiskFreeSpaceExA(directory,&free,NULL,NULL))return 0;return free.QuadPart;
#else
    struct statvfs fs;int fd=directory_fd(directory,NULL);uint64_t result=0;if(fd>=0&&!fstatvfs(fd,&fs)){if(fs.f_frsize&&(uint64_t)fs.f_bavail>UINT64_MAX/fs.f_frsize)result=UINT64_MAX;else result=(uint64_t)fs.f_bavail*fs.f_frsize;}if(fd>=0)close(fd);return result;
#endif
}
int fw_running_root(long pid,char root[FW_PATH_BYTES],char *error){
#ifdef __linux__
    char proc[64],exe[FW_PATH_BYTES],absolute[FW_PATH_BYTES];const char *suffix="/bin/t113-desk",*override=getenv("DSC_UPDATE_ROOT");ssize_t n;size_t length;struct stat running,current;
    snprintf(proc,sizeof(proc),"/proc/%ld/exe",pid);n=readlink(proc,exe,sizeof(exe)-1);if(n<0||n>=(ssize_t)sizeof(exe)-1)return fail(error,"Cannot identify running executable");exe[n]=0;length=strlen(exe);if(length<=strlen(suffix)||strcmp(exe+length-strlen(suffix),suffix))return fail(error,"Runtime must be installed as <root>/bin/t113-desk");
    memcpy(root,exe,length-strlen(suffix));root[length-strlen(suffix)]=0;if(!fw_absolute_directory(root,absolute,error)||strcmp(root,absolute))return fail(error,"Running application root is unsafe");
    {char bin[FW_PATH_BYTES];struct stat directory;int fd=directory_fd(root,error);if(fd<0)return 0;if(fstat(fd,&directory)||directory.st_uid!=geteuid()||(directory.st_mode&0022)){close(fd);return fail(error,"Application root must be owned and not writable by other users");}close(fd);if(!fw_join(bin,root,"bin"))return 0;fd=directory_fd(bin,error);if(fd<0)return 0;if(fstat(fd,&directory)||directory.st_uid!=geteuid()||(directory.st_mode&0022)){close(fd);return fail(error,"Application bin directory is not private to its owner for writes");}close(fd);}
    if(override&&*override){char verified[FW_PATH_BYTES];if(!fw_absolute_directory(override,verified,error)||strcmp(verified,root))return fail(error,"DSC_UPDATE_ROOT does not match the actual running executable");}
    if(stat(proc,&running)||lstat(exe,&current)||!S_ISREG(current.st_mode)||current.st_ino!=running.st_ino||current.st_dev!=running.st_dev)return fail(error,"Running executable was replaced or is symlinked");return 1;
#else
    (void)pid;(void)root;return fail(error,"Activation is supported only by the Linux runtime; simulator supports validation/query");
#endif
}
static int target_size(const FwManifest *m,const char *relative,uint64_t *size,char *error){
    char target[FW_PATH_BYTES],parent[FW_PATH_BYTES],*slash;
    if(!*m->root){*size=0;return 1;}if(!fw_join(target,m->root,relative))return 0;
    strcpy(parent,target);slash=strrchr(parent,'/');if(!slash)return 0;*slash=0;
    if(!fw_directory(parent,0,0,error)){
        /* A new card directory may not exist yet. Check its existing cards
         * parent; do not accept an existing symlink masquerading as missing. */
        if(!strncmp(relative,"cards/",6)){
            char cards[FW_PATH_BYTES];uint64_t ignored;fw_join(cards,m->root,"cards");if(!fw_directory(cards,0,0,error))return 0;
#ifndef _WIN32
            {char leaf[FW_PATH_BYTES];int p=parent_open(parent,leaf,error);struct stat st;if(p<0)return 0;if(fstatat(p,leaf,&st,AT_SYMLINK_NOFOLLOW)==-1&&errno==ENOENT){close(p);*size=0;return 1;}close(p);}
#endif
            (void)ignored;
        }return fail(error,"Unsafe or unavailable target directory");
    }
    return fw_regular_size(target,size,1,error)!=0;
}
int fw_space_check(FwManifest *m,int fresh_stage,char *error){
    uint64_t rollback=0,size,stage_required,target_required;unsigned i;int same=1;
    for(i=0;i<m->count;i++){if(!target_size(m,m->files[i].path,&size,error))return 0;if(size>64u*1024u*1024u-rollback)return fail(error,"Rollback data exceeds the 64 MiB application-update limit");rollback+=size;}
    m->rollback_bytes=rollback;
#ifndef _WIN32
    if(*m->root){struct stat a,b;if(stat(m->state_root,&a)||stat(m->root,&b))return fail(error,"Cannot identify update storage volume");same=a.st_dev==b.st_dev;}
#endif
#if defined(DSC_PROTECTED_CORE) && defined(__linux__)
    if(fw_compact_core(m)){
        if(!device_provisioned())return fail(error,"Device key not provisioned");
        if(!rollback||fw_free_bytes(m->state_root)<FW_RESERVE_BYTES+(fresh_stage?m->total_bytes:0))
            return fail(error,"Insufficient protected core replacement space");
        return 1;
    }
#endif
    /* Reserve an extra expanded copy for atomic target temporaries as well as
     * the requested archive+expanded+rollback+1 MiB staging allowance. */
    stage_required=m->archive_bytes+(fresh_stage?m->total_bytes:0)+rollback+FW_RESERVE_BYTES;
    target_required=m->total_bytes+FW_RESERVE_BYTES;
    if(same)stage_required+=target_required;
    if(fw_free_bytes(m->state_root)<stage_required)return fail(error,"Insufficient actual-volume space for staging and rollback reserve");
    if(*m->root&&!same&&fw_free_bytes(m->root)<target_required)return fail(error,"Insufficient target-volume space for atomic replacement");return 1;
}
static cJSON *error_result(const char *message){cJSON *v=cJSON_CreateObject();cJSON_AddBoolToObject(v,"ok",0);cJSON_AddStringToObject(v,"error",message);return v;}
static int updates_path(Desk *d,char state[FW_PATH_BYTES],char updates[FW_PATH_BYTES],int create,char *error){return fw_absolute_directory(d->state_dir,state,error)&&fw_join(updates,state,"updates")&&fw_directory(updates,create,1,error);}
static int lock_updates(const char *updates,char *error){char path[FW_PATH_BYTES];int fd;if(!fw_join(path,updates,".lock"))return -1;fd=fw_open_regular(path,1,0,1,error);if(fd<0)return -1;
#ifndef _WIN32
    if(flock(fd,LOCK_EX|LOCK_NB)){fw_close_file(fd);fail(error,"Another update operation is active");return -1;}
#endif
    return fd;
}
static int active_update(const char *updates){char path[FW_PATH_BYTES],error[FW_ERROR_BYTES];uint64_t bytes;if(!fw_join(path,updates,"activating.json"))return 1;return fw_regular_size(path,&bytes,1,error)!=2;}
static cJSON *query_job(const FwManifest *m,const char *updates,char *error){
    cJSON *state=fw_status_read(m,error);
#ifdef __linux__
    char marker_path[FW_PATH_BYTES];cJSON *marker;uint64_t pid_value;
    if(!state||!fw_join(marker_path,updates,"activating.json"))return state;
    marker=fw_read_json(marker_path,8192,error);
    if(marker&&!strcmp(str(marker,"jobId"),m->job_id)&&natural(marker,"helperPid",INT32_MAX,&pid_value)&&pid_value>1){
        int child_status;pid_t reaped=waitpid((pid_t)pid_value,&child_status,WNOHANG);int dead=reaped==(pid_t)pid_value||(kill((pid_t)pid_value,0)<0&&errno==ESRCH);
        if(dead){
            int lock=lock_updates(updates,error);
            if(lock>=0){
                if(!strcmp(str(state,"state"),"activating")){
                    char journal_path[FW_PATH_BYTES],ignored[FW_ERROR_BYTES];uint64_t bytes;int journal_kind;
                    fw_join(journal_path,m->stage,"journal.json");journal_kind=fw_regular_size(journal_path,&bytes,1,ignored);
                    if(fw_status_write(m,"failed",100,journal_kind==2?"Update helper exited before preparing a transaction; no files were replaced":"Update helper exited unexpectedly; inspect the durable journal/backups before another activation",ignored)){
                        cJSON_Delete(state);state=fw_status_read(m,error);
                        /* A transaction with a journal remains locked for a
                         * human recovery audit; never guess rollback progress. */
                        if(journal_kind==2)fw_safe_remove(marker_path,ignored);
                    }
                }else if(!strcmp(str(state,"state"),"complete")||!strcmp(str(state,"state"),"rolled-back"))fw_safe_remove(marker_path,error);
                fw_close_file(lock);
            }
        }
    }
    cJSON_Delete(marker);
#else
    (void)updates;
#endif
    return state;
}
static int helper_available(const char *root,char *error){char path[FW_PATH_BYTES];uint64_t bytes;int fd;if(!*root||!fw_join(path,root,"bin/dsc-update-helper")||!fw_regular_size(path,&bytes,0,error)||bytes<52)return fail(error,"Install the controlled update helper beside the runtime");fd=fw_open_regular(path,0,0,0,error);if(fd<0)return 0;
#ifndef _WIN32
    {struct stat st;if(fstat(fd,&st)||st.st_uid!=geteuid()||(st.st_mode&0022)||!(st.st_mode&0111)){close(fd);return fail(error,"Update helper must be owned, non-writable by other users and executable");}}
#endif
    fw_close_file(fd);return 1;
}
static int private_children(const FwManifest *m,char *error){
    char path[FW_PATH_BYTES],payload[FW_PATH_BYTES],directory[FW_PATH_BYTES],*slash;unsigned i;
    if(!fw_directory(m->stage,1,1,error)||!fw_join(payload,m->stage,"payload")||!fw_directory(payload,1,1,error))return 0;
    for(i=0;i<m->count;i++){if(!fw_join(path,payload,m->files[i].path))return 0;strcpy(directory,path);slash=strchr(directory+strlen(payload)+1,'/');if(!slash)return 0;*slash=0;if(!fw_directory(directory,1,1,error))return 0;*slash='/';slash=strrchr(directory,'/');*slash=0;if(!fw_directory(directory,1,1,error))return 0;}
    return 1;
}
static uint64_t uploaded(const FwManifest *m){char payload[FW_PATH_BYTES],path[FW_PATH_BYTES],error[FW_ERROR_BYTES];uint64_t sum=0,size;unsigned i;fw_join(payload,m->stage,"payload");for(i=0;i<m->count;i++){fw_join(path,payload,m->files[i].path);if(fw_regular_size(path,&size,1,error)&&size<=m->files[i].bytes)sum+=size;}return sum;}
static void read_device_id(const char *state,char out[81]){char path[FW_PATH_BYTES],error[FW_ERROR_BYTES];cJSON *v=NULL;fw_join(path,state,"pairing.json");v=fw_read_json(path,16384,error);snprintf(out,81,"%s",*str(v,"deviceId")?str(v,"deviceId"):"t113-desk");cJSON_Delete(v);}
static int same_manifest(const FwManifest *a,const FwManifest *b){unsigned i;if(strcmp(a->job_id,b->job_id)||strcmp(a->version,b->version)||strcmp(a->base_version,b->base_version)||a->archive_bytes!=b->archive_bytes||a->count!=b->count)return 0;for(i=0;i<a->count;i++)if(strcmp(a->files[i].path,b->files[i].path)||strcmp(a->files[i].sha256,b->files[i].sha256)||a->files[i].bytes!=b->files[i].bytes)return 0;return 1;}
static int make_stage(Desk *d,const cJSON *body,FwManifest *m,const char *state,const char *updates,char *error){
    char path[FW_PATH_BYTES];cJSON *v;uint64_t bytes;int existing;
    if(!fw_manifest_parse(body,m,error))return 0;
#ifdef DSC_STABLE_OTA
    if(!device_provisioned()&&!strcmp(m->files[0].path,"bin/t113-desk"))return fail(error,"Device key not provisioned");
#endif
    if(strcmp(m->base_version,DESK_VERSION))return fail(error,"baseVersion must match the installed runtime exactly");
    strcpy(m->state_root,state);if(!fw_join(m->stage,updates,m->job_id))return 0;read_device_id(state,m->device_id);
#ifdef __linux__
    if(!fw_running_root((long)getpid(),m->root,error))return 0;
#else
    (void)d;
#endif
    if(!fw_join(path,m->stage,"manifest.json"))return 0;
    /* Check an existing job by its directory entry without traversing links. */
#ifndef _WIN32
    {char leaf[FW_PATH_BYTES];struct stat st;int parent=parent_open(m->stage,leaf,error);if(parent<0)return 0;existing=fstatat(parent,leaf,&st,AT_SYMLINK_NOFOLLOW)==0;close(parent);if(existing){FwManifest previous;if(!fw_manifest_load(m->stage,&previous,error)||!same_manifest(m,&previous))return fail(error,"Job ID already belongs to a different or unsafe package");*m=previous;return 1;}}
#else
    existing=GetFileAttributesA(m->stage)!=INVALID_FILE_ATTRIBUTES;if(existing){FwManifest previous;if(!fw_manifest_load(m->stage,&previous,error)||!same_manifest(m,&previous))return fail(error,"Job ID already exists");*m=previous;return 1;}
#endif
    (void)bytes;if(!fw_space_check(m,1,error)||!private_children(m,error))return 0;v=fw_manifest_json(m);if(!fw_atomic_json(m->stage,"manifest.json",v,error)){cJSON_Delete(v);return 0;}cJSON_Delete(v);return fw_status_write(m,"staging",0,"Receiving a verified application delta; not activated",error);
}
static int chunk(const FwManifest *m,const cJSON *body,cJSON **result,char *error){
    const char *relative=str(body,"path"),*hex=str(body,"data");uint64_t offset,size;size_t length=strlen(hex),n,i;unsigned file;char payload[FW_PATH_BYTES],path[FW_PATH_BYTES];unsigned char data[8192];int fd;
    if(!fw_path_valid(relative)||!length||(length&1)||length>sizeof(data)*2||!natural(body,"offset",FW_MAX_BYTES,&offset))return fail(error,"Invalid chunk path, offset or hex payload");
    for(file=0;file<m->count;file++)if(!strcmp(m->files[file].path,relative))break;if(file==m->count)return fail(error,"Chunk path is not listed in this job");n=length/2;
    for(i=0;i<n;i++){unsigned a,b;char x=hex[2*i],y=hex[2*i+1];if(x>='0'&&x<='9')a=x-'0';else if(x>='a'&&x<='f')a=x-'a'+10;else if(x>='A'&&x<='F')a=x-'A'+10;else return fail(error,"Non-hex chunk data");if(y>='0'&&y<='9')b=y-'0';else if(y>='a'&&y<='f')b=y-'a'+10;else if(y>='A'&&y<='F')b=y-'A'+10;else return fail(error,"Non-hex chunk data");data[i]=(unsigned char)((a<<4)|b);}
    if(offset>m->files[file].bytes||n>m->files[file].bytes-offset)return fail(error,"Chunk exceeds declared file length");
    fw_join(payload,m->stage,"payload");fw_join(path,payload,relative);if(!fw_regular_size(path,&size,1,error))return 0;
    if(size!=offset){
        /* A lost response can be retried, but only byte-identical data already
         * committed at this exact range receives a resumed acknowledgement. */
        if(offset<=size&&n<=size-offset){unsigned char previous[8192];int read_bytes;fd=fw_open_regular(path,0,0,1,error);if(fd<0)return 0;if(fw_seek(fd,(int64_t)offset,SEEK_SET)<0){fw_close_file(fd);return 0;}read_bytes=(int)fw_read(fd,previous,(unsigned)n);fw_close_file(fd);if(read_bytes!=(int)n||memcmp(previous,data,n))return fail(error,"Chunk retry differs from stored data");}
        else return fail(error,"Out-of-order chunk; offset must equal stored file length");
    }else{fd=fw_open_regular(path,1,0,1,error);if(fd<0)return 0;if(fw_seek(fd,(int64_t)offset,SEEK_SET)<0||!fw_write_all(fd,data,n)||!fw_sync_file(fd)){fw_close_file(fd);return fail(error,"Cannot persist chunk");}fw_close_file(fd);}
    {uint64_t received=uploaded(m);int progress=(int)(received*90/m->total_bytes);if(!fw_status_write(m,"staging",progress,"Receiving application files",error))return 0;}
    *result=cJSON_CreateObject();cJSON_AddStringToObject(*result,"jobId",m->job_id);cJSON_AddStringToObject(*result,"path",relative);cJSON_AddNumberToObject(*result,"nextOffset",(double)(offset+n));return 1;
}
static cJSON *capabilities(Desk *d){
    char state[FW_PATH_BYTES],updates[FW_PATH_BYTES],root[FW_PATH_BYTES]="",error[FW_ERROR_BYTES]="",path[FW_PATH_BYTES];uint64_t available=0,rollback=0;int ok=0,supported=0,persistent=1;const char *kind="filesystem";cJSON *v=cJSON_CreateObject();
    if(fw_absolute_directory(d->state_dir,state,error)){available=fw_free_bytes(state);
#ifdef __linux__
        ok=fw_running_root((long)getpid(),root,error)&&helper_available(root,error);
        {struct statfs fs;if((!statfs(state,&fs)&&(fs.f_type==0x01021994||fs.f_type==0x858458f6))||(*root&&!statfs(root,&fs)&&(fs.f_type==0x01021994||fs.f_type==0x858458f6))){persistent=0;kind="volatile";}}
#else
        fail(error,"Simulator validates and queries packages; Linux helper is required to activate");
#endif
        supported=ok;if(*root&&fw_join(path,root,"bin/t113-desk"))fw_regular_size(path,&rollback,0,error);
        if(fw_join(updates,state,"updates")&&fw_directory(updates,0,1,NULL)&&active_update(updates)){ok=0;fail(error,"An activation is pending; query its job before staging another update");}
    }
#ifdef DSC_PROTECTED_CORE
    cJSON_AddBoolToObject(v,"protectedCore",1);
    cJSON_AddBoolToObject(v,"provisioned",device_provisioned());
#ifdef __linux__
    {struct stat a,b;
     if(ok&&persistent&&rollback&&!stat(root,&a)&&!stat(state,&b)&&a.st_dev==b.st_dev)
         cJSON_AddStringToObject(v,"coreStorage","sealed-replace-v1");}
#endif
#else
    cJSON_AddBoolToObject(v,"protectedCore",0);
#endif
    cJSON_AddBoolToObject(v,"available",ok);if(!ok)cJSON_AddStringToObject(v,"reason",*error?error:"Update storage unavailable");cJSON_AddStringToObject(v,"model","t113-s3");cJSON_AddStringToObject(v,"installedVersion",DESK_VERSION);cJSON_AddNumberToObject(v,"availableBytes",(double)available);cJSON_AddNumberToObject(v,"rollbackBytes",(double)rollback);cJSON_AddBoolToObject(v,"slotsSupported",0);cJSON_AddBoolToObject(v,"rollbackSupported",supported);cJSON_AddBoolToObject(v,"persistent",persistent);cJSON_AddStringToObject(v,"storageKind",kind);return v;
}
static int activate(Desk *d,FwManifest *m,const char *updates,char *error){
#ifdef __linux__
    char root[FW_PATH_BYTES],helper[FW_PATH_BYTES],pid_text[32],port[16],id[81];int ready[2];pid_t pid;cJSON *marker;unsigned char go=1;
    if(!fw_running_root((long)getpid(),root,error)||strcmp(root,m->root)||strcmp(m->base_version,DESK_VERSION)||!helper_available(root,error)||!fw_verify_files(m,error)||!fw_space_check(m,0,error))return fail(error,*error?error:"Activation preflight failed");
    read_device_id(m->state_root,id);if(strcmp(id,m->device_id))return fail(error,"Paired device identity changed since staging");
    if(d->port<1||d->port>65535||pipe2(ready,O_CLOEXEC))return fail(error,"Cannot prepare updater launch");
    fw_join(helper,root,"bin/dsc-update-helper");snprintf(pid_text,sizeof(pid_text),"%ld",(long)getpid());snprintf(port,sizeof(port),"%d",d->port);
    pid=fork();if(pid<0){close(ready[0]);close(ready[1]);return fail(error,"Cannot fork update helper");}
    if(!pid){unsigned char value;close(ready[1]);if(read(ready[0],&value,1)!=1||value!=1)_exit(125);close(ready[0]);setsid();{long max=sysconf(_SC_OPEN_MAX);if(max<0||max>65536)max=65536;for(int fd=3;fd<max;fd++)close(fd);}execl(helper,helper,"--root",m->root,"--stage",m->stage,"--pid",pid_text,"--port",port,(char*)NULL);_exit(126);}
    close(ready[0]);marker=cJSON_CreateObject();cJSON_AddStringToObject(marker,"jobId",m->job_id);cJSON_AddNumberToObject(marker,"helperPid",(double)pid);cJSON_AddNumberToObject(marker,"sourcePid",(double)getpid());
    if(!fw_atomic_json(updates,"activating.json",marker,error)||!fw_status_write(m,"activating",95,"Controlled helper is preparing application replacement",error)){cJSON_Delete(marker);close(ready[1]);waitpid(pid,NULL,0);return 0;}cJSON_Delete(marker);
    if(write(ready[1],&go,1)!=1){close(ready[1]);return fail(error,"Cannot release update helper");}close(ready[1]);return 1;
#else
    (void)d;(void)m;(void)updates;return fail(error,"unsupported: activation requires the Linux update helper");
#endif
}
int desk_firmware_route(Desk *d,const char *method,const char *path,const cJSON *body,cJSON **result,int *status){
    char state[FW_PATH_BYTES],updates[FW_PATH_BYTES],stage[FW_PATH_BYTES],error[FW_ERROR_BYTES]="Invalid firmware request";FwManifest m;cJSON *job=NULL;int lock=-1,ok=0;
    if(strcmp(path,"/v1/firmware")&&strncmp(path,"/v1/firmware/",13))return 0;*status=200;*result=NULL;
    if(!strcmp(method,"GET")&&!strcmp(path,"/v1/firmware")){*result=capabilities(d);return 1;}
    if(strcmp(method,"POST")){*status=405;*result=error_result("Firmware endpoint requires POST");return 1;}
    if(strcmp(path,"/v1/firmware/stage")&&strcmp(path,"/v1/firmware/chunk")&&strcmp(path,"/v1/firmware/finish")&&strcmp(path,"/v1/firmware/job")&&strcmp(path,"/v1/firmware/activate")){*status=404;*result=error_result("Unknown firmware operation");return 1;}
    if(!cJSON_IsObject(body)||!fw_id_valid(str(body,"jobId"))){*status=400;*result=error_result("jobId must contain exactly 32 lower-case hexadecimal characters");return 1;}
    if(!updates_path(d,state,updates,!strcmp(path,"/v1/firmware/stage"),error)||!fw_join(stage,updates,str(body,"jobId"))){*status=409;goto done;}
    if(!strcmp(path,"/v1/firmware/job")){if(!fw_manifest_load(stage,&m,error)){*status=404;goto done;}*result=query_job(&m,updates,error);if(!*result)*status=404;goto done;}
    lock=lock_updates(updates,error);if(lock<0){*status=409;goto done;}
    if(active_update(updates)){*status=409;fail(error,"Activation is in progress or needs recovery; only job queries are allowed");goto done;}
    if(!strcmp(path,"/v1/firmware/stage")){if(!make_stage(d,body,&m,state,updates,error)){*status=400;goto done;}*result=fw_status_read(&m,error);goto done;}
    if(!fw_manifest_load(stage,&m,error)){*status=404;goto done;}job=fw_status_read(&m,error);if(!job){*status=409;goto done;}
    if(!strcmp(path,"/v1/firmware/chunk")){if(strcmp(str(job,"state"),"staging")){*status=409;fail(error,"Chunks are accepted only while staging");goto done;}ok=chunk(&m,body,result,error);}
    else if(!strcmp(path,"/v1/firmware/finish")){if(strcmp(str(job,"state"),"staging")&&strcmp(str(job,"state"),"ready")){*status=409;fail(error,"Job cannot be finalized in this state");goto done;}ok=fw_verify_files(&m,error);if(ok)ok=fw_status_write(&m,"ready",100,"All hashes and executable checks passed; explicit activation is required",error);else{char ignored[FW_ERROR_BYTES];fw_status_write(&m,"failed",100,error,ignored);
#if defined(DSC_PROTECTED_CORE) && defined(__linux__)
        char sealed[FW_PATH_BYTES];
        if(fw_compact_core(&m)&&fw_join(sealed,m.stage,"payload/bin/t113-desk"))fw_safe_remove(sealed,ignored);
#endif
    }if(ok)*result=fw_status_read(&m,error);}
    else if(!strcmp(path,"/v1/firmware/activate")){if(strcmp(str(job,"state"),"ready")){*status=409;fail(error,"Only a verified ready job may activate");goto done;}ok=activate(d,&m,updates,error);if(ok){*status=202;*result=fw_status_read(&m,error);}}
    if(!ok)*status=!strncmp(error,"unsupported:",12)?501:400;
done:cJSON_Delete(job);if(lock>=0)fw_close_file(lock);if(!*result){if(*status==200)*status=500;*result=error_result(error);}return 1;
}
