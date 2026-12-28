#ifndef FGO_RUNTIME_HOST_H
#define FGO_RUNTIME_HOST_H
/* Private host adapter; never part of the translated-core ABI. */
#include "portable.h"
enum { FGO_HOST_PATH_CAPACITY = 4096, FGO_HOST_FILE_LIMIT = 16 * 1024 * 1024 };
/* Last failed host operation on this thread. Contains paths/metadata only, never save contents.
   Capture before cleanup/logging, which may perform another host operation. */
typedef struct {
    fgo_status status;
    uint32_t native_error, exists, readable, writable;
    char operation[32], path[FGO_HOST_PATH_CAPACITY];
} fgo_host_io_error;
void fgo_host_io_error_get(fgo_host_io_error *out);
void fgo_host_io_error_record(const char *operation,const char *path,fgo_status status,uint32_t native_error);
fgo_status fgo_host_root(const char *utf8, char out[FGO_HOST_PATH_CAPACITY]);
fgo_status fgo_host_directory(const char *path, uint32_t create);
fgo_status fgo_host_read(const char *path, void *out, uint64_t capacity, uint64_t *bytes);
fgo_status fgo_host_write(const char *path, const void *data, uint64_t bytes, uint32_t append);
/* Save operations: missing reads are UNAVAILABLE; access/IO errors propagate.
   Replace uses a same-directory temporary, flush and atomic namespace replace. */
fgo_status fgo_host_save_read(const char *path, void *out, uint64_t capacity, uint64_t *bytes);
fgo_status fgo_host_save_replace(const char *path, const void *data, uint64_t bytes);
uint64_t fgo_host_monotonic_ns(void);
#endif
