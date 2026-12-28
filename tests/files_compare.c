/* The game's files: the C version and the Rust one do the same random things, each on its own copy of a small game folder.
   Answers, error numbers, contents, listings and at the end both trees must agree. */
#include "boot_files.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <process.h>
#define make(p) _mkdir(p)
#define getpid _getpid
#define close _close
#define write _write
#else
#include <sys/stat.h>
#include <unistd.h>
#define make(p) mkdir(p, 0777)
#endif
#define ALSO_C(f) extern __typeof__(f) c_##f;
ALSO_C(fgo_boot_files_create) ALSO_C(fgo_boot_files_destroy) ALSO_C(fgo_boot_files_resolve) ALSO_C(fgo_boot_files_open)
ALSO_C(fgo_boot_files_open_descriptor) ALSO_C(fgo_boot_files_fd_open) ALSO_C(fgo_boot_files_fd_close) ALSO_C(fgo_boot_files_stat)
ALSO_C(fgo_boot_files_mkdir) ALSO_C(fgo_boot_files_rmdir) ALSO_C(fgo_boot_files_remove) ALSO_C(fgo_boot_files_rename) ALSO_C(fgo_boot_files_move)
ALSO_C(fgo_boot_files_read) ALSO_C(fgo_boot_files_write) ALSO_C(fgo_boot_files_seek) ALSO_C(fgo_boot_files_tell) ALSO_C(fgo_boot_files_flush)
ALSO_C(fgo_boot_files_close) ALSO_C(fgo_boot_files_borrow_native_file) ALSO_C(fgo_boot_files_transfer_native_file)
ALSO_C(fgo_boot_files_native_closed) ALSO_C(fgo_boot_files_lookup_native_file) ALSO_C(fgo_boot_files_find_first)
ALSO_C(fgo_boot_files_find_next) ALSO_C(fgo_boot_files_find_close) ALSO_C(fgo_boot_files_app_directory)

static const char *part = "start"; static int step; static char about[9000];
#define SAME(x) do { if (!(x)) { fprintf(stderr, "C and Rust differ, line %d (%s, step %d): %s\n  %s\n", __LINE__, part, step, #x, about); exit(1); } } while (0)
/* one call on each side, with the error number each leaves */
static int ec, er;
#define BOTH(T, a, b, C, R) errno = 0; T a = C; ec = errno; errno = 0; T b = R; er = errno
#define ANSWERS(a, b) do { if ((a) != (b) || ((a) && ec != er)) fprintf(stderr, "C: %lld errno %d, Rust: %lld errno %d\n", (long long)(a), ec, (long long)(b), er); SAME((a) == (b) && (!(a) || ec == er)); } while (0)
static uint64_t seed = 0x2545f4914f6cdd1dull;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)((seed >> 20) % n); }

static char base[2][1500], roots[2][5][1600];
static void put(const char *path, const char *text) { FILE *f = fopen(path, "wb"); if (!f || fputs(text, f) < 0 || fclose(f)) { perror(path); exit(2); } }
static void trees(const char *top) {
    static const char *const names[] = {"data", "state", "cache", "log", "pack"};
    static const char *const folders[] = {"data/rom", "data/rom/sprite", "data/rom/aet", "data/rom/font", "data/rom/Text", "data/sub", "data/empty", "pack/rom", "pack/rom/Text",
        "pack/rom/font", "state/drive_y", "state/drive_y/SDEJ", "state/sub", "state/rom", "state/rom/Text"};
    static const char *const files[] = {"data/input.bin", "data/rom/a.farc", "data/rom/sprite/spr_sel_aimeinfo.farc", "data/rom/sprite/se_aime.farc", "data/rom/sprite/Spr_Two.farc",
        "data/rom/font/f.ttf", "data/rom/Text/menu.txt", "data/rom/Text/only.txt", "data/sub/one.dat", "data/sub/two.DAT", "data/sub/three.txt", "data/sub/x.pem",
        "data/top.txt", "pack/rom/Text/menu.txt", "pack/rom/Text/added.txt", "pack/rom/font/f.ttf", "pack/top.txt", "pack/rom/a.farc", "state/sub/two.DAT", "state/drive_y/SDEJ/amdaemon_aux.json",
        "state/drive_y/SDEJ/save.bin", "cache/c.bin", "log/l.txt"};
    make(top);
    for (int s = 0; s < 2; ++s) { char p[1800]; snprintf(base[s], sizeof base[s], "%s/%d-%c", top, (int)getpid(), "cr"[s]); if (make(base[s])) { perror(base[s]); exit(2); }
        for (int i = 0; i < 5; ++i) { snprintf(roots[s][i], sizeof roots[s][i], "%s/%s", base[s], names[i]); if (make(roots[s][i])) exit(2); }
        for (size_t i = 0; i < sizeof folders / sizeof *folders; ++i) { snprintf(p, sizeof p, "%s/%s", base[s], folders[i]); if (make(p)) exit(2); }
        for (size_t i = 0; i < sizeof files / sizeof *files; ++i) { snprintf(p, sizeof p, "%s/%s", base[s], files[i]); put(p, files[i]); } }
}

