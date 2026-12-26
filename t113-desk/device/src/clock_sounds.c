#define _GNU_SOURCE
#include "clock_sounds.h"
#include "update_sha256.h"
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <direct.h>
#else
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <fcntl.h>
#include <unistd.h>
#endif

#define SOUND_PATH 1200
struct DeskSoundLibrary {char directory[SOUND_PATH],warning[192];unsigned count;int writable;DeskSoundInfo sounds[4];};
static const cJSON *get(const cJSON *v,const char *key){return cJSON_GetObjectItemCaseSensitive(v,key);}
static const char *text(const cJSON *v,const char *key){const cJSON *x=get(v,key);return cJSON_IsString(x)?x->valuestring:NULL;}
static int fail(cJSON **result,int status,const char *code,const char *message){*result=cJSON_CreateObject();cJSON_AddStringToObject(*result,"code",code);cJSON_AddStringToObject(*result,"message",message);return status;}
static int hex64(const char *s){if(!s||strlen(s)!=64)return 0;for(unsigned i=0;i<64;i++)if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')))return 0;return 1;}
int desk_sound_id_valid(const char *id){return id&&strlen(id)==71&&!memcmp(id,"custom-",7)&&hex64(id+7);}
static int path_join(const char *directory,const char *leaf,char out[SOUND_PATH]){int n=snprintf(out,SOUND_PATH,"%s/%s",directory,leaf);return n>0&&n<SOUND_PATH;}
static int sound_path(const DeskSoundLibrary *lib,const char *id,char out[SOUND_PATH]){char leaf[80];if(!desk_sound_id_valid(id))return 0;snprintf(leaf,sizeof(leaf),"%s.wav",id);return path_join(lib->directory,leaf,out);}
static int safe_directory(const char *path,int create){
#ifdef _WIN32
    DWORD attributes=GetFileAttributesA(path);if(attributes==INVALID_FILE_ATTRIBUTES&&create){if(!CreateDirectoryA(path,NULL)&&GetLastError()!=ERROR_ALREADY_EXISTS)return 0;attributes=GetFileAttributesA(path);}return attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&FILE_ATTRIBUTE_DIRECTORY)&&!(attributes&FILE_ATTRIBUTE_REPARSE_POINT);
#else
    struct stat st;if(lstat(path,&st)&&create){if(errno!=ENOENT||mkdir(path,0700))return 0;if(lstat(path,&st))return 0;}else if(lstat(path,&st))return 0;return S_ISDIR(st.st_mode)&&st.st_uid==geteuid()&&!(st.st_mode&0022);
#endif
}
static FILE *safe_read(const char *path){
#ifdef _WIN32
    HANDLE h=CreateFileA(path,GENERIC_READ,FILE_SHARE_READ,NULL,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,NULL);BY_HANDLE_FILE_INFORMATION st;int fd;if(h==INVALID_HANDLE_VALUE)return NULL;if(!GetFileInformationByHandle(h,&st)||(st.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))||st.nNumberOfLinks!=1){CloseHandle(h);return NULL;}fd=_open_osfhandle((intptr_t)h,_O_RDONLY|_O_BINARY);if(fd<0){CloseHandle(h);return NULL;}FILE *f=_fdopen(fd,"rb");if(!f)_close(fd);return f;
#else
    int fd=open(path,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);struct stat st;if(fd<0)return NULL;if(fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||(st.st_mode&0077)||st.st_nlink!=1){close(fd);return NULL;}FILE *f=fdopen(fd,"rb");if(!f)close(fd);return f;
#endif
}
static int safe_unlink(const char *path){
#ifdef _WIN32
    DWORD attributes=GetFileAttributesA(path);if(attributes==INVALID_FILE_ATTRIBUTES)return GetLastError()==ERROR_FILE_NOT_FOUND;if(attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))return 0;return DeleteFileA(path)!=0;
#else
    struct stat st;if(lstat(path,&st))return errno==ENOENT;if(!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||st.st_nlink!=1)return 0;return unlink(path)==0;
