/* Temporary LT8911EXB I2C and eDP AUX diagnostic for the T113-S3 board.
 * The board's S_ADR strap is low. AUX register sequences follow StarFive U-Boot
 * drivers/video/starfive_edp.c at 8c7b3f31fb546f829bbce9ee52435342314fabbf. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/i2c.h>
#include <linux/i2c-dev.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

enum { BRIDGE = 0x29, BASE_EDID = 128 };

static void fail(const char *reason) { fprintf(stderr, "%s\n", reason); exit(1); }

/* Userspace open-drain I2C for the specific T113 direct-power PCB.
 * GPIO v1: a released line uses input, an asserted line uses output-low. */
#include "tina-gpio-uapi.h"
#include <time.h>
static int chip = -1;
struct pin { unsigned offset; int fd; int released; };
static struct pin scl = {140,-1,-1}, sda = {141,-1,-1};
static int use_fast_bus;
static int bus_pin(const struct pin *p)
{
    return p == &scl || p == &sda;
}
static void die_io(const char *what) { perror(what); exit(1); }
static int request_pin(unsigned offset, int released)
{
    struct gpiohandle_request r = {0};
    r.lines=1;
    r.lineoffsets[0]=offset;
    r.flags = released ? GPIOHANDLE_REQUEST_INPUT : GPIOHANDLE_REQUEST_OUTPUT;
    r.default_values[0]=0;
    snprintf(r.consumer_label,sizeof(r.consumer_label),"ipad34-test-%u",offset);
    if (ioctl(chip,GPIO_GET_LINEHANDLE_IOCTL,&r)<0) return -1;
    return r.fd;
}
/* Keep one open-drain kernel handle per bus line for the second timing test. */
static void set_open_drain(struct pin *p, int release)
{
    if (p->fd < 0) {
        struct gpiohandle_request req = {0};
        req.lines = 1;
        req.lineoffsets[0] = p->offset;
        req.flags = GPIOHANDLE_REQUEST_OUTPUT | GPIOHANDLE_REQUEST_OPEN_DRAIN;
        req.default_values[0] = 1;
        snprintf(req.consumer_label, sizeof(req.consumer_label), "ipad34-bus-%u", p->offset);
        if (ioctl(chip, GPIO_GET_LINEHANDLE_IOCTL, &req) < 0) die_io("request open-drain line");
        p->fd = req.fd;
        p->released = 1;
    }
    if (p->released != release) {
        struct gpiohandle_data value = {0};
        value.values[0] = release;
        if (ioctl(p->fd, GPIOHANDLE_SET_LINE_VALUES_IOCTL, &value) < 0)
            die_io("set open-drain line");
        p->released = release;
    }
}
static void line(struct pin *p, int released)
{
    if (use_fast_bus && bus_pin(p)) {
        set_open_drain(p, released);
        return;
    }
    if (p->fd>=0 && p->released==released) return;
    if (p->fd>=0) close(p->fd);
    p->fd = request_pin(p->offset,released);
    if (p->fd<0) {fprintf(stderr,"GPIO %u: ",p->offset); die_io("request line");}
    p->released=released;
}
static void done_pin(struct pin *p)
{
    if (p->fd<0) return;
    if (use_fast_bus && bus_pin(p) && !p->released) {
        struct gpiohandle_data value = {0};
        value.values[0] = 1;
        (void)ioctl(p->fd, GPIOHANDLE_SET_LINE_VALUES_IOCTL, &value);
    }
    close(p->fd);p->fd=-1;
    if (!p->released) {
        int in=request_pin(p->offset,1);
        if(in>=0) close(in);
    }
    p->released=-1;
}
static int level(const struct pin *p)
{
    struct gpiohandle_data val = {0};
    if(ioctl(p->fd,GPIOHANDLE_GET_LINE_VALUES_IOCTL,&val)<0) die_io("read GPIO");
    return !!val.values[0];
}
static void cleanup(void)
{
    done_pin(&sda);done_pin(&scl);
    if(chip>=0) close(chip);
}
static unsigned long long now_us(void)
{
    struct timespec t;
    if(clock_gettime(CLOCK_MONOTONIC,&t)<0) die_io("clock");
    return (unsigned long long)t.tv_sec*1000000u+(unsigned long)t.tv_nsec/1000u;
}
static void bit_delay(void)
{
    if (!use_fast_bus) {
        usleep(5);
        return;
    }
    unsigned long long deadline = now_us() + 5;
    while (now_us() < deadline) { }
}
static void clock_high(void)
{
    line(&scl,1);
    unsigned long long end=now_us()+10000;
    while(!level(&scl)) {
        if(now_us()>end) fail("SCL held low for >10 ms");
        usleep(20);
    }
}
static void start_bit(void)
{
    line(&sda,1); clock_high();bit_delay();
    if(!level(&sda)) fail("SDA held low at START");
    line(&sda,0);bit_delay();line(&scl,0);
}
static void stop_bit(void)
{
    line(&sda,0);bit_delay();clock_high();bit_delay();line(&sda,1);bit_delay();
}
static int cycle(int released)
{
    line(&sda,released);bit_delay();clock_high();bit_delay();
    int v=level(&sda);line(&scl,0);return v;
}
static void send_byte(uint8_t value, const char *phase)
{
    for (unsigned m=0x80;m;m>>=1) (void)cycle(!!(value&m));
    if(cycle(1)) { stop_bit();fprintf(stderr,"%s byte 0x%02x NACK\n",phase,value); exit(1); }
}
static uint8_t receive_byte(int last)
{
    unsigned value=0;
    for (unsigned i=0;i<8;++i) value=(value<<1)|cycle(1);
    (void)cycle(last);return value;
}
static void transfer(struct i2c_msg *messages, unsigned count)
{
    for(unsigned j=0;j<count;++j) {
        struct i2c_msg *m=messages+j;int rd=!!(m->flags&I2C_M_RD);
        start_bit();send_byte((uint8_t)((m->addr<<1)|rd),"I2C address");
        for(unsigned k=0;k<m->len;++k) {
            if(rd) m->buf[k]=receive_byte(k+1==m->len);
            else send_byte(m->buf[k],"I2C data");
        }
    }
    stop_bit();usleep(15);
}
static void open_gpio(const char *path)
{
    static const char model[] = "T113-S3 custom board, UART3 SPI NAND bring-up";
    char actual[sizeof(model) + 1] = {0};
    FILE *dt = fopen("/proc/device-tree/model", "rb");
    if (!dt) die_io("read board model");
    size_t n = fread(actual, 1, sizeof(actual), dt);
    fclose(dt);
    if (n != sizeof(model) || memcmp(actual, model, sizeof(model)))
        fail("GPIO mapping requires the T113-S3 direct-power prototype");
    static const char twi_status[] = "/proc/device-tree/soc@3000000/twi@2502800/status";
    char state[16] = {0};
    dt = fopen(twi_status, "rb");
    if (!dt) fail("TWI2 status unavailable; GPIO test requires the disabled controller");
    n = fread(state, 1, sizeof(state), dt);
    fclose(dt);
    if (n != sizeof("disabled") || memcmp(state, "disabled", sizeof("disabled")))
        fail("TWI2 has a native driver; use its I2C adapter");
    chip=open(path,O_RDONLY);
    if(chip<0) die_io("open GPIO chip");
    if(atexit(cleanup)) fail("atexit");
    struct gpiochip_info ci={0};
    if(ioctl(chip,GPIO_GET_CHIPINFO_IOCTL,&ci)<0) die_io("GPIO chip info");
    if(strcmp(ci.label,"2000000.pinctrl") || ci.lines<=141) fail("Unexpected T113 GPIO chip");
    line(&scl,1);line(&sda,1);printf("PE12/SCL=%d PE13/SDA=%d\n",level(&scl),level(&sda));
}
static void pulse_bridge_reset(void)
{
    struct pin reset={117,-1,-1};
    line(&reset,0); usleep(110000);line(&reset,1); usleep(110000);done_pin(&reset);
}
static uint8_t who_imu(void)
{
    uint8_t reg=0x0f,val=0;
    struct i2c_msg m[2]={{.addr=0x6a,.len=1,.buf=&reg},
                         {.addr=0x6a,.flags=I2C_M_RD,.len=1,.buf=&val}};
    transfer(m,2);return val;
}