static const char *const NAMES[] = {"rom", "sprite", "aet", "font", "Text", "sub", "empty", "SDEJ", "input.bin", "a.farc", "spr_sel_aimeinfo.farc", "se_aime.farc", "Spr_Two.farc",
    "f.ttf", "menu.txt", "only.txt", "added.txt", "one.dat", "two.DAT", "three.txt", "top.txt", "save.bin", "new1.bin", "new2.bin", "made", "amdaemon_aux.json", "drive_y"};
static const char *const REAL[] = {"input.bin", "rom/a.farc", "rom/sprite/spr_sel_aimeinfo.farc", "rom/sprite/Spr_Two.farc", "rom/font/f.ttf", "rom/Text/menu.txt", "rom/Text/only.txt",
    "rom/Text/added.txt", "sub/one.dat", "sub/two.DAT", "sub/three.txt", "top.txt", "Y:/SDEJ/save.bin", "Y:/SDEJ/amdaemon_aux.json", "Y:/SDEJ/new1.bin", "Y:/made", "made", "sub/new1.bin", "new2.bin", "Y:/SDEJ", "sub", "rom/Text", "", "."};
static const char *const BAD[] = {"..", "con", "NUL.txt", "com1.x", "lpt", "a:b", "x*", "q?", "end.", "end ", "am", "device", "k.pem", "x.ini", "config.json", "aime", "keychip.bin", "icfx", "identity",
    "\xff\xfe", "\x01", "\xc3\xa9t\xc3\xa9", "a|b", "\"", "spr_sel_aimeinfo_table.bin", "aet_aime.farc", "amdaemon.log", ".git", "com10", "x.key", "payment"};
/* the same name for both sides, except the absolute form of each side's own roots */
static void name(char out[2][4300]) {
    char rel[4200] = "";
    if (rnd(3)) strcpy(rel, REAL[rnd(sizeof REAL / sizeof *REAL)]);
    else for (uint32_t i = 0, n = 1 + rnd(4); i < n; ++i) { if (i) strcat(rel, rnd(4) ? "/" : rnd(2) ? "\\" : "//./"); strcat(rel, rnd(9) ? NAMES[rnd(sizeof NAMES / sizeof *NAMES)] : BAD[rnd(sizeof BAD / sizeof *BAD)]); }
    if (!rnd(6)) for (char *p = rel; *p; ++p) { if (*p >= 'a' && *p <= 'z' && rnd(2)) *p -= 32; else if (*p >= 'A' && *p <= 'Z' && rnd(2)) *p += 32; }
    if (!rnd(12)) for (char *p = rel; *p; ++p) if (*p == '/') *p = '\\';
    if (!rnd(400)) { memset(rel, 'n', 4100); rel[rnd(2) ? 4100 : 4086 + rnd(12)] = 0; }
    const uint32_t kind = rel[1] == ':' ? 9 : rnd(12);
    for (int s = 0; s < 2; ++s) switch (kind) {
        case 0: snprintf(out[s], 4300, "C:\\Game/App/%s", rel); break;
        case 1: snprintf(out[s], 4300, "c:/GAME\\app\\%s", rel); break;
        case 2: snprintf(out[s], 4300, "Y:/%s", rel); break;
        case 3: snprintf(out[s], 4300, "y:\\SDEJ/%s", rel); break;
#ifdef _WIN32
        case 4: snprintf(out[s], 4300, "%s/%s", roots[s][step % 4], rel); break;
#endif
        case 5: snprintf(out[s], 4300, "%s%s", step % 3 == 0 ? "/" : step % 3 == 1 ? "C:/Elsewhere/" : "Y:", rel); break;
        default: snprintf(out[s], 4300, "%s", rel); break;
    }
    snprintf(about, sizeof about, "%.2000s", out[0]);
}
static void with(const char *format, const char *more) { const size_t n = strlen(about); snprintf(about + n, sizeof about - n, format, more); }
static unsigned long good[16], refused[16], listed;
static void counted(int what, int ok) { ++*(ok ? &good[what] : &refused[what]); }
static int near_(int64_t a, int64_t b) { return a - b <= 90 && b - a <= 90; } /* the trees are made one after the other */

