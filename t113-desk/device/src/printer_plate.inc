/* Read-only, current plate only. No directory listings, filesystem extraction
 * or G-code execution. Both FTPS channels verify the paired certificate. Only bounded matching ZIP entries are buffered. */
static unsigned plate_u16(const unsigned char *p){return p[0]|(p[1]<<8);}
static unsigned plate_u32(const unsigned char *p){return plate_u16(p)|(plate_u16(p+2)<<16);}
typedef struct {
    Printers *owner;
    unsigned epoch,index,seen,offset,header,skip,compressed,plain,method,crc,want,finished;
    unsigned char prefix[286],*payload;
    unsigned streamed,scan;
    unsigned char tail[32];
    PrinterImage image;
    double grams;
} PlateReader;
static double plate_weight(char *xml,unsigned plate){
    const char *cursor=xml;char key[80];snprintf(key,sizeof(key),"key=\"index\" value=\"%u\"",plate);
    while((cursor=strstr(cursor,"<plate>"))!=NULL){
        const char *end=strstr(cursor,"</plate>");if(!end)return -1;
        const char *found=strstr(cursor,key);
        if(found&&found<end){
            double total=0;const char *f=cursor;
            while((f=strstr(f,"<filament "))&&f<end){
                const char *last=strchr(f,'>'),*v=strstr(f,"used_g=\"");
                if(!last||last>end||!v||v>=last)return -1;
                char *tail=NULL;double g=strtod(v+8,&tail);
                if(!isfinite(g)||g<0||g>100000||tail==v+8||*tail!='"')return -1;
                total+=g;f=last;
            }
            return total>0&&total<100000?total:-1;
        }
        cursor=end+8;
    }
    return -1;
}
static void plate_entry(PlateReader *r){
    unsigned char *data=NULL;size_t len=0;
    if(!r->method){data=r->payload;r->payload=NULL;len=r->compressed;}
    else {
        LodePNGDecompressSettings cfg=lodepng_default_decompress_settings;
        cfg.max_output_size=r->plain;
        if(lodepng_inflate(&data,&len,r->payload,r->compressed,&cfg)){free(data);return;}
    }
    if(data&&len==r->plain&&lodepng_crc32(data,len)==r->crc){
        if(r->want==1&&!r->image.data)printer_decode(&r->image,data,len);
        if(r->want==2){char *xml=malloc(len+1);if(xml){memcpy(xml,data,len);xml[len]=0;r->grams=plate_weight(xml,r->index);free(xml);}}
    }
    free(data);
}
static size_t plate_receive(char *bytes,size_t size,size_t count,void *user){
    PlateReader *r=user;size_t n=size*count,left=n;
    if(!media_current(r->owner,r->epoch)||n>64u*1024u*1024u-r->seen)return 0;
    r->seen+=n;
    while(left){
        if(r->skip){size_t m=left<r->skip?left:r->skip;r->skip-=m;left-=m;bytes+=m;continue;}
        if(r->streamed){
            /* Bambu Studio can append sizes after each ZIP entry (bit 3).
             * Keep a rolling descriptor, not a copy of the G-code. Accept the
             * optional signature or a following local/central header. */
            while(left){
                unsigned at=r->scan++;
                unsigned char ch=(unsigned char)*bytes++;left--;
                if(r->payload&&at<REPLY_MAX)r->payload[at]=ch;
                r->tail[at&15]=r->tail[16+(at&15)]=ch;
                if(at<15)continue;
                const unsigned char *t=r->tail+(r->scan&15);
                int marked=t[0]==0x50&&plate_u32(t)==0x08074b50;
                if(!marked&&!(t[12]==0x50&&(plate_u32(t+12)==0x04034b50||plate_u32(t+12)==0x02014b50)))continue;
                const unsigned char *desc=t+(marked?4:0);
                unsigned comp=plate_u32(desc+4);
                if(comp!=r->scan-16)continue;
                r->crc=plate_u32(desc);r->plain=plate_u32(desc+8);r->compressed=comp;
                if(r->payload&&comp&&comp<=REPLY_MAX&&r->plain&&r->plain<=REPLY_MAX)plate_entry(r);
                free(r->payload);r->payload=NULL;
                r->compressed=r->offset=r->streamed=r->scan=0;r->header=30;
                if(!marked){memcpy(r->prefix,t+12,4);r->offset=4;}
                if(r->image.data&&r->grams>0){r->finished=1;return 0;}
                break;
            }
            continue;
        }
        if(r->compressed){
            size_t m=r->compressed-r->offset;if(m>left)m=left;
            if(r->payload)memcpy(r->payload+r->offset,bytes,m);
            r->offset+=m;bytes+=m;left-=m;
            if(r->offset<r->compressed)continue;
            if(r->payload)plate_entry(r);
            free(r->payload);r->payload=NULL;r->offset=0;r->compressed=0;r->header=30;
            if(r->image.data&&r->grams>0){r->finished=1;return 0;}
            continue;
        }
        unsigned char *p=r->prefix;
        size_t take=r->header-r->offset;if(take>left)take=left;
        memcpy(p+r->offset,bytes,take);r->offset+=take;bytes+=take;left-=take;
        if(r->offset!=r->header)continue;
        if(plate_u32(p)!=0x04034b50||plate_u16(p+6)&1)return 0;
        unsigned fn=plate_u16(p+26);if(!fn||fn>255)return 0;
        if(r->header==30){r->header+=fn;continue;}
        r->skip=plate_u16(p+28);r->method=plate_u16(p+8);r->crc=plate_u32(p+14);
        r->compressed=plate_u32(p+18);r->plain=plate_u32(p+22);r->offset=0;r->header=30;
        char name[60];snprintf(name,sizeof(name),"Metadata/plate_%u.png",r->index);
        r->want=fn==strlen(name)&&!memcmp(p+30,name,fn)?1:
            fn==strlen("Metadata/slice_info.config")&&!memcmp(p+30,"Metadata/slice_info.config",fn)?2:0;
        if(plate_u16(p+6)&8){
            r->streamed=1;r->scan=0;r->compressed=0;
            if(r->want&&(r->method==0||r->method==8)){
                r->payload=malloc(REPLY_MAX);if(!r->payload)return 0;
            }
            continue;
        }
        if(r->image.data&&r->compressed>2*REPLY_MAX)return 0;
        if(r->want&&r->plain&&r->plain<=REPLY_MAX&&r->compressed&&r->compressed<=REPLY_MAX&&(r->method==0||r->method==8)){
            r->payload=malloc(r->compressed);if(!r->payload)return 0;
        }
    }
    return n;
}
/* The compact image ships libcurl with HTTPS only. CONNECT_ONLY supplies
 * the TLS socket; no HTTP data is sent. Never follow a PASV host address. */
