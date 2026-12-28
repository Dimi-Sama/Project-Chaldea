#ifndef FGO_PORTABLE_H
#define FGO_PORTABLE_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef uint32_t fgo_status;
enum { FGO_OK = 0, FGO_INVALID = 1, FGO_UNAVAILABLE = 2, FGO_DRIVER_ERROR = 3, FGO_IO_ERROR = 4 };
typedef void (*fgo_log_fn)(void *user, uint32_t severity, const char *message);
typedef struct { fgo_log_fn write; void *user; } fgo_diagnostics;
typedef struct { uint32_t width, height; const uint8_t *rgba; uint64_t byte_count; } fgo_image;
typedef struct { float x, y, u, v; } fgo_vertex;
void fgo_log(fgo_diagnostics diagnostics, uint32_t severity, const char *message);
fgo_status fgo_validate_image(const fgo_image *image);
fgo_status fgo_write_ppm(const char *path, uint32_t width, uint32_t height, const uint8_t *rgba);
#ifdef __cplusplus
}
#endif
#endif
