/* The C runtime functions of the game (src/guest/boot/executor/guest_crt.h, guest_stdio.h): the C++ version and the Rust one
   get the same random calls and must give the same answers and leave the same memory. guest_crt.cpp in this folder compares
   the one in use with the UCRT itself. */
#define gcrt c_gcrt
#define gstdio c_gstdio
#include "guest_stdio.h"
#undef gcrt
#undef gstdio
#undef FGO_GUEST_CRT_H
#undef FGO_GUEST_STDIO_H
#include "guest_stdio.h"
#include "host_cpu.h"
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>
typedef unsigned long long u64;

static const char *part = "start"; static int step; static std::string what;
static std::map<std::string, long> seen;
#define SAME(x) do { if (!(x)) { std::fprintf(stderr, "C++ and Rust differ, line %d (%s, step %d, %s): %s\n", __LINE__, part, step, what.c_str(), #x); std::exit(1); } } while (0)
#define MANY(name, least) do { if (seen[name] < (least)) { std::fprintf(stderr, "too few cases of %s: %ld\n", name, seen[name]); std::exit(1); } } while (0)
static uint64_t seed = 0x9e3779b97f4a7c15ull;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)((seed >> 20) % n); }
static u64 wide() { return (u64)rnd(~0u) << 32 | rnd(~0u); }
static u64 P(const void *p) { return (u64)(uintptr_t)p; }

/* what each of the two told the program around it */
static std::string told[2];
template <int I> static void on_invalid(const char *f, const char *d) { told[I] += std::string(f) + ": " + d + "; "; ++seen["wrong arguments"]; }
template <int I> static void on_raise(const char *f, const char *d) { told[I] += std::string("raise ") + f + ": " + d + "; "; ++seen["raised"]; }
static int &err(int i) { return i ? *gcrt::guest_errno() : *c_gcrt::guest_errno(); }
#define TOLD() do { SAME(err(0) == err(1)); SAME(told[0] == told[1]); err(0) = err(1) = 0; told[0].clear(); told[1].clear(); } while (0)
typedef u64 (*Call)(u64, u64, u64, u64, u64, u64);
static Call function(int i, const char *name) {
    if (i) { auto e = gcrt::lookup(name); if (!e) e = gstdio::lookup(name); return e ? (Call)e->fn : nullptr; }
    auto e = c_gcrt::lookup(name); if (!e) e = c_gstdio::lookup(name); return e ? (Call)e->fn : nullptr;
}