static fgo_boot_files *c, *r; static fgo_boot_file *fc[6], *fr[6]; static int dc[4], dr[4];
static void contents(FILE *a, FILE *b) { char x[64] = {0}, y[64] = {0}; const size_t n = fread(x, 1, 64, a), m = fread(y, 1, 64, b); SAME(n == m && !memcmp(x, y, 64)); }
static void files(void) {
    const uint32_t k = rnd(6);
    if (!fc[k]) { static const char *const modes[] = {"rb", "r", "rt", "r+b", "rb+", "r+", "wb", "w", "w+b", "ab", "a", "a+b", "", "x", "rw", "r++", "rbt", "rbb", "rb+t++", "wt"};
        char n[2][4300]; name(n); const char *m = modes[rnd(2) ? rnd(6) : rnd(20)]; with(" mode %s", m);
        BOTH(fgo_boot_file *, a, b, c_fgo_boot_files_open(c, n[0], m), fgo_boot_files_open(r, n[1], m)); SAME(!a == !b); ANSWERS(!a, !b); counted(0, a != NULL); fc[k] = a; fr[k] = b;
        if (a) { void *x = c_fgo_boot_files_borrow_native_file(a), *y = fgo_boot_files_borrow_native_file(b); SAME(x && y);
            SAME(c_fgo_boot_files_lookup_native_file(c, x) == a && fgo_boot_files_lookup_native_file(r, y) == b); SAME(!fgo_boot_files_lookup_native_file(r, &step) && errno == EBADF); }
        return; }
    fgo_boot_file *a = fc[k], *b = fr[k]; char x[80], y[80]; snprintf(about, sizeof about, "open file %u", k);
    switch (rnd(9)) {
    case 0: case 1: { memset(x, 7, 80); memset(y, 7, 80); const uint64_t size = rnd(5), count = rnd(16); BOTH(uint64_t, p, q, c_fgo_boot_files_read(a, x, size, count), fgo_boot_files_read(b, y, size, count)); SAME(p == q && ec == er && !memcmp(x, y, 80)); break; }
    case 2: { BOTH(uint64_t, p, q, c_fgo_boot_files_write(a, "written by the test", 1, 1 + step % 19), fgo_boot_files_write(b, "written by the test", 1, 1 + step % 19)); SAME(p == q && ec == er); break; }
    case 3: { const int64_t at = (int64_t)rnd(40) - 12; const uint32_t from = rnd(4); BOTH(int, p, q, c_fgo_boot_files_seek(a, at, from), fgo_boot_files_seek(b, at, from)); ANSWERS(p, q); break; }
    case 4: { BOTH(int64_t, p, q, c_fgo_boot_files_tell(a), fgo_boot_files_tell(b)); SAME(p == q && ec == er); break; }
    case 5: { BOTH(int, p, q, c_fgo_boot_files_flush(a), fgo_boot_files_flush(b)); ANSWERS(p, q); break; }
    case 6: { SAME(!c_fgo_boot_files_read(a, NULL, 1, 1) && !fgo_boot_files_read(b, NULL, 1, 1)); BOTH(uint64_t, p, q, c_fgo_boot_files_write(a, x, UINT64_MAX, 2), fgo_boot_files_write(b, x, UINT64_MAX, 2)); SAME(p == q && ec == er); break; }
    case 7: if (!rnd(3)) { /* closed by someone else */
            void *x1 = c_fgo_boot_files_transfer_native_file(a), *y1 = fgo_boot_files_transfer_native_file(b); SAME(x1 && y1); SAME(!fgo_boot_files_transfer_native_file(b) && errno == EINVAL);
            { BOTH(int, p, q, c_fgo_boot_files_close(a), fgo_boot_files_close(b)); ANSWERS(p, q); SAME(q == -1 && er == EBUSY); }
            { BOTH(int, p, q, c_fgo_boot_files_destroy(c), fgo_boot_files_destroy(r)); ANSWERS(p, q); SAME(q == -1 && er == EBUSY); }
            SAME(fclose((FILE *)x1) == fclose((FILE *)y1)); BOTH(int, p, q, c_fgo_boot_files_native_closed(a), fgo_boot_files_native_closed(b)); ANSWERS(p, q); SAME(!q); fc[k] = fr[k] = NULL; break; }
        /* fallthrough */
    default: { SAME(fgo_boot_files_native_closed(b) == -1); BOTH(int, p, q, c_fgo_boot_files_close(a), fgo_boot_files_close(b)); ANSWERS(p, q); fc[k] = fr[k] = NULL; }
    }
}
static void descriptors(void) {
    char n[2][4300]; int a = 5, b = 5;
    if (rnd(2)) { static const char *const modes[] = {"r", "rb", "r+", "w", "wb+", "a", "a+c", "rn", "r,ccs=UTF-8", "rq", "r++", "", "wx", "rSRTD", "+"}; const char *m = modes[rnd(15)]; name(n); with(" descriptor %s", m);
        BOTH(int, p, q, c_fgo_boot_files_open_descriptor(c, n[0], m, &a), fgo_boot_files_open_descriptor(r, n[1], m, &b)); ANSWERS(p, q); SAME((a < 0) == (b < 0)); counted(1, !p);
        if (!p) { SAME(write(a, "xyz", 3) == write(b, "xyz", 3)); SAME(!close(a) && !close(b)); }
        return; }
    const uint32_t k = rnd(4);
    if (dc[k] < 0) { const int flags = rnd(9) ? 0x301 : 0x302, share = rnd(9) ? 0x40 : 0x20, may = rnd(9) ? 0x180 : 0x100, secure = !rnd(9); name(n);
        BOTH(int, p, q, c_fgo_boot_files_fd_open(c, n[0], flags, share, may, secure, &a), fgo_boot_files_fd_open(r, n[1], flags, share, may, secure, &b)); ANSWERS(p, q); SAME((a < 0) == (b < 0)); counted(2, !p); if (!p) { dc[k] = a; dr[k] = b; }
    } else { SAME(write(dc[k], "a\nb", 3) == write(dr[k], "a\nb", 3)); BOTH(int, p, q, c_fgo_boot_files_fd_close(c, dc[k]), fgo_boot_files_fd_close(r, dr[k])); ANSWERS(p, q); SAME(!q); dc[k] = dr[k] = -1; }
    BOTH(int, p, q, c_fgo_boot_files_fd_close(c, 900), fgo_boot_files_fd_close(r, 900)); ANSWERS(p, q);
}
/* Windows refuses to put something in the place of another folder as "there already" or, while a scanner looks into it, as
   "denied": the same refusal, whichever side met the scanner */
