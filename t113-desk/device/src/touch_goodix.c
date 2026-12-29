#include "touch_goodix.h"

#ifdef __linux__
#include <errno.h>
#include <fcntl.h>
#include <linux/gpio.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

/* This fallback is restricted to the prototype whose TWI2 pins are also used
 * by the display bridge. Native evdev devices take precedence in touch.c. */
#define DSC_PANEL_BIT_US 2
#include "panel_bus.h"
#include "gt928_config.h"
enum { GOODIX_INT = 34 };

struct DeskGoodix {
    int chip, interrupt, events[2], stop[2], edge_mode, asserted, config_checked;
    pthread_t thread;
    pthread_mutex_t samples;
    DeskAccel accel;
};

static int read_register(GoodixBus *bus, unsigned address, unsigned reg, unsigned char *data,unsigned size)
{
    return read_reg(bus,address,1,reg,data,size);
}

static int imu_write(GoodixBus *bus,unsigned reg,unsigned val)
{
    int ok=bus_start(bus)&&send_byte(bus,0x6a<<1)&&send_byte(bus,reg)&&send_byte(bus,val);
    return bus_stop(bus)&&ok;
}

static int clear_status(GoodixBus *bus, unsigned address)
{
    int ok = bus_start(bus) && send_byte(bus, address << 1) &&
             send_byte(bus, 0x81) && send_byte(bus, 0x4e) && send_byte(bus, 0);
    return bus_stop(bus) && ok;
}

static int bus_open(DeskGoodix *reader, GoodixBus *bus)
{
    return panel_bus_open(reader->chip, bus, "dsc-goodix-bus");
}

/* Same bus owner as the GT928. Only configure the accelerometer after
 * WHO_AM_I matches the fitted LSM6DSM. Leave gyro, interrupts and FIFO alone. */
static int sample_imu(DeskGoodix *r,int *configured,uint64_t now)
{
    GoodixBus b; unsigned char v,raw[6]; int delay=100;
    if(!bus_open(r,&b))return 100;
    if(!*configured){
        if(!read_reg(&b,0x6a,0,0x0f,&v,1)||v!=0x6a ||
           !read_reg(&b,0x6a,0,0x12,&v,1)||!imu_write(&b,0x12,(v|0x44)&~2u)||
           !read_reg(&b,0x6a,0,0x10,&v,1)||!imu_write(&b,0x10,0x20|(v&3))){delay=3000;goto end;}
        *configured=1; fprintf(stderr,"IMU: LSM6DSM 0x6a, accel 26 Hz / +/-2 g\n");
    }else{
        if(!read_reg(&b,0x6a,0,0x1e,&v,1)){*configured=0;delay=1000;goto end;}
        if(!(v&1))goto end;
        if(!read_reg(&b,0x6a,0,0x28,raw,6)){*configured=0;delay=1000;goto end;}
        int mg[3];for(int i=0;i<3;i++)mg[i]=(int16_t)(raw[i*2]|(raw[i*2+1]<<8))*61/1000;
        pthread_mutex_lock(&r->samples);r->accel=(DeskAccel){now,mg[0],mg[1],mg[2]};pthread_mutex_unlock(&r->samples);
    }
end:bus_close(&b);return delay;
}
int desk_goodix_accel(DeskGoodix *r,DeskAccel *a){
    pthread_mutex_lock(&r->samples);*a=r->accel;pthread_mutex_unlock(&r->samples);return a->at!=0;
}

static int send_config(GoodixBus *bus,unsigned address,const uint8_t *data)
{
    int ok=bus_start(bus)&&send_byte(bus,address<<1)&&send_byte(bus,0x80)&&send_byte(bus,0x47);
    for(unsigned i=0;ok&&i<GT928_SIZE-1;++i)ok=send_byte(bus,data[i]);
    /* Config_Fresh must be last. Do not commit an incomplete transfer. */
    if(ok)ok=send_byte(bus,1);
    return bus_stop(bus)&&ok;
}

