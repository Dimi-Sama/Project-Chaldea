/* MIT, LICENSE beside it. The data of fsr4up.cpp, from a file (chaldea_fsr4.h). */
#include "chaldea_fsr4.h"
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {
const unsigned char *fsr4up_assets = nullptr;

__attribute__((visibility("default"))) int chaldea_fsr4_open(const char *file) {
    if (fsr4up_assets) return 1;
    const int f = open(file, O_RDONLY | O_CLOEXEC);
    if (f < 0) return 0;
    struct stat s {};
    void *at = MAP_FAILED;
    if (!fstat(f, &s) && s.st_size == (off_t)CHALDEA_FSR4_DATA_SIZE) at = mmap(nullptr, CHALDEA_FSR4_DATA_SIZE, PROT_READ, MAP_PRIVATE, f, 0);
    close(f);
    if (at == MAP_FAILED) return 0;
    fsr4up_assets = (const unsigned char *)at;
    return 1;
}
}
