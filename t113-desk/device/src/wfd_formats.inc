/* Freeze the initial M3 choice for this peer, including keepalives. R1
 * encodes the native index in bits 7:3, R2 in bits 7:2. VESA bit 28 is
 * 1920x1200p30. Do not advertise 2560x1440 or a fictional 2048 WFD bit. */
void wfd_media_budget(WfdMedia *w,int kb,int cma,int cap){
    if(!w)return;
    w->available_kb=kb;w->cma_kb=cma;
    if(w->offered)return;
    if(cap>=1200&&dsc_wfd_fits(kb,cma,1920,1080,1)&&dsc_wfd_fits(kb,cma,1920,1200,1)&&dsc_wfd_fits(kb,cma,1200,1920,1)&&
       dsc_wfd_fits(kb,cma,1080,1920,1))w->state.max_height=1200;
    else if(cap>=1080&&dsc_wfd_fits(kb,cma,1920,1080,1)&&
            dsc_wfd_fits(kb,cma,1080,1920,1))w->state.max_height=1080;
    else if(cap>=720&&(kb<=0||dsc_wfd_fits(kb,cma,1280,720,1)))w->state.max_height=720;
    else w->state.max_height=480;
}
/* CEA: VGA, 720p24/25/30 and, only with HD headroom, 720p50/60
 * and 1080p24/25/30. Keep the 720 recovery tier at <=30 Hz. */
#define WFD_AVC(profile,level,cea,vesa) profile " " level " " cea " " vesa " 00000000 00 0000 0000 00 none none"
#define WFD_PAIR(level,cea,vesa) WFD_AVC("01",level,cea,vesa) ", " WFD_AVC("02",level,cea,vesa)
static const char *wfd_formats(int h){
    if(h>=1200)return "e1 00 " WFD_PAIR("10","00019ce1","10000000");
    if(h>=1080)return "38 00 " WFD_PAIR("04","00019ce1","00000000");
    if(h>=720)return "28 00 " WFD_PAIR("01","00008421","00000000");
    return "00 00 " WFD_PAIR("01","00000001","00000000");
}
#undef WFD_PAIR
#undef WFD_AVC
/* A source can ask for WFD2 explicitly even on a legacy P2P group. It
 * chooses portrait in M4. The coded raster still comes from the SPS. */
#define WFD2_AVC(profile,level,cea,vesa) "01 " profile " " level " " cea " " vesa " 000000000000 00 0000 0000 00"
#define WFD2_PAIR(level,cea,vesa) WFD2_AVC("01",level,cea,vesa) ", " WFD2_AVC("02",level,cea,vesa) " 00"
/* R2 also supports 720x480p60 above the compatibility tier. */
static const char *wfd2_formats(int h){
    if(h>=1200)return "71 " WFD2_PAIR("0010","000000019ce3","000010000000");
    if(h>=1080)return "1c " WFD2_PAIR("0004","000000019ce3","000000000000");
    if(h>=720)return "14 " WFD2_PAIR("0001","000000008423","000000000000");
    return "00 " WFD2_PAIR("0001","000000000001","000000000000");
}
#undef WFD2_PAIR
#undef WFD2_AVC
static int wfd_selection(char *v,int r2,int max_height,int *fps){
    const unsigned digits=r2?12:8;
    char *fields[7];
    for(int i=0;i<7;i++){
        v=wfd_trim(v);fields[i]=wfd_token(&v,' ');
        if(!*fields[i])return 0;
    }
    if(r2&&strcmp(fields[1],"01"))return 0;
    if(strcmp(fields[2],"01")&&strcmp(fields[2],"02"))return 0;
    for(int i=4;i<7;i++){
        if(strlen(fields[i])!=digits||strspn(fields[i],"0123456789abcdefABCDEF")!=digits)return 0;
        if(r2&&strncmp(fields[i],"0000",4))return 0;
    }
    unsigned cea=(unsigned)strtoul(fields[4],NULL,16),vesa=(unsigned)strtoul(fields[5],NULL,16);
    if(strtoul(fields[6],NULL,16))return 0;
    /* M4 selects exactly one mode. Never turn a bit mask containing several
     * formats into a guessed resolution; SPS still determines the real size. */
    if(vesa){
        if(cea||vesa!=0x10000000u||max_height<1200)return 0;
        *fps=30;return 1200;
    }
    static const struct {unsigned bit;int height,hz,min_offer;} modes[]={
        {0,480,60,480},{1,480,60,720},{5,720,30,720},{6,720,60,1080},
        {7,1080,30,1080},{10,720,25,720},{11,720,50,1080},
        {12,1080,25,1080},{15,720,24,720},{16,1080,24,1080}
    };
    if(!r2&&cea==2)return 0;
    for(unsigned i=0;i<sizeof modes/sizeof *modes;i++){
        if(cea==(1u<<modes[i].bit)&&max_height>=modes[i].min_offer){
            *fps=modes[i].hz;return modes[i].height;
        }
    }
    return 0;
}