static int confirm_config(GoodixBus *bus,unsigned address,const uint8_t *expected)
{
    uint8_t current[GT928_SIZE];
    for(unsigned i=0;i<3;++i){
        usleep(50000);
        if(read_register(bus,address,0x8047,current,sizeof current)&&!current[185]&&
           !memcmp(current,expected,GT928_SIZE-1))return 1;
    }
    return 0;
}

static int configure_contacts(DeskGoodix *reader,GoodixBus *bus,unsigned address,
                              const uint8_t *id,uint8_t *header)
{
    const char *setting=getenv("DSC_GT928_CONTACTS");
    unsigned target=!setting||!strcmp(setting,"10")?10:!strcmp(setting,"5")?5:0;
    if(reader->config_checked||!gt928_candidate(id,header,target))return 1;
    reader->config_checked=1;
    uint8_t original[GT928_SIZE],verify[GT928_SIZE],next[GT928_SIZE];
    if(!read_register(bus,address,0x8047,original,sizeof original)||memcmp(header,original,16)||
       !read_register(bus,address,0x8047,verify,sizeof verify)||
       !gt928_prepare(id,original,verify,target,next))return 1;
    if(send_config(bus,address,next)&&confirm_config(bus,address,next)){
        memcpy(header,next,16);
        fprintf(stderr,"Touch: verified GT928 %u-contact configuration\n",target);
        return 1;
    }
    /* Keep the actual capacity if the IC declined the change. If the ACK
     * was ambiguous, restore the original image before accepting events. */
    if(confirm_config(bus,address,original))return 1;
    fprintf(stderr,"Touch: GT928 restoring previous sensor configuration\n");
    return send_config(bus,address,original)&&confirm_config(bus,address,original);
}

static unsigned identify(DeskGoodix *reader, DeskGoodixFrame *frame)
{
    const unsigned addresses[] = {0x14, 0x5d};
    GoodixBus bus;
    unsigned found = 0;
    if (!bus_open(reader, &bus)) return 0;
    for (unsigned i = 0; i < sizeof(addresses) / sizeof(addresses[0]); ++i) {
        unsigned char id[8], config[16];
        if (!read_register(&bus, addresses[i], 0x8140, id, sizeof(id)) ||
            memcmp(id, "928\0", 4) ||
            !read_register(&bus, addresses[i], 0x8047, config, sizeof(config))) continue;
        if(!configure_contacts(reader,&bus,addresses[i],id,config))break;
        int width = config[1] | (config[2] << 8);
        int height = config[3] | (config[4] << 8);
        int contacts = config[5] & 15;
        if (!width || !height || !contacts || contacts > DESK_GOODIX_CONTACTS) continue;
        frame->capacity = (unsigned char)contacts;
        frame->trigger = config[6] & 3;
        frame->refresh = 5 + (config[15] & 15); /* 0x8056, read only */
        frame->width = width;
        frame->height = height;
        found = addresses[i];
        fprintf(stderr, "Touch: GT928 at 0x%02x, %dx%d, %d contacts, firmware %02x%02x\n",
                found, width, height, contacts, id[5], id[4]);
        break;
    }
    bus_close(&bus);
    return found;
}

