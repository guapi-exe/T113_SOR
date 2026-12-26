#define _GNU_SOURCE
#include "firmware_device.h"
#include "update_sha256.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#ifdef __linux__
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
extern char **environ;

typedef struct {
    int existed,temporary_owned,linked_backup;unsigned mode;uint64_t bytes;char sha256[65];
    char target[FW_PATH_BYTES],temporary[FW_PATH_BYTES],backup[FW_PATH_BYTES];
} Original;
typedef struct {char data[8193],*argv[129],cwd[FW_PATH_BYTES];uint64_t start;int argc;} Invocation;
static uint64_t monotonic_ms(void){struct timespec ts;if(clock_gettime(CLOCK_MONOTONIC,&ts))return 0;return (uint64_t)ts.tv_sec*1000+ts.tv_nsec/1000000;}
static void nap(unsigned ms){struct timespec ts={ms/1000,(long)(ms%1000)*1000000};while(nanosleep(&ts,&ts)&&errno==EINTR){}}
static int error_set(char *error,const char *text){snprintf(error,FW_ERROR_BYTES,"%s",text);return 0;}
static const char *string(const cJSON *o,const char *key){const cJSON *v=cJSON_GetObjectItemCaseSensitive(o,key);return cJSON_IsString(v)?v->valuestring:"";}
static int number_equals(const cJSON *o,const char *key,long value){const cJSON *v=cJSON_GetObjectItemCaseSensitive(o,key);return cJSON_IsNumber(v)&&v->valuedouble==(double)value;}
static int proc_read(long pid,const char *leaf,char *data,size_t maximum,size_t *length){
    char path[80];int fd;ssize_t n;size_t used=0;snprintf(path,sizeof(path),"/proc/%ld/%s",pid,leaf);fd=open(path,O_RDONLY|O_CLOEXEC);if(fd<0)return 0;
    while(used<maximum){n=read(fd,data+used,maximum-used);if(n<0&&errno==EINTR)continue;if(n<0){close(fd);return 0;}if(!n)break;used+=(size_t)n;}
    {char extra;do{n=read(fd,&extra,1);}while(n<0&&errno==EINTR);if(n!=0){close(fd);return 0;}}close(fd);*length=used;return 1;
}
static uint64_t process_start(long pid){
    char data[2048],*end,*p,*tail;size_t length;int field;unsigned long long value;
    if(!proc_read(pid,"stat",data,sizeof(data)-1,&length))return 0;data[length]=0;end=strrchr(data,')');if(!end||end[1]!=' ')return 0;p=end+2;
    for(field=3;field<22;field++){p=strchr(p,' ');if(!p)return 0;while(*p==' ')p++;}
    errno=0;value=strtoull(p,&tail,10);return errno||tail==p?0:(uint64_t)value;
}
static int pid_matches(long pid,const char *binary,uint64_t start){
    char proc[64],target[FW_PATH_BYTES];ssize_t n;struct stat a,b;
    if(pid<=1||!start||process_start(pid)!=start)return 0;snprintf(proc,sizeof(proc),"/proc/%ld/exe",pid);n=readlink(proc,target,sizeof(target)-1);if(n<0||n>=(ssize_t)sizeof(target)-1)return 0;target[n]=0;
    return !strcmp(target,binary)&&!stat(proc,&a)&&!lstat(binary,&b)&&S_ISREG(b.st_mode)&&a.st_dev==b.st_dev&&a.st_ino==b.st_ino;
}
/* The original process may legitimately run from /. This is only a read-only
 * cwd identity: update roots and write paths still use the strict shared
 * validators, which require a nonempty final component and reject /. */