static CURL *plate_socket(Printers *p,const MediaRequest *q,unsigned port,const char **error){
    char url[280],pin[65];const char *colon=strrchr(q->lan,':');
    if(!colon||colon<=q->lan+8||port>65535)return NULL;
    snprintf(url,sizeof(url),"%.*s:%u",(int)(colon-q->lan),q->lan,port);
    CURL *h=transport(p,url);if(!h)return NULL;
    curl_easy_setopt(h,CURLOPT_CONNECT_ONLY,1L);curl_easy_setopt(h,CURLOPT_CERTINFO,1L);
    curl_easy_setopt(h,CURLOPT_SSL_VERIFYHOST,0L);curl_easy_setopt(h,CURLOPT_SSL_VERIFYPEER,0L);
    if(curl_easy_perform(h)!=CURLE_OK){curl_easy_cleanup(h);return NULL;}
    if(!printer_cert(h,pin)||strcmp(pin,q->pin)){
        *error="文件服务证书与配对设备不符";curl_easy_cleanup(h);return NULL;
    }
    return h;
}
static int plate_reply(Mqtt *conn,char *reply,size_t cap){
    unsigned initial=0;
    for(unsigned line=0;line<12;line++){
        size_t n=0;
        while(n+1<cap){
            if(!wire(conn,(unsigned char*)reply+n,1,0))return 0;
            if(reply[n++]=='\n')break;
        }
        if(!n||reply[n-1]!='\n')return 0;
        reply[n]=0;
        if(n<4||reply[0]<'1'||reply[0]>'5'||!isdigit((unsigned char)reply[1])||!isdigit((unsigned char)reply[2])){
            if(initial)continue;
            return 0;
        }
        unsigned code=(reply[0]-'0')*100+(reply[1]-'0')*10+reply[2]-'0';
        if(!initial&&reply[3]=='-')initial=code;
        if((!initial||initial==code)&&reply[3]!='-')return (int)code;
    }
    return 0;
}
static int plate_send(Mqtt *conn,const char *op,const char *value){
    char line[366];int n=snprintf(line,sizeof(line),"%s%s\r\n",op,value);
    int ok=n>0&&(size_t)n<sizeof(line)&&wire(conn,(unsigned char*)line,(size_t)n,1);
    cloud_wipe(line,sizeof(line));return ok;
}
static int plate_cmd(Mqtt *conn,const char *op,const char *value){
    char reply[520];return plate_send(conn,op,value)?plate_reply(conn,reply,sizeof(reply)):0;
}
static int plate_passive(Mqtt *conn){
    char line[520];unsigned v[6];
    if(!plate_send(conn,"PASV","")||plate_reply(conn,line,sizeof(line))!=227)return 0;
    const char *s=strchr(line,'(');
    if(!s||sscanf(s+1,"%3u,%3u,%3u,%3u,%3u,%3u",v,v+1,v+2,v+3,v+4,v+5)!=6||v[4]>255||v[5]>255)return 0;
    unsigned port=v[4]*256+v[5];return port>=1024?(int)port:0;
}
static const char *plate_fetch(Printers *p,MediaRequest *q,PrinterImage *img,double *grams){
    if(!*q->file||strlen(q->pin)!=64||!*q->access||strncmp(q->lan,"https://",8))return "请先在局域网配对打印机";
    if(!clean(q->file,240)||strpbrk(q->file,"/\\")||!clean(q->access,32))return "任务名称不可用";
    const char *why="无法连接打印机文件服务";
    CURL *ctrl=plate_socket(p,q,990,&why);if(!ctrl)return why;
    Mqtt io={ctrl,p,desk_millis()+6500};char line[520];
    if(plate_reply(&io,line,sizeof(line))!=220||!media_current(p,q->epoch))goto done;
    int code=plate_cmd(&io,"USER ","bblp");if(code==331)code=plate_cmd(&io,"PASS ",q->access);
    if(code!=230){why="打印机未授权读取模型";goto done;}
    why="文件服务不支持加密传输";
    if(plate_cmd(&io,"PBSZ ","0")!=200||plate_cmd(&io,"PROT ","P")!=200||plate_cmd(&io,"TYPE ","I")!=200)goto done;
    int ext=strlen(q->file)>4&&!strcasecmp(q->file+strlen(q->file)-4,".3mf");
    for(int j=0;j<(ext?2:4)&&media_current(p,q->epoch);j++){
        char name[300];snprintf(name,sizeof(name),"/%s%s%s",j%2?"":"cache/",q->file,ext?"":j<2?".3mf":".gcode.3mf");
        code=plate_cmd(&io,"SIZE ",name);
        if(code==550){why="本地无匹配模型，可登录拓竹云";continue;}
        why="未能打开模型文件";
        int port=plate_passive(&io);if(!port||!plate_send(&io,"RETR ",name))break;
        CURL *data=plate_socket(p,q,(unsigned)port,&why);
        code=plate_reply(&io,line,sizeof(line));
        if(code==550){if(data)curl_easy_cleanup(data);why="本地无匹配模型，可登录拓竹云";continue;}
        if(!data)break;
        if(code!=125&&code!=150){curl_easy_cleanup(data);break;}
        PlateReader r={.owner=p,.epoch=q->epoch,.index=q->plate,.header=30,.grams=-1};
        char bytes[8192];uint64_t until=desk_millis()+20000;
        while(media_current(p,q->epoch)&&desk_millis()<until){
            size_t n=0;CURLcode rc=curl_easy_recv(data,bytes,sizeof(bytes),&n);
            if(rc==CURLE_AGAIN){desk_sleep(15);continue;}
            if(rc!=CURLE_OK||!n||plate_receive(bytes,1,n,&r)!=n)break;
        }
        curl_easy_cleanup(data);free(r.payload);if(r.grams>0)*grams=r.grams;
        if(r.image.data){*img=r.image;why="";}
        else why=r.seen?"当前切片没有可用缩略图":"未收到模型文件";
        break;
    }
done:
    curl_easy_cleanup(ctrl);return why;
}
