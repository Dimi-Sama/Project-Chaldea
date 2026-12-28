/* The game's program in memory: host_image.c against the Rust one (src/runtime-rs/src/guest/program.rs). The program files are
 * made here, with random sections, and most of them damaged in one place; no file of the game is used. Then the tables of
 * functions and imports, and the paths where a run may write.
 *
 * program_compare <directory of its own> */
#define _CRT_SECURE_NO_WARNINGS
#include "host_image.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
fgo_status c_guest_host_function_index(const fgo_guest_host_function *, uint32_t, uint64_t, uint64_t, uint32_t *);
fgo_status c_guest_host_symbol_index(const fgo_guest_host_function *, uint32_t, const char *, uint32_t *);
fgo_status c_guest_host_import_index(const fgo_guest_host_import *, uint32_t, uint32_t, const char *, const char *, uint32_t *);
fgo_status c_guest_host_map(fgo_guest_host_image *, const char *, uint32_t, uint32_t);
fgo_status c_guest_host_hold(void);
fgo_status c_guest_host_unmap(fgo_guest_host_image *);
void c_guest_host_protection(const fgo_guest_host_image *, uint32_t *, uint32_t *);
fgo_status c_guest_host_stack_allocate(unsigned char **, uint64_t);
fgo_status c_guest_host_stack_release(unsigned char **);
fgo_status c_guest_host_output_path(const char *, wchar_t[4096], const char *, uint32_t);
fgo_status c_guest_host_lifecycle_claim(void);
void c_guest_host_lifecycle_creation_failed(void);