/* ---- characters, strings, numbers in strings */
/* memory: two strings at 0 and 256, a place at 512 that begins with one, a pointer at 1000 */
static uint8_t memory[2][1024];
static void put_string(int at, bool number) {
    static const char *const letters[] = {"ab", "abAB01 .", "\xff\x80" "aZ@[`{", "0123456789"};
    static const char *const starts[] = {"", " ", "\t-", "+", "0x", "-0X", "0", "  +0", "-", "2147483647", "2147483648", "-2147483649", "4294967296", "18446744073709551615", "18446744073709551616", "-9223372036854775809", "zz"};
    std::string s; const char *from = letters[number && rnd(4) ? 3 : rnd(4)];
    if (number) s = starts[rnd(sizeof starts / sizeof *starts)];
    for (uint32_t n = rnd(4) ? rnd(12) : rnd(100), i = 0; i < n; ++i) s += from[rnd((uint32_t)strlen(from))];
    const bool two = rnd(2); /* 16-bit characters, or two bytes each; both readings end */
    uint8_t b[256] = {}; for (size_t i = 0; i < s.size(); ++i) { if (two) { b[2 * i] = (uint8_t)s[i]; b[2 * i + 1] = rnd(30) ? 0 : 1; } else b[i] = (uint8_t)s[i]; }
    for (auto &m : memory) memcpy(m + at, b, 240);
}
static void text() {
    /* s: a string, S: also null, t: the start of the other one, d: a place, D: also null, n: a count, z: its size, c: a character, b: a base, e: where the end goes; the result: p: a pointer */
    static const struct { const char *name, *takes; char gives; } all[] = {
        {"isalnum", "c", 'v'}, {"isalpha", "c", 'v'}, {"iscntrl", "c", 'v'}, {"isdigit", "c", 'v'}, {"islower", "c", 'v'}, {"isprint", "c", 'v'}, {"ispunct", "c", 'v'}, {"isspace", "c", 'v'},
        {"isupper", "c", 'v'}, {"isxdigit", "c", 'v'}, {"tolower", "c", 'v'}, {"toupper", "c", 'v'}, {"strcmp", "st", 'v'}, {"strncmp", "stn", 'v'}, {"strcoll", "st", 'v'}, {"strcpy", "ds", 'p'},
        {"strncpy", "dsn", 'p'}, {"strncat", "dsn", 'p'}, {"strcspn", "st", 'v'}, {"strpbrk", "st", 'p'}, {"strchr", "sc", 'p'}, {"strrchr", "sc", 'p'}, {"strstr", "st", 'p'}, {"strlen", "s", 'v'},
        {"strcpy_s", "DzS", 'v'}, {"strncpy_s", "DzSn", 'v'}, {"wcslen", "s", 'v'}, {"wcsnlen", "sn", 'v'}, {"wcsncmp", "stn", 'v'}, {"wcsrchr", "sc", 'p'}, {"wcsstr", "st", 'p'},
        {"wcsncpy_s", "DzSn", 'v'}, {"lstrlenA", "S", 'v'}, {"lstrlenW", "S", 'v'}, {"atoi", "s", 'v'}, {"strtol", "seb", 'v'}, {"strtoul", "seb", 'v'}, {"wcstoull", "seb", 'v'}};
    size_t n = 0, m = 0; auto a = c_gcrt::entries(&n); auto b = gcrt::entries(&m); SAME(n == m);
    for (size_t i = 0; i < n; ++i) { what = a[i].name; auto r = gcrt::lookup(a[i].name); SAME(r && !strcmp(r->name, a[i].name) && (int)r->shape == (int)a[i].shape); SAME(c_gcrt::lookup(b[i].name)); }
    for (const char *x : {"fgetc", "getc", "fread_s", "__acrt_iob_func", "__stdio_common_vfprintf", "_lock_file"}) { what = x; SAME(function(0, x) && function(1, x)); }
    for (const char *x : {"", "strto", "strtof", "malloc", "fopen"}) { what = x; SAME(!function(0, x) && !function(1, x)); }
    for (step = 0; step < 600000; ++step) {
        const auto &f = all[rnd(sizeof all / sizeof *all)]; what = f.name; const bool number = strstr(f.takes, "eb") || !strcmp(f.name, "atoi");
        put_string(0, number); put_string(256, false); put_string(512, false); if (!rnd(3)) for (auto &x : memory) memcpy(x + 256, x, 256);
        u64 v[2][6] = {}; int i = 0; const bool from_itself = rnd(8) != 0; const uint32_t inside = 2 * rnd(4);
        for (const char *t = f.takes; *t; ++t, ++i) {
            const uint32_t none = rnd(40); u64 x = 0; int at = -1;
            switch (*t) {
            case 's': at = 0; break; case 'S': at = none ? 0 : -1; break; case 't': at = 256 + (from_itself ? 0 : inside); break; case 'd': at = 512; break; case 'D': at = none ? 512 : -1; break;
            case 'n': x = rnd(12) ? rnd(16) : rnd(3) ? 100 : f.takes[0] == 'D' ? ~0ull : 60; break; case 'z': x = rnd(30) ? 1 + rnd(20) : rnd(2) ? 0 : 200; break;
            case 'c': x = rnd(3) ? (uint32_t)(int)(rnd(258) - 1) : rnd(4) ? "abAB019 "[rnd(8)] : wide(); if (f.gives == 'v' && x != (uint32_t)-1 && x > 0xffffffff) x &= 0xffff; break;
            case 'e': at = none > 10 ? 1000 : -1; break; case 'b': { static const int bases[] = {0, 10, 16, 8, 2, 36, 1, 37, -1, 7}; x = (u64)(int64_t)bases[rnd(rnd(4) ? 4 : 10)]; break; }
            }
            for (int k = 0; k < 2; ++k) v[k][i] = at < 0 ? x : P(memory[k] + at);
        }
        u64 r[2]; for (int k = 0; k < 2; ++k) { r[k] = function(k, f.name)(v[k][0], v[k][1], v[k][2], v[k][3], v[k][4], v[k][5]); if (f.gives == 'p' && r[k]) r[k] -= P(memory[k]); }
        SAME(r[0] == r[1]); u64 e[2]; for (int k = 0; k < 2; ++k) { memcpy(&e[k], memory[k] + 1000, 8); if (e[k]) e[k] -= P(memory[k]); memset(memory[k] + 1000, 0, 8); }
        SAME(e[0] == e[1]); if (strstr(f.takes, "Dz") && r[0]) SAME(!memcmp(memory[0] + 512, memory[1] + 512, 1)); else SAME(!memcmp(memory[0], memory[1], 1000));
        if (r[0]) ++seen[std::string("result of ") + f.name]; TOLD();
    }
    for (const auto &f : all) MANY((std::string("result of ") + f.name).c_str(), 200);
    /* numbers with a point, and the host's own errno */
    for (step = 0; step < 60000; ++step) {
        static const char *const some[] = {"1.5", "-0", "1e400", "-1e400", "1e-400", "inf", "-Infinity", "nan", "nan(1)", "0x1.8p3", "0x", ".", "1e", "1e+", " 7.25x", "4.9e-324", "2.4703282292062328e-324", "3.4028236e38"};
        char s[80]; if (rnd(3)) std::snprintf(s, sizeof s, rnd(2) ? "%.17g" : "%.9e", ldexp((double)(int64_t)wide(), (int)rnd(1200) - 640)); else std::strcpy(s, some[rnd(18)]); what = s;
        char *a_end = nullptr, *b_end = nullptr; errno = 77; typedef double (*D)(u64, u64);
        const double x = ((D)function(0, "strtod"))(P(s), P(&a_end)), y = ((D)function(1, "strtod"))(P(s), P(&b_end));
        SAME(!memcmp(&x, &y, 8) && a_end == b_end && errno == 77); if (err(0)) ++seen["out of range"]; TOLD();
    }
    MANY("out of range", 1000);
}

