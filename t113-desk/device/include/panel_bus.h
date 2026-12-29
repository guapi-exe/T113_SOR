/* Shared open-drain PE12/13 transport. The boot check releases the line
 * handle before the normal Goodix/IMU reader is allowed to start. */
#ifndef DSC_PANEL_BUS_H
#define DSC_PANEL_BUS_H
#include <stdint.h>
#include <string.h>
#include <linux/gpio.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
enum { GOODIX_SCL=140, GOODIX_SDA=141 };
typedef struct {
    int fd;
    struct gpiohandle_data output;
} GoodixBus;

static uint64_t micros(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
}

/* Display setup retains the original bus timing. The touch worker owns
 * its lines exclusively and requests a shorter delay between GPIO ioctls. */
#ifndef DSC_PANEL_BIT_US
#define DSC_PANEL_BIT_US 5
#endif
static void bit_delay(void)
{
    uint64_t deadline = micros() + DSC_PANEL_BIT_US;
    while (micros() < deadline) { }
}

static int bus_line(GoodixBus *bus, int pin, int released)
{
    if (bus->output.values[pin] == released) return 1;
    bus->output.values[pin] = (unsigned char)released;
    return ioctl(bus->fd, GPIOHANDLE_SET_LINE_VALUES_IOCTL, &bus->output) == 0;
}

static int bus_level(GoodixBus *bus, int pin)
{
    struct gpiohandle_data values = {0};
    if (ioctl(bus->fd, GPIOHANDLE_GET_LINE_VALUES_IOCTL, &values) < 0) return -1;
    return !!values.values[pin];
}

static int clock_high(GoodixBus *bus)
{
    if (!bus_line(bus, 0, 1)) return 0;
    uint64_t deadline = micros() + 10000;
    int level;
    while ((level = bus_level(bus, 0)) == 0 && micros() < deadline) usleep(20);
    return level == 1;
}

static int bus_start(GoodixBus *bus)
{
    if (!bus_line(bus, 1, 1) || !clock_high(bus)) return 0;
    bit_delay();
    if (bus_level(bus, 1) != 1 || !bus_line(bus, 1, 0)) return 0;
    bit_delay();
    return bus_line(bus, 0, 0);
}

static int bus_stop(GoodixBus *bus)
{
    if (!bus_line(bus, 1, 0)) return 0;
    bit_delay();
    if (!clock_high(bus)) return 0;
    bit_delay();
    if (!bus_line(bus, 1, 1)) return 0;
    bit_delay();
    return 1;
}

static int bus_cycle(GoodixBus *bus, int released)
{
    if (!bus_line(bus, 1, released)) return -1;
    bit_delay();
#if DSC_PANEL_BIT_US < 5
    /* Both pins belong to the same handle. Sample SDA and check for
     * stretching in one read; never accept data with SCL still low. */
    struct gpiohandle_data pins = {0};
    if (!bus_line(bus, 0, 1)) return -1;
    bit_delay();
    if (ioctl(bus->fd, GPIOHANDLE_GET_LINE_VALUES_IOCTL, &pins) < 0) return -1;
    if (!pins.values[0]) {
        if (!clock_high(bus)) return -1;
        bit_delay();
        if (ioctl(bus->fd, GPIOHANDLE_GET_LINE_VALUES_IOCTL, &pins) < 0 || !pins.values[0]) return -1;
    }
    int value = !!pins.values[1];
#else
    if (!clock_high(bus)) return -1;
    bit_delay();
    int value = bus_level(bus, 1);
#endif
    if (!bus_line(bus, 0, 0)) return -1;
    return value;
}

static int send_byte(GoodixBus *bus, unsigned value)
{
    for (unsigned mask = 0x80; mask; mask >>= 1)
        if (bus_cycle(bus, !!(value & mask)) < 0) return 0;
    return bus_cycle(bus, 1) == 0;
}

static int read_reg(GoodixBus *bus, unsigned address, int wide, unsigned reg,
                         unsigned char *data, unsigned size)
{
    if (!bus_start(bus) || !send_byte(bus, address << 1) ||
        (wide && !send_byte(bus, reg >> 8)) || !send_byte(bus, reg & 255) ||
        !bus_start(bus) || !send_byte(bus, (address << 1) | 1)) goto fail;
    for (unsigned i = 0; i < size; ++i) {
        unsigned value = 0;
        for (int j = 0; j < 8; ++j) {
            int bit = bus_cycle(bus, 1);
            if (bit < 0) goto fail;
            value = (value << 1) | (unsigned)bit;
        }
        data[i] = (unsigned char)value;
        if (bus_cycle(bus, i + 1 == size) < 0) goto fail;
    }
    return bus_stop(bus);
fail:
    bus_stop(bus);
    return 0;
}

static int open_drain_pair(int chip, GoodixBus *bus, const char *label, unsigned scl, unsigned sda)
{
    struct gpiohandle_request request = {0};
    request.lines = 2;
    request.lineoffsets[0] = scl;
    request.lineoffsets[1] = sda;
    request.flags = GPIOHANDLE_REQUEST_OUTPUT | GPIOHANDLE_REQUEST_OPEN_DRAIN;
    request.default_values[0] = request.default_values[1] = 1;
    if (strlen(label) >= sizeof(request.consumer_label)) return 0;
    strcpy(request.consumer_label, label);
    if (ioctl(chip, GPIO_GET_LINEHANDLE_IOCTL, &request) < 0) return 0;
    bus->fd = request.fd;
    memset(&bus->output, 0, sizeof(bus->output));
    bus->output.values[0] = bus->output.values[1] = 1;
    return 1;
}

static inline int panel_bus_open(int chip, GoodixBus *bus, const char *label)
{
    return open_drain_pair(chip, bus, label, GOODIX_SCL, GOODIX_SDA);
}

static void bus_close(GoodixBus *bus)
{
    bus->output.values[0] = bus->output.values[1] = 1;
    ioctl(bus->fd, GPIOHANDLE_SET_LINE_VALUES_IOCTL, &bus->output);
    close(bus->fd);
}

#endif
