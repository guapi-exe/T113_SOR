/* UPnP AV MediaRenderer:1. All service paths use a dedicated Wi-Fi listener;
 * the management server and its pairing token never participate in UPnP. */
#define TV_SERVICE "urn:schemas-upnp-org:service:"
#define TV_RENDERER "urn:schemas-upnp-org:device:MediaRenderer:1"
#define TV_SERVER "Linux/5.4 UPnP/1.0 DSC/1.0"
#define TV_MULTICAST "239.255.255.250"
#define TV_SINK "http-get:*:video/mp4:*,http-get:*:video/x-m4v:*,http-get:*:audio/mpeg:*,http-get:*:audio/mp3:*," \
                "http-get:*:audio/wav:*,http-get:*:audio/x-wav:*,http-get:*:audio/mp4:*,http-get:*:audio/x-m4a:*," \
                "http-get:*:image/jpeg:*,http-get:*:image/jpg:*"
#define TV_XML "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
#define TV_VERSION "<specVersion><major>1</major><minor>0</minor></specVersion>"
static const char *services[]={"AVTransport","RenderingControl","ConnectionManager"};
static const char *targets[]={"upnp:rootdevice",NULL,TV_RENDERER,TV_SERVICE "AVTransport:1",TV_SERVICE "RenderingControl:1",TV_SERVICE "ConnectionManager:1"};
static int tv_header(const char *text,const char *key,char *dst,size_t cap){
    size_t len=strlen(key);*dst=0;int found=0;
    const char *line=strstr(text,"\r\n");
    while(line){
        line+=2;const char *end=strstr(line,"\r\n");if(!end||end==line)break;
        if((size_t)(end-line)>len&&line[len]==':'&&!strncasecmp(line,key,len)){
            const char *a=line+len+1,*b=end;
            while(a<b&&(*a==' '||*a=='\t'))a++;
            while(b>a&&(b[-1]==' '||b[-1]=='\t'))b--;
            if(found||b-a>=cap)return -1;
            memcpy(dst,a,b-a);dst[b-a]=0;found=1;
        }
        line=end;
    }
    return found;
}
static int local_peer(TV *v,uint32_t ip){return ip!=v->ip&&lan_ip(ip)&&!((ip^v->ip)&v->mask);}
static void advert(TV *v,const struct sockaddr_in *peer,int target,int alive){
    char line[920],usn[160];
    struct sockaddr_in group={.sin_family=AF_INET,.sin_port=htons(1900),.sin_addr.s_addr=inet_addr(TV_MULTICAST)};
    for(int i=0;i<6;i++){
        if(target>=0&&target!=i)continue;
        const char *st=targets[i]?targets[i]:v->uuid;
        snprintf(usn,sizeof usn,"%s%s%s",v->uuid,i==1?"":"::",i==1?"":st);
        int n=snprintf(line,sizeof line,"%s%s: %s\r\nUSN: %s\r\n%s",
            peer?"HTTP/1.1 200 OK\r\nEXT:\r\n":"NOTIFY * HTTP/1.1\r\nHOST: " TV_MULTICAST ":1900\r\n",
            peer?"ST":"NT",st,usn,peer?"":alive?"NTS: ssdp:alive\r\n":"NTS: ssdp:byebye\r\n");
        if(alive)n+=snprintf(line+n,sizeof line-n,"CACHE-CONTROL: max-age=120\r\nLOCATION: http://%s:%d/description.xml\r\nSERVER: " TV_SERVER "\r\n",v->address,TV_PORT);
        strcpy(line+n,"\r\n");sendto(v->udp,line,n+2,0,(void*)(peer?peer:&group),sizeof group);
    }
}
static void discovery(TV *v,uint64_t now){
    if(now>=v->announce_at){advert(v,NULL,-1,1);v->announce_at=now+55000;}
    if(now-v->last_ssdp>=1000){v->last_ssdp=now;v->searches=0;}
    for(int k=0;k<8;k++){
        struct sockaddr_in p={0};socklen_t len=sizeof p;char b[2048],st[160],man[52];
        int n=recvfrom(v->udp,b,sizeof b-1,0,(void*)&p,&len);if(n<0)break;
        b[n]=0;
        if(!local_peer(v,p.sin_addr.s_addr)||ntohs(p.sin_port)<1024||v->searches>=24||
           strncasecmp(b,"M-SEARCH * HTTP/1.1\r\n",21)||tv_header(b,"MAN",man,sizeof man)!=1||
           !strcasestr(man,"ssdp:discover")||tv_header(b,"ST",st,sizeof st)!=1)continue;
        int which=-1;
        if(strcasecmp(st,"ssdp:all")){
            for(which=0;which<6;which++)if(!strcasecmp(st,targets[which]?targets[which]:v->uuid))break;
            if(which==6)continue;
        }
        /* Phone controllers often send a burst of identical M-SEARCHes.
         * Coalesce pending duplicates without suppressing later retries. */
        int slot=-1;
        for(int i=0;i<8;i++){
            if(!v->search[i].due){if(slot<0)slot=i;continue;}
            if(v->search[i].peer.sin_addr.s_addr==p.sin_addr.s_addr&&v->search[i].peer.sin_port==p.sin_port&&
               (v->search[i].target==which||v->search[i].target==-1)){slot=-1;break;}
        }
        if(slot>=0){
            v->search[slot].peer=p;v->search[slot].target=which;
            v->search[slot].due=now+10+((++v->nonce*1103515245u+(unsigned)now)>>16)%128;v->searches++;
        }
    }
    for(int i=0;i<8;i++)if(v->search[i].due&&v->search[i].due<=now){
        advert(v,&v->search[i].peer,v->search[i].target,1);v->search[i].due=0;
    }
}
static void drop_peer(TVPeer *p){drop(&p->fd);free(p->photo);p->photo=NULL;p->file_part=p->keep=0;p->wait_file=0;}
static void offline(TV *v){
    if(v->udp>=0&&v->http>=0&&*v->address)advert(v,NULL,-1,0);
    drop(&v->udp);drop(&v->http);
    for(int i=0;i<TV_PEERS;i++)drop_peer(&v->peers[i]);
    memset(v->subscriptions,0,sizeof v->subscriptions);memset(v->search,0,sizeof v->search);
    v->ip=v->mask=0;v->address[0]=v->key[0]=v->matrix[0]=0;v->dirty=1;
}
static void wifi(Desk *d,uint64_t now){
    TV *v=d->tv;v->probe_at=now+1700;
    int fd=socket(AF_INET,SOCK_DGRAM|SOCK_CLOEXEC,0),one=1;
    struct ifreq req={0};strcpy(req.ifr_name,desk_direct_iface(&d->direct));
    uint32_t ip=0,mask=0;
    if(fd>=0&&!ioctl(fd,SIOCGIFFLAGS,&req)&&(req.ifr_flags&IFF_RUNNING)&&!ioctl(fd,SIOCGIFADDR,&req)){
        ip=((struct sockaddr_in*)&req.ifr_addr)->sin_addr.s_addr;
        if(!ioctl(fd,SIOCGIFNETMASK,&req))mask=((struct sockaddr_in*)&req.ifr_netmask)->sin_addr.s_addr;
    }
    if(!lan_ip(ip)||!mask)ip=mask=0;
    if(v->ip==ip&&v->mask==mask){drop(&fd);return;}
    reset_item(d);offline(v);if(!ip){drop(&fd);return;}
    v->ip=ip;v->mask=mask;v->udp=fd;v->http=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);
    struct sockaddr_in a={.sin_family=AF_INET,.sin_port=htons(1900)};
    struct ip_mreq group={.imr_multiaddr.s_addr=inet_addr(TV_MULTICAST),.imr_interface.s_addr=ip};
    setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one);
    setsockopt(v->http,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one);
    setsockopt(fd,IPPROTO_IP,IP_MULTICAST_TTL,&one,sizeof one);
    if(v->http<0||!nonblock(fd)||!nonblock(v->http)||bind(fd,(void*)&a,sizeof a)||
       setsockopt(fd,IPPROTO_IP,IP_ADD_MEMBERSHIP,&group,sizeof group)||
       setsockopt(fd,IPPROTO_IP,IP_MULTICAST_IF,&group.imr_interface,sizeof group.imr_interface))goto fail;
    a.sin_port=htons(TV_PORT);a.sin_addr.s_addr=ip;
    if(bind(v->http,(void*)&a,sizeof a)||listen(v->http,5))goto fail;
    inet_ntop(AF_INET,&ip,v->address,sizeof v->address);issue_code(v);v->announce_at=0;return;
