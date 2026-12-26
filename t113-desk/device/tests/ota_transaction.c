/* Factory QA only: link the exact protected ARM objects. Run in a fresh
 * /tmp/dsc-sealed-NNNN directory with an isolated root/ fixture. Never invoke
 * the process control path or launch the fixture on the running desktop. */
#define main dsc_updater_cli
#include "../src/update_helper.c"
#undef main
#define CHECK(x) do { if(!(x)){fprintf(stderr,"FAIL %d: %s: %s\n",__LINE__,#x,error);return 1;} error[0]=0; } while(0)
static int toggle(const char *path,off_t offset){
    unsigned char b=0;int fd=open(path,O_RDWR|O_NOFOLLOW);if(fd<0)return 0;
    int ok=pread(fd,&b,1,offset)==1;b^=1;
    ok=ok&&pwrite(fd,&b,1,offset)==1;close(fd);return ok;
}
int main(int argc,char **argv){
    static Original old[FW_MAX_FILES];char error[FW_ERROR_BYTES]="",digest[65],cwd[512];
    struct stat st;FwManifest m;uint64_t size;umask(0077);
    CHECK(argc==2&&strlen(argv[1])==64&&getcwd(cwd,sizeof cwd)&&!strncmp(cwd,"/tmp/dsc-sealed-",16));
    CHECK(!lstat("root",&st)&&S_ISDIR(st.st_mode)&&st.st_uid==geteuid()&&!(st.st_mode&0077));
    CHECK(!chroot("root")&&!chdir("/")&&access("/fixture.json",R_OK)==0);
    const char *payload="/job/payload/bin/t113-desk",*key="/etc/dsc/core.key";
    cJSON *body=fw_read_json("/fixture.json",8192,error);CHECK(body);
    CHECK(fw_manifest_parse(body,&m,error));
    cJSON_ReplaceItemInObject(body,"version",cJSON_CreateString("0.0.0"));
    FwManifest bad;CHECK(!fw_manifest_parse(body,&bad,error));cJSON_Delete(body);
    strcpy(m.root,"/app");strcpy(m.stage,"/job");strcpy(m.state_root,"/job");
    CHECK(fw_compact_core(&m)&&fw_space_check(&m,0,error));
    CHECK(fw_verify_files(&m,error));puts("Verified intact ARM delta, rejected downgrade");
    CHECK(!chmod(key,0644)&&!fw_verify_files(&m,error)&&!chmod(key,0600));
    CHECK(toggle(key,1)&&!fw_verify_files(&m,error)&&toggle(key,1));
    char last=m.version[strlen(m.version)-1];m.version[strlen(m.version)-1]=last=='2'?'3':'2';
    CHECK(!fw_verify_files(&m,error));m.version[strlen(m.version)-1]=last;
    off_t offsets[]={32,m.files[0].bytes-1};
    for(int j=0;j<2;j++){
        CHECK(toggle(payload,offsets[j]));
        CHECK(fw_file_hash(payload,m.files[0].bytes,m.files[0].sha256,0,error));
        CHECK(!fw_verify_files(&m,error));
        CHECK(toggle(payload,offsets[j]));
        CHECK(fw_file_hash(payload,m.files[0].bytes,m.files[0].sha256,0,error));
    }
    puts("Rejected public or incorrect device key, incorrect target, corrupt body and signature even after rehash");
    CHECK(prepare(&m,old,error)&&old[0].linked_backup);
    CHECK(!stat(old[0].target,&st)&&st.st_nlink==2);
    CHECK(fw_regular_size(payload,&size,1,error)==2);
    CHECK(fw_safe_rename(old[0].temporary,old[0].target,error));
    CHECK(fw_file_hash(old[0].target,m.files[0].bytes-100,digest,1,error)&&!strcmp(digest,argv[1]));
    puts("New ARM ELF matches independent host SHA-256; requesting rollback");
    CHECK(restore(&m,old,1,error));
    CHECK(fw_file_hash(old[0].target,old[0].bytes,digest,1,error)&&!strcmp(digest,old[0].sha256));
    CHECK(!stat(old[0].target,&st)&&st.st_nlink==1);
    puts("Rollback restored original bytes and released the temporary link");return 0;
}