#endif
}
static int replace_file(const char *source,const char *destination){
#ifdef _WIN32
    DWORD attributes=GetFileAttributesA(destination);if(attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))return 0;return MoveFileExA(source,destination,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
#else
    struct stat st;if(!lstat(destination,&st)){if(!S_ISREG(st.st_mode)||st.st_uid!=geteuid()||st.st_nlink!=1)return 0;}else if(errno!=ENOENT)return 0;return rename(source,destination)==0;
#endif
}
static int write_atomic(const DeskSoundLibrary *lib,const char *leaf,const void *bytes,size_t size){
    char destination[SOUND_PATH],temporary[SOUND_PATH],tmp_leaf[100];FILE *file=NULL;int ok=0;
    if(!safe_directory(lib->directory,0)||!path_join(lib->directory,leaf,destination))return 0;
    snprintf(tmp_leaf,sizeof(tmp_leaf),"%s.new",leaf);if(!path_join(lib->directory,tmp_leaf,temporary)||!safe_unlink(temporary))return 0;
#ifdef _WIN32
    {HANDLE h=CreateFileA(temporary,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);int fd;if(h==INVALID_HANDLE_VALUE)return 0;fd=_open_osfhandle((intptr_t)h,_O_BINARY|_O_WRONLY);if(fd<0){CloseHandle(h);return 0;}file=_fdopen(fd,"wb");if(!file)_close(fd);}
#else
    {int fd=open(temporary,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);if(fd<0)return 0;file=fdopen(fd,"wb");if(!file)close(fd);}
#endif
    if(!file)return 0;ok=fwrite(bytes,1,size,file)==size&&!fflush(file);
#ifdef _WIN32
    if(ok)ok=_commit(_fileno(file))==0;
#else
    if(ok)ok=fsync(fileno(file))==0;
#endif
    if(fclose(file))ok=0;if(ok)ok=replace_file(temporary,destination);if(!ok)safe_unlink(temporary);
#ifndef _WIN32
    if(ok){int fd=open(lib->directory,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);if(fd>=0){(void)fsync(fd);close(fd);}}
#endif
    return ok;
}
static uint16_t le16(const unsigned char *p){return (uint16_t)(p[0]|((unsigned)p[1]<<8));}
static uint32_t le32(const unsigned char *p){return (uint32_t)p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24);}
static int wav_header(const unsigned char *p,size_t bytes,unsigned *samples){
    if(bytes<46||bytes>DESK_SOUND_MAX_BYTES||memcmp(p,"RIFF",4)||le32(p+4)!=bytes-8||memcmp(p+8,"WAVEfmt ",8)||le32(p+16)!=16||le16(p+20)!=1||le16(p+22)!=1||le32(p+24)!=24000||le32(p+28)!=48000||le16(p+32)!=2||le16(p+34)!=16||memcmp(p+36,"data",4)||le32(p+40)!=bytes-44||((bytes-44)&1))return 0;*samples=(unsigned)(bytes-44)/2;return *samples<=360000;
}
static FILE *verified_read(const DeskSoundLibrary *lib,const char *id,unsigned *samples){
    char path[SOUND_PATH],hash[65];unsigned char header[44],buffer[4096],digest[32];DscSha256 sha;FILE *file;long bytes;size_t count;
    if(!safe_directory(lib->directory,0)||!sound_path(lib,id,path)||(file=safe_read(path))==NULL)return NULL;
    if(fseek(file,0,SEEK_END)||(bytes=ftell(file))<46||bytes>(long)DESK_SOUND_MAX_BYTES||fseek(file,0,SEEK_SET)||fread(header,1,44,file)!=44||!wav_header(header,(size_t)bytes,samples)){fclose(file);return NULL;}
    dsc_sha_init(&sha);dsc_sha_update(&sha,header,44);while((count=fread(buffer,1,sizeof(buffer),file))>0)dsc_sha_update(&sha,buffer,count);
    if(ferror(file)){fclose(file);return NULL;}dsc_sha_final(&sha,digest);dsc_sha_hex(digest,hash);if(strcmp(hash,id+7)||fseek(file,44,SEEK_SET)){fclose(file);return NULL;}return file;
}
FILE *desk_sound_file_open(const char *state,const char *id,unsigned *samples){DeskSoundLibrary lib;memset(&lib,0,sizeof(lib));if(!state||!path_join(state,"sounds",lib.directory))return NULL;return verified_read(&lib,id,samples);}
static int valid_name(const char *name){size_t n=name?strlen(name):0;if(!n||n>96)return 0;for(size_t i=0;i<n;){uint32_t cp;unsigned more;unsigned char b=(unsigned char)name[i++];if(b<128){cp=b;more=0;}else if(b>=0xc2&&b<=0xdf){cp=b&31;more=1;}else if(b>=0xe0&&b<=0xef){cp=b&15;more=2;}else if(b>=0xf0&&b<=0xf4){cp=b&7;more=3;}else return 0;if(i+more>n)return 0;for(unsigned j=0;j<more;j++){b=(unsigned char)name[i++];if((b&0xc0)!=0x80)return 0;cp=(cp<<6)|(b&63);}if(cp<32||(cp>=127&&cp<=159)||(more==1&&cp<128)||(more==2&&cp<2048)||(more==3&&cp<65536)||(cp>=0xd800&&cp<=0xdfff)||cp>0x10ffff)return 0;}return 1;}
static int index_of(const DeskSoundLibrary *lib,const char *id){if(!lib||!id)return -1;for(unsigned i=0;i<lib->count;i++)if(!strcmp(lib->sounds[i].id,id))return (int)i;return -1;}
const DeskSoundInfo *desk_sounds_find(const DeskSoundLibrary *lib,const char *id){int i=index_of(lib,id);return i<0?NULL:lib->sounds+i;}
unsigned desk_sounds_count(const DeskSoundLibrary *lib){return lib?lib->count:0;}
const DeskSoundInfo *desk_sounds_at(const DeskSoundLibrary *lib,unsigned index){return lib&&index<lib->count?lib->sounds+index:NULL;}
const char *desk_sounds_warning(const DeskSoundLibrary *lib){return lib?lib->warning:"音效库不可用，自定义音效将回退为提示音";}
uint64_t desk_sounds_free_bytes(const DeskSoundLibrary *lib){if(!lib)return 0;
#ifdef _WIN32
    ULARGE_INTEGER available;if(!GetDiskFreeSpaceExA(lib->directory,&available,NULL,NULL))return 0;return available.QuadPart;
#else
    struct statvfs fs;if(statvfs(lib->directory,&fs))return 0;return (uint64_t)fs.f_bavail*fs.f_frsize;
#endif
}
int desk_sounds_resolve(DeskSoundLibrary *lib,const char *id,unsigned *duration_ms){int index=index_of(lib,id);unsigned samples=0;FILE *file;if(index<0)return 0;file=verified_read(lib,id,&samples);lib->sounds[index].available=file!=NULL;if(file)fclose(file);if(duration_ms)*duration_ms=(samples*1000+23999)/24000;return lib->sounds[index].available;}
void desk_sounds_refresh(DeskSoundLibrary *lib){if(lib)for(unsigned i=0;i<lib->count;i++)desk_sounds_resolve(lib,lib->sounds[i].id,NULL);}
static int index_save(const DeskSoundLibrary *lib){cJSON *root=cJSON_CreateObject(),*sounds=cJSON_AddArrayToObject(root,"sounds");char *json;int ok;cJSON_AddNumberToObject(root,"schemaVersion",1);for(unsigned i=0;i<lib->count;i++){const DeskSoundInfo *s=lib->sounds+i;cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"id",s->id);cJSON_AddStringToObject(v,"name",s->name);cJSON_AddNumberToObject(v,"bytes",s->bytes);cJSON_AddNumberToObject(v,"durationMs",s->duration_ms);cJSON_AddNumberToObject(v,"createdEpoch",(double)s->created);cJSON_AddItemToArray(sounds,v);}json=cJSON_PrintUnformatted(root);cJSON_Delete(root);if(!json)return 0;ok=write_atomic(lib,"catalog.json",json,strlen(json));free(json);return ok;}
static int unsigned_number(const cJSON *o,const char *key,uint64_t max,uint64_t *out){const cJSON *v=get(o,key);if(!cJSON_IsNumber(v)||!isfinite(v->valuedouble)||v->valuedouble<0||v->valuedouble>(double)max||floor(v->valuedouble)!=v->valuedouble)return 0;*out=(uint64_t)v->valuedouble;return 1;}
DeskSoundLibrary *desk_sounds_open(const char *state){
    DeskSoundLibrary *lib=calloc(1,sizeof(*lib));char path[SOUND_PATH],buffer[4097];FILE *file;size_t length;cJSON *root;const cJSON *list;uint64_t n;if(!lib)return NULL;
    if(!state||!path_join(state,"sounds",lib->directory)||!safe_directory(lib->directory,1)){strcpy(lib->warning,"音效目录不可用，请检查存储权限");return lib;}lib->writable=1;path_join(lib->directory,"catalog.json",path);file=safe_read(path);
    if(!file){
#ifdef _WIN32
        int missing=GetFileAttributesA(path)==INVALID_FILE_ATTRIBUTES&&GetLastError()==ERROR_FILE_NOT_FOUND;
#else
        struct stat st;int missing=lstat(path,&st)&&errno==ENOENT;
#endif
        if(missing)return lib;goto invalid;
    }
    length=fread(buffer,1,4097,file);fclose(file);if(!length||length>4096||memchr(buffer,0,length))goto invalid;buffer[length]=0;root=cJSON_ParseWithOpts(buffer,NULL,1);if(!root)goto invalid;
    list=get(root,"sounds");if(!unsigned_number(root,"schemaVersion",1,&n)||n!=1||!cJSON_IsArray(list)||cJSON_GetArraySize(list)>4){cJSON_Delete(root);goto invalid;}
    for(const cJSON *v=list->child;v;v=v->next){DeskSoundInfo *s=lib->sounds+lib->count;const char *id=text(v,"id"),*name=text(v,"name");if(!desk_sound_id_valid(id)||!valid_name(name)||index_of(lib,id)>=0||!unsigned_number(v,"bytes",DESK_SOUND_MAX_BYTES,&n)||n<46){cJSON_Delete(root);goto invalid;}s->bytes=(unsigned)n;strcpy(s->id,id);strcpy(s->sha256,id+7);strcpy(s->name,name);if(!unsigned_number(v,"durationMs",15000,&n)||!n){cJSON_Delete(root);goto invalid;}s->duration_ms=(unsigned)n;if(!unsigned_number(v,"createdEpoch",4102444799,&n)){cJSON_Delete(root);goto invalid;}s->created=(int64_t)n;lib->count++;}cJSON_Delete(root);desk_sounds_refresh(lib);return lib;
invalid:lib->count=0;lib->writable=0;strcpy(lib->warning,"音效目录索引损坏，保留原文件；自定义音效将回退为提示音");return lib;
}
void desk_sounds_close(DeskSoundLibrary *library){free(library);}
static int base64_digit(unsigned char c){if(c>='A'&&c<='Z')return c-'A';if(c>='a'&&c<='z')return c-'a'+26;if(c>='0'&&c<='9')return c-'0'+52;return c=='+'?62:c=='/'?63:-1;}
static unsigned char *decode(const char *encoded,size_t *size){size_t n=encoded?strlen(encoded):0,padding=0,out=0;unsigned char *bytes;if(!n||n%4||n>960060)return NULL;if(encoded[n-1]=='=')padding++;if(encoded[n-2]=='=')padding++;*size=n/4*3-padding;if(*size>DESK_SOUND_MAX_BYTES||*size<46)return NULL;bytes=malloc(*size);if(!bytes)return NULL;for(size_t i=0;i<n;i+=4){int a=base64_digit(encoded[i]),b=base64_digit(encoded[i+1]),c=encoded[i+2]=='='?0:base64_digit(encoded[i+2]),d=encoded[i+3]=='='?0:base64_digit(encoded[i+3]);int last=i+4==n;if(a<0||b<0||c<0||d<0||(!last&&(encoded[i+2]=='='||encoded[i+3]=='='))||(encoded[i+2]=='='&&encoded[i+3]!='=')||(last&&padding==2&&(b&15))||(last&&padding==1&&(c&3))){free(bytes);return NULL;}uint32_t value=((unsigned)a<<18)|((unsigned)b<<12)|((unsigned)c<<6)|(unsigned)d;bytes[out++]=(unsigned char)(value>>16);if(out<*size)bytes[out++]=(unsigned char)(value>>8);if(out<*size)bytes[out++]=(unsigned char)value;}return bytes;}
static void time_json(cJSON *v,int64_t epoch){if(epoch<1704067200||epoch>4102444799){cJSON_AddNullToObject(v,"createdAt");return;}int y=1970,m=0;int days_month[]={31,28,31,30,31,30,31,31,30,31,30,31};int64_t days=epoch/86400;int seconds=(int)(epoch%86400);while(days>=(y%4==0&&(y%100!=0||y%400==0)?366:365)){days-=y%4==0&&(y%100!=0||y%400==0)?366:365;y++;}days_month[1]+=y%4==0&&(y%100!=0||y%400==0);while(days>=days_month[m])days-=days_month[m++];char iso[32];snprintf(iso,sizeof(iso),"%04d-%02d-%02dT%02d:%02d:%02dZ",y,m+1,(int)days+1,seconds/3600,seconds/60%60,seconds%60);cJSON_AddStringToObject(v,"createdAt",iso);}
cJSON *desk_sound_json(const DeskSoundInfo *sound,int referenced){cJSON *v=cJSON_CreateObject();cJSON_AddStringToObject(v,"id",sound->id);cJSON_AddStringToObject(v,"name",sound->name);cJSON_AddStringToObject(v,"sha256",sound->sha256);cJSON_AddNumberToObject(v,"bytes",sound->bytes);cJSON_AddNumberToObject(v,"durationMs",sound->duration_ms);time_json(v,sound->created);cJSON_AddBoolToObject(v,"referenced",referenced);cJSON_AddBoolToObject(v,"available",sound->available);return v;}
int desk_sounds_upload(DeskSoundLibrary *lib,const cJSON *body,int64_t utc,cJSON **result){
    const char *name=text(body,"name"),*sha=text(body,"sha256"),*base64=text(body,"wavBase64");size_t size;unsigned samples;unsigned char *bytes,digest[32];char computed[65],id[72],leaf[80],path[SOUND_PATH];DscSha256 hash;DeskSoundLibrary candidate;int index,existed;uint64_t used=0;*result=NULL;
    if(!lib||!lib->writable)return fail(result,503,"clock_sound_storage_unavailable","音效库不可写，请检查存储状态");
    if(!cJSON_IsObject(body)||!valid_name(name)||!hex64(sha))return fail(result,400,"clock_sound_invalid_input","请提供有效音效名称和小写 SHA256");
    if(!base64||strlen(base64)>960060)return fail(result,413,"clock_sound_too_large","音效最长 15 秒，上传数据超过限制");
    bytes=decode(base64,&size);if(!bytes)return fail(result,400,"clock_sound_invalid_base64","音效编码无效或文件大小不符合要求");
    if(!wav_header(bytes,size,&samples)){free(bytes);return fail(result,400,"clock_sound_invalid_wav","仅支持 24kHz 单声道 16bit PCM WAV，最长 15 秒");}
    dsc_sha_init(&hash);dsc_sha_update(&hash,bytes,size);dsc_sha_final(&hash,digest);dsc_sha_hex(digest,computed);if(strcmp(sha,computed)){free(bytes);return fail(result,400,"clock_sound_hash_mismatch","音效校验失败，请重新上传");}
    snprintf(id,sizeof(id),"custom-%s",computed);index=index_of(lib,id);existed=index>=0;if(index<0&&lib->count>=4){free(bytes);return fail(result,409,"clock_sound_library_full","最多保存 4 个自定义音效，请先删除未使用的音效");}
    for(unsigned i=0;i<lib->count;i++)if((int)i!=index)used+=lib->sounds[i].bytes;
    if(used+size>DESK_SOUND_LIBRARY_BYTES||desk_sounds_free_bytes(lib)<size+8192+131072){free(bytes);return fail(result,507,"clock_sound_no_space","设备存储空间不足，需保留至少 128KiB 空闲空间");}
    candidate=*lib;if(index<0)index=(int)candidate.count++;DeskSoundInfo *s=candidate.sounds+index;memset(s,0,sizeof(*s));strcpy(s->id,id);strcpy(s->sha256,computed);strcpy(s->name,name);s->bytes=(unsigned)size;s->duration_ms=(samples*1000+23999)/24000;s->created=existed?lib->sounds[index].created:(utc>=1704067200&&utc<=4102444799?utc:0);s->available=1;
    snprintf(leaf,sizeof(leaf),"%s.wav",id);int wrote=write_atomic(lib,leaf,bytes,size);free(bytes);if(!wrote)return fail(result,500,"clock_sound_save_failed","音效保存失败，原有音效保留");
    if(!index_save(&candidate)){if(!existed&&sound_path(lib,id,path))safe_unlink(path);return fail(result,500,"clock_sound_save_failed","音效索引保存失败，原有列表保留");}
    *lib=candidate;*result=desk_sound_json(lib->sounds+index,0);return existed?200:201;
}
int desk_sounds_delete(DeskSoundLibrary *lib,const char *id,int referenced,cJSON **result){
    DeskSoundLibrary candidate;int index;char path[SOUND_PATH];*result=NULL;if(!desk_sound_id_valid(id))return fail(result,400,"clock_sound_invalid_id","音效标识无效");if(!lib||!lib->writable)return fail(result,503,"clock_sound_storage_unavailable","音效库不可写");index=index_of(lib,id);if(index<0)return fail(result,404,"clock_sound_not_found","未找到该音效");if(referenced)return fail(result,409,"clock_sound_in_use","计时器、闹钟或试听正在使用此音效，请先切换音效");
    candidate=*lib;memmove(candidate.sounds+index,candidate.sounds+index+1,(candidate.count-(unsigned)index-1)*sizeof(*candidate.sounds));candidate.count--;
    if(!index_save(&candidate))return fail(result,500,"clock_sound_save_failed","音效列表保存失败，文件保留");
    if(!sound_path(lib,id,path)||!safe_unlink(path)){(void)index_save(lib);return fail(result,500,"clock_sound_delete_failed","音效文件无法安全删除，列表保留");}
    *lib=candidate;*result=cJSON_CreateObject();cJSON_AddStringToObject(*result,"deleted",id);return 200;
}