static int invocation_cwd(const char *path,char normalized[FW_PATH_BYTES],char *error){
    if(path&&!strcmp(path,"/")){
        int fd=open("/",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
        if(fd<0)return error_set(error,"Cannot inspect original root working directory");
        close(fd);strcpy(normalized,"/");return 1;
    }
    return fw_absolute_directory(path,normalized,error);
}
static int invocation_path(char out[FW_PATH_BYTES],const char *cwd,const char *argument){
    int n;if(!argument||!*argument)return 0;
    if(argument[0]=='/'){if(strlen(argument)>=FW_PATH_BYTES)return 0;strcpy(out,argument);return 1;}
    if(!strcmp(cwd,"/")){n=snprintf(out,FW_PATH_BYTES,"/%s",argument);return n>0&&n<FW_PATH_BYTES;}
    return fw_join(out,cwd,argument);
}
static int capture_invocation(long pid,const FwManifest *m,int port,Invocation *out,char *error){
    char path[80],normalized[FW_PATH_BYTES],cards[FW_PATH_BYTES],expected_cards[FW_PATH_BYTES];size_t size,at=0;ssize_t n;int state_found=0,port_found=0,i,cards_found=0;
    memset(out,0,sizeof(*out));if(!proc_read(pid,"cmdline",out->data,8192,&size)||!size||out->data[size-1])return error_set(error,"Original runtime argv exceeds 8 KiB or is malformed");
    while(at<size){size_t length=strlen(out->data+at);if(out->argc>=128||!length)return error_set(error,"Original argv contains invalid arguments");out->argv[out->argc++]=out->data+at;at+=length+1;}out->argv[out->argc]=NULL;
    snprintf(path,sizeof(path),"/proc/%ld/cwd",pid);n=readlink(path,out->cwd,sizeof(out->cwd)-1);if(n<0||n>=(ssize_t)sizeof(out->cwd)-1)return error_set(error,"Cannot capture original working directory");out->cwd[n]=0;if(!invocation_cwd(out->cwd,normalized,error)||strcmp(normalized,out->cwd))return 0;
    for(i=1;i<out->argc;i++){
        if(!strcmp(out->argv[i],"--state")&&i+1<out->argc){const char *arg=out->argv[++i];char resolved[FW_PATH_BYTES];if(state_found++)return error_set(error,"Duplicate state option in runtime argv");if(!invocation_path(resolved,out->cwd,arg)||!fw_absolute_directory(resolved,normalized,error)||strcmp(normalized,m->state_root))return error_set(error,"Original runtime state does not match the staged package");}
        else if(!strcmp(out->argv[i],"--port")&&i+1<out->argc){char *end;long value=strtol(out->argv[++i],&end,10);if(port_found++||*end||value!=port)return error_set(error,"Original runtime port does not match activation request");}
        else if(!strcmp(out->argv[i],"--cards")&&i+1<out->argc){const char *arg=out->argv[++i];if(cards_found++)return error_set(error,"Duplicate card directory in runtime argv");if(!invocation_path(cards,out->cwd,arg))return error_set(error,"Original card directory path is too long or empty");}
    }
    if(!state_found||(!port_found&&port!=17832))return error_set(error,"Explicit stable state path and matching port are required");
    for(i=0;i<(int)m->count;i++)if(!strncmp(m->files[i].path,"cards/",6)){if(!cards_found){if(!invocation_path(cards,out->cwd,"cards"))return 0;}if(!fw_join(expected_cards,m->root,"cards")||!fw_absolute_directory(cards,normalized,error)||strcmp(normalized,expected_cards))return error_set(error,"Runtime cards path differs from the allowed application root");break;}
    out->start=process_start(pid);return out->start!=0;
}
static int wait_socket(int fd,int writing,unsigned milliseconds){fd_set set;struct timeval tv;int rc;FD_ZERO(&set);FD_SET(fd,&set);tv.tv_sec=milliseconds/1000;tv.tv_usec=(milliseconds%1000)*1000;do{rc=select(fd+1,writing?NULL:&set,writing?&set:NULL,NULL,&tv);}while(rc<0&&errno==EINTR);return rc>0;}
static int health(int port,const FwManifest *m,const char *version){
    static const char request[]="GET /v1/health HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0),flags,error=0,ok=0;struct sockaddr_in address;char response[16385],*body,*header_end;size_t used=0,sent=0;socklen_t len=sizeof(error);uint64_t end=monotonic_ms()+1200;cJSON *json=NULL;
    if(fd<0||fd>=FD_SETSIZE){if(fd>=0)close(fd);return 0;}flags=fcntl(fd,F_GETFL,0);if(flags<0||fcntl(fd,F_SETFL,flags|O_NONBLOCK)){close(fd);return 0;}
    memset(&address,0,sizeof(address));address.sin_family=AF_INET;address.sin_port=htons((unsigned short)port);address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if(connect(fd,(struct sockaddr*)&address,sizeof(address))&&errno!=EINPROGRESS)goto done;
    if(!wait_socket(fd,1,500)||getsockopt(fd,SOL_SOCKET,SO_ERROR,&error,&len)||error)goto done;
    while(sent<sizeof(request)-1){ssize_t n=send(fd,request+sent,sizeof(request)-1-sent,MSG_NOSIGNAL);if(n>0)sent+=(size_t)n;else if((errno==EAGAIN||errno==EINTR)&&monotonic_ms()<end){if(!wait_socket(fd,1,100))goto done;}else goto done;}
    while(used<sizeof(response)-1&&monotonic_ms()<end){ssize_t n;if(!wait_socket(fd,0,100))continue;n=recv(fd,response+used,sizeof(response)-1-used,0);if(n>0)used+=(size_t)n;else if(!n)break;else if(errno!=EAGAIN&&errno!=EINTR)goto done;}
    response[used]=0;if(used<16||memchr(response,0,used)||strncmp(response,"HTTP/1.1 200 ",13))goto done;header_end=strstr(response,"\r\n\r\n");if(!header_end)goto done;body=header_end+4;
    json=cJSON_ParseWithOpts(body,NULL,1);if(json&&cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(json,"ok"))&&!strcmp(string(json,"model"),"t113-s3")&&!strcmp(string(json,"deviceId"),m->device_id)&&!strcmp(string(json,"runtimeVersion"),version))ok=1;
done:cJSON_Delete(json);close(fd);return ok;
}
/* Matching JSON alone is insufficient for a same-version update: a lingering
 * process could answer the health request. Require the expected PID itself to
 * own the listening TCP inode, in its own network namespace, before and after
 * accepting health. This also rejects a child that has not bound its port. */