static void write_reg(uint8_t reg, uint8_t value)
{
    uint8_t bytes[2] = {reg, value};
    struct i2c_msg message = { .addr = BRIDGE, .len = sizeof(bytes), .buf = bytes };
    transfer(&message, 1);
}
static uint8_t read_reg(uint8_t reg)
{
    uint8_t value = 0;
    struct i2c_msg msg[2] = {
        { .addr = BRIDGE, .len = 1, .buf = &reg },
        { .addr = BRIDGE, .flags = I2C_M_RD, .len = 1, .buf = &value }
    };
    transfer(msg, 2);
    return value;
}
static void identify(char id[7])
{
    uint8_t first[3], second[3];
    write_reg(0xff, 0x81);
    write_reg(0x08, 0x7f);
    for (unsigned i = 0; i < 3; ++i) first[i] = read_reg(i);
    for (unsigned i = 0; i < 3; ++i) second[i] = read_reg(i);
    if (memcmp(first, second, 3) || (first[0] == first[1] && first[1] == first[2]))
        fail("Bridge ID unstable or uniform");
    snprintf(id, 7, "%02x%02x%02x", first[0], first[1], first[2]);
    printf("I2C 7-bit=0x29 registers 8100..8102=%02x %02x %02x id=%s\n",
           first[0], first[1], first[2], id);
}
static void aux_setup(void)
{
    write_reg(0xff, 0xac);
    write_reg(0x00, 0x20);
    write_reg(0xff, 0xa6);
    write_reg(0x2a, 0x01);
}
static void aux_command(const uint8_t *command, size_t length, unsigned wait_us)
{
    for (size_t i = 0; i < length; ++i) write_reg(0x2b, command[i]);
    write_reg(0x2c, 0x00);
    usleep(wait_us);
    uint8_t status = read_reg(0x25);
    if ((status & 0x0f) != 0x0c) {
        fprintf(stderr, "AUX cmd=0x%02x status=0x%02x\n", command[0], status);
        exit(1);
    }
}
static void aux_read_reply(uint8_t expected, uint8_t *out, unsigned len)
{
    uint8_t reply = read_reg(0x39);
    if (reply != expected) {
        fprintf(stderr, "AUX reply=0x%02x expected=0x%02x\n", reply, expected);
        exit(1);
    }
    (void)read_reg(0x2b);
    for (unsigned i = 0; i < len; ++i) out[i] = read_reg(0x2b);
}
static void capabilities(void)
{
    uint8_t dpcd[3];
    aux_setup();
    for (unsigned i = 0; i < 3; ++i) {
        const uint8_t request[] = {0x90, 0x00, i, 0x00};
        aux_command(request, sizeof(request), 50000);
        aux_read_reply(0x22, dpcd + i, 1);
    }
    printf("DPCD[000..002]=%02x %02x %02x max_lane_count=%u\n",
           dpcd[0], dpcd[1], dpcd[2], dpcd[2] & 0x1f);
}
static void read_edid(uint8_t edid[BASE_EDID])
{
    const uint8_t offset[] = {0x40, 0x00, 0x50, 0, 0};
    aux_setup();
    aux_command(offset, sizeof(offset), 25000);
    for (unsigned i = 0; i < BASE_EDID; i += 16) {
        uint8_t request[] = {i == BASE_EDID-16 ? 0x10 : 0x50, 0, 0x50, 15};
        aux_command(request, sizeof(request), 55000);
        aux_read_reply(0x31, edid + i, 16);
    }
}
static void decode(const uint8_t edid[BASE_EDID])
{
    const uint8_t header[8] = {0, 255, 255, 255, 255, 255, 255, 0};
    if (memcmp(header, edid, sizeof(header))) fail("Invalid EDID header");
    unsigned sum = 0;
    for (unsigned i = 0; i < BASE_EDID; ++i) sum += edid[i];
    if (sum & 255) fail("Invalid EDID checksum");
    printf("EDID base v%u.%u valid; extension blocks advertised=%u\n",
           edid[18], edid[19], edid[126]);
    for (unsigned off = 54; off <= 108; off += 18) {
        const uint8_t *d = edid + off;
        unsigned clock = (d[0] | (d[1] << 8)) * 10000u;
        if (!clock) continue;
        unsigned w = d[2] + ((d[4] & 0xf0u) << 4);
        unsigned hb = d[3] + ((d[4] & 0x0fu) << 8);
        unsigned h = d[5] + ((d[7] & 0xf0u) << 4);
        unsigned vb = d[6] + ((d[7] & 0x0fu) << 8);
        unsigned hf = d[8] + ((d[11] & 0xc0u) << 2);
        unsigned hs = d[9] + ((d[11] & 0x30u) << 4);
        unsigned vf = (d[10] >> 4) + ((d[11] & 0x0cu) << 2);
        unsigned vs = (d[10] & 15) + ((d[11] & 3u) << 4);
        if (!w || !h || hf+hs > hb || vf+vs > vb) fail("Invalid EDID timing");
        printf("DTD%u: %ux%u clock=%u Hz total=%ux%u H(front,sync,back)=%u,%u,%u "
               "V(front,sync,back)=%u,%u,%u flags=0x%02x\n", (off-54)/18+1, w,h,clock,
               w+hb,h+vb,hf,hs,hb-hf-hs,vf,vs,vb-vf-vs,d[17]);
    }
    printf("EDID_BASE_HEX=");
    for (unsigned i=0;i<BASE_EDID;++i) printf("%02x",edid[i]);
    putchar('\n');
}
static struct pin panel_power = {115,-1,-1};
static struct pin bridge_en = {116,-1,-1};
static struct pin bridge_reset = {117,-1,-1};
static struct pin backlight_pwm = {118,-1,-1};
static void finish_control(void)
{
    done_pin(&bridge_reset);done_pin(&bridge_en);done_pin(&panel_power);done_pin(&backlight_pwm);
}
static void power_regulator_on(void)
{
    if(panel_power.fd>=0) close(panel_power.fd);
    struct gpiohandle_request r={0};
    r.lines=1; r.lineoffsets[0]=115; r.flags=GPIOHANDLE_REQUEST_OUTPUT;r.default_values[0]=1;
    snprintf(r.consumer_label,sizeof(r.consumer_label),"ipad34-regulator-en");
    if(ioctl(chip,GPIO_GET_LINEHANDLE_IOCTL,&r)<0) {panel_power.fd=-1;die_io("PD19 regulator enable");}
    panel_power.fd=r.fd;panel_power.released=0;
}
static void initial_levels(void)
{
    if(atexit(finish_control)) fail("control cleanup");
    line(&backlight_pwm,1);line(&panel_power,1);line(&bridge_en,1);line(&bridge_reset,1);
    printf("T113 input samples PD19/PWREN=%d PD20/EN=%d PD21/RESET_N=%d PD22/PWM=%d\n",
          level(&panel_power),level(&bridge_en),level(&bridge_reset),level(&backlight_pwm));
}
static void power_sequence(void)
{
    line(&backlight_pwm,0);
    line(&bridge_reset,0);line(&bridge_en,0);
    power_regulator_on();usleep(120000);
    line(&bridge_en,1);usleep(120000);
    line(&bridge_reset,1);usleep(160000);
    printf("T113 levels after enable/reset PD19=%d PD20=%d PD21=%d PD22=%d\n",
          level(&panel_power),level(&bridge_en),level(&bridge_reset),level(&backlight_pwm));
}
static int address_ack(uint8_t addr)
{
    start_bit();unsigned byte=(unsigned)addr<<1;
    for(unsigned mask=0x80;mask;mask>>=1) (void)cycle(!!(byte&mask));
    int ack=!cycle(1);stop_bit();return ack;
}
static int addresses(void)
{
    const uint8_t candidates[] = {BRIDGE, 0x2c, 0x2d, 0x6a};
    int bridge_at_default = 0;
    for (size_t i = 0; i < sizeof(candidates); ++i) {
        unsigned long long start = now_us();
        int ack = address_ack(candidates[i]);
        unsigned long long elapsed = now_us() - start;
        printf("address 0x%02x %s (%llu us including START/STOP)\n",
               candidates[i], ack ? "ACK" : "NACK", elapsed);
        if (candidates[i] == BRIDGE) bridge_at_default = ack;
    }
    return bridge_at_default ? 0 : 2;
}
int main(int argc, char **argv)
{
    char id[7]; uint8_t edid[BASE_EDID];
    if (argc > 1 && !strcmp(argv[1], "--fast")) {
        use_fast_bus = 1;
        ++argv;
        --argc;
    }
    if (argc < 2)
        fail("Usage: panel-gpio [--fast] id|reset-id|imu|address|power-address|dpcd|edid [confirmed-id]");
    if (!strcmp(argv[1],"address") || !strcmp(argv[1],"power-address")) {
        if (argc!=2) fail("Expected exactly one command");
        open_gpio("/dev/gpiochip0");
        initial_levels();
        if (!strcmp(argv[1],"power-address")) power_sequence();
        return addresses();
    }
    int idmode=!strcmp(argv[1],"id"), rst=!strcmp(argv[1],"reset-id");
    int imu=!strcmp(argv[1],"imu"),dpcd=!strcmp(argv[1],"dpcd"),ed=!strcmp(argv[1],"edid");
    if((idmode||rst||imu) ? argc!=2 : (!(dpcd||ed) || argc!=3))
        fail("Invalid probe command or missing ID");
    open_gpio("/dev/gpiochip0");
    if (imu) {
        uint8_t identity = who_imu();
        printf("IMU WHO_AM_I=0x%02x\n", identity);
        return identity == 0x6a ? 0 : 2;
    }
    if(rst) pulse_bridge_reset();
    identify(id);
    if(dpcd || ed) {
        if(strcmp(id,argv[2])) fail("Unexpected bridge ID");
        if(dpcd) capabilities(); else {read_edid(edid);decode(edid);}
    }
    return 0;
}
