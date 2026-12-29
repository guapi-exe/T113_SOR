/* Standalone Linux test: cc -std=gnu99 -Iinclude tests/goodix_recovery_tests.c -pthread -o goodix-test */
#ifdef NDEBUG
#undef NDEBUG /* This test must also exercise each injected transfer in Release. */
#endif
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../src/touch_goodix.h"

/* Keep production decoding, retries and publication. Replace only GPIO, the
 * monotonic clock and the event pipe; no board or /dev access is needed. */
#define DSC_PANEL_BUS_H
#define GOODIX_SDA 141
typedef struct { int placeholder; } GoodixBus;
enum Fault { NO_BUS, NO_ACK, BAD_COUNT, BAD_COORD, IDLE, DOWN, MOVE, UP,
             UP_ACK_FAIL, MOVE_ACK_FAIL, SECOND_READ_FAIL, WRONG_ID, TEN, REVERSED, DUPLICATE };
static enum Fault script[32], step;
static unsigned script_length, index_read, release_count, fail_pipe;
static uint64_t clock_us;
static uint64_t micros(void) { return clock_us; }
static int wait_us(unsigned delay) { clock_us += delay; return 0; }
static int panel_bus_open(int chip, GoodixBus *bus, const char *label)
{
    (void)chip; (void)bus; (void)label;
    step = index_read < script_length ? script[index_read] : IDLE;
    ++index_read;
    clock_us += 500;
    return step != NO_BUS;
}
static void bus_close(GoodixBus *bus) { (void)bus; }
static int bus_start(GoodixBus *bus) { (void)bus; return 1; }
static int send_byte(GoodixBus *bus,unsigned byte) { (void)bus; (void)byte; return 1; }
static int bus_stop(GoodixBus *bus) { (void)bus; return step != UP_ACK_FAIL && step != MOVE_ACK_FAIL; }
static int read_reg(GoodixBus *bus,unsigned addr,int wide,unsigned reg,unsigned char *p,unsigned size)
{
    (void)bus; (void)addr; (void)wide;
    if (step == NO_ACK || (reg > 0x814e && step == SECOND_READ_FAIL)) return 0;
    unsigned char packet[1+8*DESK_GOODIX_CONTACTS] = {0x81, 3, 200, 0, 80, 0};
    switch (step) {
    case TEN: case REVERSED: case DUPLICATE:
        packet[0] = 0x8a;
        for(unsigned i=0;i<10;++i) {
            unsigned id = step == REVERSED ? 15-i : i+6;
            unsigned char *v=packet+1+i*8;
            v[0]=(unsigned char)id; v[1]=(unsigned char)(id*13); v[2]=1;
            v[3]=(unsigned char)(id*9); v[4]=2;
        }
        if(step == DUPLICATE)packet[1+9*8]=packet[1];
        break;
    case IDLE: packet[0] = 0; break;
    case BAD_COUNT: packet[0] = 0x8f; break;
    case BAD_COORD: packet[3] = 99; break;
    case SECOND_READ_FAIL: packet[0] = 0x82; break;
    case UP: case UP_ACK_FAIL: packet[0] = 0x80; break;
    case DOWN: packet[2] = 10; break;
    case WRONG_ID: packet[1] = 4; break;
    default: break;
    }
    assert(reg >= 0x814e && reg - 0x814e + size <= sizeof packet);
    memcpy(p, packet + (reg - 0x814e), size);
    return 1;
}
static int capture_write(int fd,const void *p,size_t size)
{
    const DeskGoodixFrame *f = p;
    (void)fd;
    assert(size == sizeof *f && f->connected && f->count == 0 && !f->resync);
    if (fail_pipe) return 0;
    ++release_count;
    return (int)size;
}
#define usleep wait_us
#define write capture_write
#include "../src/touch_goodix.c"
#undef write
#undef usleep