static int pid_listens(long pid,int port){
    char path[96],link[128],line[512],address[9];DIR *directory;struct dirent *entry;uint64_t sockets[128];unsigned count=0,visited=0;FILE *table;
    snprintf(path,sizeof(path),"/proc/%ld/fd",pid);directory=opendir(path);if(!directory)return 0;
    while((entry=readdir(directory))&&visited++<4096){char *end;unsigned long number;ssize_t n;unsigned long long inode;char extra;
        if(entry->d_name[0]<'0'||entry->d_name[0]>'9')continue;errno=0;number=strtoul(entry->d_name,&end,10);if(errno||*end||number>INT32_MAX)continue;
        snprintf(path,sizeof(path),"/proc/%ld/fd/%lu",pid,number);n=readlink(path,link,sizeof(link)-1);if(n<0||n>=(ssize_t)sizeof(link)-1)continue;link[n]=0;
        if(sscanf(link,"socket:[%llu]%c",&inode,&extra)==1){if(count>=128){closedir(directory);return 0;}sockets[count++]=(uint64_t)inode;}
    }
    closedir(directory);if(!count)return 0;snprintf(path,sizeof(path),"/proc/%ld/net/tcp",pid);table=fopen(path,"r");if(!table)return 0;visited=0;
    while(fgets(line,sizeof(line),table)&&visited++<8192){unsigned local_port,state;unsigned long long inode;unsigned i;
        if(sscanf(line," %*u: %8[0-9a-fA-F]:%x %*s %x %*s %*s %*s %*u %*u %llu",address,&local_port,&state,&inode)!=4||local_port!=(unsigned)port||state!=0x0a)continue;
        for(i=0;i<count;i++)if(sockets[i]==(uint64_t)inode){fclose(table);return 1;}
    }fclose(table);return 0;
}
static int target_parent(const FwManifest *m,const char *relative,char parent[FW_PATH_BYTES],char *error){
    char full[FW_PATH_BYTES],top[FW_PATH_BYTES],*slash;int fd;struct stat st;
    if(!fw_join(full,m->root,relative))return 0;strcpy(parent,full);slash=strrchr(parent,'/');if(!slash)return 0;*slash=0;
    if(!strncmp(relative,"cards/",6)){if(!fw_join(top,m->root,"cards")||!fw_directory(top,0,0,error))return 0;fd=open(top,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);if(fd<0)return 0;if(fstat(fd,&st)||st.st_uid!=geteuid()||(st.st_mode&0022)){close(fd);return error_set(error,"Application cards directory is writable by another user");}close(fd);if(!fw_directory(parent,1,0,error))return 0;}
    else if(!fw_directory(parent,0,0,error))return 0;
    fd=open(parent,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);if(fd<0)return 0;if(fstat(fd,&st)||st.st_uid!=geteuid()||(st.st_mode&0022)){close(fd);return error_set(error,"Target parent must be owned and not writable by other users");}close(fd);return 1;
}
static int copy_file(const char *source,const char *destination,uint64_t bytes,unsigned mode,char *error){
    int in=-1,out=-1,ok=0;unsigned char buffer[8192];uint64_t total=0;ssize_t n;
    in=fw_open_regular(source,0,0,0,error);if(in<0)goto done;out=fw_open_regular(destination,1,1,1,error);if(out<0)goto done;
    while((n=read(in,buffer,sizeof(buffer)))!=0){if(n<0&&errno==EINTR)continue;if(n<0||(uint64_t)n>bytes-total||!fw_write_all(out,buffer,(size_t)n))goto done;total+=(uint64_t)n;}
    if(total!=bytes||fchmod(out,mode)||!fw_sync_file(out))goto done;
    {char parent[FW_PATH_BYTES],checked[FW_PATH_BYTES],*slash;int directory;snprintf(parent,sizeof(parent),"%s",destination);slash=strrchr(parent,'/');if(!slash)goto done;*slash=0;if(!fw_absolute_directory(parent,checked,error))goto done;directory=open(checked,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);if(directory<0)goto done;if(fsync(directory)){close(directory);goto done;}close(directory);}ok=1;
done:if(in>=0)close(in);if(out>=0)close(out);if(!ok){if(out>=0){char ignored[FW_ERROR_BYTES];fw_safe_remove(destination,ignored);}error_set(error,"File copy/flush failed; original application has not been committed");}return ok;
}
static int journal(const FwManifest *m,const Original old[FW_MAX_FILES],unsigned prepared,unsigned installed,char *error){
    cJSON *v=cJSON_CreateObject(),*files=cJSON_AddArrayToObject(v,"files");unsigned i;int ok;cJSON_AddStringToObject(v,"jobId",m->job_id);cJSON_AddNumberToObject(v,"installedCount",installed);cJSON_AddStringToObject(v,"root",m->root);
    for(i=0;i<prepared;i++){cJSON *f=cJSON_CreateObject();cJSON_AddStringToObject(f,"path",m->files[i].path);cJSON_AddBoolToObject(f,"existed",old[i].existed);cJSON_AddNumberToObject(f,"bytes",(double)old[i].bytes);cJSON_AddNumberToObject(f,"mode",old[i].mode);cJSON_AddStringToObject(f,"sha256",old[i].sha256);cJSON_AddItemToArray(files,f);}ok=fw_atomic_json(m->stage,"journal.json",v,error);cJSON_Delete(v);return ok;
}
static int prepare(const FwManifest *m,Original old[FW_MAX_FILES],char *error){
    char rollback[FW_PATH_BYTES],payload[FW_PATH_BYTES],source[FW_PATH_BYTES],parent[FW_PATH_BYTES],leaf[128],digest[65];unsigned i;int kind;struct stat st;
    if(!fw_join(rollback,m->stage,"rollback")||!fw_directory(rollback,1,1,error)||!fw_join(payload,m->stage,"payload"))return 0;
    for(i=0;i<m->count;i++){
        if(!target_parent(m,m->files[i].path,parent,error)||!fw_join(old[i].target,m->root,m->files[i].path))return 0;
        snprintf(leaf,sizeof(leaf),".dsc-update-%s-%u.new",m->job_id,i);if(!fw_join(old[i].temporary,parent,leaf))return 0;
        snprintf(leaf,sizeof(leaf),"%02u.old",i);if(!fw_join(old[i].backup,rollback,leaf))return 0;
        kind=fw_regular_size(old[i].target,&old[i].bytes,1,error);if(!kind)return 0;old[i].existed=kind==1;old[i].mode=!strcmp(m->files[i].path,"bin/t113-desk")?0755:0644;
        if(old[i].existed){
            if(lstat(old[i].target,&st)||st.st_uid!=geteuid()||(st.st_mode&0022))return error_set(error,"Existing target must be owned and not writable by other users");old[i].mode=(unsigned)st.st_mode&0777;
#ifdef DSC_PROTECTED_CORE
            if(fw_compact_core(m)){
                if(!fw_link_backup(old[i].target,old[i].backup,error))return 0;
                old[i].linked_backup=1;
            }else
#endif
            if(!copy_file(old[i].target,old[i].backup,old[i].bytes,0600,error))return 0;
            if(!fw_file_hash(old[i].backup,old[i].bytes,old[i].sha256,0,error))return 0;
            if(!fw_file_hash(old[i].target,old[i].bytes,digest,0,error)||strcmp(digest,old[i].sha256))return error_set(error,"Original file changed while creating rollback copy");
        }
        if(!fw_join(source,payload,m->files[i].path))return 0;
#ifdef DSC_PROTECTED_CORE
        if(!strcmp(m->files[i].path,"bin/t113-desk")){
            if(!fw_open_sealed(m,source,old[i].temporary,error))return 0;
            old[i].temporary_owned=1;
        }else
#endif
        {
            if(!copy_file(source,old[i].temporary,m->files[i].bytes,0600,error))return 0;
            old[i].temporary_owned=1;
            if(!fw_file_hash(old[i].temporary,m->files[i].bytes,digest,!strcmp(m->files[i].path,"bin/t113-desk"),error)||strcmp(digest,m->files[i].sha256))return error_set(error,"Prepared target does not match verified package");
        }
        {int fd=fw_open_regular(old[i].temporary,0,0,1,error);if(fd<0)return 0;if(fchmod(fd,!strcmp(m->files[i].path,"bin/t113-desk")?0755:0644)||!fw_sync_file(fd)){close(fd);return 0;}close(fd);}
        if(!journal(m,old,i+1,0,error))return 0;
    }return 1;
}
static void clean_temps(const FwManifest *m,Original old[FW_MAX_FILES]){unsigned i;char ignored[FW_ERROR_BYTES];for(i=0;i<m->count;i++)if(old[i].temporary_owned)fw_safe_remove(old[i].temporary,ignored);}
static int original_gone(long pid,uint64_t start){char data[2048],*p;size_t length;uint64_t current=process_start(pid);if(current&&current!=start)return 1;if(!current&&kill((pid_t)pid,0)<0&&errno==ESRCH)return 1;if(!proc_read(pid,"stat",data,sizeof(data)-1,&length))return 0;data[length]=0;p=strrchr(data,')');return p&&p[1]==' '&&(p[2]=='Z'||p[2]=='X');}
static int stop_original(long pid,const char *binary,uint64_t start,char *error){
    uint64_t deadline;if(!pid_matches(pid,binary,start))return error_set(error,"Original PID identity changed; refusing to signal it");
    if(kill((pid_t)pid,SIGTERM))return error_set(error,"Cannot request original runtime shutdown");deadline=monotonic_ms()+10000;
    while(monotonic_ms()<deadline){if(original_gone(pid,start))return 1;nap(100);}return error_set(error,"Original runtime did not stop; no application file was replaced");
}
static int runtime_pid(const FwManifest *m,long pid,char *error){
    char path[FW_PATH_BYTES],temporary[FW_PATH_BYTES],value[32];int fd,ok;
    if(!fw_join(path,m->root,"runtime.pid")||!fw_join(temporary,m->root,".runtime.pid.update"))return 0;
    {uint64_t size;int kind=fw_regular_size(temporary,&size,1,error);if(kind==1){int check=fw_open_regular(temporary,0,0,1,error);if(check<0)return 0;close(check);if(!fw_safe_remove(temporary,error))return 0;}else if(!kind)return 0;}
    fd=fw_open_regular(temporary,1,1,1,error);if(fd<0)return 0;snprintf(value,sizeof(value),"%ld\n",pid);ok=fw_write_all(fd,value,strlen(value))&&fw_sync_file(fd);close(fd);return ok&&fw_safe_rename(temporary,path,error);
}
static pid_t start_runtime(const FwManifest *m,const Invocation *inv,char *error){
    char binary[FW_PATH_BYTES],logpath[FW_PATH_BYTES];int execfd,pipefd[2],logfd;pid_t pid;int child_errno=0;ssize_t count;
    if(!fw_join(binary,m->root,"bin/t113-desk")||!fw_join(logpath,m->stage,"runtime.log"))return -1;
    execfd=fw_open_regular(binary,0,0,0,error);if(execfd<0)return -1;logfd=fw_open_regular(logpath,1,0,1,error);if(logfd<0){close(execfd);return -1;}lseek(logfd,0,SEEK_END);
    if(pipe2(pipefd,O_CLOEXEC)){close(execfd);close(logfd);return -1;}
    pid=fork();if(!pid){long max;close(pipefd[0]);setsid();if(chdir(inv->cwd)){child_errno=errno;write(pipefd[1],&child_errno,sizeof(child_errno));_exit(125);}dup2(logfd,STDOUT_FILENO);dup2(logfd,STDERR_FILENO);{int input=open("/dev/null",O_RDONLY);if(input>=0){dup2(input,STDIN_FILENO);if(input>2)close(input);}}max=sysconf(_SC_OPEN_MAX);if(max<0||max>65536)max=65536;for(int fd=3;fd<max;fd++)if(fd!=pipefd[1]&&fd!=execfd)close(fd);fexecve(execfd,inv->argv,environ);child_errno=errno;write(pipefd[1],&child_errno,sizeof(child_errno));_exit(126);}
    close(execfd);close(logfd);close(pipefd[1]);if(pid<0){close(pipefd[0]);return -1;}
    if(!wait_socket(pipefd[0],0,3000)){close(pipefd[0]);kill(pid,SIGTERM);waitpid(pid,NULL,0);error_set(error,"Runtime exec acknowledgement timed out");return -1;}
    do{count=read(pipefd[0],&child_errno,sizeof(child_errno));}while(count<0&&errno==EINTR);close(pipefd[0]);if(count!=0){waitpid(pid,NULL,0);error_set(error,"Runtime exec failed");return -1;}
    if(!runtime_pid(m,(long)pid,error)){kill(pid,SIGTERM);waitpid(pid,NULL,0);return -1;}return pid;
}
static int healthy_runtime(pid_t pid,const FwManifest *m,int port,const char *version){
    char binary[FW_PATH_BYTES];uint64_t deadline=monotonic_ms()+30000,start=0;int status;
    fw_join(binary,m->root,"bin/t113-desk");while(monotonic_ms()<deadline){if(waitpid(pid,&status,WNOHANG)==pid)return 0;if(!start)start=process_start(pid);if(start&&pid_matches(pid,binary,start)&&pid_listens(pid,port)&&health(port,m,version)&&pid_matches(pid,binary,start)&&pid_listens(pid,port))return 1;nap(200);}return 0;
}
static int stop_child(pid_t pid){
    int status;pid_t result;uint64_t deadline;if(pid<=1)return 1;result=waitpid(pid,&status,WNOHANG);if(result==pid||(result<0&&errno==ECHILD))return 1;kill(pid,SIGTERM);deadline=monotonic_ms()+5000;while(monotonic_ms()<deadline){result=waitpid(pid,&status,WNOHANG);if(result==pid||(result<0&&errno==ECHILD))return 1;nap(100);}kill(pid,SIGKILL);deadline=monotonic_ms()+2000;while(monotonic_ms()<deadline){result=waitpid(pid,&status,WNOHANG);if(result==pid||(result<0&&errno==ECHILD))return 1;nap(100);}return 0;
}
static int restore(const FwManifest *m,Original old[FW_MAX_FILES],unsigned installed,char *error){
    unsigned i;char digest[65];for(i=0;i<installed;i++){
        if(!old[i].existed){if(!fw_safe_remove(old[i].target,error))return 0;continue;}
        if(!fw_file_hash(old[i].backup,old[i].bytes,digest,0,error)||strcmp(digest,old[i].sha256))return error_set(error,"Rollback backup hash failed; manual recovery is required");
        if(old[i].linked_backup){
            if(!fw_safe_rename(old[i].backup,old[i].target,error))return 0;
            /* rename is a no-op if the original commit never changed the inode. */
            if(!fw_safe_remove(old[i].backup,error))return 0;
            old[i].linked_backup=0;continue;
        }
        if(!fw_safe_remove(old[i].temporary,error)||!copy_file(old[i].backup,old[i].temporary,old[i].bytes,old[i].mode,error)||!fw_safe_rename(old[i].temporary,old[i].target,error))return 0;
    }return 1;
}
static void marker_clear(const char *updates,const char *job){char path[FW_PATH_BYTES],error[FW_ERROR_BYTES];cJSON *value;fw_join(path,updates,"activating.json");value=fw_read_json(path,8192,error);if(value&&!strcmp(string(value,"jobId"),job))fw_safe_remove(path,error);cJSON_Delete(value);}
static int helper_identity(const char *root,char *error){char expected[FW_PATH_BYTES],actual[FW_PATH_BYTES];ssize_t n;struct stat a,b;fw_join(expected,root,"bin/dsc-update-helper");n=readlink("/proc/self/exe",actual,sizeof(actual)-1);if(n<0||n>=(ssize_t)sizeof(actual)-1)return 0;actual[n]=0;if(strcmp(actual,expected)||stat("/proc/self/exe",&a)||lstat(expected,&b)||a.st_dev!=b.st_dev||a.st_ino!=b.st_ino||!S_ISREG(b.st_mode)||b.st_uid!=geteuid()||(b.st_mode&0022))return error_set(error,"Helper executable is not the controlled application helper");return 1;}
static int apply(const char *root,const char *stage,long original_pid,int port){
    FwManifest m;Original old[FW_MAX_FILES];Invocation inv;char error[FW_ERROR_BYTES]="Update preflight failed",ignored[FW_ERROR_BYTES],actual[FW_PATH_BYTES],updates[FW_PATH_BYTES],lockpath[FW_PATH_BYTES],binary[FW_PATH_BYTES],marker_path[FW_PATH_BYTES];int lock=-1,stopped=0,success=0;unsigned installed=0,i;pid_t child=-1;cJSON *marker=NULL,*state=NULL;
    memset(old,0,sizeof(old));umask(0077);signal(SIGPIPE,SIG_IGN);
    if(!fw_absolute_directory(root,actual,error)||strcmp(root,actual)||!helper_identity(root,error)||!fw_manifest_load(stage,&m,error)||strcmp(root,m.root)||!fw_running_root(original_pid,actual,error)||strcmp(root,actual))goto early;
    fw_join(updates,m.state_root,"updates");fw_join(lockpath,updates,".lock");lock=fw_open_regular(lockpath,1,0,1,error);if(lock<0)goto early;
    {uint64_t until=monotonic_ms()+5000;while(flock(lock,LOCK_EX|LOCK_NB)){if(errno!=EWOULDBLOCK||monotonic_ms()>=until){error_set(error,"Updater lock unavailable");goto early;}nap(50);}}
    fw_join(marker_path,updates,"activating.json");marker=fw_read_json(marker_path,8192,error);state=fw_status_read(&m,error);
    if(!marker||strcmp(string(marker,"jobId"),m.job_id)||!number_equals(marker,"sourcePid",original_pid)||!number_equals(marker,"helperPid",(long)getpid())||!state||strcmp(string(state,"state"),"activating")){error_set(error,"Activation authorization marker does not identify this helper");goto early;}
    cJSON_Delete(marker);marker=NULL;cJSON_Delete(state);state=NULL;
    fw_join(binary,root,"bin/t113-desk");
    /* The reply leaves the HTTP process before we request shutdown. */
    nap(600);
    if(!capture_invocation(original_pid,&m,port,&inv,error)||!pid_matches(original_pid,binary,inv.start)||!pid_listens(original_pid,port)||!health(port,&m,m.base_version)||!fw_verify_files(&m,error)||!fw_space_check(&m,0,error)){if(!*error)error_set(error,"Original health or staged package preflight failed");goto failure;}
    if(!prepare(&m,old,error))goto failure;
    if(!fw_status_write(&m,"activating",96,"Rollback copies are durable; stopping the verified original runtime",error)||!stop_original(original_pid,binary,inv.start,error))goto failure;
    stopped=1;
    for(i=0;i<m.count;i++){
        /* Journal intent before rename; restoring an unchanged original is
         * safe if rename fails or the process is interrupted here. */
        installed=i+1;if(!journal(&m,old,m.count,installed,error)||!fw_safe_rename(old[i].temporary,old[i].target,error))goto failure;
    }
    if(!fw_status_write(&m,"activating",98,"Starting the new runtime and checking device identity/version",error))goto failure;
    child=start_runtime(&m,&inv,error);if(child<0||!healthy_runtime(child,&m,port,m.version)){error_set(error,"New runtime failed the model, identity or version health check");goto failure;}
    if(!fw_status_write(&m,"complete",100,old[0].linked_backup?"Protected core healthy; rollback journal retained":"Application update healthy; original files retained for rollback audit",error))goto failure;
    if(old[0].linked_backup)fw_safe_remove(old[0].backup,ignored);
    success=1;marker_clear(updates,m.job_id);goto done;
failure:
    if(child>0){if(!stop_child(child)){fw_status_write(&m,"failed",100,"New runtime could not be stopped; journal and activation lock retained for manual recovery",ignored);goto done;}child=-1;}
    if(stopped){
        if(restore(&m,old,installed,ignored)){
            child=start_runtime(&m,&inv,ignored);
            if(child>0&&healthy_runtime(child,&m,port,m.base_version))fw_status_write(&m,"rolled-back",100,"New application failed validation; previous application restored and healthy",ignored);
            else{if(child>0&&!stop_child(child)){fw_status_write(&m,"failed",100,"Rollback runtime could not be stopped or verified; manual recovery required",ignored);goto done;}fw_status_write(&m,"failed",100,"Rollback files restored but previous application could not become healthy; manual recovery required",ignored);}
        }else fw_status_write(&m,"failed",100,"Rollback restoration failed; inspect private journal and backups",ignored);
    }else fw_status_write(&m,"failed",100,error,ignored);
    if(!installed&&old[0].linked_backup)fw_safe_remove(old[0].backup,ignored);
    clean_temps(&m,old);marker_clear(updates,m.job_id);goto done;
early:
    /* No destructive operation has happened. Only an authorized marker may
     * be cleared; an unrelated job is never altered. */
    fprintf(stderr,"Update helper refused: %s\n",error);
done:cJSON_Delete(marker);cJSON_Delete(state);if(lock>=0)close(lock);return success?0:1;
}
#endif