/* ---- sums, memory, what the runtime keeps */
static void state() {
    auto both = [](const char *name, u64 a = 0, u64 b = 0, u64 c = 0) { what = name; u64 x = function(0, name)(a, b, c, 0, 0, 0), y = function(1, name)(a, b, c, 0, 0, 0); SAME(x == y); TOLD(); return x; };
    static const u64 edges[] = {0, 1, 2, ~0ull, 0x7fffffff, 0x80000000, 0xffffffff, 0x7fffffffffffffff, 0x8000000000000000, 3, 0xfffffffd};
    auto any = [] { return rnd(3) ? wide() >> rnd(64) : edges[rnd(11)]; };
    for (step = 0; step < 200000; ++step) {
        for (const char *f : {"abs", "labs", "llabs", "_byteswap_uint64", "_byteswap_ulong", "_byteswap_ushort"}) both(f, any());
        if (both("MulDiv", any(), any(), any()) != 0xffffffff) ++seen["MulDiv"];
        if (!rnd(50)) both("srand", any()); both("rand");
    }
    MANY("MulDiv", 50000);
    for (int e = -5; e < 200; ++e) {
        step = e; what = "errors"; SAME(c_gcrt::ucrt_errno(e) == gcrt::ucrt_errno(e) || e < 0);
        SAME(!strcmp((char *)function(0, "strerror")((u64)(int64_t)e, 0, 0, 0, 0, 0), (char *)function(1, "strerror")((u64)(int64_t)e, 0, 0, 0, 0, 0)));
        for (u64 size : {0, 1, 5, 100}) { char a[100], b[100]; memset(a, 7, 100); memset(b, 7, 100); SAME(function(0, "strerror_s")(P(a), size, (u64)(int64_t)e, 0, 0, 0) == function(1, "strerror_s")(P(b), size, (u64)(int64_t)e, 0, 0, 0)); SAME(!memcmp(a, b, 100)); TOLD(); }
    }
    for (step = 0; step < 3000; ++step) {
        both("_set_new_mode", rnd(3)); static const int locales[] = {0, 1, 2, -1, 3, 1, 2}; both("_configthreadlocale", (u64)(int64_t)locales[rnd(7)]);
        both("_set_fmode", rnd(9) ? rnd(2) ? 0x4000 : 0x8000 : rnd(3));
        what = "setlocale"; static const char *const names[] = {"C", "", "fr", "C.UTF-8"}; const u64 name = rnd(3) ? P(names[rnd(4)]) : 0, category = (u64)(int64_t)((int)rnd(9) - 1);
        const char *x = (char *)function(0, "setlocale")(category, name, 0, 0, 0, 0), *y = (char *)function(1, "setlocale")(category, name, 0, 0, 0, 0); SAME(!x == !y && (!x || !strcmp(x, y))); TOLD();
    }
    function(0, "_set_fmode")(0x4000, 0, 0, 0, 0, 0); function(1, "_set_fmode")(0x4000, 0, 0, 0, 0, 0);
    what = "localeconv"; struct Lconv { const char *t[10]; char n[8]; const char16_t *w[8]; }; auto x = (Lconv *)function(0, "localeconv")(0, 0, 0, 0, 0, 0), y = (Lconv *)function(1, "localeconv")(0, 0, 0, 0, 0, 0);
    for (int i = 0; i < 10; ++i) SAME(!strcmp(x->t[i], y->t[i])); SAME(!memcmp(x->n, y->n, 8)); for (int i = 0; i < 8; ++i) SAME(gcrt::wlen(x->w[i]) == gcrt::wlen(y->w[i]) && x->w[i][0] == y->w[i][0]);
    SAME(both("_get_heap_handle")); what = "commit mode"; SAME(*(int *)function(1, "__p__commode")(0, 0, 0, 0, 0, 0) == 0); SAME((int *)function(1, "_errno")(0, 0, 0, 0, 0, 0) == gcrt::guest_errno());
    /* memory: from ours, given back to ours */
    what = "memory"; Call allocate = function(1, "_aligned_malloc"), give_back = function(1, "_aligned_free");
    for (step = 0; step < 4000; ++step) {
        u64 align = 1ull << rnd(13); uint8_t *p = (uint8_t *)allocate(rnd(5000), align, 0, 0, 0, 0); SAME(p && !(P(p) & (align - 1))); give_back(P(p), 0, 0, 0, 0, 0);
        uint8_t *q = (uint8_t *)function(1, "calloc")(1 + rnd(50), 8, 0, 0, 0, 0); SAME(q && !q[0] && !q[7]); q[7] = 9; q = (uint8_t *)function(1, "realloc")(P(q), 3000, 0, 0, 0, 0); SAME(q && q[7] == 9); function(1, "LocalFree")(P(q), 0, 0, 0, 0, 0);
        both("_aligned_malloc", 5, rnd(2) ? 0 : 3 + 4 * rnd(9));
    }
    /* the processor's rules; ours are back before anything else runs */
    what = "_controlfp_s"; const uint32_t before = fgo_host_mxcsr_get(); Call f[2] = {function(0, "_controlfp_s"), function(1, "_controlfp_s")};
    for (step = 0; step < 200000; ++step) {
        static const uint32_t masks[] = {0x8001f, 0x300, 0x3000000, 0x30000, 0x40000, 0x30b031f, ~0u, 0x20, 0}; const uint32_t start = 0x1f80 | (rnd(4) << 13) | (rnd(2) << 15) | (rnd(2) << 6) | rnd(64);
        const u64 mask = masks[rnd(9)] | (rnd(4) ? 0 : masks[rnd(9)]), value = (wide() & ~0x8001full) | 0x8001f; uint32_t word[2] = {5, 5}, left[2]; u64 r[2]; const bool none = !rnd(20);
        for (int k = 0; k < 2; ++k) { fgo_host_mxcsr_set(start); r[k] = f[k](none ? 0 : P(&word[k]), value, mask, 0, 0, 0); left[k] = fgo_host_mxcsr_get(); fgo_host_mxcsr_set(before); }
        SAME(r[0] == r[1]); SAME(word[0] == word[1]); SAME(left[0] == left[1]); if (left[0] != start) ++seen["rules changed"]; TOLD();
        /* exceptions let through: only the word is read, nothing is computed with them */
        const uint32_t open = rnd(32); for (int k = 0; k < 2; ++k) { fgo_host_mxcsr_set(before); f[k](P(&word[k]), open, 0x1f, 0, 0, 0); left[k] = fgo_host_mxcsr_get(); fgo_host_mxcsr_set(before); } SAME(word[0] == word[1]); SAME(left[0] == left[1]); TOLD();
    }
    MANY("rules changed", 50000); MANY("wrong arguments", 1000);
}

