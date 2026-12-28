/* Runtime census of the original image's pages (image_page_census.h). */
#include "image_page_census.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <psapi.h>

namespace {
std::atomic<bool> running{false}, stop{false};
std::thread sampler;
std::uint64_t census_base = 0, census_pages = 0;
std::vector<unsigned char> touched;

void sample() {
    std::vector<PSAPI_WORKING_SET_EX_INFORMATION> info(census_pages);
    for (std::uint64_t i = 0; i < census_pages; ++i) info[i].VirtualAddress = reinterpret_cast<void *>(census_base + (i << 12));
    if (!QueryWorkingSetEx(GetCurrentProcess(), info.data(), static_cast<DWORD>(info.size() * sizeof info[0]))) return;
    for (std::uint64_t i = 0; i < census_pages; ++i)
        if (info[i].VirtualAttributes.Valid) touched[i] = 1;
}
} // namespace

extern "C" int fgo_image_census_start(uint64_t base, uint64_t size) {
    const char *e = std::getenv("FGO_IMAGE_PAGE_CENSUS");
    if (!e || std::strcmp(e, "1") || running.load()) return 0;
    census_base = base;
    census_pages = (size + 4095) >> 12;
    touched.assign(census_pages, 0);
    /* trim the image's pages: unlocking pages that are not locked removes them from the working set */
    VirtualUnlock(reinterpret_cast<void *>(base), static_cast<SIZE_T>(size));
    running = true;
    stop = false;
    sampler = std::thread([] {
        while (!stop.load()) {
            sample();
            for (int i = 0; i < 10 && !stop.load(); ++i) Sleep(100);
        }
    });
    return 1;
}

extern "C" void fgo_image_census_finish(const char *out_path, const char *exe_path) {
    if (!running.exchange(false)) return;
    stop = true;
    if (sampler.joinable()) sampler.join();
    sample();
    /* the file's bytes per page, mapped by the section table (headers: page 0) */
    std::vector<unsigned char> file_page(4096);
    std::FILE *exe = exe_path ? std::fopen(exe_path, "rb") : nullptr;
    struct Section { std::uint32_t rva, vsize, raw, rsize; };
    std::vector<Section> sections;
    if (exe) {
        unsigned char h[4096];
        if (std::fread(h, 1, sizeof h, exe) == sizeof h) {
            const std::uint32_t lfanew = *reinterpret_cast<std::uint32_t *>(h + 0x3c);
            const unsigned char *coff = h + lfanew + 4, *opt = coff + 20;
            const unsigned n = *reinterpret_cast<const std::uint16_t *>(coff + 2), optsz = *reinterpret_cast<const std::uint16_t *>(coff + 16);
            for (unsigned i = 0; i < n && i < 16; ++i) {
                const unsigned char *s = opt + optsz + 40 * i;
                sections.push_back({*reinterpret_cast<const std::uint32_t *>(s + 12), *reinterpret_cast<const std::uint32_t *>(s + 8),
                                    *reinterpret_cast<const std::uint32_t *>(s + 20), *reinterpret_cast<const std::uint32_t *>(s + 16)});
            }
        }
    }
    std::FILE *out = std::fopen(out_path, "w");
    if (!out) { if (exe) std::fclose(exe); return; }
    std::fprintf(out, "rva\ttouched\tmodified\n");
    for (std::uint64_t i = 0; i < census_pages; ++i) {
        const std::uint32_t rva = static_cast<std::uint32_t>(i << 12);
        int modified = -1; /* -1: not compared (untouched, or outside the file's sections) */
        if (touched[i] && exe) {
            std::memset(file_page.data(), 0, file_page.size());
            bool known = rva == 0;
            if (rva == 0) { std::fseek(exe, 0, SEEK_SET); std::fread(file_page.data(), 1, 4096, exe); }
            for (const Section &s : sections) {
                const std::uint32_t span = s.vsize > s.rsize ? s.vsize : s.rsize;
                if (rva < s.rva || rva >= s.rva + span) continue;
                known = true;
                const std::uint32_t off = rva - s.rva;
                if (off < s.rsize) {
                    const std::uint32_t len = s.rsize - off < 4096 ? s.rsize - off : 4096;
                    std::fseek(exe, static_cast<long>(s.raw + off), SEEK_SET);
                    std::fread(file_page.data(), 1, len, exe);
                }
            }
            if (known) modified = std::memcmp(file_page.data(), reinterpret_cast<const void *>(census_base + rva), 4096) != 0;
        }
        std::fprintf(out, "%x\t%d\t%d\n", rva, touched[i], modified);
    }
    std::fclose(out);
    if (exe) std::fclose(exe);
}

#else
extern "C" int fgo_image_census_start(uint64_t, uint64_t) { return 0; }
extern "C" void fgo_image_census_finish(const char *, const char *) {}
#endif