static int selftest(void){
    static const char *bad[]={"../bin/t113-desk","/bin/t113-desk","bin/../bin/t113-desk","cards/a/card.lua","cards/Ab/card.lua","cards/ab/../card.lua","cards/ab/card.lua/extra","cards/ab/config.json","cards/ab\\card.lua","boot/u-boot.bin"};unsigned i;FwManifest m;char error[FW_ERROR_BYTES];cJSON *manifest;
    if(!dsc_sha256_selftest()||!fw_path_valid("bin/t113-desk")||!fw_path_valid("cards/ai-usage/card.lua")||!fw_path_valid("cards/ab/manifest.json"))return 1;
    for(i=0;i<sizeof(bad)/sizeof(*bad);i++)if(fw_path_valid(bad[i]))return 1;
    if(fw_id_valid("../00000000000000000000000000000")||!fw_id_valid("0123456789abcdef0123456789abcdef")||fw_version_valid("..")||fw_version_valid("1.0/evil"))return 1;
    manifest=cJSON_Parse("{\"jobId\":\"0123456789abcdef0123456789abcdef\",\"version\":\"1.0\",\"baseVersion\":\"1.0\",\"archiveBytes\":1,\"files\":[{\"path\":\"cards/ab/card.lua\",\"bytes\":1,\"sha256\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"},{\"path\":\"cards/ab/card.lua\",\"bytes\":1,\"sha256\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\"}]}");
    if(!manifest)return 1;if(fw_manifest_parse(manifest,&m,error)){cJSON_Delete(manifest);return 1;}cJSON_Delete(manifest);
#ifdef __linux__
    {char normalized[FW_PATH_BYTES],joined[FW_PATH_BYTES];
        if(!invocation_cwd("/",normalized,error)||strcmp(normalized,"/")||
           !invocation_path(joined,"/","tmp")||strcmp(joined,"/tmp")||
           !invocation_path(joined,"/","/tmp")||strcmp(joined,"/tmp")||
           !invocation_path(joined,"/tmp","fixture")||strcmp(joined,"/tmp/fixture")||
           invocation_cwd("//",normalized,error)||invocation_cwd("/../",normalized,error)||
           fw_absolute_directory("/",normalized,error)||fw_directory("/",0,0,error)){
            fprintf(stderr,"Read-only root cwd / strict update directory self-test failed\n");return 1;
        }
        /* Relative argv is normalized only at the leading root separator;
         * traversal still reaches and fails the unchanged strict validator. */
        if(!invocation_path(joined,"/","../tmp")||fw_absolute_directory(joined,normalized,error))return 1;
    }
    {int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);struct sockaddr_in address;socklen_t length=sizeof(address);memset(&address,0,sizeof(address));address.sin_family=AF_INET;address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);if(fd<0)return 1;if(bind(fd,(struct sockaddr*)&address,sizeof(address))||listen(fd,1)||getsockname(fd,(struct sockaddr*)&address,&length)||!pid_listens((long)getpid(),ntohs(address.sin_port))||pid_listens((long)getppid(),ntohs(address.sin_port))){close(fd);fprintf(stderr,"Listener ownership self-test failed\n");return 1;}close(fd);}