fail: offline(v);v->failed=2;
}
/* Generate the service descriptions from the same action list used to route
 * requests. '+' marks an output argument. */
typedef struct { int service;const char *name,*args; } Method;
#define INSTANCE "InstanceID:ID "
#define MASTER INSTANCE "Channel:Channel "
static const Method methods[]={
    {0,"SetAVTransportURI",INSTANCE "CurrentURI:AVTransportURI CurrentURIMetaData:AVTransportURIMetaData"},
    {0,"GetMediaInfo",INSTANCE "+NrTracks:NumberOfTracks +MediaDuration:CurrentMediaDuration +CurrentURI:AVTransportURI +CurrentURIMetaData:AVTransportURIMetaData +NextURI:NextAVTransportURI +NextURIMetaData:NextAVTransportURIMetaData +PlayMedium:PlaybackStorageMedium +RecordMedium:RecordStorageMedium +WriteStatus:RecordMediumWriteStatus"},
    {0,"GetPositionInfo",INSTANCE "+Track:CurrentTrack +TrackDuration:CurrentTrackDuration +TrackMetaData:CurrentTrackMetaData +TrackURI:CurrentTrackURI +RelTime:RelativeTimePosition +AbsTime:AbsoluteTimePosition +RelCount:RelativeCounterPosition +AbsCount:AbsoluteCounterPosition"},
    {0,"GetTransportInfo",INSTANCE "+CurrentTransportState:TransportState +CurrentTransportStatus:TransportStatus +CurrentSpeed:TransportPlaySpeed"},
    {0,"GetDeviceCapabilities",INSTANCE "+PlayMedia:PossiblePlaybackStorageMedia +RecMedia:PossibleRecordStorageMedia +RecQualityModes:PossibleRecordQualityModes"},
    {0,"GetTransportSettings",INSTANCE "+PlayMode:CurrentPlayMode +RecQualityMode:CurrentRecordQualityMode"},
    {0,"GetCurrentTransportActions",INSTANCE "+Actions:CurrentTransportActions"},
    {0,"Play",INSTANCE "Speed:TransportPlaySpeed"},{0,"Pause",INSTANCE},{0,"Stop",INSTANCE},
    {0,"Seek",INSTANCE "Unit:SeekMode Target:SeekTarget"},{0,"Next",INSTANCE},{0,"Previous",INSTANCE},
    {1,"ListPresets",INSTANCE "+CurrentPresetNameList:PresetNameList"},{1,"SelectPreset",INSTANCE "PresetName:PresetName"},
    {1,"GetVolume",MASTER "+CurrentVolume:Volume"},{1,"SetVolume",MASTER "DesiredVolume:Volume"},
    {1,"GetMute",MASTER "+CurrentMute:Mute"},{1,"SetMute",MASTER "DesiredMute:Mute"},
    {2,"GetProtocolInfo","+Source:SourceProtocolInfo +Sink:SinkProtocolInfo"},
    {2,"GetCurrentConnectionIDs","+ConnectionIDs:CurrentConnectionIDs"},
    {2,"GetCurrentConnectionInfo","ConnectionID:ConnectionID +RcsID:RcsID +AVTransportID:AVTransportID +ProtocolInfo:ProtocolInfo +PeerConnectionManager:ConnectionManager +PeerConnectionID:ConnectionID +Direction:Direction +Status:ConnectionStatus"},
    {-1,NULL,NULL}
};
#undef MASTER
#undef INSTANCE
static const char *actions(const TV *v){
    if(!v->url[0])return "";
    if(!running(v))return "Play";
    if(v->photo==1)return "Stop";
    return v->paused?"Play,Stop,Seek":"Pause,Stop,Seek";
}
typedef struct {char *data;int used,capacity;} Xml;
static void emit(Xml *x,const char *format,...){
    if(x->used<0)return;
    va_list ap;va_start(ap,format);
    int n=vsnprintf(x->data+x->used,x->capacity-x->used,format,ap);va_end(ap);
    x->used=n<0||n>=x->capacity-x->used?-1:x->used+n;
}
static void escape(Xml *x,const char *s){
    while(*s){
        int n=strcspn(s,"&<>\"'");if(n){emit(x,"%.*s",n,s);s+=n;}
        if(*s){emit(x,"%s",*s=='&'?"&amp;":*s=='<'?"&lt;":*s=='>'?"&gt;":*s=='\"'?"&quot;":"&apos;");s++;}
    }
}
static void describe(TV *v,Xml *x){
    emit(x,TV_XML "<root xmlns=\"urn:schemas-upnp-org:device-1-0\" xmlns:dlna=\"urn:schemas-dlna-org:device-1-0\">" TV_VERSION
        "<device><deviceType>" TV_RENDERER "</deviceType><friendlyName>%s</friendlyName>"
        "<manufacturer>DSC</manufacturer><modelName>DSC Display</modelName><UDN>%s</UDN>"
        "<dlna:X_DLNADOC>DMR-1.50</dlna:X_DLNADOC><serviceList>",v->name,v->uuid);
    for(int i=0;i<3;i++)emit(x,"<service><serviceType>" TV_SERVICE "%s:1</serviceType>"
        "<serviceId>urn:upnp-org:serviceId:%s</serviceId><SCPDURL>/%s.xml</SCPDURL>"
        "<controlURL>/%s/control</controlURL><eventSubURL>/%s/event</eventSubURL></service>",
        services[i],services[i],services[i],services[i],services[i]);
    emit(x,"</serviceList></device></root>");
}
static const char *var_prefix(const char *s,int service,int *events){
    const char *prefix="";
    int event=service==2?(!strcmp(s,"CurrentConnectionIDs")||!strcmp(s,"SourceProtocolInfo")||!strcmp(s,"SinkProtocolInfo")):!strcmp(s,"LastChange");
    if((service==2&&!event)||!strcmp(s,"InstanceID")||!strcmp(s,"Channel")||!strcmp(s,"PresetName")||!strncmp(s,"Seek",4))prefix="A_ARG_TYPE_";
    if(events)*events=event;
    return prefix;
}
static void variable(Xml *x,const char *s,int service){
    const char *type="string",*allowed=NULL;
    if(!strcmp(s,"ID"))s="InstanceID";
    if(!strcmp(s,"InstanceID")||!strcmp(s,"CurrentTrack")||!strcmp(s,"NumberOfTracks")||!strcmp(s,"RcsID")||!strcmp(s,"AVTransportID"))type="ui4";
    if(strstr(s,"CounterPosition")||!strcmp(s,"ConnectionID"))type="i4";
    if(!strcmp(s,"Volume"))type="ui2";
    if(!strcmp(s,"Mute"))type="boolean";
    if(!strcmp(s,"Channel"))allowed="Master";
    if(!strcmp(s,"PresetName"))allowed="FactoryDefaults";
    if(!strcmp(s,"TransportState"))allowed="STOPPED PLAYING PAUSED_PLAYBACK TRANSITIONING NO_MEDIA_PRESENT";
    if(!strcmp(s,"TransportStatus"))allowed="OK ERROR_OCCURRED";
    if(!strcmp(s,"TransportPlaySpeed"))allowed="1";
    if(!strcmp(s,"SeekMode"))allowed="REL_TIME ABS_TIME";
    if(!strcmp(s,"CurrentPlayMode"))allowed="NORMAL";
    if(!strcmp(s,"PlaybackStorageMedium"))allowed="NETWORK NONE";
    if(!strcmp(s,"Direction"))allowed="Input Output";
    if(!strcmp(s,"ConnectionStatus"))allowed="OK ContentFormatMismatch InsufficientBandwidth UnreliableChannel Unknown";
    int event;const char *prefix=var_prefix(s,service,&event);
    emit(x,"<stateVariable sendEvents=\"%s\"><name>%s%s</name><dataType>%s</dataType>",event?"yes":"no",prefix,s,type);
    if(allowed){
        emit(x,"<allowedValueList>");while(*allowed){int n=strcspn(allowed," ");emit(x,"<allowedValue>%.*s</allowedValue>",n,allowed);allowed+=n;if(*allowed)allowed++;}
        emit(x,"</allowedValueList>");
    }
    if(!strcmp(s,"Volume"))emit(x,"<allowedValueRange><minimum>0</minimum><maximum>100</maximum><step>1</step></allowedValueRange>");
    emit(x,"</stateVariable>");
}
static void scpd(int service,Xml *x){
    char vars[48][48];int count=0;
    emit(x,TV_XML "<scpd xmlns=\"urn:schemas-upnp-org:service-1-0\">" TV_VERSION "<actionList>");
    for(const Method *m=methods;m->name;m++)if(m->service==service){
        emit(x,"<action><name>%s</name><argumentList>",m->name);
        const char *a=m->args;
        while(*a){
            int out=*a=='+';a+=out;
            const char *colon=strchr(a,':'),*v=colon+1;size_t n=strcspn(v," ");
            char name[48];if(!colon||n>=sizeof name||count>=48){x->used=-1;return;}
            memcpy(name,v,n);name[n]=0;
            if(!strcmp(name,"ID"))strcpy(name,"InstanceID");
            int k=0;while(k<count&&strcmp(vars[k],name))k++;
            if(k==count)strcpy(vars[count++],name);
            emit(x,"<argument><name>%.*s</name><direction>%s</direction><relatedStateVariable>%s%s</relatedStateVariable></argument>",
                 (int)(colon-a),a,out?"out":"in",var_prefix(name,service,NULL),name);
            a=v+n;if(*a)a++;
        }
        emit(x,"</argumentList></action>");
    }
    emit(x,"</actionList><serviceStateTable>");
    for(int i=0;i<count;i++)variable(x,vars[i],service);
    if(service!=2)variable(x,"LastChange",service);
    emit(x,"</serviceStateTable></scpd>");
}
/* Only read bounded scalar SOAP arguments. No DTDs, external entities or
 * unescaped markup in resource URLs. Prefixes on arguments are optional. */
