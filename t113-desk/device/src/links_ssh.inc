/* SSH is an independent, bounded reader. It does not inherit any app token,
 * terminal or stdin, and the only input from the owner is a validated endpoint,
 * user, fingerprint and mount point. The key never enters a cJSON tree. */
static int pin_valid(const char *s){return strlen(s)==50&&starts(s,"SHA256:")&&chars(s+7,43,"+/");}
static int ssh_origin(const char *s){
    char url[56];if(!starts(s,"ssh://")||strlen(s)>32)return 0;
    snprintf(url,sizeof(url),"http://%s",s+6);return origin(url);
}
static int ssh_mount(const char *s){
    size_t n=strlen(s);return chars(s,90,"_./-")&&s[0]=='/'&&(n==1||s[n-1]!='/')&&!strstr(s,"//")&&!strstr(s,"/../")&&!strstr(s,"/./")&&
      (n<2||!eq(s+n-2,"/."))&&(n<3||!eq(s+n-3,"/.."));
}
static int ssh_config(const cJSON *v){return starts(dj_str(v,"base",""),"ssh://");}
#if defined(DESK_WITH_CURL) && !defined(_WIN32)
#include <errno.h>
#include <poll.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#include <sys/wait.h>
#define DSC_SSH_READER "/opt/dsc/bin/dsc-ssh"
/* Factory images keep the reader on the immutable partition. An in-place
 * upgrade on older units may provision this exact, hash-pinned artifact in
 * the same directory as the app. Never execute an arbitrary UDISK file. */
#if defined(__linux__) && defined(DSC_SSH_COMPAT_SHA256)
#include <sys/stat.h>
#include <sys/mman.h>
#include <zlib.h>
#include "update_sha256.h"
#define DSC_COMPAT_READER "/mnt/UDISK/dsc-apps/current/bin/dsc-ssh.gz"
/* Only runs in the single SSH worker. The board has 128 MiB RAM. Bound both
 * input and output, verify the unpacked executable and close it with the job. */
