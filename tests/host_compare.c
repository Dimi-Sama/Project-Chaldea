/* The Rust host file functions (src/runtime-rs/src/host.rs) against the C ones: same status, same data, same diagnostics,
   on good and bad paths. host_compare <absolute scratch directory>   both versions work in their own new directory there */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#define _CRT_SECURE_NO_WARNINGS
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif
#define ALSO_C(f) extern __typeof__(f) c_##f;
ALSO_C(fgo_host_io_error_get) ALSO_C(fgo_host_io_error_record) ALSO_C(fgo_host_root) ALSO_C(fgo_host_directory) ALSO_C(fgo_host_read)
ALSO_C(fgo_host_write) ALSO_C(fgo_host_save_read) ALSO_C(fgo_host_save_replace) ALSO_C(fgo_host_monotonic_ns)
static uint64_t seed = 0x9e3779b97f4a7c15u;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }
#define SAME(test) do { if (!(test)) { fprintf(stderr, "C and Rust differ, line %d: %s\n  path %s\n", __LINE__, #test, shown); exit(1); } } while (0)
static char shown[FGO_HOST_PATH_CAPACITY + 64];
static unsigned long good, bad, noted;
static char ra[FGO_HOST_PATH_CAPACITY], rb[FGO_HOST_PATH_CAPACITY];

/* After a call: the C record, if it made one, with its own root in the path. The Windows C version notes nothing for a
   save that cannot be replaced and gives the C library's number for a file it cannot open; the Rust one is more exact. */
