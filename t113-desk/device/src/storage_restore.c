/* Restore the compact, read-only runtime into a private RAM directory. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "update_sha256.h"
#include "xz.h"

#define BUFFER_BYTES 32768
#define MAX_COMPRESSED (16u * 1024u * 1024u)
#define MAX_EXPANDED (32u * 1024u * 1024u)
#define MAX_FILE_BYTES (16u * 1024u * 1024u)
#define MAX_FILES 256u

typedef struct {
    char **paths;
    int path_count;
    int next_path;
    int input_fd;
    size_t compressed_bytes;
    size_t expanded_bytes;
    DscSha256 hash;
    const char *expected_hash;
    struct xz_dec *decoder;
    struct xz_buf buffer;
    unsigned char input[BUFFER_BYTES];
    unsigned char output[BUFFER_BYTES];
    size_t output_pos;
    int finished;
    int failed;
} RestoreStream;

static int fail(const char *message)
{
    fprintf(stderr, "DSC restore failed, %s\n", message);
    return 0;
}

static int valid_hash(const char *text)
{
    size_t i;
    if (strlen(text) != 64) return 0;
    for (i = 0; i < 64; i++) {
        if (!((text[i] >= '0' && text[i] <= '9') ||
              (text[i] >= 'a' && text[i] <= 'f'))) return 0;
    }
    return 1;
}

static ssize_t compressed_read(RestoreStream *stream, void *data, size_t capacity)
{
    for (;;) {
        ssize_t bytes;
        if (stream->input_fd < 0) {
            struct stat info;
            if (stream->next_path == stream->path_count) return 0;
            stream->input_fd = open(stream->paths[stream->next_path++], O_RDONLY | O_NOFOLLOW);
            if (stream->input_fd < 0 || fstat(stream->input_fd, &info) ||
                !S_ISREG(info.st_mode)) return -1;
        }
        bytes = read(stream->input_fd, data, capacity);
        if (bytes < 0 && errno == EINTR) continue;
        if (bytes < 0) return -1;
        if (bytes == 0) {
            close(stream->input_fd);
            stream->input_fd = -1;
            continue;
        }
        if ((size_t)bytes > MAX_COMPRESSED - stream->compressed_bytes) return -1;
        stream->compressed_bytes += (size_t)bytes;
        dsc_sha_update(&stream->hash, data, (size_t)bytes);
        return bytes;
    }
}

static int verify_end(RestoreStream *stream)
{
    unsigned char extra, digest[32];
    char hex[65];
    if (stream->buffer.in_pos != stream->buffer.in_size ||
        compressed_read(stream, &extra, 1) != 0) return fail("trailing compressed data");
    dsc_sha_final(&stream->hash, digest);
    dsc_sha_hex(digest, hex);
    if (strcmp(hex, stream->expected_hash)) return fail("compressed SHA-256 mismatch");
    stream->finished = 1;
    return 1;
}

static int fill_output(RestoreStream *stream)
{
    enum xz_ret result;
    if (stream->failed) return 0;
    if (stream->finished) return 1;
    stream->output_pos = 0;
    stream->buffer.out_pos = 0;
    do {
        if (stream->buffer.in_pos == stream->buffer.in_size) {
            ssize_t bytes = compressed_read(stream, stream->input, sizeof(stream->input));
            if (bytes < 0) return fail("cannot read compressed input");
            stream->buffer.in_pos = 0;
            stream->buffer.in_size = (size_t)bytes;
        }
        result = xz_dec_run(stream->decoder, &stream->buffer);
        if (result != XZ_OK && result != XZ_STREAM_END) return fail("invalid or truncated XZ stream");
        if (result == XZ_STREAM_END && !verify_end(stream)) return 0;
    } while (!stream->buffer.out_pos && !stream->finished);
    if (stream->buffer.out_pos > MAX_EXPANDED - stream->expanded_bytes) return fail("expanded size limit");
    stream->expanded_bytes += stream->buffer.out_pos;
    return 1;
}

static ssize_t decoded_read(RestoreStream *stream, void *data, size_t capacity)
{
    size_t bytes;
    if (stream->output_pos == stream->buffer.out_pos) {
        if (stream->finished) return 0;
        if (!fill_output(stream)) {
            stream->failed = 1;
            return -1;
        }
    }
    bytes = stream->buffer.out_pos - stream->output_pos;
    if (bytes > capacity) bytes = capacity;
    memcpy(data, stream->output + stream->output_pos, bytes);
    stream->output_pos += bytes;
    return (ssize_t)bytes;
}

static int read_exact(RestoreStream *stream, void *data, size_t length)
{
    unsigned char *cursor = data;
    while (length) {
        ssize_t bytes = decoded_read(stream, cursor, length);
        if (bytes <= 0) return fail("incomplete package record");
        cursor += bytes;
        length -= (size_t)bytes;
    }
    return 1;
}

static int write_all(int fd, const void *data, size_t length)
{
    const unsigned char *cursor = data;
    while (length) {
        ssize_t bytes = write(fd, cursor, length);
        if (bytes < 0 && errno == EINTR) continue;
        if (bytes <= 0) return fail("cannot write restored file");
        cursor += bytes;
        length -= (size_t)bytes;
    }
    return 1;
}

static uint32_t little32(const unsigned char *bytes)
{
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 |
           (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static int valid_path(const char *path)
{
    const char *part = path;
    const char *cursor;
    for (cursor = path; ; cursor++) {
        char ch = *cursor;
        if (ch == '/' || !ch) {
            size_t length = (size_t)(cursor - part);
            if (!length || (length == 1 && part[0] == '.') ||
                (length == 2 && part[0] == '.' && part[1] == '.')) return 0;
            if (!ch) return 1;
            part = cursor + 1;
        } else if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                     (ch >= '0' && ch <= '9') || ch == '.' || ch == '_' || ch == '-')) {
            return 0;
        }
    }
}

static int open_payload(int root_fd, char *path)
{
    int parent = dup(root_fd);
    char *part = path;
    char *slash;
    int fd;
    if (parent < 0) return -1;
    while ((slash = strchr(part, '/')) != NULL) {
        int next;
        *slash = '\0';
        if (mkdirat(parent, part, 0700) && errno != EEXIST) {
            close(parent);
            return -1;
        }
        next = openat(parent, part, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
        close(parent);
        if (next < 0) return -1;
        parent = next;
        part = slash + 1;
    }
    fd = openat(parent, part, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    close(parent);
    return fd;
}

/* With a persistent app volume, restore only immutable dependencies to RAM.
 * All other payload bytes are still consumed and verified, including hashes. */
