#ifndef DSC_AVC_FRAMING_H
#define DSC_AVC_FRAMING_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

/* Reframe one complete AVC or HEVC Annex B access unit in cached RAM. Cedar can skip
 * each NAL by length instead of scanning the DMA mapping. The NVENC output
 * mixes three- and four-byte prefixes. Keep escaped bytes in the payload.
 * Input and output are disjoint. A zero result invalidates the entire output. */
static size_t avc_lengths(const uint8_t *src, size_t size, uint8_t *dst, size_t capacity) {
    const uint8_t *end = src + size, *p = src, *nal = NULL;
    size_t written = 0;
    for (;;) {
        const uint8_t *one = memchr(p, 1, (size_t)(end - p));
        const uint8_t *start = end;
        if (one) {
            p = one + 1;
            if (one - src < 2 || one[-1] || one[-2]) continue;
            start = one - 2;
            if (start > src && !start[-1]) --start;
        }
        if (nal) {
            if (start <= nal || capacity - written < 4) return 0;
            size_t n = (size_t)(start - nal);
            if (n > capacity - written - 4 || n > UINT32_MAX) return 0;
            dst[written++] = (uint8_t)(n >> 24);
            dst[written++] = (uint8_t)(n >> 16);
            dst[written++] = (uint8_t)(n >> 8);
            dst[written++] = (uint8_t)n;
            memcpy(dst + written, nal, n);
            written += n;
        } else if (start != src) {
            return 0;
        }
        if (!one) return written;
        nal = p;
    }
}
#endif