static void same_errors(fgo_status st) {
    static fgo_host_io_error x, y;
    c_fgo_host_io_error_get(&x); fgo_host_io_error_get(&y);
    if (st) ++bad; else ++good;
    if (!x.status) { if (!st) SAME(!y.status && !y.operation[0] && !y.path[0]); return; }
    ++noted;
    SAME(x.status == y.status && x.exists == y.exists && x.readable == y.readable && x.writable == y.writable && !strcmp(x.operation, y.operation));
#ifdef _WIN32
    if (strcmp(x.operation, "open"))
#endif
    SAME(x.native_error == y.native_error);
    { const size_t a = strlen(ra), b = strlen(rb);
      SAME(strncmp(x.path, ra, a) || strncmp(y.path, rb, b) ? !strcmp(x.path, y.path) : !strcmp(x.path + a, y.path + b)); }
}
/* Below the root; mostly good names, some that are refused, and long ones. */
static void some_path(char out[1200]) {
    static const char *const names[] = {"a", "b", "c d", "\xe6\x97\xa5\xe6\x9c\xac", "Save.bin", "x.tmp", "a"};
    static const char *const odd[] = {"", ".", "..", "a\\b", "q\"x", "\xff\xfe", "t\tb", "con", "end ", "dot."};
    char *p = out; const uint32_t parts = 1 + rnd(4);
    for (uint32_t i = 0; i < parts; ++i) p += sprintf(p, "/%s", rnd(12) ? names[rnd(7)] : odd[rnd(10)]);
#ifndef _WIN32
    if (!rnd(40)) { *p++ = '/'; const uint32_t n = 100 + rnd(900); memset(p, 'n', n); p += n; }
#endif
    if (!rnd(20)) *p++ = '/';
    *p = 0;
}
int main(int argc, char **argv) {
    char base[FGO_HOST_PATH_CAPACITY]; static char a[8192], b[8192], out_a[FGO_HOST_PATH_CAPACITY], out_b[FGO_HOST_PATH_CAPACITY];
    static uint8_t data[4096], x[5000], y[5000];
    if (argc != 2) { fprintf(stderr, "usage: host_compare <absolute scratch directory>\n"); return 2; }
    SAME(!fgo_host_root(argv[1], base));
    sprintf(ra, "%s/%d/c", base, (int)getpid()); sprintf(rb, "%s/%d/r", base, (int)getpid());
    SAME(!c_fgo_host_directory(ra, 1) && !fgo_host_directory(rb, 1));
    for (size_t i = 0; i < sizeof data; ++i) data[i] = (uint8_t)rnd(256);
    for (unsigned k = 0; k < 12000; ++k) {
        char path[1200]; some_path(path); sprintf(a, "%s%s", ra, path); sprintf(b, "%s%s", rb, path); strcpy(shown, path);
        const uint32_t size = rnd(5) ? rnd(300) : 0, room = rnd(4) ? sizeof x - 1 : rnd(200); uint64_t n = 7, m = 7; fgo_status st;
        const uint8_t *from = size || rnd(2) ? data + rnd(1000) : NULL;
        memset(x, 0x5a, sizeof x); memset(y, 0x5a, sizeof y);
        switch (rnd(8)) {
        case 0:
            { const uint32_t create = rnd(2); st = c_fgo_host_directory(a, create); SAME(st == fgo_host_directory(b, create)); } break;
        case 1: st = c_fgo_host_write(a, from, size, 0); SAME(st == fgo_host_write(b, from, size, 0)); break;
        case 2: st = c_fgo_host_write(a, from, size, 1); SAME(st == fgo_host_write(b, from, size, 1)); break;
        case 3: st = c_fgo_host_read(a, x, room, &n); SAME(st == fgo_host_read(b, y, room, &m)); break;
        case 4: st = c_fgo_host_save_read(a, x, room, &n); SAME(st == fgo_host_save_read(b, y, room, &m)); break;
        case 5: case 6: st = c_fgo_host_save_replace(a, from, size); SAME(st == fgo_host_save_replace(b, from, size)); break;
        default:
            if (!rnd(6)) { static const char *const roots[] = {"", "/", "C:", "C:/", "c:\\x", "C:relative", "relative", "//server/share", "/no/such/root", "C:/no//such///root//", "C:/a/../b"};
                strcpy(a, roots[rnd(11)]); strcpy(b, a); }
            st = c_fgo_host_root(a, out_a); SAME(st == fgo_host_root(b, out_b));
            if (!st) SAME(!strcmp(a, b) ? !strcmp(out_a, out_b) : !strcmp(out_a + strlen(ra), out_b + strlen(rb)));
        }
        SAME(n == m && !memcmp(x, y, sizeof x));
        same_errors(st);
    }
    /* arguments that are no path at all, and sizes over the limit */
    { uint64_t n = 7, m = 7; fgo_status st; strcpy(shown, "(arguments)");
      st = c_fgo_host_root(NULL, out_a); SAME(st == fgo_host_root(NULL, out_b)); same_errors(st);
      st = c_fgo_host_root(ra, NULL); SAME(st == fgo_host_root(rb, NULL));
      st = c_fgo_host_directory(NULL, 1); SAME(st == fgo_host_directory(NULL, 1)); same_errors(st);
      st = c_fgo_host_read(NULL, x, 5, &n); SAME(st == fgo_host_read(NULL, y, 5, &m)); same_errors(st);
      st = c_fgo_host_save_read(ra, NULL, 5, &n); SAME(st == fgo_host_save_read(rb, NULL, 5, &m)); same_errors(st);
      st = c_fgo_host_save_read(ra, x, 5, NULL); SAME(st == fgo_host_save_read(rb, y, 5, NULL)); same_errors(st);
      st = c_fgo_host_save_read(ra, x, FGO_HOST_FILE_LIMIT + 1u, &n); SAME(st == fgo_host_save_read(rb, y, FGO_HOST_FILE_LIMIT + 1u, &m)); same_errors(st);
      st = c_fgo_host_save_replace(ra, NULL, 5); SAME(st == fgo_host_save_replace(rb, NULL, 5)); same_errors(st);
      st = c_fgo_host_write(ra, data, FGO_HOST_FILE_LIMIT + 1u, 0); SAME(st == fgo_host_write(rb, data, FGO_HOST_FILE_LIMIT + 1u, 0)); same_errors(st);
      memset(a, 'p', 4200); a[4200] = 0; memcpy(a, "C:/", 3); st = c_fgo_host_directory(a, 0); SAME(st == fgo_host_directory(a, 0)); same_errors(st);
      c_fgo_host_io_error_record("an operation with a name that is too long for it", a, FGO_IO_ERROR, 99); fgo_host_io_error_record("an operation with a name that is too long for it", a, FGO_IO_ERROR, 99); same_errors(FGO_IO_ERROR);
      c_fgo_host_io_error_record("no path", NULL, FGO_UNAVAILABLE, 5); fgo_host_io_error_record("no path", NULL, FGO_UNAVAILABLE, 5); same_errors(FGO_UNAVAILABLE); }
    /* longer than the old Windows limit, which stopped the C version there */
    { char *p = b + sprintf(b, "%s", rb); uint64_t m = 0; strcpy(shown, "(long)");
      for (int i = 0; i < 12; ++i) p += sprintf(p, "/a directory with a rather long name %d", i);
      strcpy(p, "/save.bin");
      SAME(!fgo_host_save_replace(b, data, 100) && !fgo_host_save_replace(b, data, 90) && !fgo_host_save_read(b, y, 100, &m) && m == 90 && !memcmp(data, y, 90)); }
    /* one clock: each reading lies between two of the other */
    for (int i = 0; i < 1000; ++i) { const uint64_t p = c_fgo_host_monotonic_ns(), q = fgo_host_monotonic_ns(), r = c_fgo_host_monotonic_ns(); SAME(p <= q + 1000 && q <= r + 1000); }
    SAME(good > 3000 && bad > 3000 && noted > 2000);
    printf("host: C and Rust agree (%lu good, %lu refused, %lu diagnostics)\n", good, bad, noted);
    return 0;
}