/* Keep the last published contacts intact across a short GPIO/I2C fault. */
enum { GOODIX_UNACKED_UP = -2, GOODIX_FAILED = -1, GOODIX_IDLE = 0, GOODIX_REPORT = 1 };
static int read_frame(DeskGoodix *reader, unsigned address, DeskGoodixFrame *frame, int burst)
{
    GoodixBus bus;
    unsigned char report[1 + DESK_GOODIX_CONTACTS * 8];
    int result = GOODIX_FAILED;
    if (!bus_open(reader, &bus)) return GOODIX_FAILED;
    /* Status and the first contact are consecutive. Fetch both on an INT
     * or while dragging. Keep idle watchdog probes to a single byte. */
    /* Only ID, X and Y are consumed. Skip width and the reserved byte
     * on the final contact, but keep the eight-byte stride between IDs. */
    unsigned first = burst ? 6 : 1;
    if (!read_register(&bus, address, 0x814e, report, first)) goto done;
    if (!(report[0] & 0x80)) { result = GOODIX_IDLE; goto done; }
    int count = report[0] & 15;
    if (count > frame->capacity || count > DESK_GOODIX_CONTACTS) {
        clear_status(&bus, address);
        goto done;
    }
    unsigned total = desk_goodix_bytes(count);
    if (total > first && !read_register(&bus, address, 0x814e + first, report + first, total - first)) goto done;
    DeskGoodixFrame next = *frame;
    int valid = desk_goodix_decode(&next, report, total);
    /* Even malformed reports must be cleared to let the next one through.
     * A failed STOP may mean the controller already consumed our ACK. */
    if (!clear_status(&bus, address)) {
        if (valid && !next.count) result = GOODIX_UNACKED_UP;
        goto done;
    }
    if (!valid) goto done;
    next.sampled = micros() / 1000;
    *frame = next;
    result = GOODIX_REPORT;
done:
    bus_close(&bus);
    return result;
}

/* The panel and bridge share SDA/SCL, but INT is dedicated to the touch
 * controller. Ask gpiolib to latch even short pulses while the IMU is read.
 * On BSPs without a GPIO IRQ, keep the existing input handle fallback. */
static void open_interrupt(DeskGoodix *r, unsigned trigger, int try_edge)
{
    if (r->interrupt >= 0) close(r->interrupt);
    r->interrupt = -1;
    r->edge_mode = 0;
    r->asserted = trigger == 0 || trigger == 3; /* rising / falling / low / high */
#ifdef GPIO_GET_LINEEVENT_IOCTL
    if (try_edge) {
        struct gpioevent_request ev = {0};
        ev.lineoffset = GOODIX_INT;
        ev.handleflags = GPIOHANDLE_REQUEST_INPUT;
        ev.eventflags = r->asserted ? GPIOEVENT_REQUEST_RISING_EDGE : GPIOEVENT_REQUEST_FALLING_EDGE;
        strcpy(ev.consumer_label, "dsc-goodix-int");
        if (ioctl(r->chip, GPIO_GET_LINEEVENT_IOCTL, &ev) == 0) {
            if (fcntl(ev.fd, F_SETFL, O_NONBLOCK) == 0 && fcntl(ev.fd, F_SETFD, FD_CLOEXEC) == 0) {
                r->interrupt = ev.fd;
                r->edge_mode = 1;
                return;
            }
            close(ev.fd);
        }
    }
#endif
    struct gpiohandle_request pin = {0};
    pin.lines = 1;
    pin.lineoffsets[0] = GOODIX_INT;
    pin.flags = GPIOHANDLE_REQUEST_INPUT;
    strcpy(pin.consumer_label, "dsc-goodix-int");
    if (ioctl(r->chip, GPIO_GET_LINEHANDLE_IOCTL, &pin) == 0) r->interrupt = pin.fd;
}

static int interrupt_active(const DeskGoodix *reader)
{
    struct gpiohandle_data values = {0};
    if (reader->interrupt < 0 || ioctl(reader->interrupt, GPIOHANDLE_GET_LINE_VALUES_IOCTL, &values) < 0) return 0;
    return !!values.values[0] == reader->asserted;
}

static int publish(DeskGoodix *reader, DeskGoodixFrame *frame)
{
    ssize_t written;
    do { written = write(reader->events[1], frame, sizeof(*frame)); }
    while (written < 0 && errno == EINTR);
    if (written == sizeof(*frame)) { frame->resync = 0; return 1; }
    frame->resync = 1;
    return 0;
}

/* Run only on the reader thread. Never turn one NACK into a one-second
 * disconnect, or interpret a missing ready bit as a finger lift. */