static int feed(DeskGoodixFrame *frame,const enum Fault *steps,unsigned length)
{
    DeskGoodix reader = {0};
    memcpy(script, steps, length * sizeof *steps);
    script_length = length; index_read = release_count = 0;
    clock_us = 1000000;
    return read_with_retry(&reader,0x5d,frame,frame->count != 0);
}
#define FEED(f, ...) feed(&(f),(const enum Fault[]){__VA_ARGS__}, \
                          sizeof((const enum Fault[]){__VA_ARGS__}) / sizeof(enum Fault))

int main(void)
{
    DeskGoodixFrame f = {.width=1024,.height=768,.capacity=5,.connected=1};
    assert(FEED(f,IDLE) == GOODIX_IDLE && index_read == 1);
    assert(FEED(f,NO_BUS,IDLE) == GOODIX_IDLE && index_read == 2 && !f.resync);
    assert(FEED(f,DOWN) == GOODIX_REPORT && f.count == 1 && f.points[0].x == 10);
    assert(FEED(f,IDLE) == GOODIX_IDLE && f.count == 1 && !f.resync);
    const enum Fault errors[] = {NO_BUS,NO_ACK,BAD_COUNT,BAD_COORD,SECOND_READ_FAIL,MOVE_ACK_FAIL};
    for (unsigned i = 0; i < sizeof errors / sizeof errors[0]; ++i) {
        assert(FEED(f,DOWN) == GOODIX_REPORT);
        assert(FEED(f,errors[i],IDLE,MOVE) == GOODIX_REPORT);
        assert(index_read == 3 && f.count == 1 && f.points[0].x == 200 && f.points[0].id == 3);
        assert(!f.resync && !release_count && f.connected);
        assert(FEED(f,UP) == GOODIX_REPORT && !f.count);
    }
    assert(FEED(f,DOWN) == GOODIX_REPORT);
    assert(FEED(f,UP_ACK_FAIL,IDLE) == GOODIX_REPORT && !f.count && !release_count);
    assert(FEED(f,DOWN) == GOODIX_REPORT);
    assert(FEED(f,UP_ACK_FAIL,UP) == GOODIX_REPORT && !f.count && !release_count);
    assert(FEED(f,DOWN) == GOODIX_REPORT);
    assert(FEED(f,UP_ACK_FAIL,DOWN) == GOODIX_REPORT && f.count && release_count == 1);
    assert(FEED(f,UP_ACK_FAIL,WRONG_ID) == GOODIX_REPORT && f.points[0].id == 4 && release_count == 1);
    fail_pipe = 1;
    assert(FEED(f,UP_ACK_FAIL,DOWN) == GOODIX_REPORT && f.resync && !release_count);
    fail_pipe = f.resync = 0;
    assert(FEED(f,BAD_COORD,IDLE) == GOODIX_IDLE && f.resync && !f.count && !release_count);
    assert(clock_us >= 1045000 && clock_us <= 1046000);
    f.resync = 0;
    assert(FEED(f,DOWN) == GOODIX_REPORT);
    assert(FEED(f,MOVE_ACK_FAIL,NO_BUS,BAD_COORD,NO_ACK) == GOODIX_FAILED);
    assert(index_read == 4 && clock_us <= 1045000 && f.count == 1 && f.points[0].x == 10);
    /* Use sparse tracking IDs including 15. First report uses a short status
     * read, the next uses the optimized burst path with the same ten contacts. */
    f=(DeskGoodixFrame){.width=1024,.height=768,.capacity=10,.connected=1};
    assert(FEED(f,TEN)==GOODIX_REPORT && f.count==10 && index_read==1);
    assert(f.points[9].id==15 && f.points[9].x==451 && f.points[9].y==647);
    assert(FEED(f,DUPLICATE,REVERSED)==GOODIX_REPORT && index_read==2 && f.count==10);
    for(int i=0;i<10;++i)assert(f.points[i].id==15-i && f.points[i].x==256+(15-i)*13);
    assert(FEED(f,UP)==GOODIX_REPORT && !f.count);
    f.capacity=5;
    assert(FEED(f,TEN,DOWN)==GOODIX_REPORT && f.count==1 && index_read==2);
    puts("GT928: ten points, reordered and duplicate IDs, transient faults and disconnect passed");
    return 0;
}