static int unpack_package(RestoreStream *stream, const char *destination, int resources)
{
    unsigned char header[42], bytes[BUFFER_BYTES], digest[32], extra;
    uint32_t count, index;
    int root_fd, ok = 0;
    if (!read_exact(stream, header, 12) || memcmp(header, "DSCPK1\0\0", 8)) return fail("invalid package header");
    count = little32(header + 8);
    if (!count || count > MAX_FILES) return fail("file count limit");
    if (mkdir(destination, 0700)) return fail("destination must be a new directory");
    root_fd = open(destination, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (root_fd < 0) return fail("cannot open destination");
    for (index = 0; index < count; index++) {
        char path[241];
        uint32_t length, mode, remaining;
        size_t path_length;
        int fd = -1, file_ok = 1;
        DscSha256 file_hash;
        if (!read_exact(stream, header, sizeof(header))) goto done;
        path_length = (size_t)header[0] | (size_t)header[1] << 8;
        mode = little32(header + 2);
        length = little32(header + 6);
        if (!path_length || path_length >= sizeof(path) ||
            (mode != 0644 && mode != 0755) || length > MAX_FILE_BYTES) {
            fail("invalid file record");
            goto done;
        }
        if (!read_exact(stream, path, path_length)) goto done;
        path[path_length] = '\0';
        if (strlen(path) != path_length || !valid_path(path)) {
            fail("invalid file path");
            goto done;
        }
        if (!resources || !strncmp(path, "assets/", 7) || !strncmp(path, "lib/", 4) ||
            !strncmp(path, "licenses/", 9) || !strcmp(path, "THIRD-PARTY-NOTICES.md")) {
            fd = open_payload(root_fd, path);
            if (fd < 0) {
                fail("duplicate or unsafe file path");
                goto done;
            }
        }
        dsc_sha_init(&file_hash);
        remaining = length;
        while (remaining) {
            size_t amount = remaining;
            if (amount > sizeof(bytes)) amount = sizeof(bytes);
            if (!read_exact(stream, bytes, amount) || (fd >= 0 && !write_all(fd, bytes, amount))) {
                file_ok = 0;
                break;
            }
            dsc_sha_update(&file_hash, bytes, amount);
            remaining -= (uint32_t)amount;
        }
        dsc_sha_final(&file_hash, digest);
        if (memcmp(digest, header + 10, sizeof(digest))) file_ok = fail("file SHA-256 mismatch");
        if (file_ok && fd >= 0 && fchmod(fd, (mode_t)mode)) file_ok = fail("cannot set file mode");
        if (fd >= 0 && close(fd)) file_ok = fail("cannot close restored file");
        if (!file_ok) goto done;
    }
    if (decoded_read(stream, &extra, 1) != 0 || !stream->finished || stream->failed) {
        fail("package has trailing data or failed integrity check");
        goto done;
    }
    ok = 1;
done:
    close(root_fd);
    return ok;
}

static int unpack_file(RestoreStream *stream, const char *destination)
{
    unsigned char bytes[BUFFER_BYTES];
    ssize_t amount;
    int ok = 1;
    int fd = open(destination, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) return fail("output file already exists or cannot be created");
    while ((amount = decoded_read(stream, bytes, sizeof(bytes))) > 0) {
        if (!write_all(fd, bytes, (size_t)amount)) {
            ok = 0;
            break;
        }
    }
    if (amount < 0 || !stream->finished || stream->failed) ok = 0;
    if (close(fd)) ok = 0;
    if (!ok) unlink(destination);
    return ok;
}

int main(int argc, char **argv)
{
    RestoreStream *stream;
    int ok;
    if (argc < 5 || (strcmp(argv[1], "package") && strcmp(argv[1], "resources") && strcmp(argv[1], "file")) || !valid_hash(argv[3])) {
        fprintf(stderr, "Usage: dsc-restore package|resources|file destination sha256 part...\n");
        return 2;
    }
    stream = calloc(1, sizeof(*stream));
    if (!stream) return 1;
    stream->paths = argv + 4;
    stream->path_count = argc - 4;
    stream->input_fd = -1;
    stream->expected_hash = argv[3];
    stream->buffer.in = stream->input;
    stream->buffer.out = stream->output;
    stream->buffer.out_size = sizeof(stream->output);
    dsc_sha_init(&stream->hash);
    xz_crc32_init();
    stream->decoder = xz_dec_init(XZ_DYNALLOC, 4u * 1024u * 1024u);
    if (!stream->decoder) {
        free(stream);
        return 1;
    }
    if (strcmp(argv[1], "file")) ok = unpack_package(stream, argv[2], !strcmp(argv[1], "resources"));
    else ok = unpack_file(stream, argv[2]);
    if (stream->input_fd >= 0) close(stream->input_fd);
    xz_dec_end(stream->decoder);
    free(stream);
    return ok ? 0 : 1;
}
