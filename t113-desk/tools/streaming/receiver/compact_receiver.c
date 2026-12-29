/* Optional receiver for battery v2 boards with read-only /opt/dsc.
 * The generated delta is paired with a single factory image. The entire
 * reconstructed executable must match before it can be run. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>
#include <zlib.h>
#include "../../../device/include/update_sha256.h"
#include "receiver_delta.h"

static const char *ctl_path = "/tmp/t113-side-screen.sock";
#include "ctl_client.inc"

static int reconstruct(const uint8_t *stock, uint8_t *out) {
    uLongf count = RX_BYTES;
    if (sizeof offsets / sizeof offsets[0] != (RX_BYTES + RX_PAGE - 1) / RX_PAGE ||
        uncompress(out, &count, changes, sizeof changes) != Z_OK || count != RX_BYTES)
        return 0;
    for (size_t pos = 0; pos < RX_BYTES; pos += RX_PAGE) {
        int32_t old = offsets[pos / RX_PAGE];
        if (old == -1) continue;
        size_t bytes = RX_BYTES - pos < RX_PAGE ? RX_BYTES - pos : RX_PAGE;
        if (old < 0 || (size_t)old > RX_BASE_BYTES || bytes > RX_BASE_BYTES - (size_t)old)
            return 0;
        for (size_t i = 0; i < bytes; i++) out[pos+i] ^= stock[(size_t)old+i];
    }
    DscSha256 state;
    unsigned char hash[32];
    char hex[65];
    dsc_sha_init(&state);
    dsc_sha_update(&state, out, RX_BYTES);
    dsc_sha_final(&state, hash);
    dsc_sha_hex(hash, hex);
    return !strcmp(hex, RX_SHA);
}

int main(int argc, char **argv) {
    /* Do not inflate a second copy for volume, health checks or stop. */
    if (argc == 3 && !strcmp(argv[1], "ctl")) return ctl_client(argv[2]);
    if (argc != 2) return 2;
    int verify = !strcmp(argv[1], "--verify-delta");
    int file = open("/opt/dsc/bin/side-screen", O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    struct stat st;
    if (file < 0 || fstat(file, &st) || !S_ISREG(st.st_mode) || st.st_uid != 0 ||
        (st.st_mode & 0022) || st.st_size != RX_BASE_BYTES) {
        fputs("Unexpected DSC receiver base\n", stderr);
        return 125;
    }
    int fd = memfd_create("side-screen", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    if (fd < 0 || ftruncate(fd, RX_BYTES)) {
        perror("receiver memory");
        return 125;
    }
    void *stock = mmap(NULL, RX_BASE_BYTES, PROT_READ, MAP_PRIVATE, file, 0);
    close(file);
    void *out = mmap(NULL, RX_BYTES, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (stock == MAP_FAILED || out == MAP_FAILED || (verify && !dsc_sha256_selftest()) ||
        !reconstruct(stock, out)) {
        fputs("DSC receiver verification failed\n", stderr);
        return 125;
    }
    munmap(stock, RX_BASE_BYTES);
    if (munmap(out, RX_BYTES) || fchmod(fd, 0500) ||
        fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE | F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL)) {
        perror("receiver seal");
        return 125;
    }
    if (verify) { puts(RX_SHA); return 0; }
    char path[64];
    snprintf(path, sizeof path, "/proc/self/fd/%d", fd);
    execv(path, argv);
    perror("start receiver");
    return 126;
}
