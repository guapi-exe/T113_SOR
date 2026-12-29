static int ctl_client(const char *cmd){
    struct sockaddr_un a={.sun_family=AF_UNIX},b={.sun_family=AF_UNIX};
    snprintf(a.sun_path,sizeof(a.sun_path),"/tmp/t113-side-client-%ld",(long)getpid());strcpy(b.sun_path,ctl_path);
    int f=socket(AF_UNIX,SOCK_DGRAM,0);if(f<0)return 1;
    if(bind(f,(struct sockaddr*)&a,sizeof(a))<0){close(f);return 1;}
    struct timeval tv={4,0};setsockopt(f,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));
    char out[1400];ssize_t n=-1;if(sendto(f,cmd,strlen(cmd),0,(struct sockaddr*)&b,sizeof(b))>=0)n=recv(f,out,sizeof(out)-1,0);
    if(n>0){out[n]=0;puts(out);}close(f);unlink(a.sun_path);return n>0&&strncmp(out,"ERR",3)?0:1;
}
