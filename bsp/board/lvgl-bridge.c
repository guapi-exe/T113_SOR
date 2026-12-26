/* Board-specific AUX bring-up using the existing GPIO/I2C transport.
 * TX PLL, PHY, AUX FIFO and lock indication follow StarFive U-Boot
 * starfive_edp.c at 8c7b3f31fb546f829bbce9ee52435342314fabbf. */
#define main panel_gpio_entry
#include "verified-kit/src/panel-gpio.c"
#undef main

struct reg8 { uint8_t reg, value; };
static void registers(const struct reg8 *seq, size_t count)
{
    for (size_t i = 0; i < count; ++i) write_reg(seq[i].reg, seq[i].value);
}
#define APPLY(seq) registers(seq, sizeof(seq)/sizeof((seq)[0]))
static void bank(uint8_t page) { write_reg(0xff, page); }
static void aux_reset_only(void)
{
    static const struct reg8 reset[] = {{0x07,0xfe},{0x07,0xff},{0x0a,0xfc},{0x0a,0xfe}};
    bank(0x81); APPLY(reset); usleep(10000);
}
static uint8_t pll_status(void) { bank(0x87); return read_reg(0x37); }
static int start_tx_clock(int rbr)
{
    static const struct reg8 synth[] = {{0x19,0x31},{0x1a,0x36},{0x1b,0},{0x1c,0}};
    static const struct reg8 analog[] = {{0x09,0},{0x02,0x42},{0x03,0},{0x03,1}};
    static const struct reg8 cal_reset[] = {{0x09,0xfc},{0x09,0xfd}};
    static const struct reg8 ssc[] = {{0x13,0x83},{0x14,0x41},{0x16,0x0a},{0x18,0x0a},{0x19,0x33}};
    bank(0x81); write_reg(0x49,0xff);
    bank(0x87); APPLY(synth);
    if (rbr) { write_reg(0x1a,0x20);write_reg(0x1b,0x19);write_reg(0x1c,0x99); }
    bank(0x82); APPLY(analog);
    bank(0x87); write_reg(0x0c,0x10);
    bank(0x81); APPLY(cal_reset);
    bank(0x87); write_reg(0x0c,0x11); APPLY(ssc);
    for (unsigned i=0; i<5; ++i) {
        usleep(10000);
        uint8_t state=pll_status();
        printf("TX PLL 8737=0x%02x lock=%u attempt=%u\n",state,!!(state&2),i+1);
        if (state&2) return 1;
        bank(0x81); APPLY(cal_reset);
        bank(0x87); write_reg(0x0c,0x10); write_reg(0x0c,0x11);
    }
    return 0;
}
static void start_aux_phy(void)
{
    static const struct reg8 phy[] = {
        {0x11,0x00},{0x13,0x10},{0x14,0x0c},{0x14,0x08},{0x13,0x20},{0x0e,0x35}
    };
    aux_reset_only();
    bank(0x82); APPLY(phy);
    usleep(25000);
}
static int dpcd_fifo(unsigned address, uint8_t *v)
{
    uint8_t req[]={0x90|((address>>16)&0x0f),address>>8,address,0};
    aux_setup();
    for (size_t i=0; i<sizeof(req); ++i) write_reg(0x2b,req[i]);
    write_reg(0x2c,0x00);
    usleep(55000);
    uint8_t status=read_reg(0x25);
    uint8_t reply=read_reg(0x39);
    printf("DPCD[%05x] FIFO A625=%02x A639=%02x",address,status,reply);
    if ((status&15)!=0x0c || reply!=0x22) {puts(" no valid reply");return 0;}
    (void)read_reg(0x2b);
    *v=read_reg(0x2b);
    printf(" data=%02x\n",*v);
    return 1;
}
/* Secondary read path from lt8911exb_dpcd_read in aystshen's driver.
 * Success requires its explicit status byte as well as plausible capability data. */