static int read_with_retry(DeskGoodix *reader, unsigned address, DeskGoodixFrame *frame, int burst)
{
    uint64_t deadline = micros() + 45000, release_at = 0;
    unsigned failures = 0;
    for (;;) {
        int result = read_frame(reader, address, frame, burst);
        if (result == GOODIX_REPORT) {
            /* A new press can reuse the previous ID before we see idle. */
            if (release_at && frame->count) {
                DeskGoodixFrame up = *frame;
                up.count = 0;
                up.sampled = release_at;
                if (!publish(reader, &up)) frame->resync = 1;
            }
            return result;
        }
        uint64_t now = micros();
        if (result == GOODIX_IDLE) {
            if (!failures || !frame->count) return GOODIX_IDLE;
            if (release_at) {
                /* Confirm the decoded zero-contact report, not a guessed UP. */
                frame->count = 0;
                frame->sampled = release_at;
                return GOODIX_REPORT;
            }
            if (now >= deadline) {
                /* The bus is alive, but contact continuity was lost. Cancel
                 * the gesture without inventing an UP or resetting the bus. */
                frame->count = 0;
                frame->resync = 1;
                return GOODIX_IDLE;
            }
        } else {
            if (++failures > 3 || now >= deadline) return GOODIX_FAILED;
            if (result == GOODIX_UNACKED_UP && frame->count && !release_at)
                release_at = now / 1000;
        }
        unsigned delay = result == GOODIX_IDLE ? 3000 : 3000 * failures;
        if (deadline - now < delay) delay = (unsigned)(deadline - now);
        usleep(delay);
    }
}

static void *watch_goodix(void *argument)
{
    DeskGoodix *reader = argument;
    DeskGoodixFrame frame = {0};
    unsigned address = 0;
    uint64_t next_read = 0, ready_until = 0, next_imu = 0;
    int pending = 0, imu_ready = 0;
    for (;;) {
        uint64_t now = micros() / 1000;
        int edge = address && reader->edge_mode;
        struct pollfd wait[2] = {{reader->stop[0], POLLIN, 0}, {edge ? reader->interrupt : -1, POLLIN, 0}};
        int timeout = frame.count || ready_until ? 1 : 2;
        if (edge && !ready_until && !pending) {
            uint64_t wake = next_read < next_imu ? next_read : next_imu;
            timeout = wake > now ? (int)(wake - now) : 0;
        }
        int rc = poll(wait, 2, timeout);
        if (rc < 0 && errno == EINTR) continue;
        if (rc < 0 || wait[0].revents) break;
        if (pending) pending = !publish(reader, &frame);
        int irq = 0;
#ifdef GPIO_GET_LINEEVENT_IOCTL
        if (edge && wait[1].revents) {
            struct gpioevent_data events[16];
            ssize_t n = read(reader->interrupt, events, sizeof(events));
            if (n > 0) irq = 1;
            else if (!n || (errno != EINTR && errno != EAGAIN) || (wait[1].revents & (POLLERR|POLLHUP|POLLNVAL)))
                open_interrupt(reader, frame.trigger, 0);
        }
#endif
        if (address && !reader->edge_mode) irq = interrupt_active(reader);
        now = micros() / 1000;
        /* A pulse may precede the ready bit. Bound retries rather than
         * treating a pulse as a complete report or sleeping a full cycle. */
        if (irq) ready_until = now + 20;
        if (now >= ready_until) ready_until = 0;
        if (!address && now >= next_read) {
            next_read = now + 2000;
            address = identify(reader, &frame);
            if (address) {
                open_interrupt(reader, frame.trigger, 1);
                frame.connected = frame.resync = 1;
                frame.count = 0;
                next_read = now;
            }
        }
        if (address && (now >= next_read || ready_until)) {
            frame.edge_mode = reader->edge_mode;
            frame.signaled = !!ready_until;
            uint64_t start = micros();
            int result = read_with_retry(reader, address, &frame, ready_until || frame.count);
            frame.read_us = (unsigned)(micros() - start);
            if (result) ready_until = 0;
            if (result < 0) {
                fprintf(stderr, "Touch: GT928 bus unavailable, retrying\n");
                address = 0;
                frame.connected = frame.count = 0;
                frame.resync = 1;
                next_read = now + 1000;
            } else {
                /* Interrupts bypass this watchdog. In fallback polling mode
                 * retry a miss soon, rather than skipping another report. */
                unsigned gap = reader->interrupt < 0 ? 12 : 24;
                if (frame.count) {
                    /* Catch lost/merged edges before a second report cycle.
                     * A valid IRQ still wakes the reader immediately. */
                    gap = frame.refresh < 9 ? frame.refresh : 9;
                    if (!result) gap = 2;
                }
                next_read = now + gap;
            }
            if (result || frame.resync) {
                if (result <= 0) frame.sampled = now;
                pending = !publish(reader, &frame);
            }
        }
        /* Publish first. Sample the IMU between contacts or immediately
         * after an ACK, while the controller is acquiring the next frame. */
        now = micros() / 1000;
        if (now >= next_imu && (!ready_until || now - next_imu >= 80))
            next_imu = now + sample_imu(reader, &imu_ready, now);
    }
    return NULL;
}