static int argument(const char *xml,const char *key,char *dst,size_t cap){
    static const char *entities[]={"&amp;","&lt;","&gt;","&quot;","&apos;","&#38;","&#x26;"};
    const char *p=xml;*dst=0;size_t k=strlen(key);
    while((p=strchr(p,'<'))){
        p++;const char *end=p+strcspn(p," />\r\n\t");if(!*end)return 0;
        const char *colon=memchr(p,':',end-p);if(colon)p=colon+1;
        if(end-p!=k||memcmp(p,key,k)){p=end;continue;}
        p=strchr(end,'>');if(!p)return 0;
        if(p[-1]=='/')return 1;
        p++;while(isspace((unsigned char)*p))p++;
        int cdata=!strncmp(p,"<![CDATA[",9);if(cdata)p+=9;
        const char *last=cdata?strstr(p,"]]>"):strchr(p,'<');if(!last)return 0;
        const char *closing=last+(cdata?3:0);
        while(isspace((unsigned char)*closing))closing++;
        if(strncmp(closing,"</",2))return 0;
        closing+=2;const char *q=closing+strcspn(closing,":>\r\n \t");if(*q==':')closing=q+1;
        if(strncmp(closing,key,k)||closing[k]!='>')return 0;
        while(last>p&&isspace((unsigned char)last[-1]))last--;
        while(p<last){
            if(cap--<2)return 0;
            if(!cdata&&*p=='&'){
                size_t i=0;while(i<7&&strncmp(p,entities[i],strlen(entities[i])))i++;
                if(i==7)return 0;
                *dst++="&<>\"'&&"[i];p+=strlen(entities[i]);
            }else *dst++=*p++;
        }
        *dst=0;return 1;
    }
    return 0;
}
static int time_ms(const char *s){
    int h,m,t,n=0;
    if(sscanf(s,"%3d:%2d:%2d%n",&h,&m,&t,&n)!=3||h<0||h>595||m<0||m>59||t<0||t>59)return -1;
    if(s[n]&&(s[n]!='.'||!s[n+1]||s[n+1+strspn(s+n+1,"0123456789")]))return -1;
    int ms=((h*60+m)*60+t)*1000;
    if(s[n])for(int place=100;place&&s[++n];place/=10)ms+=(s[n]-'0')*place;
    return ms;
}
static void hms(char s[16],int ms){int t=ms/1000;snprintf(s,16,"%02d:%02d:%02d",t/3600,t/60%60,t%60);}
static int kind_hint(const char *url,const char *body){
    size_t n=strcspn(url,"?");
    if((n>=4&&!strncasecmp(url+n-4,".mp3",4))||strcasestr(body,"audio/mpeg")||strcasestr(body,"audio/mp3"))return 2;
    if((n>=4&&!strncasecmp(url+n-4,".wav",4))||strcasestr(body,"audio/wav")||strcasestr(body,"audio/x-wav"))return 3;
    if((n>=4&&!strncasecmp(url+n-4,".m4a",4))||strcasestr(body,"audio/mp4")||strcasestr(body,"audio/x-m4a")||strstr(body,"object.item.audioItem"))return 4;
    if(strcasestr(body,"video/mp4")||strcasestr(body,"video/x-m4v")||strstr(body,"object.item.videoItem"))return 0;
    if((n>=4&&!strncasecmp(url+n-4,".jpg",4))||(n>=5&&!strncasecmp(url+n-5,".jpeg",5))||strcasestr(body,"image/jpeg")||strcasestr(body,"image/jpg")||strstr(body,"object.item.imageItem"))return 1;
    return 0;
}
static int control(Desk *d,TVPeer *client,int service,const char *body,Xml *x){
    TV *v=d->tv;char action[160],a[64],dur[16],pos[16];
    if(tv_header(client->in,"SOAPACTION",action,sizeof action)!=1||strstr(body,"<!DOCTYPE")||strstr(body,"<!ENTITY"))return 401;
    char *ns=action;
    if(*ns=='\"'||*ns=='\''){
        size_t n=strlen(ns);if(n<3||ns[n-1]!=*ns)return 401;
        ns[n-1]=0;ns++;
    }
    char *name=strchr(ns,'#');if(!name)return 401;
    *name++=0;
    if(strcmp(ns,targets[service+3]))return 401;
    const Method *m=methods;while(m->name&&(m->service!=service||strcmp(name,m->name)))m++;
    if(!m->name||!strstr(body,name))return 401;
    if(service<2&&(!argument(body,"InstanceID",a,sizeof a)||strcmp(a,"0")))return service==0?718:702;
    int mine=!v->owner||client->ip==v->owner;
    if(!mine&&strncmp(name,"Get",3)&&strcmp(name,"ListPresets"))return 501;
    hms(dur,v->duration);hms(pos,v->position);
    emit(x,"<u:%sResponse xmlns:u=\"%s\">",name,ns);
#define IS(s) !strcmp(name,s)
    if(IS("SetAVTransportURI")){
        char url[TV_URL];if(!argument(body,"CurrentURI",url,sizeof url))return 402;
        if(*url&&!media_url(url,client->ip))return 716;
        reset_item(d);
        if(*url){
            v->owner=client->ip;strcpy(v->url,url);v->photo=kind_hint(url,body);
        }
    }else if(IS("Play")){
        if(argument(body,"Speed",a,sizeof a)&&strcmp(a,"1"))return 717;
        if(!play_item(d,0))return 701;
    }else if(IS("Pause")){
        if(!play_item(d,1))return 701;
    }else if(IS("Stop")){
        stop_item(d,0);v->position=0;
    }else if(IS("Next")||IS("Previous"))return 701;
    else if(IS("Seek")){
        if(!argument(body,"Unit",a,sizeof a)||(strcmp(a,"REL_TIME")&&strcmp(a,"ABS_TIME"))||v->photo==1)return 710;
        if(!argument(body,"Target",a,sizeof a))return 402;
        int ms=time_ms(a);if(!*v->url||ms<0||(v->duration&&ms>v->duration))return 711;
        if(v->playing&&!message(v->link,'S',ms,0))return 701;
        v->seek=ms;v->frame_at=v->progress_at=desk_millis();changed(v);
    }else if(IS("GetTransportInfo"))emit(x,"<CurrentTransportState>%s</CurrentTransportState><CurrentTransportStatus>%s</CurrentTransportStatus><CurrentSpeed>1</CurrentSpeed>",transport(v),v->failed?"ERROR_OCCURRED":"OK");
    else if(IS("GetPositionInfo")){
        emit(x,"<Track>%d</Track><TrackDuration>%s</TrackDuration><TrackMetaData></TrackMetaData><TrackURI>",!!v->url[0],dur);
        if(mine)escape(x,v->url);
        emit(x,"</TrackURI><RelTime>%s</RelTime><AbsTime>%s</AbsTime><RelCount>2147483647</RelCount><AbsCount>2147483647</AbsCount>",pos,pos);
    }else if(IS("GetMediaInfo")){
        emit(x,"<NrTracks>%d</NrTracks><MediaDuration>%s</MediaDuration><CurrentURI>",!!v->url[0],dur);
        if(mine)escape(x,v->url);
        emit(x,"</CurrentURI><CurrentURIMetaData/><NextURI/><NextURIMetaData/><PlayMedium>NETWORK</PlayMedium><RecordMedium>NOT_IMPLEMENTED</RecordMedium><WriteStatus>NOT_IMPLEMENTED</WriteStatus>");
    }else if(IS("GetDeviceCapabilities"))emit(x,"<PlayMedia>NETWORK</PlayMedia><RecMedia>NOT_IMPLEMENTED</RecMedia><RecQualityModes>NOT_IMPLEMENTED</RecQualityModes>");
    else if(IS("GetTransportSettings"))emit(x,"<PlayMode>NORMAL</PlayMode><RecQualityMode>NOT_IMPLEMENTED</RecQualityMode>");
    else if(IS("GetCurrentTransportActions"))emit(x,"<Actions>%s</Actions>",actions(v));
    else if(IS("ListPresets"))emit(x,"<CurrentPresetNameList>FactoryDefaults</CurrentPresetNameList>");
    else if(IS("SelectPreset")){
        if(!argument(body,"PresetName",a,sizeof a)||strcmp(a,"FactoryDefaults"))return 701;
        volume(v,65,0);
    }else if(service==1){
        if(argument(body,"Channel",a,sizeof a)&&strcasecmp(a,"Master"))return 402;
        if(IS("GetVolume"))emit(x,"<CurrentVolume>%d</CurrentVolume>",v->volume);
        else if(IS("GetMute"))emit(x,"<CurrentMute>%d</CurrentMute>",v->mute);
        else if(IS("SetVolume")){
            if(!argument(body,"DesiredVolume",a,sizeof a)||integer(a,100)<0)return 402;
            volume(v,integer(a,100),v->mute);
        }else{
            if(!argument(body,"DesiredMute",a,sizeof a))return 402;
            if(!strcasecmp(a,"true")||!strcmp(a,"1"))volume(v,v->volume,1);
            else if(!strcasecmp(a,"false")||!strcmp(a,"0"))volume(v,v->volume,0);
            else return 402;
        }
    }else if(IS("GetProtocolInfo"))emit(x,"<Source/><Sink>" TV_SINK "</Sink>");
    else if(IS("GetCurrentConnectionIDs"))emit(x,"<ConnectionIDs>0</ConnectionIDs>");
    else if(IS("GetCurrentConnectionInfo")){
        if(!argument(body,"ConnectionID",a,sizeof a)||strcmp(a,"0"))return 706;
        emit(x,"<RcsID>0</RcsID><AVTransportID>0</AVTransportID><ProtocolInfo/><PeerConnectionManager/><PeerConnectionID>-1</PeerConnectionID><Direction>Input</Direction><Status>OK</Status>");
    }
    emit(x,"</u:%sResponse>",name);return 0;
#undef IS
}
static void reply(TVPeer *p,int code,int size,int head,const char *extra){
    const char *result=code==200?"OK":code==500?"Internal Server Error":code==412?"Precondition Failed":code==404?"Not Found":"Bad Request";
    if(size<0){size=0;code=500;result="Internal Server Error";}
    p->len=snprintf(p->out,512,"HTTP/1.1 %d %s\r\nServer: " TV_SERVER "\r\nContent-Type: text/xml; charset=\"utf-8\"\r\nContent-Length: %d\r\n%sConnection: close\r\n\r\n",code,result,size,extra);
    if(!head&&size){memmove(p->out+p->len,p->out+512,size);p->len+=size;}
}
static void subscription(TV *v,TVPeer *p,int svc,int cancel,uint64_t now){
    char sid[64],cb[480],nt[32];
    int have=tv_header(p->in,"SID",sid,sizeof sid),callback=tv_header(p->in,"CALLBACK",cb,sizeof cb),type=tv_header(p->in,"NT",nt,sizeof nt);
    TVSub *s=NULL;
    if(have==1&&callback==0&&type==0){
        for(int i=0;i<TV_SUBS;i++){
            TVSub *a=&v->subscriptions[i];
            if(a->expires>now&&a->ip==p->ip&&a->service==svc&&!strcmp(sid,a->sid))s=a;
        }
    }else if(!have&&!cancel&&callback==1&&type==1&&!strcasecmp(nt,"upnp:event")&&!strncasecmp(cb,"<http://",8)){
        /* A NOTIFY can only return to the subscriber, never to a third host. */
        char *port=strchr(cb+8,':'),*path=port?strchr(port,'/'):NULL;
        if(!path||cb[strlen(cb)-1]!='>'||strlen(path)>=384)goto reject;
        cb[strlen(cb)-1]=0;*port++=0;*path++=0;
        struct in_addr address;int n=integer(port,65535);
        if(inet_pton(AF_INET,cb+8,&address)!=1||address.s_addr!=p->ip||n<1024||strpbrk(path,"<> \r\n\t"))goto reject;
        for(int i=0;i<TV_SUBS;i++)if(v->subscriptions[i].expires<=now){s=&v->subscriptions[i];break;}
        if(!s)goto reject;
        *s=(TVSub){.ip=p->ip,.service=svc,.port=n};snprintf(s->path,sizeof s->path,"/%s",path);
        snprintf(s->sid,sizeof s->sid,"uuid:%08x-0dc1-4aea-8ef0-%012llx",++v->nonce,(unsigned long long)(now&0xffffffffffffULL));
    }
    if(s){
        if(cancel){s->expires=0;reply(p,200,0,0,"");return;}
        s->expires=now+300000;char extra[112];snprintf(extra,sizeof extra,"SID: %s\r\nTIMEOUT: Second-300\r\n",s->sid);
        reply(p,200,0,0,extra);return;
    }
reject:reply(p,412,0,0,"");
}
static void notify(TV *v,TVSub *s,TVPeer *p,uint64_t now){
    int fd=socket(AF_INET,SOCK_STREAM|SOCK_CLOEXEC,0);
    struct sockaddr_in addr={.sin_family=AF_INET,.sin_addr.s_addr=s->ip,.sin_port=htons(s->port)};
    if(fd<0||!nonblock(fd)||(connect(fd,(void*)&addr,sizeof addr)&&errno!=EINPROGRESS)){drop(&fd);s->expires=0;return;}
    p->fd=fd;p->sent=0;p->expires=now+1400;
    Xml x={p->out+1024,0,TV_REPLY-1024};
    emit(&x,TV_XML "<e:propertyset xmlns:e=\"urn:schemas-upnp-org:event-1-0\"><e:property>");
    if(s->service<2){
        char buf[1024],dur[16];hms(dur,v->duration);Xml inner={buf,0,sizeof buf};
        emit(&inner,"<Event xmlns=\"urn:schemas-upnp-org:metadata-1-0/%s/\"><InstanceID val=\"0\">",s->service?"RCS":"AVT");
        if(s->service)emit(&inner,"<Volume channel=\"Master\" val=\"%d\"/><Mute channel=\"Master\" val=\"%d\"/>",v->volume,v->mute);
        else emit(&inner,"<TransportState val=\"%s\"/><TransportStatus val=\"%s\"/><TransportPlaySpeed val=\"1\"/><CurrentTransportActions val=\"%s\"/><CurrentTrackDuration val=\"%s\"/>",transport(v),v->failed?"ERROR_OCCURRED":"OK",actions(v),dur);
        emit(&inner,"</InstanceID></Event>");emit(&x,"<LastChange>");escape(&x,buf);emit(&x,"</LastChange>");
    }else emit(&x,"<SourceProtocolInfo/></e:property><e:property><SinkProtocolInfo>" TV_SINK "</SinkProtocolInfo></e:property><e:property><CurrentConnectionIDs>0</CurrentConnectionIDs>");
    emit(&x,"</e:property></e:propertyset>");
    p->len=snprintf(p->out,1024,"NOTIFY %s HTTP/1.1\r\nHOST: %s:%d\r\nCONTENT-TYPE: text/xml; charset=\"utf-8\"\r\nNT: upnp:event\r\nNTS: upnp:propchange\r\nSID: %s\r\nSEQ: %u\r\nCONTENT-LENGTH: %d\r\nConnection: close\r\n\r\n",s->path,inet_ntoa(addr.sin_addr),s->port,s->sid,s->seq++,x.used);
    memmove(p->out+p->len,p->out+1024,x.used);p->len+=x.used;s->version=v->revision[s->service];
}
#include "tv_phone.inc"
static void web_reply(TVPeer *p,int code,const char *body,int html,int head){
    const char *status=code==200?"OK":code==403?"Forbidden":code==409?"Conflict":"Bad Request";
    if(code!=200||p->photo)p->keep=0;
    int n=strlen(body);
    p->len=snprintf(p->out,sizeof p->out,"HTTP/1.1 %d %s\r\nContent-Type: %s; charset=utf-8\r\n"
        "Cache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nX-Content-Type-Options: nosniff\r\n"
        "Content-Security-Policy: default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
        "img-src blob:; connect-src 'self'; frame-ancestors 'none'; form-action 'none'; base-uri 'none'\r\n"
        "Content-Length: %d\r\nConnection: %s\r\n\r\n%s",code,status,html?"text/html":"application/json",n,p->keep?"keep-alive":"close",head?"":body);
    if(p->len<0||p->len>=TV_REPLY)p->len=0;
}
static int web_auth(const TV *v,const TVPeer *p,int post){
    char host[48],origin[64],buf[80];
    snprintf(host,sizeof host,"%s:%d",v->address,TV_PORT);
    snprintf(origin,sizeof origin,"http://%s",host);
    if(tv_header(p->in,"Host",buf,sizeof buf)!=1||strcmp(buf,host))return 0;
    if(!post)return 1;
    return *v->key&&tv_header(p->in,"Origin",buf,sizeof buf)==1&&!strcmp(buf,origin)&&
        tv_header(p->in,"X-DSC-Cast",buf,sizeof buf)==1&&!strcmp(buf,v->key);
}
static void web_status(TV *v,TVPeer *p){
    char buf[260];
    snprintf(buf,sizeof buf,"{\"name\":\"%s\",\"active\":%d,\"paused\":%d,\"photo\":%d,\"error\":%d,\"busy\":%d,\"pending\":%d}",
        v->name,running(v),v->paused,v->photo==1,v->failed,v->owner&&v->owner!=p->ip,v->next_play||v->stopping);
    web_reply(p,200,buf,0,0);
}
#include "tv_file_web.inc"
static void web_action(Desk *d,TVPeer *p,const char *op,const char *body){
    TV *v=d->tv;
    if(!web_auth(v,p,1)){web_reply(p,403,"{}",0,0);return;}
    if(!strcmp(op,"status")){web_status(v,p);return;}
    if(!strcmp(op,"next")){web_file_next(v,p,desk_millis());return;}
    if(v->owner&&v->owner!=p->ip){web_reply(p,409,"{}",0,0);return;}
    if(!strcmp(op,"file")){web_file_begin(d,p,body);return;}
    if(!strcmp(op,"url")){
        if(strlen(body)>=TV_URL||!media_url(body,p->ip))goto invalid;
        reset_item(d);v->owner=p->ip;strcpy(v->url,body);v->photo=kind_hint(body,"");
        if(!play_item(d,0))goto invalid;
    }else if(!strcmp(op,"stop"))reset_item(d);
    else if(!strcmp(op,"pause")||!strcmp(op,"resume")){
        if(!running(v)||v->photo==1||!play_item(d,!strcmp(op,"pause")))goto invalid;
    }else goto invalid;
    web_status(v,p);return;
invalid:web_reply(p,400,"{}",0,0);
}
/* At most one bounded RAM upload. Check authorization before allocating, and
 * recheck ownership on completion as another DLNA client may have started. */