static int same_refusal(uint32_t a, uint32_t b, uint32_t denied, uint32_t there) { return a == b || (a == denied && b == there) || (a == there && b == denied); }
static void changes(void) {
    char n[2][4300], m[2][4300]; name(n); const uint32_t what = rnd(5);
    if (what == 0) { with(" %s", "mkdir"); BOTH(int, p, q, c_fgo_boot_files_mkdir(c, n[0]), fgo_boot_files_mkdir(r, n[1])); ANSWERS(p, q); counted(3, !p); return; }
    if (what == 1) { with(" %s", "rmdir"); BOTH(int, p, q, c_fgo_boot_files_rmdir(c, n[0]), fgo_boot_files_rmdir(r, n[1])); ANSWERS(p, q); counted(4, !p); return; }
    if (what == 2) { with(" %s", "remove"); BOTH(int, p, q, c_fgo_boot_files_remove(c, n[0]), fgo_boot_files_remove(r, n[1])); ANSWERS(p, q); counted(5, !p); return; }
    char first[2100]; snprintf(first, sizeof first, "%s", about); name(m); with(" <- %s", first);
    if (what == 3) { with(" %s", "rename"); BOTH(int, p, q, c_fgo_boot_files_rename(c, n[0], m[0]), fgo_boot_files_rename(r, n[1], m[1])); if (p && q && same_refusal((uint32_t)ec, (uint32_t)er, EACCES, EEXIST)) er = ec; ANSWERS(p, q); counted(6, !p); return; }
    uint32_t x = 1, y = 1; const uint32_t flags = rnd(8) ? rnd(2) | rnd(2) << 3 : rnd(32); with(" %s", "move");
    BOTH(int, p, q, c_fgo_boot_files_move(c, n[0], m[0], flags, &x), fgo_boot_files_move(r, n[1], m[1], flags, &y)); if (p && q && same_refusal(x, y, 5, 183)) y = x; if (x != y) fprintf(stderr, "C: %u, Rust: %u\n", x, y); SAME(p == q && x == y); counted(7, !p);
}
static void looks(void) {
    char n[2][4300]; name(n);
    if (rnd(2)) { fgo_boot_file_info x, y; memset(&x, 0, sizeof x); memset(&y, 0, sizeof y); with(" %s", "stat"); BOTH(int, p, q, c_fgo_boot_files_stat(c, n[0], &x), fgo_boot_files_stat(r, n[1], &y)); ANSWERS(p, q); counted(8, !p);
        SAME(near_(x.accessed_seconds, y.accessed_seconds) && near_(x.modified_seconds, y.modified_seconds) && near_(x.created_seconds, y.created_seconds));
        y.accessed_seconds = x.accessed_seconds; y.modified_seconds = x.modified_seconds; y.created_seconds = x.created_seconds; SAME(!memcmp(&x, &y, sizeof x)); return; }
    static char x[5000], y[5000]; uint32_t i = 9, j = 9; memset(x, 0, sizeof x); memset(y, 0, sizeof y); const uint32_t writing = rnd(40) ? rnd(2) : 2; const uint64_t room = rnd(40) ? 4096 : 4095; with(" %s", writing ? "where to write" : "where");
    BOTH(int, p, q, c_fgo_boot_files_resolve(c, n[0], writing, &i, x, room), fgo_boot_files_resolve(r, n[1], writing, &j, y, room)); ANSWERS(p, q); counted(9, !p); if (!p) SAME(i == j && !strcmp(x, y));
}
static void same_entry(const fgo_boot_file_entry *x, fgo_boot_file_entry *y) {
    ++listed; SAME(near_(x->accessed_seconds, y->accessed_seconds) && near_(x->modified_seconds, y->modified_seconds) && near_(x->created_seconds, y->created_seconds));
    if (strcmp(x->name, y->name) || x->bytes != y->bytes || x->attributes != y->attributes) fprintf(stderr, "C: %s %llu %x, Rust: %s %llu %x\n", x->name, (unsigned long long)x->bytes, x->attributes, y->name, (unsigned long long)y->bytes, y->attributes);
    SAME(!strcmp(x->name, y->name) && x->bytes == y->bytes && x->attributes == y->attributes);
}
static void lists(void) {
    static const char *const masks[] = {"*", "*.*", "*.txt", "*.DAT", "t*", "?op.txt", "none*", "", "a:b", "*.farc", "one.dat"}; char n[2][4300]; name(n); if (strlen(n[0]) > 4000) return;
    const char *mask = masks[rnd(11)]; for (int s = 0; s < 2; ++s) { if (*n[s]) strcat(n[s], step & 1 ? "/" : "\\"); strcat(n[s], mask); }
    with(" list %s", mask); static fgo_boot_file_entry x, y; memset(&x, 0, sizeof x); memset(&y, 0, sizeof y);
    BOTH(fgo_boot_find *, a, b, c_fgo_boot_files_find_first(c, n[0], &x), fgo_boot_files_find_first(r, n[1], &y)); SAME(!a == !b); ANSWERS(!a, !b); counted(10, a != NULL); if (!a) return;
    for (;;) { same_entry(&x, &y); if (!rnd(12)) break; BOTH(int, p, q, c_fgo_boot_files_find_next(a, &x), fgo_boot_files_find_next(b, &y)); ANSWERS(p, q); if (p) break; }
    if (rnd(30)) { BOTH(int, p, q, c_fgo_boot_files_find_close(a), fgo_boot_files_find_close(b)); ANSWERS(p, q); SAME(!q); } /* else its owner closes it */
}
/* everything below a root, by the module's own listing; both sides in the same order */
static void compare_tree(const char *folder, int depth) {
    char pattern[3000]; snprintf(pattern, sizeof pattern, "%s*", folder); fgo_boot_file_entry x, y; snprintf(about, sizeof about, "tree %s", pattern);
    fgo_boot_find *a = c_fgo_boot_files_find_first(c, pattern, &x), *b = fgo_boot_files_find_first(r, pattern, &y); SAME(!a == !b); if (!a) return;
    for (int p = 0; !p;) { same_entry(&x, &y); char inner[3000]; snprintf(inner, sizeof inner, "%s%s", folder, x.name);
        if (x.attributes & 0x10) { strcat(inner, "/"); if (depth < 12) compare_tree(inner, depth + 1); }
        else { fgo_boot_file *f = c_fgo_boot_files_open(c, inner, "rb"), *g = fgo_boot_files_open(r, inner, "rb"); SAME(!f == !g); if (f) { contents(c_fgo_boot_files_borrow_native_file(f), fgo_boot_files_borrow_native_file(g)); c_fgo_boot_files_close(f); fgo_boot_files_close(g); } }
        p = c_fgo_boot_files_find_next(a, &x); SAME(p == fgo_boot_files_find_next(b, &y)); }
    c_fgo_boot_files_find_close(a); fgo_boot_files_find_close(b);
}
static fgo_boot_files_desc description(int s, int pack, uint32_t keep) { return (fgo_boot_files_desc){roots[s][0], roots[s][1], roots[s][2], roots[s][3], "C:/Game/App/", pack ? roots[s][4] : NULL, keep}; }
static void creation(void) {
    part = "creation"; unsigned long made = 0, no = 0;
    for (step = 0; step < 600; ++step) { char t[2][6][1800]; const char *p[2][6]; const uint32_t which = rnd(6), how = rnd(12);
        for (int s = 0; s < 2; ++s) { for (int i = 0; i < 6; ++i) { snprintf(t[s][i], 1800, "%s", i == 4 ? "C:/Game/App" : roots[s][i == 5 ? 4 : i]); p[s][i] = t[s][i]; }
            char *w = t[s][which];
            switch (how) {
            case 0: strcat(w, "/missing"); break; case 1: strcat(w, "//"); break; case 2: strcat(w, "/../data"); break; case 3: strcpy(w, "relative"); break; case 4: p[s][which] = NULL; break;
            case 5: snprintf(w, 1800, "%s", which == 4 ? "C:/x:y" : roots[s][step % 5]); break; case 6: snprintf(w, 1800, "%s/%s", roots[which == 4 ? 0 : s][step % 5], step & 1 ? "rom" : "drive_y"); break;
            case 7: snprintf(w, 1800, "%s/input.bin", roots[which == 4 ? 0 : s][0]); break; case 8: strcpy(w, ""); break; case 9: strcat(w, " "); break; default: break; } }
        snprintf(about, sizeof about, "root %u, change %u: %s", which, how, p[0][which] ? p[0][which] : "(null)");
        fgo_boot_files_desc x = {p[0][0], p[0][1], p[0][2], p[0][3], p[0][4], step & 1 || which == 5 ? p[0][5] : NULL, 0}, y = {p[1][0], p[1][1], p[1][2], p[1][3], p[1][4], step & 1 || which == 5 ? p[1][5] : NULL, 0};
        fgo_boot_files *a = NULL, *b = NULL; BOTH(fgo_status, m, n, c_fgo_boot_files_create(&x, &a), fgo_boot_files_create(&y, &b)); SAME(m == n && !a == !b); ANSWERS(m, n);
        if (!a) { ++no; continue; }
        ++made; char u[300] = {0}, v[300] = {0}; uint64_t i = 0, j = 0; const uint64_t room = rnd(2) ? 300 : rnd(14); BOTH(int, q, w, c_fgo_boot_files_app_directory(a, u, room, &i), fgo_boot_files_app_directory(b, v, room, &j)); ANSWERS(q, w); SAME(i == j && !strcmp(u, v));
        SAME(!c_fgo_boot_files_destroy(a) && !fgo_boot_files_destroy(b)); }
    SAME(made > 100 && no > 100); printf("creation: %lu made, %lu refused\n", made, no);
}
static void people(void) { /* a player's own name in the path */
    part = "people"; static const struct { const char *folder; int ok; } known[] = {{"Jaime", 1}, {"aime", 0}, {"My aime", 0}, {"J\xc3\xa9" "aime", 1}, {"keychip", 0}};
    for (step = 0; step < 5; ++step) { char p[2][4][1800]; for (int s = 0; s < 2; ++s) { char top[1700]; snprintf(top, sizeof top, "%s/people%d", base[s], step); make(top); snprintf(top, sizeof top, "%s/people%d/%s", base[s], step, step == 3 ? "Jaime" : known[step].folder); make(top);
            for (int i = 0; i < 4; ++i) { snprintf(p[s][i], 1800, "%s/%d", top, i); make(p[s][i]); } }
        fgo_boot_files_desc x = {p[0][0], p[0][1], p[0][2], p[0][3], "C:/Game"}, y = {p[1][0], p[1][1], p[1][2], p[1][3], "C:/Game"}; fgo_boot_files *a = NULL, *b = NULL; snprintf(about, sizeof about, "%s", known[step].folder);
        const fgo_status m = c_fgo_boot_files_create(&x, &a), n = fgo_boot_files_create(&y, &b); SAME(m == n && (n == FGO_OK) == known[step].ok); if (a) SAME(!c_fgo_boot_files_destroy(a) && !fgo_boot_files_destroy(b)); }
}
int main(int argc, char **argv) {
    if (argc != 2) return 2;
    trees(argv[1]); creation(); people();
    part = "files";
    for (int round = 0; round < 6; ++round) { const fgo_boot_files_desc x = description(0, round > 0, round & 1), y = description(1, round > 0, round & 1);
        SAME(!c_fgo_boot_files_create(&x, &c) && !fgo_boot_files_create(&y, &r)); for (int i = 0; i < 4; ++i) dc[i] = dr[i] = -1;
        for (step = 0; step < 5000; ++step) switch (rnd(10)) { case 0: case 1: case 2: files(); break; case 3: descriptors(); break; case 4: changes(); break; case 5: lists(); break; default: looks(); break; }
        /* what is still open is closed by its owner */
        memset(fc, 0, sizeof fc); memset(fr, 0, sizeof fr); SAME(!c_fgo_boot_files_destroy(c)); SAME(!fgo_boot_files_destroy(r));
        SAME(!c_fgo_boot_files_create(&x, &c) && !fgo_boot_files_create(&y, &r)); compare_tree("", 0); compare_tree("Y:/", 0); SAME(!c_fgo_boot_files_destroy(c) && !fgo_boot_files_destroy(r)); }
    static const char *const what[] = {"open", "descriptor", "marker", "mkdir", "rmdir", "remove", "rename", "move", "stat", "resolve", "list"};
    for (int i = 0; i < 11; ++i) printf("%s %lu done %lu refused, ", what[i], good[i], refused[i]);
    printf("%lu names listed\n", listed); for (int i = 0; i < 11; ++i) SAME(good[i] > 15 && refused[i] > 15);
    puts("files: C and Rust agree"); return 0;
}
