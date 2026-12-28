#include "portable.h"
#include <stdio.h>
_Static_assert(sizeof(float) == 4 && sizeof(fgo_vertex) == 16, "Renderer-001 needs 32-bit float vertices");
void fgo_log(fgo_diagnostics d, uint32_t severity, const char *message) {
    if (d.write) d.write(d.user, severity, message);
}
fgo_status fgo_validate_image(const fgo_image *image) {
    if (!image || !image->width || !image->height || !image->rgba) return FGO_INVALID;
    uint64_t pixels = (uint64_t)image->width * image->height;
    if (pixels > UINT64_MAX / 4 || image->byte_count != pixels * 4 || image->byte_count > SIZE_MAX)
        return FGO_INVALID;
    return FGO_OK;
}
fgo_status fgo_write_ppm(const char *path, uint32_t width, uint32_t height, const uint8_t *rgba) {
    fgo_image image = {width, height, rgba, (uint64_t)width * height * 4};
    if (!path || fgo_validate_image(&image)) return FGO_INVALID;
    FILE *file = fopen(path, "wb");
    if (!file) return FGO_IO_ERROR;
    int ok = fprintf(file, "P6\n%u %u\n255\n", width, height) > 0;
    for (uint64_t i = 0; ok && i < (uint64_t)width * height; ++i)
        ok = fwrite(rgba + i * 4, 1, 3, file) == 3;
    if (fclose(file)) ok = 0;
    return ok ? FGO_OK : FGO_IO_ERROR;
}