/* ---- dates */
static void dates() {
    static const long long edges[] = {0, 86399, 951782400, 1711846799, 1711846800, 1729990799, 1729990800, 32535244799ll, 32535244800ll, -1, 4102444800ll};
    int a[9], b[9]; Call f[2];
#ifdef _WIN32
    _putenv("TZ=CET-1CEST"); _tzset(); /* a place with a summer time */
#else
    setenv("TZ", "CET-1CEST", 1); tzset();
#endif
    for (step = 0; step < 60000; ++step) {
        const long long t = rnd(4) ? (long long)(wide() % 32535244800ull) : edges[rnd(11)]; const u64 at = rnd(50) ? P(&t) : 0;
        for (const char *name : {"_localtime64_s", "_gmtime64_s"}) { what = name; memset(a, 1, 36); memset(b, 1, 36); const bool none = !rnd(60); SAME(function(0, name)(none ? 0 : P(a), at, 0, 0, 0, 0) == function(1, name)(none ? 0 : P(b), at, 0, 0, 0, 0)); SAME(!memcmp(a, b, 36)); TOLD(); }
        for (const char *name : {"_localtime64", "_gmtime64"}) { what = name; int *x = (int *)function(0, name)(at, 0, 0, 0, 0, 0), *y = (int *)function(1, name)(at, 0, 0, 0, 0, 0); SAME(!x == !y && (!x || !memcmp(x, y, 36))); TOLD(); if (x) { memcpy(a, x, 36); ++seen["dates"]; } }
        what = "_mktime64"; for (int i = 0; i < 6; ++i) if (!rnd(6)) a[i] += (int)rnd(80) - 40; a[8] = (int)rnd(4) - 1; memcpy(b, a, 36);
        f[0] = function(0, what.c_str()); f[1] = function(1, what.c_str()); const bool none = !rnd(60); const u64 x = f[0](none ? 0 : P(a), 0, 0, 0, 0, 0), y = f[1](none ? 0 : P(b), 0, 0, 0, 0, 0); SAME(x == y); SAME(!memcmp(a, b, 36)); if (x != ~0ull) ++seen["times"]; TOLD();
    }
    MANY("dates", 80000); MANY("times", 40000); what = "strftime";
    for (step = 0; step < 100000; ++step) {
        const long long t = (long long)(wide() % 32535244800ull); function(1, "_gmtime64_s")(P(a), P(&t), 0, 0, 0, 0); const bool odd = !rnd(4); if (odd) { a[6] = (int)rnd(12) - 2; a[4] = (int)rnd(16) - 2; a[2] = (int)rnd(40) - 5; }
        std::string format; for (uint32_t n = rnd(6); n-- > 0;) { const char *s = odd ? "aAbBhcxXdHIjmMpSwyY%nt" : "aAbBhcxXdHIjmMpSwyY%ntCDeFgGrRTuUVWzZ"; format += rnd(5) ? "%" : "- "; if (format.back() == '%') { if (!rnd(4)) { format += "#"; } format += rnd(200) ? s[rnd((uint32_t)strlen(s))] : 'Q'; } }
        if (!rnd(200)) format += rnd(2) ? "%" : "%#"; what = "strftime " + format;
        char x[400], y[400]; memset(x, 7, 400); memset(y, 7, 400); const u64 size = rnd(5) ? 400 : rnd(30); const bool none = !rnd(100);
        SAME(function(0, "strftime")(P(x), size, P(format.c_str()), none ? 0 : P(a), 0, 0) == function(1, "strftime")(P(y), size, P(format.c_str()), none ? 0 : P(a), 0, 0)); SAME(!memcmp(x, y, 400)); if (x[0] != 7 && x[0]) ++seen["texts"]; TOLD();
    }
    MANY("texts", 60000); what = "now"; u64 x = 0, y = 0; const u64 p = function(0, "_time64")(P(&x), 0, 0, 0, 0, 0), q = function(1, "_time64")(P(&y), 0, 0, 0, 0, 0); SAME(p == x && q == y && q - p < 3);
    typedef double (*D)(u64, u64); SAME(((D)function(0, "_difftime64"))(5, 9) == ((D)function(1, "_difftime64"))(5, 9)); Call clock = function(1, "clock"); const u64 one = clock(0, 0, 0, 0, 0, 0); std::this_thread::sleep_for(std::chrono::milliseconds(60)); const u64 later = clock(0, 0, 0, 0, 0, 0) - one; SAME(later >= 55 && later < 5000);
}

/* ---- printf */
static double number() {
    static const double some[] = {0.0, -0.0, 1.0, 0.5, 1.5, 2.5, 9.5, 95.0, 0.95, 0.125, 9.995, 1e22, 1e23, 5e-324, 1e-310, 1.7976931348623157e308, 2.2250738585072014e-308, 999999.5, 0.0001, 0.00001};
    double d; const u64 bits = wide();
    switch (rnd(8)) {
    case 0: return some[rnd(20)]; case 1: std::memcpy(&d, &bits, 8); return d;
    case 2: case 3: return (rnd(2) ? 1 : -1) * ldexp((double)rnd(1u << rnd(24)), -(int)rnd(14)); /* often just between two */
    case 4: return (double)rnd(100000) / 100; case 5: return ((double)rnd(2000) * 5) * std::pow(10, (int)rnd(20)); /* the same, above the point */
    case 6: { static const u64 special[] = {0x7ff0000000000000, 0xfff0000000000000, 0xfff8000000000000, 0x7ff8000000000000, 0x7ff0000000000001, 0xfff0000000000001, 0xfff8000000000001}; std::memcpy(&d, &special[rnd(7)], 8); return d; }
    default: return ldexp((double)(int64_t)bits, (int)rnd(200) - 160);
    }
}
static u64 slots[64]; static int used;
static std::string random_format() {
    static const char16_t w[2][8] = {u"wide", u"\u0142x"}; alignas(8) static const char s[2][16] = {"some text", ""}; /* each ends for both readings */
    static struct Counted { uint16_t length, most; uint32_t zero; const void *text; } counted[2] = {{8, 8, 0, w[0]}, {4, 4, 0, nullptr}};
    std::string f; used = 0;
    for (uint32_t n = 1 + rnd(5); n-- > 0;) {
        if (!rnd(3)) f += rnd(6) ? "x=" : "%%"; if (!rnd(60)) { f += "%5.2%"; continue; }
        f += "%"; while (!rnd(3)) f += "-+ #0"[rnd(5)];
        if (!rnd(3)) { if (rnd(5)) f += std::to_string(rnd(30)); else { f += "*"; slots[used++] = (u64)(int64_t)((int)rnd(30) - 10) & 0xffffffff; } }
        if (!rnd(2)) { f += "."; if (rnd(8)) f += rnd(20) ? std::to_string(rnd(20)) : std::to_string(rnd(400)); else if (rnd(2)) { f += "*"; slots[used++] = (u64)(int64_t)((int)rnd(12) - 3) & 0xffffffff; } }
        static const char *const lengths[] = {"h", "hh", "l", "ll", "L", "w", "j", "z", "t", "I", "I64", "I32"}; const char kind = "diuoxXpeEfFgGaAcCsSZ"[rnd(20)]; std::string l = rnd(3) ? "" : lengths[rnd(12)]; if (kind == 'Z' && l == "hh") l = "h"; f += l;
        if (!rnd(400)) { f += "nqk"[rnd(3)]; slots[used++] = 0; continue; } if (!rnd(400)) return f;
        f += kind;
        if (strchr("eEfFgGaA", kind)) { const double d = number(); std::memcpy(&slots[used++], &d, 8); if (kind == 'F') return f; /* it takes none with option 8 */ }
        else if (kind == 's' || kind == 'S') slots[used++] = rnd(12) ? rnd(2) ? P(w[!rnd(9)]) : P(s[!rnd(9)]) : 0;
        else if (kind == 'Z') slots[used++] = rnd(12) ? P(&counted[!rnd(5)]) : 0;
        else if (kind == 'c' || kind == 'C') slots[used++] = rnd(9) ? 32 + rnd(90) : rnd(400);
        else slots[used++] = rnd(3) ? wide() >> rnd(64) : (u64)(int64_t)((int)rnd(9) - 4);
    }
    return f;
}
struct Text { std::string all; };
static void collect(void *u, const void *p, size_t n) { ((Text *)u)->all.append((const char *)p, n); }
static void formats() {
    static const unsigned long long options[] = {0, 1, 2, 4, 6, 8, 0x10, 0x20, 0x26, 5, 0x18, 0x3e};
    static uint8_t a[4096], b[4096]; u64 before[64];
    for (step = 0; step < 300000; ++step) {
        const std::string f = random_format(); const std::u16string g(f.begin(), f.end()); const bool w = rnd(2); std::memcpy(before, slots, sizeof slots); const unsigned long long o = options[rnd(12)]; what = f + " options " + std::to_string(o);
        for (int i = 0; i < used; ++i) { char h[24]; std::snprintf(h, sizeof h, " %llx", slots[i]); what += h; }
        const u64 text = !rnd(300) ? 0 : w ? P(g.c_str()) : P(f.c_str()); const char *name = w ? rnd(2) ? "__stdio_common_vswprintf" : "__stdio_common_vswprintf_s" : rnd(2) ? "__stdio_common_vsprintf" : "__stdio_common_vsprintf_s";
        const u64 size = rnd(3) ? 2000 : rnd(60); const bool none = !rnd(12); if (none && text && size && !rnd(2)) continue; std::memset(a, 7, 4096); std::memset(b, 7, 4096);
        const u64 x = function(0, name)(o, none ? 0 : P(a), size, text, 0, P(slots)), y = function(1, name)(o, none ? 0 : P(b), size, text, 0, P(slots));
        if (x != y || std::memcmp(a, b, 4096)) { if (w) std::fprintf(stderr, "wide\n"); else std::fprintf(stderr, "C++ %d %.300s\nRust %d %.300s\n", (int)x, a, (int)y, b); }
        SAME(x == y); SAME(!std::memcmp(a, b, 4096)); if ((int)x > 0) ++seen["good"]; else if (told[0].empty()) ++seen["cut"]; if (err(0) == 42) ++seen["no narrow character"]; TOLD();
        if (text && !rnd(4)) {
            Text p, q; c_gcrt::Sink s{collect, &p, 3, !rnd(20)}; gcrt::Sink t{collect, &q, 3, s.failed};
            SAME((w ? c_gcrt::format_wide(o, g.c_str(), P(slots), s) : c_gcrt::format(o, f.c_str(), P(slots), s)) == (w ? gcrt::format_wide(o, g.c_str(), P(slots), t) : gcrt::format(o, f.c_str(), P(slots), t))); SAME(p.all == q.all && s.written == t.written); TOLD();
        }
    }
    MANY("good", 100000); MANY("cut", 10000); MANY("no narrow character", 1000); MANY("wrong arguments", 2000);
}