#endif
    puts("Firmware helper self-test passed: SHA-256 vectors, path/version/job boundaries, duplicate rejection, Linux read-only root cwd and unchanged strict write directories; no update executed.");return 0;
}
int main(int argc,char **argv){
    const char *root=NULL,*stage=NULL;long pid=0,port=0;int i;
    if(argc==2&&!strcmp(argv[1],"--self-test"))return selftest();
    for(i=1;i<argc;i+=2){char *end;if(i+1>=argc)goto usage;if(!strcmp(argv[i],"--root")&&!root)root=argv[i+1];else if(!strcmp(argv[i],"--stage")&&!stage)stage=argv[i+1];else if(!strcmp(argv[i],"--pid")&&!pid){errno=0;pid=strtol(argv[i+1],&end,10);if(errno||*end||pid<=1||pid>INT32_MAX)goto usage;}else if(!strcmp(argv[i],"--port")&&!port){errno=0;port=strtol(argv[i+1],&end,10);if(errno||*end||port<1||port>65535)goto usage;}else goto usage;}
    if(!root||!stage||!pid||!port)goto usage;
#ifdef __linux__
    return apply(root,stage,pid,(int)port);
#else
    fprintf(stderr,"Activation requires Linux; this simulator helper only supports --self-test.\n");return 2;
#endif
usage:fprintf(stderr,"Usage: dsc-update-helper --self-test | --root ROOT --stage PRIVATE_JOB --pid OLD_PID --port PORT\n");return 2;
}