static int compat_reader(void){
    struct stat st;DscSha256 digest;unsigned char buf[8192],hash[32];char hex[65];
    int image=-1,n,zerr;gzFile stream=NULL;
    int fd=open(DSC_COMPAT_READER,O_RDONLY|O_CLOEXEC|O_NOFOLLOW|O_NONBLOCK);
    if(fd<0)return -1;
    if(fd<3||fstat(fd,&st)||!S_ISREG(st.st_mode)||st.st_uid!=0||(st.st_mode&0022)||
       st.st_size<=0||st.st_size>3*1024*1024||!dsc_sha256_selftest())goto bad;
    image=memfd_create("dsc-ssh",MFD_CLOEXEC|MFD_ALLOW_SEALING);
    if(image<3||!(stream=gzdopen(fd,"rb")))goto bad;
    fd=-1;dsc_sha_init(&digest);
    while((n=gzread(stream,buf,sizeof buf))>0){
        if(digest.bytes+(unsigned)n>5*1024*1024||write(image,buf,(size_t)n)!=n)goto bad;
        dsc_sha_update(&digest,buf,(size_t)n);
    }
    zerr=gzclose(stream);stream=NULL;
    if(n<0||zerr!=Z_OK||fcntl(image,F_ADD_SEALS,F_SEAL_SEAL|F_SEAL_SHRINK|F_SEAL_GROW|F_SEAL_WRITE)<0)goto bad;
    dsc_sha_final(&digest,hash);dsc_sha_hex(hash,hex);
    if(!strcmp(hex,DSC_SSH_COMPAT_SHA256))return image;
bad:
    if(stream)gzclose(stream);
    if(fd>=0)close(fd);
    if(image>=0)close(image);
    return -1;
}
#else
static int compat_reader(void){return -1;}
#endif
static int ssh_supported(void){
    if(!access(DSC_SSH_READER,X_OK))return 1;
#ifdef DSC_COMPAT_READER
    return !access(DSC_COMPAT_READER,R_OK);
#else
    return 0;
#endif
}
static int ssh_read(Job *j,char *result,size_t cap){
    int fd[2],status=0;size_t n=0;uint64_t end=desk_millis()+8500;
    const char *base=dj_str(j->config,"base","");
    const char *args[]={DSC_SSH_READER,j->directory,base+6,dj_str(j->config,"user",""),dj_str(j->config,"fingerprint","-"),dj_str(j->config,"mount","/"),NULL};
    if(!ssh_supported()||pipe(fd))return -1;
    if(fcntl(fd[0],F_SETFL,O_NONBLOCK)<0){close(fd[0]);close(fd[1]);return -1;}
    int reader=-1;char path[48];
    if(access(DSC_SSH_READER,X_OK)){
        reader=compat_reader();
        if(reader<0){close(fd[0]);close(fd[1]);return -1;}
        snprintf(path,sizeof(path),"/proc/self/fd/%d",reader);args[0]=path;
    }
    long limit=sysconf(_SC_OPEN_MAX);if(limit<0||limit>65536)limit=65536;
    pid_t pid=fork();
    if(pid==0){
        char *env[]={"GOMAXPROCS=1","GOMEMLIMIT=8MiB","GOGC=40",NULL};
        int nullfd=open("/dev/null",O_RDWR);
        if(nullfd<0||dup2(nullfd,0)<0||dup2(fd[1],1)<0||dup2(nullfd,2)<0)_exit(127);
        for(int i=3;i<limit;i++)if(i!=reader)close(i);
        execve(args[0],(char *const *)args,env);_exit(127);
    }
    if(reader>=0)close(reader);
    close(fd[1]);if(pid<0){close(fd[0]);return -1;}
    int eof=0;
    while(!cancelled(j)&&desk_millis()<end&&n<cap-1){
        struct pollfd p={fd[0],POLLIN,0};int ready=poll(&p,1,75);
        if(ready<0&&errno!=EINTR)break;
        if(ready>0){
            ssize_t k=read(fd[0],result+n,cap-n-1);
            if(k>0){n+=(size_t)k;continue;}
            if(k<0&&(errno==EINTR||errno==EAGAIN))continue;
            if(!k)eof=1;
            break;
        }
    }
    close(fd[0]);result[n]=0;
    /* Closing stdout is not proof of termination. Bound this phase too. */
    while(eof&&!cancelled(j)&&desk_millis()<end){
        pid_t rc=waitpid(pid,&status,WNOHANG);
        if(rc==pid)return WIFEXITED(status)?WEXITSTATUS(status):4;
        if(rc<0&&errno!=EINTR)return -1;
        desk_sleep(5);
    }
    kill(pid,SIGKILL);
    while(waitpid(pid,&status,0)<0)if(errno!=EINTR)return -1;
    return 4;
}
#else
static int ssh_supported(void){return 0;}
#endif
static void ssh_projection(Job *j,char *reply,int code){
    char *p=reply,*end;
    if(starts(p,"dsc_key ssh-ed25519 ")&&(end=strchr(p,'\n'))!=NULL){
        *end=0;
        if(strlen(p+20)==68&&chars(p+20,68,"+/="))snprintf(j->public_key,sizeof(j->public_key),"%s",p+8);
        p=end+1;
    }
    if(starts(p,"dsc_host ")&&(end=strchr(p,'\n'))!=NULL){
        *end=0;
        if(pin_valid(p+9))snprintf(j->observed,sizeof(j->observed),"%s",p+9);
        p=end+1;
    }
    if(!code&&*j->observed&&eq(j->observed,dj_str(j->config,"fingerprint",""))&&starts(p,"dsc_metrics\n")){
        j->output=desk_links_metrics(p+12,dj_str(j->config,"mount","/"),j->previous);
        if(j->output)return;
    }
    j->failure=code==-1||code==127?"缺少 SSH 组件":code==2?"SSH 参数无效":code==3?"屏幕密钥不可用":
        code==4?"SSH 连接失败":code==5?"待核对主机指纹":code==6?"主机指纹已更改":code==7?"公钥未获授权":code==9?"指标过多":"无法读取 Linux 指标";
}
static void ssh_fetch(Job *j){
#if defined(DESK_WITH_CURL) && !defined(_WIN32)
    const size_t cap=66048;char *reply=calloc(cap,1);if(!reply){j->failure="内存不足";return;}
    int code=ssh_read(j,reply,cap);ssh_projection(j,reply,code);free(reply);
#else
    j->failure="缺少 SSH 组件";
#endif
}