/* ---- scanf */
static void scans() {
    static uint64_t places[2][32]; static const char *const words[] = {"12", "-7", "+3", "0x1F", "077", "0x", "abc", "3.5", "-2e3", "1e", ".5", "inf", "nan", "%", "]", "a-c", "99999999999999999999", " ", "\t\n", "=", "x", "\xe9"};
    for (step = 0; step < 500000; ++step) {
        std::string in, f; int at = 0; u64 v[2][32]; const bool secure = rnd(2);
        for (uint32_t n = rnd(6); n-- > 0;) { in += words[rnd(22)]; if (rnd(2)) in += " "; }
        for (uint32_t n = 1 + rnd(5); n-- > 0;) {
            if (!rnd(5)) { f += rnd(3) ? " " : words[rnd(13)]; continue; } /* no lone "%" */ if (!rnd(60)) { f += "%%"; continue; }
            f += "%"; const bool kept = rnd(6); if (!kept) f += "*"; const uint32_t width = rnd(3) ? 0 : 1 + rnd(9); if (width) f += std::to_string(width);
            static const char *const sets[] = {"[a-z]", "[^=]", "[]a]", "[^]x]", "[0-9.]", "[a-]", "[z-a]"}, *const lengths[] = {"h", "hh", "l", "ll", "I64", "I32", "I", "z", "L"};
            const uint32_t kind = rnd(14); if (kind < 11 && kind != 10 && !rnd(3)) f += lengths[rnd(9)];
            if (kind < 6) f += "diuoxX"[kind]; else if (kind < 9) f += "feg"[kind - 6]; else if (kind == 9) f += "n"; else if (kind == 10) f += "c"; else if (kind == 11) f += "s"; else f += sets[rnd(7)];
            if (kept) { for (int k = 0; k < 2; ++k) v[k][at] = P(&places[k][2 * at]); ++at; if (secure && kind >= 10) { const uint32_t size = 1 + rnd(14); v[0][at] = v[1][at] = size; ++at; } }
            if (!rnd(300)) { f += rnd(2) ? "%" : "%[a"; break; } if (!rnd(300)) { f += "%q"; }
        }
        /* without a size the longest input must fit in its place */
        if (!secure && in.size() > 15) in.resize(15); for (int i = at; i < 32; ++i) v[0][i] = v[1][i] = P(places); /* never read */
        std::memset(places, 7, sizeof places); const size_t count = rnd(4) ? ~(size_t)0 : rnd(20); what = "'" + in + "' with '" + f + "'";
        const int x = c_gcrt::scan_string(secure, in.c_str(), count, f.c_str(), P(v[0])), y = gcrt::scan_string(secure, in.c_str(), count, f.c_str(), P(v[1]));
        if (x != y || std::memcmp(places[0], places[1], sizeof places[0])) { std::fprintf(stderr, "C++ %d, Rust %d\n", x, y); for (int i = 0; i < 32; ++i) if (places[0][i] != places[1][i]) std::fprintf(stderr, "place %d: %llx %llx\n", i, (u64)places[0][i], (u64)places[1][i]); }
        SAME(x == y); SAME(!std::memcmp(places[0], places[1], sizeof places[0])); if (x > 0) ++seen["read"]; if (x < 0) ++seen["over"]; if (err(0) == 12) ++seen["no room"]; TOLD();
    }
    MANY("read", 100000); MANY("over", 10000); MANY("no room", 1000); what = "null"; for (int i = 0; i < 2; ++i) SAME(function(0, "__stdio_common_vsscanf")(0, i ? P("1") : 0, ~0ull, i ? 0 : P("1"), 0, 0) == function(1, "__stdio_common_vsscanf")(0, i ? P("1") : 0, ~0ull, i ? 0 : P("1"), 0, 0)); TOLD();
}