static void web_photo(Desk *d,TVPeer *p,const char *data,int n,int total){
    TV *v=d->tv;
    if(!p->photo){
        if(!web_auth(v,p,1)){web_reply(p,403,"{}",0,0);return;}
        if(total<32||total>3*1024*1024||n>total){web_reply(p,400,"{}",0,0);return;}
        for(int i=0;i<TV_PEERS;i++)if(v->peers[i].photo)goto busy;
        if((v->owner&&v->owner!=p->ip)||v->child)goto busy;
        p->photo=malloc(total);if(!p->photo)goto busy;
        p->bytes=0;p->total=total;p->expires=desk_millis()+14000;
    }
    memcpy(p->photo+p->bytes,data,n);p->bytes+=n;
    if(p->bytes<p->total)return;
    if((v->owner&&v->owner!=p->ip)||v->child)goto busy;
    if(p->photo[0]!=255||p->photo[1]!=216){web_reply(p,400,"{}",0,0);return;}
    reset_item(d);desk_renderer_interrupt(d);
    if(!desk_cast_picture(d,p->photo,p->total)){stop_item(d,1);web_reply(p,400,"{}",0,0);return;}
    /* Transfer ownership before the HTTP peer is released. */
    v->jpg=p->photo;p->photo=NULL;v->received=p->total;v->display_angle=desk_rotation(d);
    v->owner=p->ip;v->photo=v->playing=v->frames=1;v->visual=2;changed(v);
    web_status(v,p);return;
busy:web_reply(p,409,"{}",0,0);
}
static void route_tv(Desk *d,TVPeer *p,const char *body,uint64_t now){
    TV *v=d->tv;char verb[24],path[96],other[128];
    Xml x={p->out+512,0,TV_REPLY-512};
    if(sscanf(p->in,"%23s %95s",verb,path)!=2){reply(p,400,0,0,"");return;}
    int head=!strcmp(verb,"HEAD"),read=head||!strcmp(verb,"GET");
    if(read&&!strcmp(path,"/")&&web_auth(v,p,0)){web_reply(p,200,phone_page,1,head);return;}
    if(!strcmp(verb,"POST")&&!strncmp(path,"/cast/",6)){web_action(d,p,path+6,body);return;}
    if(tv_header(p->in,"Origin",other,sizeof other)!=0){reply(p,400,0,0,"");return;}
    if(read&&!strcmp(path,"/description.xml")){describe(v,&x);reply(p,200,x.used,head,"");return;}
    for(int s=0;s<3;s++){
        size_t len=strlen(services[s]);
        if(*path!='/'||strncmp(path+1,services[s],len))continue;
        const char *op=path+len+1;
        if(read&&!strcmp(op,".xml")){scpd(s,&x);reply(p,200,x.used,head,"");return;}
        if(!strcmp(op,"/event")&&(!strcmp(verb,"SUBSCRIBE")||!strcmp(verb,"UNSUBSCRIBE"))){subscription(v,p,s,verb[0]=='U',now);return;}
        if(strcmp(verb,"POST")||strcmp(op,"/control"))break;
        emit(&x,TV_XML "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>");
        int start=x.used,err=control(d,p,s,body,&x);
        if(err){
            x.used=start;
            emit(&x,"<s:Fault><faultcode>s:Client</faultcode><faultstring>UPnPError</faultstring><detail>"
                "<UPnPError xmlns=\"urn:schemas-upnp-org:control-1-0\"><errorCode>%d</errorCode><errorDescription>%s</errorDescription>"
                "</UPnPError></detail></s:Fault>",err,err==401?"Invalid Action":err==402?"Invalid Args":err==716?"Resource not found":err==701?"Transition not available":"Action Failed");
        }
        emit(&x,"</s:Body></s:Envelope>");reply(p,err?500:200,x.used,0,"EXT:\r\n");return;
    }
    reply(p,404,0,0,"");
}
static void exchange(Desk *d,TVPeer *p,uint64_t now){
    if(now>=p->expires){drop_peer(p);return;}
    if(p->wait_file){
        web_file_next(d->tv,p,now);
        if(!p->len)return;
    }else if(!p->len&&p->photo){
        int left=p->total-p->bytes;
        int n=recv(p->fd,p->out,left>TV_REPLY?TV_REPLY:left,0);
        if(n<0&&(errno==EAGAIN||errno==EINTR))return;
        if(n<=0){drop_peer(p);return;}
        if(p->file_part)web_file_block(d->tv,p,p->out,n,p->total);
        else web_photo(d,p,p->out,n,p->total);
        if(!p->len)return;
    }else if(!p->len){
        int n=recv(p->fd,p->in+p->used,TV_BODY-p->used,0);
        if(n<0&&(errno==EAGAIN||errno==EINTR))return;
        if(n<=0){drop_peer(p);return;}
        p->used+=n;p->in[p->used]=0;
        char *end=strstr(p->in,"\r\n\r\n");
        if(!end){if(p->used>=8192||memchr(p->in,0,p->used))drop_peer(p);return;}
        end+=4;char buf[64];int available=p->used-(end-p->in);
        int size=tv_header(p->in,"Content-Length",buf,sizeof buf);
        if(size>0)size=integer(buf,3*1024*1024);
        if(size<0||tv_header(p->in,"Transfer-Encoding",buf,sizeof buf)!=0)reply(p,400,0,0,"");
        else if(!strncmp(p->in,"POST /cast/block ",17)){
            /* Each block is authenticated again. Reuse only complete HTTP/1.1
             * browser traffic; leave photos, DLNA and errors close-delimited. */
            int connection=tv_header(p->in,"Connection",buf,sizeof buf);
            p->keep=!strncmp(p->in+17,"HTTP/1.1\r\n",10)&&
                (!connection||(connection==1&&!strcasecmp(buf,"keep-alive")));
            web_file_block(d->tv,p,end,available,size);
            if(!p->len)return;
        }else if(!strncmp(p->in,"POST /cast/photo ",17)){
            web_photo(d,p,end,available,size);
            if(!p->len)return;
        }else if(size>TV_BODY-(end-p->in)||memchr(end,0,available))reply(p,400,0,0,"");
        else{
            if(available<size)return;
            end[size]=0;route_tv(d,p,end,now);
            if(!p->len)return;
        }
    }
    int n=send(p->fd,p->out+p->sent,p->len-p->sent,MSG_NOSIGNAL);
    if(n<0&&(errno==EAGAIN||errno==EINTR||errno==EINPROGRESS||errno==ENOTCONN))return;
    if(n<=0){drop_peer(p);return;}
    if((p->sent+=n)<p->len)return;
    if(!p->keep){drop_peer(p);return;}
    p->keep=p->used=p->sent=p->len=p->total=p->bytes=0;
    p->expires=now+3000;
}
static void network(Desk *d,uint64_t now){
    TV *v=d->tv;if(v->probe_at<=now)wifi(d,now);
    if(v->udp<0)return;
    web_file_poll(v);
    discovery(v,now);
    int empty=0;
    for(int i=0;i<TV_PEERS;i++){
        TVPeer *p=&v->peers[i];
        if(p->fd>=0){exchange(d,p,now);continue;}
        if(!empty){
            struct sockaddr_in peer={0};socklen_t len=sizeof peer;
            p->fd=accept(v->http,(void*)&peer,&len);
            if(p->fd<0)empty=1;
            else if(!local_peer(v,peer.sin_addr.s_addr)||!nonblock(p->fd))drop(&p->fd);
            else{p->sent=p->used=p->len=0;p->ip=peer.sin_addr.s_addr;p->expires=now+3000;exchange(d,p,now);continue;}
        }
        if(i>=TV_PEERS-2)for(int j=0;j<TV_SUBS;j++){
            TVSub *s=&v->subscriptions[j];
            if(s->expires>now&&s->version!=v->revision[s->service]){notify(v,s,p,now);break;}
        }
    }
}