static int matches_file(const char *path, const char *expected)
{
    char actual[128];
    FILE *file = fopen(path, "rb");
    if (!file) return 0;
    size_t size = fread(actual, 1, sizeof(actual), file);
    fclose(file);
    return size == strlen(expected) + 1 && !memcmp(actual, expected, size);
}

static int event_pipe(int fds[2])
{
    if (pipe(fds) < 0) return 0;
    for (int i = 0; i < 2; ++i) {
        if (fcntl(fds[i], F_SETFD, FD_CLOEXEC) < 0 || fcntl(fds[i], F_SETFL, O_NONBLOCK) < 0) {
            close(fds[0]); close(fds[1]);
            fds[0] = fds[1] = -1;
            return 0;
        }
    }
    return 1;
}

DeskGoodix *desk_goodix_open(int *event_fd)
{
    if (!matches_file("/proc/device-tree/model", "T113-S3 custom board, UART3 SPI NAND bring-up") ||
        !matches_file("/proc/device-tree/soc@3000000/twi@2502800/status", "disabled")) return NULL;
    DeskGoodix *reader = calloc(1, sizeof(*reader));
    if (!reader) return NULL;
    reader->chip = reader->interrupt = -1;
    reader->events[0] = reader->events[1] = reader->stop[0] = reader->stop[1] = -1;
    reader->chip = open("/dev/gpiochip0", O_RDONLY | O_CLOEXEC);
    struct gpiochip_info chip = {0};
    if (reader->chip < 0 || ioctl(reader->chip, GPIO_GET_CHIPINFO_IOCTL, &chip) < 0 ||
        strcmp(chip.label, "2000000.pinctrl") || chip.lines <= GOODIX_SDA) goto fail;
    if (!event_pipe(reader->events) || !event_pipe(reader->stop)) goto fail;
    if(pthread_mutex_init(&reader->samples,NULL)!=0)goto fail;
    if(pthread_create(&reader->thread,NULL,watch_goodix,reader)!=0){pthread_mutex_destroy(&reader->samples);goto fail;}
    *event_fd = reader->events[0];
    return reader;
fail:
    for (int i = 0; i < 2; ++i) {
        if (reader->events[i] >= 0) close(reader->events[i]);
        if (reader->stop[i] >= 0) close(reader->stop[i]);
    }
    if (reader->interrupt >= 0) close(reader->interrupt);
    if (reader->chip >= 0) close(reader->chip);
    free(reader);
    return NULL;
}

void desk_goodix_close(DeskGoodix *reader)
{
    close(reader->stop[1]);
    pthread_join(reader->thread, NULL);
    pthread_mutex_destroy(&reader->samples);
    close(reader->stop[0]);
    close(reader->events[0]); close(reader->events[1]);
    if (reader->interrupt >= 0) close(reader->interrupt);
    close(reader->chip);
    free(reader);
}
#endif
