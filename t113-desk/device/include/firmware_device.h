#ifndef DSC_FIRMWARE_DEVICE_H
#define DSC_FIRMWARE_DEVICE_H
#include "desk.h"
#include <stdint.h>
#define FW_MAX_FILES 64
#define FW_MAX_BYTES (8u*1024u*1024u)
#define FW_RESERVE_BYTES (1024u*1024u)
#define FW_PATH_BYTES 1024
#define FW_ERROR_BYTES 256
typedef struct {char path[96],sha256[65];uint64_t bytes;} FwFile;
typedef struct {
    char job_id[33],version[49],base_version[49],device_id[81];
    char root[FW_PATH_BYTES],state_root[FW_PATH_BYTES],stage[FW_PATH_BYTES];
    uint64_t archive_bytes,total_bytes,rollback_bytes;
    unsigned count;FwFile files[FW_MAX_FILES];
} FwManifest;
/* All management authentication is the caller's responsibility. A recognized
 * route returns 1, with owned JSON in *result and a concrete HTTP *status. */
int desk_firmware_route(Desk *d,const char *method,const char *path,const cJSON *body,cJSON **result,int *status);

/* Shared by firmware_device.c and the standalone helper. Link helper from
 * update_helper.c + firmware_device.c + cJSON; no desk_core, TLS or LVGL needed. */
int fw_id_valid(const char *id);
int fw_version_valid(const char *version);
int fw_path_valid(const char *path);
int fw_manifest_parse(const cJSON *body,FwManifest *manifest,char *error);
cJSON *fw_manifest_json(const FwManifest *manifest);
int fw_manifest_load(const char *stage,FwManifest *manifest,char *error);
int fw_absolute_directory(const char *path,char result[FW_PATH_BYTES],char *error);
int fw_join(char out[FW_PATH_BYTES],const char *base,const char *relative);
int fw_directory(const char *absolute,int create,int private_directory,char *error);
int fw_regular_size(const char *absolute,uint64_t *size,int allow_missing,char *error);
int fw_open_regular(const char *absolute,int writing,int exclusive,int private_file,char *error);
int fw_write_all(int fd,const void *data,size_t bytes);
int fw_close_file(int fd);
int fw_sync_file(int fd);
int fw_atomic_json(const char *directory,const char *name,const cJSON *value,char *error);
cJSON *fw_read_json(const char *absolute,size_t limit,char *error);
int fw_status_write(const FwManifest *manifest,const char *state,int progress,const char *message,char *error);
cJSON *fw_status_read(const FwManifest *manifest,char *error);
int fw_file_hash(const char *path,uint64_t expected,char digest[65],int elf,char *error);
#ifdef DSC_PROTECTED_CORE
#ifdef __linux__
int fw_compact_core(const FwManifest *manifest);
int fw_link_backup(const char *source,const char *backup,char *error);
#endif
int fw_open_sealed(const FwManifest *manifest,const char *source,const char *destination,char *error);
#endif
int fw_verify_files(const FwManifest *manifest,char *error);
int fw_space_check(FwManifest *manifest,int fresh_stage,char *error);
int fw_running_root(long pid,char root[FW_PATH_BYTES],char *error);
uint64_t fw_free_bytes(const char *directory);
int fw_safe_remove(const char *absolute,char *error);
int fw_safe_rename(const char *source,const char *target,char *error);
#endif
