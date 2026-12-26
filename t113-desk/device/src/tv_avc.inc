/* Read only the SPS prefix through max_num_ref_frames (H.264 7.3.2.1.1).
 * No input-sized allocations, and never change the decoder's reference count.
 * Unusual or incomplete metadata leaves the estimate unknown. */
typedef struct { unsigned char data[64]; int bit,end; } TVBits;
static int tv_bit(TVBits *s){
    if(s->bit>=s->end)return -1;
    int i=s->bit++;
    return (s->data[i/8]>>(7-i%8))&1;
}
static int tv_code(TVBits *s){
    int n=0,b,x=1;
    while((b=tv_bit(s))==0)if(++n>16)return -1;
    if(b<0)return -1;
    while(n--){b=tv_bit(s);if(b<0)return -1;x=2*x+b;}
    return x-1;
}
static int tv_sps_refs(const uint8_t *p,int len){
    if(len<5||(p[0]&31)!=7)return -1;
    TVBits s={0};int n=0,zeros=0;
    for(int i=1;i<len&&n<(int)sizeof s.data;i++){
        if(zeros==2&&p[i]==3){zeros=0;continue;}
        zeros=p[i]==0?zeros+1:0;s.data[n++]=p[i];
    }
    s.bit=24;s.end=n*8;
    if((unsigned)tv_code(&s)>31)return -1;
    switch(s.data[0]){
    case 66:case 77:case 88:break;
    case 100:case 110:case 122:case 244:{
        int chroma=tv_code(&s);
        if((unsigned)chroma>3||(chroma==3&&tv_bit(&s)<0))return -1;
        if((unsigned)tv_code(&s)>6||(unsigned)tv_code(&s)>6||tv_bit(&s)<0||tv_bit(&s)!=0)return -1;
        break;
    }
    default:return -1;
    }
    if((unsigned)tv_code(&s)>12)return -1;
    int poc=tv_code(&s);
    if(poc==0){if((unsigned)tv_code(&s)>12)return -1;}
    else if(poc==1){
        if(tv_bit(&s)<0||tv_code(&s)<0||tv_code(&s)<0)return -1;
        int cycle=tv_code(&s);if((unsigned)cycle>255)return -1;
        while(cycle--)if(tv_code(&s)<0)return -1;
    }else if(poc!=2)return -1;
    int refs=tv_code(&s);
    return (unsigned)refs<=16?refs:-1;
}
static int tv_avc_refs(const uint8_t *p,int len){
    if(!p||len<5)return -1;
    if(p[0]==1){ /* AVCDecoderConfigurationRecord */
        if(len<8||!(p[5]&31))return -1;
        int off=6,refs=-1;
        for(int i=0;i<(p[5]&31);i++){
            if(len-off<2)return -1;
            int n=p[off]*256+p[off+1];off+=2;
            if(n>len-off)return -1;
            int r=tv_sps_refs(p+off,n);if(r>refs)refs=r;off+=n;
        }
        return refs;
    }
    if((p[0]&31)==7)return tv_sps_refs(p,len);
    for(int i=0;i<256&&i+3<len;i++)
        if(!p[i]&&!p[i+1]&&p[i+2]==1&&(p[i+3]&31)==7)
            return tv_sps_refs(p+i+3,len-i-3);
    return -1;
}

/* Admission estimate, in KiB, for this board's NV21 + rotated display path.
 * The single-reference test streams used 33-45 MiB. Leave space for CMA,
 * parser, VBV, audio, the OS and the UI thread. Complex streams can have
 * reconstruction, reordering and motion buffers alive simultaneously.
 * These are conservative board budgets, not H.264 limits. */
static int tv_avc_budget(int width,int height,int refs){
    if(width<=0||height<=0||width>4096||height>4096)return 0;
    int surface=(((width+31)&~31)*((height+15)&~15)*3+2047)/2048;
    if(refs<0)refs=4;
    int slots=7+(refs>1?(refs-1)*3:0);
    /* 4+ MiB pictures: a single-reference 2048x1536 stream consumed
     * another 14 MiB after its first frame. Cover the peak before we
     * start, rather than stalling and reopening a phone's HTTP stream. */
    if(surface>=4096)slots+=4;
    /* A running decoder also needs headroom for the smooth queue and
     * the final display handoff. Do not steal a live picture from either. */
    int reserve=surface>=3000?29:24;
    return reserve*1024+surface*slots;
}

/* CMA pages can appear in MemAvailable even when the system heap cannot
 * use them. Keep enough ordinary pages for the foreground and USB/Wi-Fi. */
static int tv_surface_fits(int kb,int cma,int bytes){
    if(bytes<=0||kb<=0||cma<0||cma>=kb)return 0;
    return ((int64_t)bytes+1023)/1024+6144<=kb-cma;
}
