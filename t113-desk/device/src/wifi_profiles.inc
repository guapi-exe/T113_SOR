/* Rewrite just the priority lines of DSC profiles. Keep other network blocks,
 * credentials and global options byte for byte. Legacy saves all had priority
 * 10; their append order is the only available record of recency. */
typedef struct {
    char name[33];
    int first, last, priority_line, priority, rank;
} WifiProfile;
typedef struct {
    WifiProfile item[64];
    int count, maximum, changed, replace, preferred;
} WifiPlan;
static int wifi_index(FILE *in,WifiPlan *plan){
    char line[1024];int row=0,ok=1,begin=0,network=0,ended=0,has_ssid=0;
    WifiProfile *p=NULL;
    while(fgets(line,sizeof(line),in)){
        row++;
        if(!strchr(line,'\n')&&!feof(in)){ok=0;break;}
        char *s=line+strspn(line," \t");s[strcspn(s,"\r\n")]=0;
        if(!strncmp(s,"# DSC: ",7)){
            if(p||plan->count>=64||network){ok=0;break;}
            begin=row;p=&plan->item[plan->count++];p->first=row;ended=has_ssid=0;
            size_t n=strlen(s+7);
            if(!n||n>64||n%2||strspn(s+7,"0123456789ABCDEFabcdef")!=n){ok=0;break;}
            for(size_t i=0;i<n;i+=2){int ch=16*wifi_digit(s[7+i])+wifi_digit(s[8+i]);if(ch<32||ch==127){ok=0;break;}p->name[i/2]=(char)ch;}
            if(!ok)break;
        }else if(!strcmp(s,"# DSC end")){
            if(!p||!ended||!has_ssid||!p->priority_line){ok=0;break;}
            p->last=row;p=NULL;
        }else if(!strcmp(s,"network={")){
            if(network||(p&&row!=begin+1)){ok=0;break;}network=1;
        }else if(!strcmp(s,"}")&&network){network=0;ended=1;}
        else if(!strncmp(s,"priority=",9)){
            char *end=NULL;long v=strtol(s+9,&end,10);
            if(end==s+9||v>2000000000L||(p&&(*end||!network||p->priority_line||v<0))){ok=0;break;}
            if(p){p->priority=(int)v;p->priority_line=row;}
            if(v>plan->maximum)plan->maximum=(int)v;
        }else if(p&&!strncmp(s,"ssid=",5)){
            char hex[65];wifi_hex(hex,p->name,strlen(p->name));if(!network||has_ssid||strcmp(s+5,hex)){ok=0;break;}has_ssid=1;
        }
    }
    wifi_zero(line,sizeof(line));return ok&&!ferror(in)&&!p&&!network;
}
static int wifi_plan(FILE *in,WifiPlan *plan,const Wifi *w){
    memset(plan,0,sizeof(*plan));plan->maximum=9;plan->replace=-1;
    if(!wifi_index(in,plan))return 0;
    int target=-1;
    for(int i=0;i<plan->count;i++){
        WifiProfile *p=&plan->item[i];p->rank=p->priority;
        if(w&&!strcmp(w->target.name,p->name))target=i;
        /* Preserve existing preferences; only break legacy ties in save order. */
        if(p->priority==10)for(int j=0;j<i;j++)if(plan->item[j].priority==10){
            p->rank=++plan->maximum;plan->changed=1;break;
        }
    }
    if(!w)return 1;
    if(w->temporary>=0){
        if(plan->count==64&&target<0)return 0;
        plan->replace=target;plan->preferred=++plan->maximum;plan->changed=1;
    }else if(target>=0){
        WifiProfile *p=&plan->item[target];
        if(p->rank!=plan->maximum){p->rank=++plan->maximum;plan->changed=1;}
        plan->preferred=p->rank;
    }else return 0;
    return 1;
}
static int wifi_rewrite(FILE *in,FILE *out,const WifiPlan *plan,const Wifi *w){
    char line[1024];int row=0,i=0,ok=1,last_lf=1;
    if(fseek(in,0,SEEK_SET))return 0;
    while(fgets(line,sizeof(line),in)){
        row++;
        if(i<plan->count){
            const WifiProfile *p=&plan->item[i];
            int skip=i==plan->replace&&row>=p->first;
            if(row==p->last)i++;
            if(skip)continue;
            if(row==p->priority_line&&p->rank!=p->priority)snprintf(line,sizeof(line),"\tpriority=%d\n",p->rank);
        }
        if(fputs(line,out)<0){ok=0;break;}last_lf=strchr(line,'\n')!=NULL;
    }
    wifi_zero(line,sizeof(line));
    if(!ok||ferror(in)||i!=plan->count)return 0;
    if(w&&w->temporary>=0){
        char hex[65];wifi_hex(hex,w->target.name,strlen(w->target.name));
        if(!last_lf)fputc('\n',out);
        fprintf(out,"# DSC: %s\nnetwork={\n\tssid=%s\n\tscan_ssid=1\n\tkey_mgmt=%s\n",hex,hex,w->target.secure?"WPA-PSK":"NONE");
        if(w->target.secure)fprintf(out,"\tpsk=%s\n",w->digest);
        fprintf(out,"\tpriority=%d\n}\n# DSC end\n",plan->preferred);
    }
    return !ferror(out)&&!fflush(out);
}
#ifdef DSC_WIFI_TEST
static int wifi_save_file(const Wifi *w,WifiPlan *plan);
#elif defined(__linux__)
static int wifi_save_file(const Wifi *w,WifiPlan *plan){
    const char *file="/mnt/UDISK/wifi/wpa_supplicant.conf";
    char tmp[]="/mnt/UDISK/wifi/.dsc-wifi-XXXXXX";
    int src=open(file,O_RDONLY|O_NOFOLLOW|O_CLOEXEC);struct stat st,current;
    if(src<0)return 0;
    if(fstat(src,&st)||!S_ISREG(st.st_mode)||st.st_size>65536||st.st_uid!=geteuid()){close(src);return 0;}
    FILE *in=fdopen(src,"r");if(!in){close(src);return 0;}
    int ok=wifi_plan(in,plan,w);
    if(!ok||!plan->changed){fclose(in);return ok;}
    int dst=mkstemp(tmp);if(dst<0){fclose(in);return 0;}
    FILE *out=fdopen(dst,"w");if(!out){close(dst);fclose(in);unlink(tmp);return 0;}
    ok=wifi_rewrite(in,out,plan,w)&&ftell(out)>0&&ftell(out)<=65536&&!fsync(dst);
    fclose(in);if(fclose(out))ok=0;
    if(!ok||lstat(file,&current)||st.st_ino!=current.st_ino||st.st_size!=current.st_size||
       st.st_mtime!=current.st_mtime||rename(tmp,file)){unlink(tmp);return 0;}
    int parent=open("/mnt/UDISK/wifi",O_DIRECTORY|O_RDONLY|O_CLOEXEC);
    if(parent>=0){fsync(parent);close(parent);}return 1;
}
#endif