/* ---- dynamic_cast: random tables as Microsoft's compiler writes them, in a block that is its own program */
static void types() {
    static struct Program {
        struct { u64 table, spare; char name[16]; } type[6]; struct { int32_t type; uint32_t contained; int32_t place[3]; uint32_t attributes; int32_t hierarchy; } base[24]; int32_t bases[48];
        struct { uint32_t signature, attributes, count; int32_t bases; } hierarchy[8]; struct { uint32_t signature, offset, constructor; int32_t type, hierarchy, self; } locator;
        u64 locator_at, table[2]; int32_t virtual_table[8]; u64 object[16];
    } p; const auto at = [](const void *x) { return (int32_t)(P(x) - P(&p)); };
    Call cast[2] = {function(0, "__RTDynamicCast"), function(1, "__RTDynamicCast")}, type[2] = {function(0, "__RTtypeid"), function(1, "__RTtypeid")};
    for (step = 0; step < 1500000; ++step) {
        const uint32_t kinds = 2 + rnd(4), count = 1 + rnd(8); const uint32_t mode = rnd(4); /* one line, several, virtual */
        for (int i = 0; i < 6; ++i) std::snprintf(p.type[i].name, 16, ".?AV%c@@", "ABCDEF"[rnd(12) ? i : 0]);
        for (int i = 0; i < 24; ++i) { auto &b = p.base[i]; b.type = at(&p.type[rnd(kinds)]); b.contained = rnd(3) ? rnd(3) : rnd(8); b.place[0] = 8 * (int32_t)rnd(3); b.place[1] = mode > 1 && !rnd(3) ? 24 : -1; b.place[2] = 4 * (int32_t)rnd(4); b.attributes = (rnd(4) ? 0 : rnd(8)) | (rnd(2) ? 0x40 : 0); b.hierarchy = at(&p.hierarchy[rnd(8)]); }
        for (auto &b : p.bases) b = at(&p.base[rnd(24)]);
        for (auto &h : p.hierarchy) { h.attributes = mode == 0 ? 0 : mode == 1 ? 1 : 3; h.count = count; h.bases = at(&p.bases[rnd(32)]); }
        for (auto &v : p.virtual_table) v = 8 * (int32_t)rnd(3);
        const uint32_t offset = 8 * rnd(2); p.locator = {1, offset, rnd(9) ? 0 : 4u, at(&p.type[rnd(kinds)]), at(&p.hierarchy[0]), at(&p.locator)};
        /* the object is in the middle; what a virtual base is found with, three places after its start, is never its own table */
        for (auto &o : p.object) o = P(p.virtual_table); p.locator_at = P(&p.locator); u64 *in = &p.object[6]; in[0] = P(&p.table[0]); in[-1] = (u64)(8 * rnd(2)) << 32; /* what a constructor left before it */
        what = "cast"; const u64 delta = rnd(5) ? 0 : 8, from = P(&p.type[rnd(kinds)]), to = P(&p.type[rnd(kinds)]), reference = rnd(9) ? 0 : 1, object = rnd(500) ? P(in) : 0;
        const u64 x = cast[0](object, delta, from, to, reference, 0), y = cast[1](object, delta, from, to, reference, 0); SAME(x == y); if (x) { static const char *const n[] = {"one line", "several", "virtual", "virtual"}; ++seen[n[mode]]; } SAME(type[0](object, 0, 0, 0, 0, 0) == type[1](object, 0, 0, 0, 0, 0)); TOLD();
    }
    MANY("one line", 20000); MANY("several", 20000); MANY("virtual", 40000); MANY("raised", 1000);
    static const char *const names[] = {".?AVa@@", ".?AUab@c@@", ".?ATu@x@yy@@", ".?AW4kind@n@@", ".?AW5k@@", ".?AV?$t@H@@", ".?AV@@", ".H", ".?AVa", ".?AVa@b", ".?AVn$x@@", ".?AXa@@", "", ".?AVa@b@?A0x12@@"};
    struct Info { u64 plain; char name[32]; } a, b;
    for (step = 0; step < 14; ++step) for (int j = 0; j < 14; ++j) {
        what = names[step]; a.plain = b.plain = 0; std::strcpy(a.name, names[step]); std::strcpy(b.name, names[step]); const char *x = (char *)function(0, "__std_type_info_name")(P(&a), 0, 0, 0, 0, 0), *y = (char *)function(1, "__std_type_info_name")(P(&b), 0, 0, 0, 0, 0);
        SAME(!x == !y && (!x || !std::strcmp(x, y))); SAME(b.plain == P(y) && (!y || P(y) == function(1, "__std_type_info_name")(P(&b), 0, 0, 0, 0, 0))); TOLD(); if (x) ++seen["names"];
        if (!*names[step] || !*names[j]) continue; std::strcpy(b.name, names[j]); SAME(function(0, "__std_type_info_compare")(P(&a), P(&b), 0, 0, 0, 0) == function(1, "__std_type_info_compare")(P(&a), P(&b), 0, 0, 0, 0)); SAME(!function(1, "__std_type_info_compare")(P(&a), P(&a), 0, 0, 0, 0));
    }
    MANY("names", 60);
}