static int dpcd_eco(unsigned address, uint8_t *v)
{
    bank(0x80); write_reg(0x62,0xbd);write_reg(0x62,0xbf);
    write_reg(0x36,0);write_reg(0x30,0x8f);write_reg(0x33,address);
    write_reg(0x34,address>>8);write_reg(0x35,(address>>16)&15);
    for (unsigned n=0; n<4; ++n) {
        write_reg(0x36,0);write_reg(0x36,0x20);usleep(3500);
        uint8_t status=read_reg(0x39);
        if (status==1) {
            *v=read_reg(0x38);
            printf("DPCD[%05x] alternate 8039=%02x data=%02x\n",address,status,*v);
            return 1;
        }
        if (n==3) printf("DPCD[%05x] alternate 8039=%02x no valid reply\n",address,status);
    }
    return 0;
}
static int sink_caps(int use_eco)
{
    uint8_t vals[3]={0};
    for(unsigned i=0;i<3;++i) {
        int ok=use_eco ? dpcd_eco(i,vals+i) : dpcd_fifo(i,vals+i);
        if (!ok) return 2;
    }
    uint8_t lanes=vals[2]&31;
    if (vals[0]<0x10 || vals[0]>0x22 ||
        !(vals[1]==0x06 || vals[1]==0x0a || vals[1]==0x14 || vals[1]==0x1e) ||
        !(lanes==1 || lanes==2 || lanes==4)) {
        puts("Invalid receiver capability tuple");return 3;
    }
    printf("SINK_CAPS revision=%02x rate=%02x lanes=%u raw=%02x\n", vals[0],vals[1],lanes,vals[2]);
    return 0;
}
static const uint8_t expected_edid[128]={0x00,0xff,0xff,0xff,0xff,0xff,0xff,0x00,0x06,0x10,0x06,0xc1,0x00,0x00,0x00,0x00,0x20,0x15,0x01,0x04,0xa5,0x14,0x0f,0x78,0x06,0xef,0x05,0xa3,0x54,0x4c,0x99,0x26,0x0f,0x50,0x54,0x00,0x00,0x00,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x29,0x50,0x00,0xa0,0x80,0x00,0x0d,0x60,0x96,0x05,0x31,0x00,0xc5,0x94,0x00,0x00,0x00,0x18,0x00,0x00,0x00,0x10,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xfe,0x00,0x30,0x39,0x37,0x4c,0x31,0x4a,0x59,0x30,0x32,0x41,0x0a,0x20,0x20,0x00,0x00,0x00,0xfc,0x00,0x43,0x6f,0x6c,0x6f,0x72,0x20,0x4c,0x43,0x44,0x0a,0x20,0x20,0x20,0x00,0x9a};
static int input_video;
static int rx_probe(void)
{
    bank(0x85);write_reg(0x1d,0);write_reg(0x40,0xf7);write_reg(0x41,0x30);
    bank(0x81);write_reg(0x09,0x7d);write_reg(0x09,0xfd);usleep(100000);
    int valid=0;
    for(unsigned i=0;i<3;++i){
        bank(0x85);unsigned stable=read_reg(0x50);
        unsigned khz=(unsigned)read_reg(0x4d)<<16;khz|=(unsigned)read_reg(0x4e)<<8;khz|=read_reg(0x4f);
        unsigned vt=(unsigned)read_reg(0x76)<<8;vt|=read_reg(0x77);
        bank(0xd0);unsigned words=(unsigned)read_reg(0x82)<<8;words|=read_reg(0x83);
        unsigned dt=read_reg(0x84),v=(unsigned)read_reg(0x85)<<8;v|=read_reg(0x86);
        unsigned pcr=read_reg(0x87);
        printf("MIPI sample=%u byteclock_st=%02x measured_kHz=%u word_bytes=%u dtype=%02x active_lines=%u vtotal=%u pcr=%02x\n",
               i+1,stable,khz,words,dt,v,vt,pcr);
        if(stable==3 && v==1536 && (words==4096 || words==6144) && vt>=1547 && vt<=1551)++valid;
        usleep(80000);
    }
    return valid>=2;
}
struct panel_timing { unsigned h,ht,hf,hs,v,vt,vf,vs,pclk10; };
static struct panel_timing native_mode(void)
{
    uint8_t e[128];read_edid(e);
    if (memcmp(e,expected_edid,sizeof(e))) fail("Unexpected display EDID, aborting");
    const uint8_t *d=e+54;
    struct panel_timing t={0};
    t.pclk10=d[0]+256u*d[1];
    t.h=d[2]+((d[4]&0xf0)<<4);t.ht=t.h+d[3]+((d[4]&15)<<8);
    t.v=d[5]+((d[7]&0xf0)<<4);t.vt=t.v+d[6]+((d[7]&15)<<8);
    t.hf=d[8]+((d[11]&0xc0)<<2);t.hs=d[9]+((d[11]&0x30)<<4);
    t.vf=(d[10]>>4)+((d[11]&0x0c)<<2);t.vs=(d[10]&15)+((d[11]&3)<<4);
    printf("Native EDID verified %ux%u totals %ux%u clock %u0 kHz\n",t.h,t.v,t.ht,t.vt,t.pclk10);
    return t;
}
static void write_pair(uint8_t reg,unsigned value)
{ write_reg(reg,value>>8);write_reg(reg+1,value); }
static unsigned read_pair(uint8_t reg)
{ unsigned high=read_reg(reg);return (high<<8)|read_reg(reg+1); }
static void prepare_pattern(struct panel_timing t, int defaults)
{
    static const struct reg8 sys[]={{0x05,0x06},{0x43,0x00},{0x44,0x1f},{0x45,0xf7},{0x46,0xf6},{0x49,0x7f}};
    static const struct reg8 rx[]={{0x12,0xff},{0x32,0x51},{0x35,0x22},{0x3a,0x77},{0x3b,0x77},{0x4c,0x0c},{0x4d,0},{0x6a,0x40},{0x6b,0x40},{0x6e,0x80}};
    static const struct reg8 dessc[]={{0xa9,0x31},{0xaa,0x17},{0xab,0xba},{0xac,0xe1},{0xad,0x47},{0xae,0x01},{0xae,0x11},{0xc0,1},{0xb0,0}};
    static const struct reg8 pcr[]={{0,0},{2,8},{3,0},{8,0},{0x0c,0x80},{0x1c,0x80},{0x24,0x70},{0x31,0x0a},{0x25,0x90},{0x2a,0x3a},{0x21,0x4f},{0x22,0xff},{0x0a,2},{0x38,2},{0x39,4},{0x3a,8},{0x3b,0x10},{0x3f,4},{0x40,8},{0x41,0x10},{0x42,0x60},{0x1e,0x0a},{0x23,0xf0},{0x2b,0x80}};
    bank(0x81);if(!defaults){APPLY(sys);}else{write_reg(0x49,0xff);}bank(0x82);APPLY(rx);bank(0x85);APPLY(dessc);bank(0xd0);APPLY(pcr);
    write_reg(0x26,(input_video?0:0x80) | (t.pclk10*2/2500));write_pair(0x0d,t.vt);write_pair(0x0f,t.v);
    write_pair(0x11,t.ht);write_pair(0x13,t.h);write_reg(0x15,t.vs);write_reg(0x16,t.hs);
    write_pair(0x17,t.vf);write_pair(0x19,t.hf);
    bank(0x81);write_reg(3,0x7b);write_reg(3,0xff);
    bank(0xa8);write_reg(0x2d,0x88);write_pair(5,t.ht);write_pair(7,t.ht-t.h-t.hf);
    write_pair(9,t.hs);write_pair(0x0b,t.h);write_pair(0x0d,t.vt);write_pair(0x11,t.vt-t.v-t.vf);
    write_reg(0x14,t.vs);write_pair(0x15,t.v);
    static const struct reg8 pattern[]={{0x24,0x50},{0x25,0x70},{0x27,0x50},{0x2d,0x88},{0x17,0x10},{0x18,0x20}};
    APPLY(pattern);if(input_video)write_reg(0x27,0x10);bank(0xa0);write_pair(0,0x80);
}
static void write_sink(unsigned address,uint8_t value)
{
    uint8_t req[]={0x80|((address>>16)&15),address>>8,address,0,value};
    aux_setup();aux_command(req,sizeof(req),25000);
}
static uint8_t sink(unsigned address)
{ uint8_t value;if (!dpcd_fifo(address,&value)) fail("DPCD status unavailable");return value; }
static int read_status_block(uint8_t state[6])
{
    uint8_t req[]={0x90,0x02,0x02,0x05};
    bank(0xac);uint8_t ac00=read_reg(0);bank(0xa6);uint8_t a62a=read_reg(0x2a);
    aux_setup();aux_command(req,sizeof(req),12000);
    unsigned reply=read_reg(0x39);
    if(reply!=0x27) fail("Unexpected six-byte DPCD reply");
    (void)read_reg(0x2b);for(unsigned i=0;i<6;++i)state[i]=read_reg(0x2b);
    bank(0xac);write_reg(0,ac00);bank(0xa6);write_reg(0x2a,a62a);
    printf("Status 202..207 = %02x %02x %02x %02x %02x %02x\n",state[0],state[1],state[2],state[3],state[4],state[5]);
    return (state[0]&0x77)==0x77 && (state[1]&0x77)==0x77 && (state[2]&1);
}
static int current_link(void)
{
    bank(0xac);uint8_t st=read_reg(0x82),rate=read_reg(0x83),lanes=read_reg(0x84);
    uint8_t ac00=read_reg(0);bank(0xa6);uint8_t a62a=read_reg(0x2a);
    printf("Bridge training AC82=%02x AC83=%02x AC84=%02x\n",st,rate,lanes);
    uint8_t sr=sink(0x100),sl=sink(0x101),pattern=sink(0x102);
    uint8_t l01=sink(0x202),l23=sink(0x203),align=sink(0x204);
    bank(0xac);write_reg(0x00,ac00);bank(0xa6);write_reg(0x2a,a62a);
    int good=(st & 0x3f)==0x3e && sr==6 && (sl&31)==4 && (pattern&3)==0 &&
        (l01&0x77)==0x77 && (l23&0x77)==0x77 && (align&1);
    printf("LINK_VERIFIED=%d RBR=%02x lanes=%u lane01=%02x lane23=%02x align=%02x\n",good,sr,sl&31,l01,l23,align);
    bank(0xa8);uint8_t mode=read_reg(0x27);unsigned h=read_pair(0x0b),v=read_pair(0x15);
    printf("Pattern source A827=%02x programmed active %u x %u\n",mode,h,v);
    return good && mode==(input_video?0x10:0x50) && h==2048 && v==1536;
}
static void manual_tx(uint8_t phase)
{ bank(0xac);write_reg(0,0);write_reg(1,6);write_reg(0x14,phase); }
static int manual_train(void)
{
    uint8_t st[6];
    write_sink(0x100,6);write_sink(0x101,0x84);
    for(unsigned i=0;i<4;++i)write_sink(0x103+i,0);
    write_sink(0x102,0x21);manual_tx(0x80);manual_tx(0x81);usleep(80000);
    printf("TPS1 ");(void)read_status_block(st);
    write_sink(0x102,0x22);manual_tx(0x84);usleep(80000);
    int locked=0;
    for(unsigned j=0;j<3;++j){printf("TPS2 ");locked=read_status_block(st);if(locked)break;usleep(50000);}
    if(!locked){write_sink(0x102,0);manual_tx(0x80);puts("Manual training incomplete; backlight off");return 6;}
    write_sink(0x102,0);manual_tx(0xc0);usleep(100000);
    printf("Streaming ");if(!read_status_block(st))return 6;
    puts("MANUAL_LINK_VERIFIED=1");return 0;
}
static int run_pattern(int standard, int rk_phy, int additional)
{
    if(additional>=5){
        line(&bridge_reset,0);usleep(120000);line(&bridge_reset,1);usleep(140000);done_pin(&bridge_reset);
        char checked[7];identify(checked);if(strcmp(checked,"1705e0")) fail("Bridge failed to return after reset");
    }
    if (!start_tx_clock(1)) return 4;
    start_aux_phy();
    const struct panel_timing t=native_mode();
    if(sink(1)!=6 || (sink(2)&31)!=4) fail("Unexpected link capability");
    uint8_t spread=sink(3),cap=sink(0x0d);
    printf("Sink downspread support=%u ASSR support=%u\n",spread&1,cap&1);
    prepare_pattern(t,additional>=5);
    if(!start_tx_clock(1)) return 4;
    start_aux_phy();
    bank(0x81);write_reg(6,0xdf);write_reg(6,0xff);
    if(additional){
        if(!(sink(6)&1)) fail("No ANSI 8b/10b support");
        write_sink(0x108,1);write_sink(0x107,(spread&1)?0x10:0);
        (void)sink(0x108);(void)sink(0x107);
        if(additional==2){
            static const struct reg8 levels[]={{0x22,0x82},{0x23,0x00},{0x24,0x80},{0x25,0x00},
                                                {0x26,0x82},{0x27,0x00},{0x28,0x80},{0x29,0x00}};
            bank(0x82);APPLY(levels);
        }
    }
    if(additional==3 || additional==4){
        bank(0x87);write_reg(0x19,0x31);write_sink(0x107,0);
        if(!(pll_status()&2))fail("Unspread TX PLL lost lock");
    }
    uint8_t assr=sink(0x10a);
    if (standard) cap &= ~1u;
    if(cap&1) {write_sink(0x10a,assr|1);write_sink(0x102,0);write_sink(0x10a,assr|1);}
    else if(assr&1) write_sink(0x10a,assr&~1u);
    if ((sink(0x10a)&1)!=(cap&1)) fail("Sink scrambler configuration mismatch");
    bank(0x85);write_reg(0xa1,(cap&1)?0x82:0x02);
    if(rk_phy){bank(0x82); write_reg(0x0e,0x25);write_reg(0x12,0xff);}
    usleep(200000);
    bank(0xac);write_reg(0,0x60);bank(0xa6);write_reg(0x2a,0);aux_reset_only();
    unsigned active=(additional==6)?1:(additional==7)?2:4;
    if(active<4){bank(0x82);write_reg(0x12,active==1?0x11:0x33);}
    bank(0x85);write_reg(0x1a,active);
    if(additional==4) return manual_train();
    bank(0xac);write_reg(0,0x64);write_reg(1,6);write_reg(0x0c,0x85);write_reg(0x0c,0xc5);
    unsigned prev=0xff;
    for(unsigned i=0;i<45;++i){usleep(25000);unsigned st=read_reg(0x82);if(st!=prev){printf("automatic t~%u ms AC82=%02x\n",25*(i+1),st);prev=st;}}
    uint8_t rx_status[6];(void)read_status_block(rx_status);
    return current_link()?0:5;
}
#include <signal.h>
static volatile sig_atomic_t stop_light;
static void stop_pulses(int ignored) { (void)ignored;stop_light=1; }
static int64_t now_ns(void)
{ struct timespec t;if(clock_gettime(CLOCK_MONOTONIC,&t))die_io("monotonic clock");return (int64_t)t.tv_sec*1000000000LL+t.tv_nsec; }
static void sleep_until(int64_t ns)
{
    struct timespec t={(time_t)(ns/1000000000LL),(long)(ns%1000000000LL)};
    int error;do{error=clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&t,NULL);}while(error==EINTR&&!stop_light);
    if(error && error!=EINTR)fail("monotonic sleep failed");
}
static void pwm_level(int high)
{
    struct gpiohandle_data v={0};v.values[0]=high;
    if(ioctl(backlight_pwm.fd,GPIOHANDLE_SET_LINE_VALUES_IOCTL,&v)<0) die_io("PD22 backlight");
}
static int light_window(void)
{
    bank(0xac);uint8_t ac=read_reg(0);bank(0xa6);uint8_t aux=read_reg(0x2a);
    (void)native_mode();bank(0xac);write_reg(0,ac);bank(0xa6);write_reg(0x2a,aux);
    if(!current_link())fail("Four trained lanes and expected source required");
    if(input_video && !rx_probe())fail("No stable full-size MIPI input");
    struct sigaction action;memset(&action,0,sizeof(action));action.sa_handler=stop_pulses;
    sigemptyset(&action.sa_mask);sigaction(SIGTERM,&action,NULL);sigaction(SIGINT,&action,NULL);sigaction(SIGHUP,&action,NULL);
    const int64_t period=4000000,high_time=400000;
    int64_t start=now_ns()+period,end=start+45000000000LL;
    unsigned sent=0,skipped=0;int high_seen=0,low_seen=0;
    printf("LIGHT_STARTED PD22 GPIO output, requested 250 Hz, 10 percent high, 45 seconds\n");fflush(stdout);
    for(int64_t edge=start;edge<end&&!stop_light;edge+=period){
        sleep_until(edge);
        if(stop_light)break;
        int64_t now=now_ns();
        if(now>=edge+high_time){++skipped;continue;}
        pwm_level(1);
        if(!sent)high_seen=level(&backlight_pwm);
        sleep_until(edge+high_time);pwm_level(0);
        if(!sent)low_seen=!level(&backlight_pwm);
        ++sent;
    }
    pwm_level(0);printf("LIGHT_ENDED sent=%u skipped=%u GPIO_read_high=%d GPIO_read_low=%d final_PD22=%d\n",sent,skipped,high_seen,low_seen,level(&backlight_pwm));
    fflush(stdout);return sent&&high_seen&&low_seen?0:7;
}
static void release_pwm(void) { done_pin(&backlight_pwm); }
int main(int argc, char **argv)
{
    if (argc!=2) fail("Expected reset-caps, clock-caps, caps, alternate-caps, edid or pll");
    const char *mode=argv[1];
    if (strcmp(mode,"reset-caps") && strcmp(mode,"clock-caps") && strcmp(mode,"caps") &&
        strcmp(mode,"alternate-caps") && strcmp(mode,"edid") && strcmp(mode,"pll") && strcmp(mode,"pattern") && strcmp(mode,"link-status") && strcmp(mode,"pattern-standard") && strcmp(mode,"pattern-rk") && strcmp(mode,"sink-details") && strcmp(mode,"pattern-coded") && strcmp(mode,"pattern-preset") && strcmp(mode,"pattern-nospread") && strcmp(mode,"manual") && strcmp(mode,"clean-four") && strcmp(mode,"diag-one") && strcmp(mode,"diag-two") && strcmp(mode,"light") && strcmp(mode,"dsi") && strcmp(mode,"rx") && strcmp(mode,"dsi-light")) fail("Unknown action");
    use_fast_bus=1;open_gpio("/dev/gpiochip0");
    /* A SoC reset can leave the bridge in its previous display state. Reset
       with the existing open-drain GPIO before the first I2C ID transaction. */
    if (!strcmp(mode,"dsi")) {
        line(&bridge_reset,0);usleep(120000);
        line(&bridge_reset,1);usleep(140000);done_pin(&bridge_reset);
    }
    char id[7];identify(id);
    if (strcmp(id,"1705e0")) fail("Unexpected LT8911EXB ID");
    if (atexit(release_pwm)) fail("GPIO cleanup");
    line(&backlight_pwm,0);
    if (!strcmp(mode,"pattern")) return run_pattern(0,0,0);
    if(!strcmp(mode,"rx"))return rx_probe()?0:8;
    if(!strcmp(mode,"dsi")){input_video=1;int training=run_pattern(0,1,5);int input=rx_probe();return training?training:input?0:8;}
    if(!strcmp(mode,"dsi-light")){input_video=1;return light_window();}
    if (!strcmp(mode,"light")) return light_window();
    if (!strcmp(mode,"clean-four")) return run_pattern(0,1,5);
    if (!strcmp(mode,"diag-one")) return run_pattern(0,1,6);
    if (!strcmp(mode,"diag-two")) return run_pattern(0,1,7);
    if (!strcmp(mode,"manual")) return run_pattern(0,0,4);
    if (!strcmp(mode,"pattern-nospread")) return run_pattern(0,0,3);
    if (!strcmp(mode,"pattern-coded")) return run_pattern(0,0,1);
    if (!strcmp(mode,"pattern-preset")) return run_pattern(0,0,2);
    if (!strcmp(mode,"pattern-standard")) return run_pattern(1,0,0);
    if (!strcmp(mode,"pattern-rk")) return run_pattern(0,1,0);
    if (!strcmp(mode,"sink-details")) {
        unsigned list[]={0x003,0x006,0x00d,0x00e,0x100,0x101,0x102,0x103,0x104,0x105,0x106,0x107,0x108,0x10a,0x202,0x203,0x204,0x205,0x206,0x207,0x600};
        for (size_t i=0;i<sizeof(list)/sizeof(list[0]);++i){uint8_t v;dpcd_fifo(list[i],&v);}
        bank(0x82);printf("TX settings"); for(unsigned i=0x22;i<=0x31;++i) printf(" %02x",read_reg(i));putchar(10); return 0;
    }
    if (!strcmp(mode,"link-status")) return current_link()?0:5;
    if (!strcmp(mode,"pll")) {printf("TX PLL 8737=0x%02x\n",pll_status());return 0;}
    if (!strcmp(mode,"reset-caps")) aux_reset_only();
    if (!strcmp(mode,"clock-caps")) {(void)start_tx_clock(0);start_aux_phy();}
    if (!strcmp(mode,"edid")) {
        uint8_t bytes[BASE_EDID];
        read_edid(bytes);decode(bytes);printf("EDID_HEX=");
        for (size_t i=0;i<sizeof(bytes);++i) printf("%02x",bytes[i]);
        putchar('\n');return 0;
    }
    return sink_caps(!strcmp(mode,"alternate-caps"));
}