static uint64_t state;
static uint64_t next(void) { uint64_t z = state += 0x9e3779b97f4a7c15ull; z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull; z = (z ^ z >> 27) * 0x94d049bb133111ebull; return z ^ z >> 31; }
static unsigned below(unsigned n) { return (unsigned)(next() % n); }
static int chance(unsigned percent) { return below(100) < percent; }
static uint64_t hash(const void *p, size_t n) { const uint8_t *b = p; uint64_t h = 1469598103934665603ull; for (; n >= 8; n -= 8, b += 8) { uint64_t v; memcpy(&v, b, 8); h = (h ^ v) * 1099511628211ull; h ^= h >> 29; } while (n--) h = (h ^ *b++) * 1099511628211ull; return h; }
static int differ(const char *what, uint64_t seed) { printf("FAIL %s, scenario %llu\n", what, (unsigned long long)seed); return 1; }
#define PAGES (0x2039000 >> 12)
typedef struct { fgo_status map, again, unmap; uint32_t held; uint32_t only_read, no_code; uint64_t contents[16], kinds, protections, headers; fgo_guest_host_image image; } seen;
static unsigned good, refused[8], with_code;
static void look(seen *s, const char *path, uint32_t headers, uint32_t writable, int hold, int rust) {
    memset(s, 0, sizeof *s);
    fgo_guest_host_image *i = calloc(1, sizeof *i); uint32_t other;
    /* the place kept beforehand, as the program does when it starts */
    if (hold) { MEMORY_BASIC_INFORMATION m; s->held = (rust ? fgo_guest_host_hold : c_guest_host_hold)() == FGO_OK && VirtualQuery((void *)0x140000000, &m, sizeof m) && m.State == MEM_RESERVE && m.RegionSize == 0x2039000; }
    s->map = (rust ? fgo_guest_host_map : c_guest_host_map)(i, path, headers, writable);
    if (!s->map) {
        s->again = (rust ? fgo_guest_host_map : c_guest_host_map)(i, path, headers, writable);
        for (uint32_t k = 0; k < i->section_count; ++k) s->contents[k] = hash(i->memory + i->sections[k].rva, i->sections[k].vsize > i->sections[k].rsize ? i->sections[k].vsize : i->sections[k].rsize);
        s->headers = hash(i->memory, 4096); s->kinds = hash(i->secmap, PAGES);
        for (uint64_t at = 0; at < i->bytes;) { MEMORY_BASIC_INFORMATION m; VirtualQuery(i->memory + at, &m, sizeof m); s->protections = s->protections * 31 + m.Protect * 7 + m.RegionSize; at += m.RegionSize; }
        (rust ? fgo_guest_host_protection : c_guest_host_protection)(i, &s->only_read, &s->no_code);
        if (chance(10)) { DWORD old; VirtualProtect(i->memory + 4096 * (uint64_t)below(PAGES), 4096, PAGE_EXECUTE_READ, &old); (rust ? fgo_guest_host_protection : c_guest_host_protection)(i, &other, &s->no_code); s->only_read = s->only_read * 2 + other; if (rust) with_code += !s->no_code; }
        s->image = *i; s->image.secmap = NULL;
    }
    s->unmap = (rust ? fgo_guest_host_unmap : c_guest_host_unmap)(i);
    static const fgo_guest_host_image none; if (memcmp(i, &none, sizeof none)) s->unmap = 99;
    free(i);
}
static void w16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void w32(uint8_t *p, uint32_t v) { w16(p, v & 0xffff); w16(p + 2, v >> 16); }
static int image(uint64_t seed, const char *directory) {
    static uint8_t file[0x9000]; static char path[4096]; static seen a, b;
    state = seed; for (size_t i = 0; i < sizeof file; i += 8) { uint64_t v = next(); memcpy(file + i, &v, 8); }
    const unsigned at = 0x40 + 8 * below(20), options = 112 + 8 * below(17), n = 1 + below(16), table = at + 24 + options;
    memcpy(file, "MZ", 2); w32(file + 0x3c, at); memcpy(file + at, "PE\0\0", 4);
    w16(file + at + 4, 0x8664); w16(file + at + 6, n); w32(file + at + 8, 1707454238u); w16(file + at + 20, options); w16(file + at + 24, 0x20b);
    w32(file + at + 48, 0x40000000); w32(file + at + 52, 1); w32(file + at + 80, 0x2039000);
    uint32_t place = 0x1000 * (1 + below(3)), length = 0x1000 + below(0x8000);
    for (unsigned i = 0; i < n; ++i) {
        static const char *const names[] = {".text", ".rdata", ".data", ".data", ".pdata", "_RDATA", "CODE", ".data1", "abcdefgh"};
        uint8_t *s = file + table + 40 * i; const uint32_t raw = chance(15) ? 0 : below(chance(50) ? 0x600 : 0x3000), from = below(length), size = raw < length - from ? raw : length - from, memory = 1 + below(chance(70) ? 0x3000 : 0x40000);
        const char *name = names[below(9)]; memset(s, 0, 8); memcpy(s, name, strlen(name));
        w32(s + 8, memory); w32(s + 12, place); w32(s + 16, size); w32(s + 20, from);
        place += memory > size ? memory : size; if (chance(80)) place = (place + 0xfff) & ~0xfffu; else place += below(40);
        if (i == n - 1 && chance(10)) w32(s + 8, 0x2039000 - (uint32_t)(s[12] | s[13] << 8 | s[14] << 16 | s[15] << 24));
    }
    if (chance(45)) { /* one place wrong */
        uint8_t *s = file + table + 40 * below(n);
        switch (below(19)) {
            case 0: file[below(2)] ^= 1; break; case 1: w32(file + 0x3c, 4072 + below(2)); break; case 2: file[at + below(4)] ^= 1; break; case 3: w16(file + at + 4, 0x14c); break;
            case 4: w16(file + at + 6, chance(50) ? 0 : 17); break; case 5: file[at + 8 + below(4)] ^= 1 << below(8); break; case 6: w16(file + at + 20, chance(50) ? 111 : 0xf00 + below(200)); break; case 7: w16(file + at + 24, 0x10b); break;
            case 8: file[at + 48 + below(8)] ^= 1; break; case 9: file[at + 80 + below(4)] ^= 1; break; case 10: s[below(8)] = (uint8_t)next(); break; case 11: w32(s + 12, chance(50) ? 0x2039000 - below(3) : (uint32_t)next()); break;
            case 12: w32(s + 8, 0); w32(s + 16, 0); break; case 13: w32(s + 20, length + below(2)); break; case 14: w32(s + 16, (uint32_t)next()); break; case 15: w32(s + 12, below(0x1001)); break;
            case 16: length = below(0x1002); break; case 17: w32(s + 8, 0x2039000 - below(2)); break; default: w32(s + 12, 0x1000 * (1 + below(8))); break; }
    }
    snprintf(path, sizeof path, "%s/program-%u.exe", directory, (unsigned)(seed & 7));
    FILE *f = fopen(path, "wb"); if (!f || fwrite(file, 1, length, f) != length || fclose(f)) { printf("FAIL cannot write %s\n", path); return 1; }
    if (chance(3)) snprintf(path, sizeof path, chance(50) ? "%s/none.exe" : "%s", directory);
    const uint32_t headers = chance(2) ? 2 : below(2), writable = chance(2) ? 2 : below(2); const uint64_t s = next();
    state = s; look(&a, path, headers, writable, 0, 0); state = s; look(&b, path, headers, writable, 0, 1);
    if (memcmp(&a, &b, sizeof a)) { printf("  C %u, Rust %u\n", a.map, b.map); return differ("image", seed); }
    if (!a.map && below(2)) for (int rust = 0; rust < 2; ++rust) { state = s; look(&b, path, headers, writable, 1, rust); if (!b.held) return differ("the place is not kept", seed); b.held = 0; if (memcmp(&a, &b, sizeof a)) return differ("image in the kept place", seed); }
    if (a.map) ++refused[a.map]; else ++good;
    return 0;
}
static unsigned found, missing, twice;
static int tables(uint64_t seed) {
    static const char *const names[] = {"a", "b", "ab", "", "A", "malloc", "free", "strlen", "_errno", "x1", "x2", "x3"};
    fgo_guest_host_function f[24]; fgo_guest_host_import m[24]; memset(f, 0, sizeof f); memset(m, 0, sizeof m);
    state = seed; const uint32_t n = below(24); uint32_t place = below(3);
    for (uint32_t i = 0; i < n; ++i) { f[i].rva = place += 1 + below(3); f[i].symbol = chance(1) ? NULL : names[below(12)]; m[i].slot = below(4); m[i].module = chance(1) ? NULL : names[below(3)]; m[i].symbol = chance(1) ? NULL : names[below(12)]; }
    for (int i = 0; i < 4; ++i) {
        uint32_t x = 77, y = 77, *px = chance(2) ? NULL : &x, *py = px ? &y : NULL; const uint64_t base = chance(80) ? 0x140000000ull : next(), at = chance(90) ? base + below(50) : chance(50) ? next() : base + 0x100000000ull + below(9);
        const char *name = chance(2) ? NULL : names[below(12)], *library = chance(2) ? NULL : names[below(3)]; const uint32_t slot = below(4); const int none = chance(2);
        fgo_status s = c_guest_host_function_index(none ? NULL : f, n, base, at, px); if (s != fgo_guest_host_function_index(none ? NULL : f, n, base, at, py) || x != y) return differ("function by address", seed); s ? ++missing : ++found;
        s = c_guest_host_symbol_index(none ? NULL : f, n, name, px); if (s != fgo_guest_host_symbol_index(none ? NULL : f, n, name, py) || x != y) return differ("function by name", seed); twice += s == FGO_INVALID; found += !s;
        s = c_guest_host_import_index(none ? NULL : m, n, slot, library, name, px); if (s != fgo_guest_host_import_index(none ? NULL : m, n, slot, library, name, py) || x != y) return differ("import", seed); twice += s == FGO_INVALID; found += !s;
    }
    return 0;
}
static unsigned paths_good, paths_bad;
static int paths(uint64_t seed, const char *root) {
    static const char *const parts[] = {"/", "\\", "/build", "/boot-p2", "/p3", "/there", "/there/file", "/new", "/..", "/.", "/BUILD", "/Boot-P2", "/there/", "/file:x", "/link", "/link/there", "\xc3\xa9", "\xff", "/p2x", "//", " ", "/file/deeper"};
    static const char *const phases[] = {"p2", "p3", "p4", "boot-p2", "boot", "", "P2"};
    char path[8192]; wchar_t a[4096] = L"", b[4096] = L""; state = seed;
    const char *phase = chance(2) ? NULL : chance(75) ? "boot-p2" : phases[below(7)]; const uint32_t directory = chance(2) ? 2 : below(2);
    snprintf(path, sizeof path, "%s%s", chance(97) ? root : chance(50) ? "C:" : "", chance(85) ? "/build/boot-p2" : "");
    for (unsigned n = below(4); n > 0; --n) strcat(path, parts[below(22)]);
    if (chance(2)) memmove(path, path + 1, strlen(path)); if (chance(1)) { memset(path + strlen(path), 'a', 4095); path[4094 + below(4)] = 0; }
    if (chance(20)) for (char *c = path; *c; ++c) if (*c >= 'a' && *c <= 'z' && chance(50)) *c -= 32;
    const char *given = chance(1) ? NULL : path;
    const fgo_status x = c_guest_host_output_path(given, a, phase, directory), y = fgo_guest_host_output_path(given, b, phase, directory);
    if (x != y || (!x && wcscmp(a, b))) { printf("  %s: C %u, Rust %u\n", path, x, y); return differ("path", seed); }
    x ? ++paths_bad : ++paths_good; return 0;
}
int main(int argc, char **argv) {
    char root[2048], path[4096], output[2 * 4096]; if (argc != 2 || !_fullpath(root, argv[1], sizeof root)) return 2;
    static const char *const made[] = {"", "/build", "/build/boot-p2", "/build/boot-p2/there", "/build/boot-p2x", "/build/p2", "/build/p3", "/build/p3/there"};
    for (int i = 0; i < 8; ++i) { snprintf(path, sizeof path, "%s%s", root, made[i]); CreateDirectoryA(path, NULL); }
    snprintf(path, sizeof path, "%s/build/boot-p2/there/file", root); FILE *f = fopen(path, "wb"); if (!f || fclose(f)) return 2;
    snprintf(output, sizeof output, "FGO_OUTPUT_ROOT=%s", root); _putenv(output);
    freopen("NUL", "w", stderr); /* why a path is refused: both say it, hundreds of times */
    for (uint64_t i = 0; i < 400000; ++i) if (tables(i)) return 1;
    for (uint64_t i = 0; i < 12000; ++i) if (paths(i, root)) return 1;
    for (uint64_t i = 0; i < 2500; ++i) if (image(i, root)) return 1;
    _putenv("FGO_OUTPUT_ROOT="); for (uint64_t i = 0; i < 500; ++i) if (paths(i, root)) return 1;
    unsigned char *a = NULL, *b = NULL;
    if (c_guest_host_stack_allocate(&a, 100000) != fgo_guest_host_stack_allocate(&b, 100000) || !a || !b || b[99999] || fgo_guest_host_stack_allocate(&b, 1) != FGO_INVALID || fgo_guest_host_stack_allocate(NULL, 1) != FGO_INVALID) return differ("stack", 0);
    memset(b, 1, 100000); if (c_guest_host_stack_release(&a) || fgo_guest_host_stack_release(&b) || a || b || fgo_guest_host_stack_release(&b) || fgo_guest_host_stack_allocate(&b, 0) != FGO_INVALID || fgo_guest_host_stack_allocate(&b, 1ull << 60) != FGO_UNAVAILABLE || c_guest_host_stack_allocate(&b, 1ull << 60) != FGO_UNAVAILABLE) return differ("stack released", 0);
    if (fgo_guest_host_lifecycle_claim() || fgo_guest_host_lifecycle_claim() != FGO_UNAVAILABLE) return differ("life", 0); fgo_guest_host_lifecycle_creation_failed(); if (fgo_guest_host_lifecycle_claim()) return differ("life again", 0);
    printf("program: 0 differences; images: %u mapped, %u invalid, %u failed, %u with code in them; tables: %u found, %u missing, %u refused; paths: %u good, %u refused\n", good, refused[1], refused[4], with_code, found, missing, twice, paths_good, paths_bad);
    if (good < 500 || refused[1] < 300 || !refused[4] || with_code < 20 || paths_good < 500 || refused[2]) { printf("FAIL too little was played\n"); return 1; }
    return 0;
}