/* ---- files: over descriptors of this test, one for each version, that fail at the same moments */
static struct Disk { std::string all; long long at; uint64_t luck; uint32_t trouble; uint64_t calls; bool open; } disks[2];
static uint32_t chance(Disk &d) { d.luck ^= d.luck << 13; d.luck ^= d.luck >> 7; d.luck ^= d.luck << 17; return d.trouble ? (uint32_t)(d.luck >> 20) % d.trouble : 99; }
static void note(Disk &d, u64 kind, u64 v) { d.calls = d.calls * 1000003 + kind * 7919 + v; }
static long long disk_read(intptr_t i, void *to, size_t n) {
    Disk &d = disks[i]; note(d, 1, n); const uint32_t c = chance(d); if (c == 0) { errno = EIO; ++seen["failed"]; return -1; } if (c == 1 && n > 1) n = 1 + n / 3;
    const size_t left = d.at < (long long)d.all.size() ? d.all.size() - (size_t)d.at : 0; if (n > left) n = left; std::memcpy(to, d.all.data() + d.at, n); d.at += (long long)n; return (long long)n;
}
static long long disk_write(intptr_t i, const void *from, size_t n) {
    Disk &d = disks[i]; note(d, 2, n); const uint32_t c = chance(d); if (c == 0) { errno = ENOSPC; ++seen["failed"]; return -1; } if (c == 1) { n /= 2; ++seen["short"]; }
    if (d.all.size() < (size_t)d.at + n) d.all.resize((size_t)d.at + n); std::memcpy(&d.all[0] + d.at, from, n); d.at += (long long)n; return (long long)n;
}
static long long disk_seek(intptr_t i, long long o, int from) {
    Disk &d = disks[i]; note(d, 3, (u64)o * 3 + (u64)from); if (chance(d) == 0) { errno = ESPIPE; ++seen["failed"]; return -1; }
    const long long to = o + (from == 0 ? 0 : from == 1 ? d.at : (long long)d.all.size()); if (to < 0) { errno = EINVAL; return -1; } return d.at = to;
}
static int disk_close(intptr_t i) { Disk &d = disks[i]; d.open = false; note(d, 4, 0); if (chance(d) == 0) { errno = EIO; return -1; } return 0; }
struct Front { char *next, *base; int count, flags, file, character, size; };
static void streams() {
    static const c_gstdio::Os os0 = {disk_read, disk_write, disk_seek, disk_close}; static const gstdio::Os os1 = {disk_read, disk_write, disk_seek, disk_close};
    static const char *const modes[] = {"r", "rb", "rt", "w", "wb", "a", "ab", "r+", "r+b", "w+", "w+b", "a+", "a+b", "rbc", "wtS", "rb,ccs=UTF-8"}; static char a[20000], b[20000], own[2][600];
    for (step = 0; step < 30000; ++step) {
        std::string text; const uint32_t length = rnd(3) ? rnd(300) : rnd(4) ? 4000 + rnd(400) : rnd(14000), kind = rnd(4);
        while (text.size() < length) { const uint32_t r = rnd(40); if (r < 2 && kind != 1) text += kind == 3 && rnd(3) ? "\n" : "\r\n"; else if (r == 2 && kind == 2) text += "\r"; else if (r == 3 && !rnd(kind == 2 ? 60 : 900)) text += "\x1a"; else text += (char)(rnd(5) ? 'a' + r % 26 : rnd(256)); }
        if (length > 4000 && kind == 2) { text[4095] = '\r'; text[4096 % text.size()] = "\n\rx"[rnd(3)]; }
        const uint64_t luck = wide() | 1; const uint32_t trouble = rnd(3) ? 0 : 20 + rnd(60); for (auto &d : disks) d = {text, 0, luck, trouble, 0, true};
        const int normal = rnd(2) ? 0x4000 : 0x8000; for (int k = 0; k < 2; ++k) function(k, "_set_fmode")((u64)normal, 0, 0, 0, 0, 0);
        const char *mode = modes[rnd(16)]; void *s = c_gstdio::open(0, mode, os0), *t = gstdio::open(1, mode, os1); std::string log = mode; what = log; SAME(s && t && gstdio::is_stream(t)); const Front *x = (Front *)s, *y = (Front *)t; SAME(x->flags == y->flags);
        for (uint32_t n = 1 + rnd(25); n-- > 0;) {
            const uint32_t op = rnd(24), k = rnd(3) ? rnd(40) : rnd(3) ? 500 + rnd(40) : 4000 + rnd(9000); long long i = 0, j = 0; log += " " + std::to_string(op) + "/" + std::to_string(k); what = log; std::memset(a, 7, k + 40); std::memset(b, 7, k + 40);
            switch (op) {
            case 0: case 1: i = c_gstdio::fgetc(s); j = gstdio::fgetc(t); break;
            case 2: case 3: { const int c = rnd(5) ? "ab\n\r"[rnd(4)] : (int)rnd(400); i = c_gstdio::fputc(c, s); j = gstdio::fputc(c, t); break; }
            case 4: { const int c = rnd(9) ? 'Q' : -1; i = c_gstdio::ungetc(c, s); j = gstdio::ungetc(c, t); break; }
            case 5: case 6: case 7: { const size_t size = 1 + rnd(3); i = (long long)c_gstdio::fread(a, size, k / size, s); j = (long long)gstdio::fread(b, size, k / size, t); break; }
            case 8: { const size_t room = rnd(k + 20); i = (long long)c_gstdio::fread_s(a, room, 1, k, s); j = (long long)gstdio::fread_s(b, room, 1, k, t); break; }
            case 9: case 10: case 11: { const size_t from = rnd(3) ? 0 : rnd(40), size = 1 + rnd(3); const std::string w = (text + std::string(14000, 'w') + "\n").substr(from, k + 1); i = (long long)c_gstdio::fwrite(w.data(), size, k / size, s); j = (long long)gstdio::fwrite(w.data(), size, k / size, t); break; }
            case 12: i = c_gstdio::fgets(a, (int)k - 2, s) != nullptr; j = gstdio::fgets(b, (int)k - 2, t) != nullptr; break;
            case 13: i = c_gstdio::fputs("one\ntwo", s); j = gstdio::fputs("one\ntwo", t); break;
            case 14: case 15: case 16: { const int from = rnd(30) ? (int)rnd(3) : 5; const long long o = from == 0 ? k : (long long)rnd(60) - 40; i = c_gstdio::fseek(s, o, from); j = gstdio::fseek(t, o, from); break; }
            case 17: case 18: i = c_gstdio::ftell(s); j = gstdio::ftell(t); break;
            case 19: i = c_gstdio::fflush(s); j = gstdio::fflush(t); break;
            case 20: if (rnd(2)) { c_gstdio::rewind(s); gstdio::rewind(t); } else { c_gstdio::clearerr(s); gstdio::clearerr(t); } break;
            case 21: { static const int kinds[] = {0, 0x40, 4, 9}; const int m = kinds[rnd(rnd(9) ? 3 : 4)]; const size_t size = rnd(9) ? 2 + rnd(590) : rnd(2); const bool user = rnd(2); if (rnd(3)) break; i = c_gstdio::setvbuf(s, user ? own[0] : nullptr, m, size); j = gstdio::setvbuf(t, user ? own[1] : nullptr, m, size); break; }
            case 22: { char **p, **q; int *c, *d; char **base; c_gstdio::buffer_pointers(s, &base, &p, &c); gstdio::buffer_pointers(t, nullptr, &q, &d); SAME((void *)p == (void *)&x->next && (void *)q == (void *)&y->next); if (*c > 3) { const int by = 1 + (int)rnd(3); *p += by; *c -= by; *q += by; *d -= by; ++seen["moved by the game"]; } break; }
            default: { u64 v[3] = {k, P("text\n"), 5}; const char *how = rnd(9) ? "%5d %s%c\n" : "%q"; i = c_gstdio::vfprintf(0, s, how, P(v)); j = gstdio::vfprintf(0, t, how, P(v)); break; }
            }
            SAME(i == j); SAME(!std::memcmp(a, b, k + 40)); SAME(x->count == y->count && x->flags == y->flags && x->size == y->size && x->file + 1 == y->file); SAME(x->next - x->base == y->next - y->base);
            SAME(c_gstdio::feof(s) == gstdio::feof(t) && c_gstdio::ferror(s) == gstdio::ferror(t)); SAME(disks[0].calls == disks[1].calls && disks[0].at == disks[1].at); SAME(disks[0].all == disks[1].all); if (i > 0) ++seen["done"]; TOLD();
            long long p = 0, q = 0; if (!rnd(9)) { SAME(c_gstdio::fgetpos(s, &p) == gstdio::fgetpos(t, &q)); SAME(p == q); SAME(c_gstdio::fsetpos(s, &p) == gstdio::fsetpos(t, &q)); TOLD(); }
        }
        if (!rnd(4)) { SAME(c_gstdio::fflush(nullptr) == gstdio::fflush(nullptr)); }
        SAME(c_gstdio::fclose(s) == gstdio::fclose(t)); SAME(disks[0].all == disks[1].all && !disks[1].open && disks[0].calls == disks[1].calls); TOLD();
    }
    MANY("done", 100000); MANY("failed", 2000); MANY("short", 500); MANY("moved by the game", 2000); MANY("wrong arguments", 500);
    what = "wrong"; for (const char *m : {"", "q", "rz", "+"}) SAME(!c_gstdio::open(0, m, os0) && !gstdio::open(1, m, os1)); SAME(!gstdio::open(1, nullptr, os1)); char not_one[200] = {};
#define WRONG(call) do { what = #call; SAME((long long)c_gstdio::call == (long long)gstdio::call); TOLD(); } while (0)
    for (void *n : {(void *)nullptr, (void *)not_one}) {
        WRONG(fclose(n)); WRONG(fgetc(n)); WRONG(fputc(1, n)); WRONG(ungetc(1, n)); WRONG(fread(a, 1, 2, n)); WRONG(fread(a, 0, 2, n)); WRONG(fwrite(a, 1, 2, n)); WRONG(fseek(n, 0, 0)); WRONG(ftell(n)); WRONG(feof(n)); WRONG(ferror(n)); WRONG(setvbuf(n, nullptr, 4, 0)); WRONG(vfprintf(0, n, "", 0)); WRONG(is_stream(n));
        WRONG(fputs(nullptr, n)); WRONG(fgetpos(n, nullptr)); WRONG(fsetpos(n, nullptr)); if (n) WRONG(fflush(n)); c_gstdio::rewind(n); gstdio::rewind(n); c_gstdio::clearerr(n); gstdio::clearerr(n); c_gstdio::lock(n); gstdio::lock(n); c_gstdio::unlock(n); gstdio::unlock(n); c_gstdio::buffer_pointers(n, nullptr, nullptr, nullptr); gstdio::buffer_pointers(n, nullptr, nullptr, nullptr); TOLD();
        WRONG(fgets(nullptr, 3, n)); WRONG(fgets(a, 0, n));
    }
    what = "standard"; SAME(!gstdio::standard(3)); for (unsigned i = 0; i < 3; ++i) { const Front *x = (Front *)c_gstdio::standard(i), *y = (Front *)gstdio::standard(i); SAME(y == (Front *)gstdio::standard(i) && x->flags == y->flags && x->file == y->file && x->size == y->size && !x->base == !y->base && x->count == y->count); }
    { void *e = gstdio::standard(2); SAME(gstdio::fputs("standard error\n", e) == 0); const char *t = "again"; u64 v[1] = {P(t)}; SAME(gstdio::vfprintf(0, e, "%s\n", P(v)) == 6); }
    /* one stream under several threads: whole lines */
    what = "threads"; disks[1] = {"", 0, 1, 0, 0, true}; void *t = gstdio::open(1, "wb", os1); std::vector<std::thread> all;
    for (int i = 0; i < 6; ++i) all.emplace_back([t, i] { for (int n = 0; n < 4000; ++n) { gstdio::lock(t); for (int c = 0; c < 9; ++c) gstdio::fputc('a' + i, t); gstdio::fputc('\n', t); gstdio::unlock(t); if (!(n & 15)) gstdio::fputs("zzzzzzzzz\n", t); } });
    for (auto &x : all) x.join(); SAME(!gstdio::fclose(t)); SAME(disks[1].all.size() == 6 * (4000 + 250) * 10); for (size_t i = 0; i < disks[1].all.size(); ++i) SAME(i % 10 == 9 ? disks[1].all[i] == '\n' : disks[1].all[i] == disks[1].all[i - i % 10]);
}

int main(int argc, char **argv) {
    c_gcrt::set_hooks({on_invalid<0>, on_raise<0>}); gcrt::set_hooks({on_invalid<1>, on_raise<1>});
    static const struct { const char *name; void (*run)(); } parts[] = {{"text", text}, {"state", state}, {"time", dates}, {"format", formats}, {"scan", scans}, {"types", types}, {"streams", streams}};
    for (const auto &p : parts) if (argc < 2 || !std::strcmp(argv[1], p.name)) { part = p.name; seen.clear(); p.run(); std::printf("PASS: %s: C++ and Rust agree (", part); for (const auto &s : seen) if (s.first.find("result of")) std::printf("%s %ld, ", s.first.c_str(), s.second); std::printf("%d steps)\n", step); }
    return 0;
}
