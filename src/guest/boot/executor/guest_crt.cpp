/* Owned Microsoft C runtime subset for the translated image: see guest_crt.h. */
#include "guest_crt.h"
#include <atomic>
#include <cerrno>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>
#include "host_cpu.h"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sched.h>
#include <unistd.h>
#endif

namespace gcrt {
typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef int32_t i32; typedef int64_t i64;

static Hooks hooks;
void set_hooks(const Hooks &h) { hooks = h; }
static void invalid(const char *function, const char *detail) {
    if (hooks.invalid_parameter) hooks.invalid_parameter(function, detail);
}

/* ---------------------------------------------------------------- errno (UCRT numbering) */
enum {
    U_EPERM = 1, U_ENOENT = 2, U_ESRCH = 3, U_EINTR = 4, U_EIO = 5, U_ENXIO = 6, U_E2BIG = 7, U_ENOEXEC = 8, U_EBADF = 9,
    U_ECHILD = 10, U_EAGAIN = 11, U_ENOMEM = 12, U_EACCES = 13, U_EFAULT = 14, U_EBUSY = 16, U_EEXIST = 17, U_EXDEV = 18,
    U_ENODEV = 19, U_ENOTDIR = 20, U_EISDIR = 21, U_EINVAL = 22, U_ENFILE = 23, U_EMFILE = 24, U_ENOTTY = 25, U_EFBIG = 27,
    U_ENOSPC = 28, U_ESPIPE = 29, U_EROFS = 30, U_EMLINK = 31, U_EPIPE = 32, U_EDOM = 33, U_ERANGE = 34, U_EDEADLK = 36,
    U_ENAMETOOLONG = 38, U_ENOLCK = 39, U_ENOSYS = 40, U_ENOTEMPTY = 41, U_EILSEQ = 42, U_STRUNCATE = 80,
    U_ENOTSUP = 129, U_ETIMEDOUT = 138, U_EWOULDBLOCK = 140
};
static thread_local int t_errno;
int *guest_errno() { return &t_errno; }
static void set_errno(int e) { t_errno = e; }
int ucrt_errno(int e) {
#ifdef _WIN32
    return e;
#else
    switch (e) {
        case 0: return 0;
        case EPERM: return U_EPERM; case ENOENT: return U_ENOENT; case ESRCH: return U_ESRCH; case EINTR: return U_EINTR;
        case EIO: return U_EIO; case ENXIO: return U_ENXIO; case E2BIG: return U_E2BIG; case ENOEXEC: return U_ENOEXEC;
        case EBADF: return U_EBADF; case ECHILD: return U_ECHILD; case EAGAIN: return U_EAGAIN; case ENOMEM: return U_ENOMEM;
        case EACCES: return U_EACCES; case EFAULT: return U_EFAULT; case EBUSY: return U_EBUSY; case EEXIST: return U_EEXIST;
        case EXDEV: return U_EXDEV; case ENODEV: return U_ENODEV; case ENOTDIR: return U_ENOTDIR; case EISDIR: return U_EISDIR;
        case EINVAL: return U_EINVAL; case ENFILE: return U_ENFILE; case EMFILE: return U_EMFILE; case ENOTTY: return U_ENOTTY;
        case EFBIG: return U_EFBIG; case ENOSPC: return U_ENOSPC; case ESPIPE: return U_ESPIPE; case EROFS: return U_EROFS;
        case EMLINK: return U_EMLINK; case EPIPE: return U_EPIPE; case EDOM: return U_EDOM; case ERANGE: return U_ERANGE;
        case EDEADLK: return U_EDEADLK; case ENAMETOOLONG: return U_ENAMETOOLONG; case ENOLCK: return U_ENOLCK;
        case ENOSYS: return U_ENOSYS; case ENOTEMPTY: return U_ENOTEMPTY; case EILSEQ: return U_EILSEQ;
        case ENOTSUP: return U_ENOTSUP; case ETIMEDOUT: return U_ETIMEDOUT;
        default: return U_EINVAL;
    }
#endif
}

/* ---------------------------------------------------------------- helpers */
static inline const char *S(u64 p) { return (const char *)(uintptr_t)p; }
static inline char *SW(u64 p) { return (char *)(uintptr_t)p; }
static inline const char16_t *W(u64 p) { return (const char16_t *)(uintptr_t)p; }
static inline char16_t *WW(u64 p) { return (char16_t *)(uintptr_t)p; }
static inline u64 ret_int(int v) { return (u64)(u32)v; }       /* an int result: EAX, upper half undefined (zeroed) */
static inline u64 cmp_result(int c) { return c < 0 ? ~0ULL : c > 0 ? 1 : 0; } /* MS strcmp: RAX = -1 / 0 / +1 */
size_t wlen(const char16_t *s) { size_t n = 0; while (s[n]) ++n; return n; }
static double f64_of(u64 bits) { double d; memcpy(&d, &bits, 8); return d; }

/* ---------------------------------------------------------------- character classes, "C" locale (UCRT table) */
enum { C_UPPER = 0x1, C_LOWER = 0x2, C_DIGIT = 0x4, C_SPACE = 0x8, C_PUNCT = 0x10, C_CONTROL = 0x20, C_BLANK = 0x40, C_HEX = 0x80, C_ALPHA = 0x103 };
static const u16 CTYPE[128] = {
    0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x28,0x28,0x28,0x28,0x28,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,
    0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x20,0x48,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x10,
    0x84,0x84,0x84,0x84,0x84,0x84,0x84,0x84,0x84,0x84,0x10,0x10,0x10,0x10,0x10,0x10,0x10,0x81,0x81,0x81,0x81,0x81,0x81,0x1,
    0x1,0x1,0x1,0x1,0x1,0x1,0x1,0x1,0x1,0x1,0x1,0x1,0x1,0x1,0x1,0x1,0x1,0x1,0x1,0x10,0x10,0x10,0x10,0x10,
    0x10,0x82,0x82,0x82,0x82,0x82,0x82,0x2,0x2,0x2,0x2,0x2,0x2,0x2,0x2,0x2,0x2,0x2,0x2,0x2,0x2,0x2,0x2,0x2,
    0x2,0x2,0x2,0x10,0x10,0x10,0x10,0x20};
static inline int ctype_of(int c) { return c >= 0 && c < 128 ? CTYPE[c] : 0; } /* EOF, 128..255 and anything else: no class */
static u64 g_isalnum(u64 c) { return ret_int(ctype_of((int)c) & (C_ALPHA | C_DIGIT)); }
static u64 g_isalpha(u64 c) { return ret_int(ctype_of((int)c) & C_ALPHA); }
static u64 g_iscntrl(u64 c) { return ret_int(ctype_of((int)c) & C_CONTROL); }
static u64 g_isdigit(u64 c) { return ret_int(ctype_of((int)c) & C_DIGIT); }
static u64 g_islower(u64 c) { return ret_int(ctype_of((int)c) & C_LOWER); }
static u64 g_isprint(u64 c) { return ret_int(ctype_of((int)c) & (C_BLANK | C_PUNCT | C_ALPHA | C_DIGIT)); }
static u64 g_ispunct(u64 c) { return ret_int(ctype_of((int)c) & C_PUNCT); }
static u64 g_isspace(u64 c) { return ret_int(ctype_of((int)c) & C_SPACE); }
static u64 g_isupper(u64 c) { return ret_int(ctype_of((int)c) & C_UPPER); }
static u64 g_isxdigit(u64 c) { return ret_int(ctype_of((int)c) & C_HEX); }
static u64 g_tolower(u64 v) { int c = (int)v; return ret_int(c >= 'A' && c <= 'Z' ? c + 32 : c); }
static u64 g_toupper(u64 v) { int c = (int)v; return ret_int(c >= 'a' && c <= 'z' ? c - 32 : c); }

/* ---------------------------------------------------------------- narrow strings */
static u64 g_strcmp(u64 a, u64 b) { return cmp_result(strcmp(S(a), S(b))); }
static u64 g_strncmp(u64 a, u64 b, u64 n) { return cmp_result(strncmp(S(a), S(b), (size_t)n)); }
static u64 g_strcoll(u64 a, u64 b) { return ret_int(strcmp(S(a), S(b)) < 0 ? -1 : strcmp(S(a), S(b)) > 0 ? 1 : 0); }
static u64 g_strcpy(u64 d, u64 s) { strcpy(SW(d), S(s)); return d; }
static u64 g_strncpy(u64 d, u64 s, u64 n) { strncpy(SW(d), S(s), (size_t)n); return d; }
static u64 g_strncat(u64 d, u64 s, u64 n) { strncat(SW(d), S(s), (size_t)n); return d; }
static u64 g_strcspn(u64 a, u64 b) { return (u64)strcspn(S(a), S(b)); }
static u64 g_strpbrk(u64 a, u64 b) { return (u64)(uintptr_t)strpbrk(S(a), S(b)); }
static u64 g_strchr(u64 a, u64 c) { return (u64)(uintptr_t)strchr(S(a), (int)(u8)c); }
static u64 g_strrchr(u64 a, u64 c) { return (u64)(uintptr_t)strrchr(S(a), (int)(u8)c); }
static u64 g_strstr(u64 a, u64 b) { return (u64)(uintptr_t)strstr(S(a), S(b)); }
static u64 g_strlen(u64 a) { return (u64)strlen(S(a)); }
/* errno_t strcpy_s(char *dest, rsize_t size, const char *src) */
static u64 g_strcpy_s(u64 d, u64 size, u64 s) {
    char *dest = SW(d); const char *src = S(s);
    if (!dest || !size) { set_errno(U_EINVAL); invalid("strcpy_s", "null or empty destination"); return U_EINVAL; }
    if (!src) { dest[0] = 0; set_errno(U_EINVAL); invalid("strcpy_s", "null source"); return U_EINVAL; }
    size_t n = strlen(src);
    if (n >= size) { dest[0] = 0; set_errno(U_ERANGE); invalid("strcpy_s", "buffer too small"); return U_ERANGE; }
    memcpy(dest, src, n + 1); return 0;
}
/* errno_t strncpy_s(char *dest, rsize_t size, const char *src, rsize_t count); count _TRUNCATE (-1) truncates */
static u64 g_strncpy_s(u64 d, u64 size, u64 s, u64 count) {
    char *dest = SW(d); const char *src = S(s);
    if (!count && !dest && !size) return 0;
    if (!dest || !size) { set_errno(U_EINVAL); invalid("strncpy_s", "null or empty destination"); return U_EINVAL; }
    if (!count) { dest[0] = 0; return 0; }
    if (!src) { dest[0] = 0; set_errno(U_EINVAL); invalid("strncpy_s", "null source"); return U_EINVAL; }
    size_t n = 0;
    if (count == ~0ULL) { while (n < size && src[n]) { dest[n] = src[n]; ++n; } if (n == size) { dest[size - 1] = 0; return U_STRUNCATE; } dest[n] = 0; return 0; }
    while (n < size && n < count && src[n]) { dest[n] = src[n]; ++n; }
    if (n == size) { dest[0] = 0; set_errno(U_ERANGE); invalid("strncpy_s", "buffer too small"); return U_ERANGE; }
    dest[n] = 0; return 0;
}

/* ---------------------------------------------------------------- wide (UTF-16) strings */
static u64 g_wcslen(u64 s) { return (u64)wlen(W(s)); }
static u64 g_wcsnlen(u64 s, u64 max) { const char16_t *p = W(s); size_t n = 0; while (n < max && p[n]) ++n; return n; }
static u64 g_wcsncmp(u64 a, u64 b, u64 n) {
    const char16_t *x = W(a), *y = W(b);
    for (size_t i = 0; i < n; ++i) { if (x[i] != y[i]) return ret_int(x[i] < y[i] ? -1 : 1); if (!x[i]) break; }
    return 0;
}
static u64 g_wcsrchr(u64 s, u64 c) { const char16_t *p = W(s), *last = nullptr; char16_t ch = (char16_t)c; for (;; ++p) { if (*p == ch) last = p; if (!*p) break; } return (u64)(uintptr_t)last; }
static u64 g_wcsstr(u64 a, u64 b) {
    const char16_t *h = W(a), *n = W(b);
    if (!*n) return a;
    for (; *h; ++h) { size_t i = 0; while (n[i] && h[i] == n[i]) ++i; if (!n[i]) return (u64)(uintptr_t)h; }
    return 0;
}
static u64 g_wcsncpy_s(u64 d, u64 size, u64 s, u64 count) {
    char16_t *dest = WW(d); const char16_t *src = W(s);
    if (!count && !dest && !size) return 0;
    if (!dest || !size) { set_errno(U_EINVAL); invalid("wcsncpy_s", "null or empty destination"); return U_EINVAL; }
    if (!count) { dest[0] = 0; return 0; }
    if (!src) { dest[0] = 0; set_errno(U_EINVAL); invalid("wcsncpy_s", "null source"); return U_EINVAL; }
    size_t n = 0;
    if (count == ~0ULL) { while (n < size && src[n]) { dest[n] = src[n]; ++n; } if (n == size) { dest[size - 1] = 0; return U_STRUNCATE; } dest[n] = 0; return 0; }
    while (n < size && n < count && src[n]) { dest[n] = src[n]; ++n; }
    if (n == size) { dest[0] = 0; set_errno(U_ERANGE); invalid("wcsncpy_s", "buffer too small"); return U_ERANGE; }
    dest[n] = 0; return 0;
}
static u64 g_lstrlenA(u64 s) { return s ? ret_int((int)strlen(S(s))) : 0; }
static u64 g_lstrlenW(u64 s) { return s ? ret_int((int)wlen(W(s))) : 0; }

/* ---------------------------------------------------------------- integer conversion (UCRT strtox rules, "C" locale) */
static inline int digit_value(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'z' ? c - 'a' + 10 : c >= 'A' && c <= 'Z' ? c - 'A' + 10 : 99; }
/* parses like strtol/strtoul for an integer of `bits` bits; returns the value (as the C type would hold it) */
template <class C> static u64 parse_integer(const C *s, const C **end, int base, unsigned bits, bool is_signed) {
    const C *p = s; if (end) *end = s;
    if (base < 0 || base == 1 || base > 36) { set_errno(U_EINVAL); invalid("strtol", "invalid base"); return 0; }
    while (*p >= 0 && *p < 128 && (CTYPE[*p] & C_SPACE)) ++p;
    bool negative = false;
    if (*p == '-') { negative = true; ++p; } else if (*p == '+') ++p;
    if (base == 0) {
        if (*p != '0') base = 10;
        else if (p[1] == 'x' || p[1] == 'X') base = 16;
        else base = 8;
    }
    if (base == 16 && *p == '0' && (p[1] == 'x' || p[1] == 'X')) {
        if ((unsigned)p[2] >= 128 || digit_value((int)p[2]) >= 16) return 0; /* UCRT: "0x" without a hex digit converts nothing */
        p += 2;
    }
    const u64 max_unsigned = bits == 64 ? ~0ULL : (1ULL << bits) - 1;
    u64 value = 0; bool overflow = false, any = false;
    for (;; ++p) {
        int dv = (unsigned)*p < 128 ? digit_value((int)*p) : 99;
        if (dv >= base) break;
        any = true;
        if (value > (max_unsigned - (u64)dv) / (u64)base) overflow = true;
        else value = value * (u64)base + (u64)dv;
    }
    if (!any) return 0; /* end stays at the start */
    if (end) *end = p;
    if (is_signed) {
        const u64 max_positive = max_unsigned >> 1, max_negative = max_positive + 1;
        if (overflow || (!negative && value > max_positive) || (negative && value > max_negative)) {
            set_errno(U_ERANGE); return negative ? (u64)(-(i64)max_negative) & max_unsigned : max_positive;
        }
        return (negative ? (u64)(-(i64)value) : value) & max_unsigned;
    }
    if (overflow) { set_errno(U_ERANGE); return max_unsigned; }
    return (negative ? (u64)(-(i64)value) : value) & max_unsigned;
}
static u64 sign_extend32(u64 v) { return (u64)(i64)(i32)(u32)v; }
static u64 g_atoi(u64 s) { return (u64)(u32)parse_integer<char>(S(s), nullptr, 10, 32, true); }
static u64 g_strtol(u64 s, u64 e, u64 base) { const char *end; u64 r = parse_integer<char>(S(s), &end, (int)base, 32, true); if (e) *(const char **)(uintptr_t)e = end; return (u64)(u32)r; }
static u64 g_strtoul(u64 s, u64 e, u64 base) { const char *end; u64 r = parse_integer<char>(S(s), &end, (int)base, 32, false); if (e) *(const char **)(uintptr_t)e = end; return (u64)(u32)r; }
static u64 g_wcstoull(u64 s, u64 e, u64 base) { const char16_t *end; u64 r = parse_integer<char16_t>(W(s), &end, (int)base, 64, false); if (e) *(const char16_t **)(uintptr_t)e = end; return r; }
/* double strtod(const char *, char **) / float strtof: the host conversion is correctly rounded like the UCRT's; "C" locale.
   The UCRT also accepts "inf"/"infinity"/"nan"/"nan(...)" and hexadecimal forms, as the host does. */
static double g_strtod(u64 s, u64 e) {
    int saved = errno; errno = 0; char *end = nullptr; double r = strtod(S(s), &end);
    if (errno == ERANGE) set_errno(U_ERANGE);
    errno = saved; if (e) *(char **)(uintptr_t)e = end; return r;
}
static float g_strtof(u64 s, u64 e) {
    int saved = errno; errno = 0; char *end = nullptr; float r = strtof(S(s), &end);
    if (errno == ERANGE) set_errno(U_ERANGE);
    errno = saved; if (e) *(char **)(uintptr_t)e = end; return r;
}
static u64 g_abs(u64 v) { i32 x = (i32)v; return (u64)(u32)(x < 0 ? -x : x); }
static u64 g_llabs(u64 v) { i64 x = (i64)v; return (u64)(x < 0 ? -x : x); }
/* MulDiv(a, b, c): a*b/c rounded half away from zero, -1 when c is 0 or the result overflows 32 bits */
static u64 g_muldiv(u64 a, u64 b, u64 c) {
    i64 n = (i64)(i32)a * (i64)(i32)b, d = (i32)c;
    if (!d) return ret_int(-1);
    i64 q = n / d, r = n % d;
    if (2 * (r < 0 ? -r : r) >= (d < 0 ? -d : d)) q += ((n < 0) != (d < 0)) ? -1 : 1;
    if (q > INT_MAX || q < INT_MIN) return ret_int(-1);
    return ret_int((int)q);
}
static u64 g_bswap64(u64 v) { return __builtin_bswap64(v); }
static u64 g_bswap32(u64 v) { return __builtin_bswap32((u32)v); }
static u64 g_bswap16(u64 v) { return (u16)__builtin_bswap16((u16)v); }

/* rand / srand: the UCRT's per-thread linear congruential generator (RAND_MAX 0x7fff) */
static thread_local u32 t_rand_state = 1;
static u64 g_srand(u64 seed) { t_rand_state = (u32)seed; return 0; }
static u64 g_rand(void) { t_rand_state = t_rand_state * 214013u + 2531011u; return (t_rand_state >> 16) & 0x7fff; }

/* ---------------------------------------------------------------- heap helpers */
static u64 g_calloc(u64 n, u64 size) { return (u64)(uintptr_t)calloc((size_t)n, (size_t)size); }
static u64 g_realloc(u64 p, u64 size) { return (u64)(uintptr_t)realloc((void *)(uintptr_t)p, (size_t)size); }
static u64 g_aligned_malloc(u64 size, u64 align) {
    if (!align || (align & (align - 1))) { set_errno(U_EINVAL); invalid("_aligned_malloc", "alignment is not a power of 2"); return 0; }
    if (align < sizeof(void *)) align = sizeof(void *);
#ifdef _WIN32
    return (u64)(uintptr_t)_aligned_malloc((size_t)size, (size_t)align);
#else
    void *p = nullptr; if (posix_memalign(&p, (size_t)align, size ? (size_t)size : 1)) { set_errno(U_ENOMEM); return 0; } return (u64)(uintptr_t)p;
#endif
}
static u64 g_aligned_free(u64 p) {
#ifdef _WIN32
    _aligned_free((void *)(uintptr_t)p);
#else
    free((void *)(uintptr_t)p);
#endif
    return 0;
}
static int new_mode;
static u64 g_set_new_mode(u64 m) { int old = new_mode; new_mode = (int)m; return ret_int(old); }
/* the heap handle the guest passes to the kernel's heap functions: on Windows those stay the system's (the process
   heap); elsewhere an opaque value that the POSIX kernel32 layer recognises */
#ifdef _WIN32
static u64 g_get_heap_handle(void) { return (u64)(uintptr_t)GetProcessHeap(); }
#else
static u64 g_get_heap_handle(void) { return 0x00007E5B00000000ULL; }
#endif
static u64 g_local_free(u64 p) { free((void *)(uintptr_t)p); return 0; }

/* ---------------------------------------------------------------- runtime state */
static thread_local int t_thread_locale = 2; /* _configthreadlocale: _DISABLE_PER_THREAD_LOCALE (2) until enabled */
static u64 g_configthreadlocale(u64 v) {
    int old = t_thread_locale == 1 ? 1 : 2, request = (int)v;
    if (request == 1 || request == 2) t_thread_locale = request;
    else if (request != 0 && request != -1) { set_errno(U_EINVAL); invalid("_configthreadlocale", "invalid argument"); return ret_int(-1); }
    return ret_int(old);
}
static int fmode = 0x4000, commode = 0;
int default_text_mode() { return fmode != 0x8000; } /* the guest's _fmode: _O_TEXT unless it set _O_BINARY */
void stdio_invalid(const char *function, const char *detail) { invalid(function, detail); }
static u64 g_set_fmode(u64 m) { if ((int)m != 0x4000 && (int)m != 0x8000) { set_errno(U_EINVAL); invalid("_set_fmode", "invalid mode"); return U_EINVAL; } fmode = (int)m; return 0; }
static u64 g_p_commode(void) { return (u64)(uintptr_t)&commode; }
static u64 g_errno_fn(void) { return (u64)(uintptr_t)&t_errno; }
/* char *setlocale(int, const char *): only the "C" locale exists here (the original runs in it unless it changes it) */
static char locale_c[] = "C";
static u64 g_setlocale(u64 category, u64 name) {
    if ((int)category < 0 || (int)category > 5) { set_errno(U_EINVAL); invalid("setlocale", "invalid category"); return 0; }
    const char *n = S(name);
    if (!n || !strcmp(n, "C")) return (u64)(uintptr_t)locale_c;
    return 0; /* another locale: not available (the documented null answer) */
}
/* struct lconv of the "C" locale, Microsoft layout: ten char pointers, eight chars, then eight wchar_t pointers */
struct MsLconv { const char *decimal_point, *thousands_sep, *grouping, *int_curr_symbol, *currency_symbol, *mon_decimal_point,
    *mon_thousands_sep, *mon_grouping, *positive_sign, *negative_sign; char int_frac_digits, frac_digits, p_cs_precedes,
    p_sep_by_space, n_cs_precedes, n_sep_by_space, p_sign_posn, n_sign_posn; const char16_t *w[8]; };
static const char16_t w_point[] = u".", w_empty[] = u"";
static MsLconv c_lconv = {".", "", "", "", "", "", "", "", "", "", CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX, CHAR_MAX,
    {w_point, w_empty, w_empty, w_empty, w_empty, w_empty, w_empty, w_empty}};
static_assert(sizeof(MsLconv) == 152, "Microsoft struct lconv is 152 bytes on x64");
static u64 g_localeconv(void) { return (u64)(uintptr_t)&c_lconv; }

/* strerror: the UCRT's message table ("C" locale), per-thread buffer */
static const char *ucrt_message(int e) {
    static const char *const m[] = {"No error", "Operation not permitted", "No such file or directory", "No such process",
        "Interrupted function call", "Input/output error", "No such device or address", "Arg list too long", "Exec format error",
        "Bad file descriptor", "No child processes", "Resource temporarily unavailable", "Not enough space", "Permission denied",
        "Bad address", "Unknown error", "Resource device", "File exists", "Improper link", "No such device", "Not a directory",
        "Is a directory", "Invalid argument", "Too many open files in system", "Too many open files", "Inappropriate I/O control operation",
        "Unknown error", "File too large", "No space left on device", "Invalid seek", "Read-only file system", "Too many links",
        "Broken pipe", "Domain error", "Result too large", "Unknown error", "Resource deadlock avoided", "Unknown error",
        "Filename too long", "No locks available", "Function not implemented", "Directory not empty", "Illegal byte sequence", "Unknown error"};
    return e >= 0 && e < (int)(sizeof m / sizeof m[0]) ? m[e] : "Unknown error";
}
static thread_local char t_strerror[128];
static u64 g_strerror(u64 e) { snprintf(t_strerror, sizeof t_strerror, "%s", ucrt_message((int)e)); return (u64)(uintptr_t)t_strerror; }
static u64 g_strerror_s(u64 buf, u64 size, u64 e) {
    if (!buf || !size) { set_errno(U_EINVAL); invalid("strerror_s", "null or empty buffer"); return U_EINVAL; }
    snprintf(SW(buf), (size_t)size, "%s", ucrt_message((int)e)); return 0;
}

/* errno_t _controlfp_s(unsigned *current, unsigned value, unsigned mask): the abstract floating-point control word of the
   UCRT, kept in this thread's MXCSR (x64: exception masks, rounding, denormal control; precision is fixed at 53 bits). */
enum { G_EM_INEXACT = 0x1, G_EM_UNDERFLOW = 0x2, G_EM_OVERFLOW = 0x4, G_EM_ZERODIVIDE = 0x8, G_EM_INVALID = 0x10, G_EM_DENORMAL = 0x80000,
       G_MCW_EM = 0x8001f, G_MCW_RC = 0x300, G_MCW_DN = 0x3000000, G_MCW_PC = 0x30000, G_MCW_IC = 0x40000, G_PC_53 = 0x10000 };
static u32 control_from_mxcsr(u32 m) {
    u32 c = G_EM_DENORMAL; /* x64: the denormal exception is reported masked and cannot be unmasked */
    if (m & 0x0080) c |= G_EM_INVALID; if (m & 0x0200) c |= G_EM_ZERODIVIDE;
    if (m & 0x0400) c |= G_EM_OVERFLOW; if (m & 0x0800) c |= G_EM_UNDERFLOW; if (m & 0x1000) c |= G_EM_INEXACT;
    c |= ((m >> 13) & 3) << 8; /* RC: near 0, down 0x100, up 0x200, chop 0x300 (the same order as MXCSR) */
    const bool ftz = m & 0x8000, daz = m & 0x0040;
    c |= ftz && daz ? 0x1000000 : daz ? 0x2000000 : ftz ? 0x3000000 : 0;
    return c;
}
static u32 mxcsr_from_control(u32 c, u32 m) {
    m &= ~0xffc0u; /* masks, rounding, FTZ, DAZ rebuilt; status flags kept */
    m |= 0x0100; if (c & G_EM_INVALID) m |= 0x0080; if (c & G_EM_ZERODIVIDE) m |= 0x0200;
    if (c & G_EM_OVERFLOW) m |= 0x0400; if (c & G_EM_UNDERFLOW) m |= 0x0800; if (c & G_EM_INEXACT) m |= 0x1000;
    m |= ((c >> 8) & 3) << 13;
    switch (c & G_MCW_DN) { case 0x1000000: m |= 0x8040; break; case 0x2000000: m |= 0x0040; break; case 0x3000000: m |= 0x8000; break; default: break; }
    return m;
}
static u64 g_controlfp_s(u64 current, u64 value, u64 mask) {
    u32 v = (u32)value, k = (u32)mask;
    if (k & ~(u32)(G_MCW_EM | G_MCW_RC | G_MCW_DN | G_MCW_PC | G_MCW_IC)) {
        if (current) *(u32 *)(uintptr_t)current = control_from_mxcsr(fgo_host_mxcsr_get());
        set_errno(U_EINVAL); invalid("_controlfp_s", "invalid mask"); return U_EINVAL;
    }
    k &= G_MCW_EM | G_MCW_RC | G_MCW_DN; /* x64: precision and infinity control are not applicable and ignored */
    u32 m = fgo_host_mxcsr_get(), c = control_from_mxcsr(m);
    if (k) { c = (c & ~k) | (v & k); fgo_host_mxcsr_set(mxcsr_from_control(c, m)); }
    if (current) *(u32 *)(uintptr_t)current = control_from_mxcsr(fgo_host_mxcsr_get());
    return 0;
}

/* ---------------------------------------------------------------- time (64-bit time_t, struct tm = nine ints) */
struct MsTm { i32 sec, min, hour, mday, mon, year, wday, yday, isdst; };
static const i64 MAX_TIME64 = 32535244799LL; /* 3000-12-31 23:59:59 UTC */
static void tm_to_ms(const struct tm &h, MsTm &m) { m = {h.tm_sec, h.tm_min, h.tm_hour, h.tm_mday, h.tm_mon, h.tm_year, h.tm_wday, h.tm_yday, h.tm_isdst > 0 ? 1 : 0}; }
static void ms_to_tm(const MsTm &m, struct tm &h) {
    memset(&h, 0, sizeof h); h.tm_sec = m.sec; h.tm_min = m.min; h.tm_hour = m.hour; h.tm_mday = m.mday; h.tm_mon = m.mon;
    h.tm_year = m.year; h.tm_wday = m.wday; h.tm_yday = m.yday; h.tm_isdst = m.isdst;
}
static u64 g_time64(u64 out) { i64 t = (i64)time(nullptr); if (out) *(i64 *)(uintptr_t)out = t; return (u64)t; }
static bool convert_time(i64 t, bool local, MsTm &out) {
    time_t h = (time_t)t; struct tm r;
#ifdef _WIN32
    if (local ? localtime_s(&r, &h) : gmtime_s(&r, &h)) return false;
#else
    if (!(local ? localtime_r(&h, &r) : gmtime_r(&h, &r))) return false;
#endif
    tm_to_ms(r, out); return true;
}
static u64 time_s(u64 out, u64 t, bool local, const char *name) {
    if (!out) { set_errno(U_EINVAL); invalid(name, "null tm"); return U_EINVAL; }
    MsTm *o = (MsTm *)(uintptr_t)out; memset(o, 0xff, sizeof *o);
    if (!t) { set_errno(U_EINVAL); invalid(name, "null time"); return U_EINVAL; }
    i64 v = *(const i64 *)(uintptr_t)t;
    if (v < 0 || v > MAX_TIME64) { set_errno(U_EINVAL); invalid(name, "time out of range"); return U_EINVAL; }
    if (!convert_time(v, local, *o)) { set_errno(U_EINVAL); return U_EINVAL; }
    return 0;
}
static u64 g_localtime64_s(u64 out, u64 t) { return time_s(out, t, true, "_localtime64_s"); }
static u64 g_gmtime64_s(u64 out, u64 t) { return time_s(out, t, false, "_gmtime64_s"); }
static thread_local MsTm t_tm;
static u64 g_localtime64(u64 t) { if (!t) { set_errno(U_EINVAL); invalid("_localtime64", "null time"); return 0; } i64 v = *(const i64 *)(uintptr_t)t; if (v < 0 || v > MAX_TIME64 || !convert_time(v, true, t_tm)) { set_errno(U_EINVAL); return 0; } return (u64)(uintptr_t)&t_tm; }
static u64 g_gmtime64(u64 t) { if (!t) { set_errno(U_EINVAL); invalid("_gmtime64", "null time"); return 0; } i64 v = *(const i64 *)(uintptr_t)t; if (v < 0 || v > MAX_TIME64 || !convert_time(v, false, t_tm)) { set_errno(U_EINVAL); return 0; } return (u64)(uintptr_t)&t_tm; }
static u64 g_mktime64(u64 p) {
    if (!p) { set_errno(U_EINVAL); invalid("_mktime64", "null tm"); return ~0ULL; }
    MsTm *m = (MsTm *)(uintptr_t)p; struct tm h; ms_to_tm(*m, h);
    if (m->isdst > 0) h.tm_isdst = 1; else if (m->isdst == 0) h.tm_isdst = 0; else h.tm_isdst = -1;
    time_t r = mktime(&h);
    if (r == (time_t)-1 || (i64)r < 0 || (i64)r > MAX_TIME64) { set_errno(U_EINVAL); return ~0ULL; }
    tm_to_ms(h, *m); return (u64)(i64)r;
}
static double g_difftime64(u64 a, u64 b) { return (double)((i64)a - (i64)b); }
/* clock(): milliseconds of wall time since the program started (UCRT; CLOCKS_PER_SEC 1000) */
static std::atomic<i64> clock_origin_ns{0};
static i64 monotonic_ns() {
#ifdef _WIN32
    LARGE_INTEGER q, f; QueryPerformanceCounter(&q); QueryPerformanceFrequency(&f);
    return (i64)((double)q.QuadPart * 1e9 / (double)f.QuadPart);
#else
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (i64)t.tv_sec * 1000000000 + t.tv_nsec;
#endif
}
static u64 g_clock(void) {
    i64 origin = clock_origin_ns.load(); if (!origin) { i64 now = monotonic_ns(); clock_origin_ns.compare_exchange_strong(origin, now); origin = clock_origin_ns.load(); }
    return ret_int((int)((monotonic_ns() - origin) / 1000000));
}
/* size_t strftime(char *, size_t, const char *, const struct tm *): "C" locale, Microsoft forms of %c %x %X and the '#' flag */
static u64 g_strftime(u64 out, u64 max, u64 fmt_p, u64 tm_p) {
    if (!out || !fmt_p || !tm_p) { set_errno(U_EINVAL); invalid("strftime", "null argument"); return 0; }
    const char *fmt = S(fmt_p); MsTm m = *(const MsTm *)(uintptr_t)tm_p; struct tm h; ms_to_tm(m, h);
    std::string res;
    static const char *const days[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char *const months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    for (const char *p = fmt; *p; ++p) {
        if (*p != '%') { res += *p; continue; }
        ++p; bool alt = false; if (*p == '#') { alt = true; ++p; }
        char b[128]; b[0] = 0;
        auto num = [&](int v, int width) { if (alt) snprintf(b, sizeof b, "%d", v); else snprintf(b, sizeof b, "%0*d", width, v); };
        switch (*p) {
            case 'a': snprintf(b, sizeof b, "%.3s", (unsigned)m.wday < 7 ? days[m.wday] : "?"); break;
            case 'A': snprintf(b, sizeof b, "%s", (unsigned)m.wday < 7 ? days[m.wday] : "?"); break;
            case 'b': case 'h': snprintf(b, sizeof b, "%.3s", (unsigned)m.mon < 12 ? months[m.mon] : "?"); break;
            case 'B': snprintf(b, sizeof b, "%s", (unsigned)m.mon < 12 ? months[m.mon] : "?"); break;
            case 'c':
                if (alt) snprintf(b, sizeof b, "%s, %s %02d, %d %02d:%02d:%02d", (unsigned)m.wday < 7 ? days[m.wday] : "?", (unsigned)m.mon < 12 ? months[m.mon] : "?", m.mday, m.year + 1900, m.hour, m.min, m.sec);
                else snprintf(b, sizeof b, "%.3s %.3s %2d %02d:%02d:%02d %d", (unsigned)m.wday < 7 ? days[m.wday] : "?", (unsigned)m.mon < 12 ? months[m.mon] : "?", m.mday, m.hour, m.min, m.sec, m.year + 1900);
                break;
            case 'x':
                if (alt) snprintf(b, sizeof b, "%s, %s %02d, %d", (unsigned)m.wday < 7 ? days[m.wday] : "?", (unsigned)m.mon < 12 ? months[m.mon] : "?", m.mday, m.year + 1900);
                else snprintf(b, sizeof b, "%02d/%02d/%02d", m.mon + 1, m.mday, (m.year + 1900) % 100);
                break;
            case 'X': snprintf(b, sizeof b, "%02d:%02d:%02d", m.hour, m.min, m.sec); break;
            case 'd': num(m.mday, 2); break;
            case 'H': num(m.hour, 2); break;
            case 'I': num(m.hour % 12 ? m.hour % 12 : 12, 2); break;
            case 'j': num(m.yday + 1, 3); break;
            case 'm': num(m.mon + 1, 2); break;
            case 'M': num(m.min, 2); break;
            case 'p': snprintf(b, sizeof b, "%s", m.hour < 12 ? "AM" : "PM"); break;
            case 'S': num(m.sec, 2); break;
            case 'w': snprintf(b, sizeof b, "%d", m.wday); break;
            case 'y': num((m.year + 1900) % 100, 2); break;
            case 'Y': snprintf(b, sizeof b, "%d", m.year + 1900); break;
            case '%': b[0] = '%'; b[1] = 0; break;
            case 'n': b[0] = '\n'; b[1] = 0; break;
            case 't': b[0] = '\t'; b[1] = 0; break;
            case 'C': case 'D': case 'e': case 'F': case 'g': case 'G': case 'r': case 'R': case 'T': case 'u': case 'U': case 'V': case 'W': case 'z': case 'Z': {
                char f[4] = {'%', *p, 0, 0}; if (!strftime(b, sizeof b, f, &h)) b[0] = 0; break; }
            default: set_errno(U_EINVAL); invalid("strftime", "invalid format"); SW(out)[0] = 0; return 0;
        }
        res += b;
    }
    if (res.size() + 1 > max) { if (max) SW(out)[0] = 0; set_errno(U_ERANGE); return 0; }
    memcpy(SW(out), res.c_str(), res.size() + 1);
    return res.size();
}

/* ---------------------------------------------------------------- printf engine */
static void sink_put(Sink &o, const void *p, size_t n) { if (n && !o.failed) o.put(o.user, p, n); o.written += n; }
enum { FL_LEFT = 1, FL_SIGN = 2, FL_SPACE = 4, FL_ALT = 8, FL_ZERO = 16 };
enum { LEN_NONE, LEN_HH, LEN_H, LEN_L, LEN_LL, LEN_BIG_L, LEN_I32, LEN_I64, LEN_W, LEN_J, LEN_Z, LEN_T };
struct VaReader { u64 p; u64 next() { u64 v = *(const u64 *)(uintptr_t)p; p += 8; return v; } };
static int int_bits(int len) {
    switch (len) { case LEN_HH: return 8; case LEN_H: return 16; case LEN_LL: case LEN_I64: case LEN_J: case LEN_Z: case LEN_T: return 64; default: return 32; }
}
/* "inf", "nan(ind)" ... as the UCRT's standard formatting writes them */
static bool special_double(double v, char conv, unsigned long long options, int precision, std::string &out, bool &negative) {
    (void)options; (void)precision;
    u64 bits; memcpy(&bits, &v, 8);
    const bool nan = std::isnan(v), inf = std::isinf(v);
    if (!nan && !inf) return false;
    negative = bits >> 63;
    const bool caps = conv == 'A' || conv == 'E' || conv == 'F' || conv == 'G';
    if (inf) out = caps ? "INF" : "inf";
    else if (!(bits & 0x0008000000000000ULL)) out = caps ? "NAN(SNAN)" : "nan(snan)";
    else if ((bits >> 63) && !(bits & 0x0007ffffffffffffULL)) out = caps ? "NAN(IND)" : "nan(ind)"; /* the x86 default NaN */
    else out = caps ? "NAN" : "nan";
    return true;
}
/* _CRT_INTERNAL_PRINTF_LEGACY_MSVCRT_COMPATIBILITY: the old msvcrt formatted a special value as the digit string "1#INF",
   "1#IND", "1#QNAN" or "1#SNAN" with decimal exponent 0, rounding those characters like digits ('#' + 1 = '$'). */
static std::string legacy_special(double v, char conv, int precision, int flags, unsigned long long options) {
    u64 bits; memcpy(&bits, &v, 8);
    const char *d = std::isinf(v) ? "1#INF" : !(bits & 0x0008000000000000ULL) ? "1#SNAN" : ((bits >> 63) && !(bits & 0x0007ffffffffffffULL)) ? "1#IND" : "1#QNAN";
    const char lower = (char)tolower((unsigned char)conv);
    int p = precision < 0 ? (lower == 'a' ? 13 : 6) : precision;
    if (lower == 'g' && p == 0) p = 1;
    const int frac = lower == 'g' ? p - 1 : p;
    std::string digits = d + 1; /* after the leading '1' */
    std::string kept = digits.substr(0, (size_t)frac < digits.size() ? (size_t)frac : digits.size());
    while ((int)kept.size() < frac) kept += '0';
    if ((size_t)frac < digits.size() && digits[(size_t)frac] >= '5') {
        int i = (int)kept.size() - 1;
        while (i >= 0 && kept[(size_t)i] == '9') kept[(size_t)i--] = '0';
        if (i >= 0) ++kept[(size_t)i];
    }
    std::string s = "1";
    if (frac > 0 || (flags & FL_ALT)) s += "." + kept;
    if (lower == 'g' && !(flags & FL_ALT)) { while (s.size() > 2 && s.back() == '0') s.pop_back(); if (s.back() == '.') s.pop_back(); }
    if (lower == 'e') s += (options & 0x10) ? "e+000" : "e+00";
    if (lower == 'a') s = "0x" + s + "p+0";
    if (conv == 'E' || conv == 'G' || conv == 'A') for (auto &c : s) if (c >= 'a' && c <= 'z') c = (char)(c - 32);
    return s;
}
/* rounds a decimal digit string up by one unit in the last place (carry may add a digit) */
static void round_up_digits(std::string &s) {
    int i = (int)s.size() - 1;
    for (; i >= 0; --i) {
        if (s[i] == '.') continue;
        if (s[i] < '0' || s[i] > '9') { s.insert((size_t)i + 1, "1"); return; }
        if (s[i] == '9') { s[i] = '0'; continue; }
        ++s[i]; return;
    }
    s.insert(0, "1");
}
/* %e %f %g %a of a finite double with the UCRT's rules: exactly rounded digits; ties rounded half away from zero unless
   _CRT_INTERNAL_PRINTF_STANDARD_ROUNDING; at least two exponent digits (three with the legacy option). Returns the text
   without sign. */
static std::string format_double(double v, char conv, int precision, int flags, unsigned long long options) {
    const bool alt = flags & FL_ALT; const double a = fabs(v); char buf[2048];
    if (conv == 'a' || conv == 'A') {
        snprintf(buf, sizeof buf, alt ? "%#.*a" : "%.*a", precision < 0 ? 13 : precision, a);
        std::string s = buf; if (conv == 'A') for (auto &c : s) c = (char)toupper((unsigned char)c);
        return s;
    }
    char lower = (char)tolower((unsigned char)conv);
    int p = precision < 0 ? 6 : precision;
    if (lower == 'g' && p == 0) p = 1;
    auto fixed_or_exp = [&](char kind, int digits) -> std::string {
        /* host conversion (round half to even on the exact value), then the legacy tie correction */
        char f[16]; snprintf(f, sizeof f, alt ? "%%#.*%c" : "%%.*%c", kind);
        snprintf(buf, sizeof buf, f, digits, a);
        std::string s = buf;
        if (!(options & 0x20)) {
            /* exact expansion: is the discarded part exactly one half? */
            static thread_local char exact[2400];
            if (kind == 'f') snprintf(exact, sizeof exact, "%.1100f", a);
            else snprintf(exact, sizeof exact, "%.800e", a);
            const char *dot = strchr(exact, '.'); const char *frac = dot ? dot + 1 : nullptr;
            if (frac && digits < (kind == 'f' ? 1100 : 800)) {
                const char *cut = frac + digits;
                bool tie = *cut == '5';
                for (const char *q = cut + 1; tie && *q && *q != 'e'; ++q) if (*q != '0') tie = false;
                if (tie) {
                    /* the host rounded to even: when that went down, go up instead */
                    const char *last = digits ? cut - 1 : (dot - 1);
                    if (((*last - '0') & 1) == 0) {
                        size_t e = s.find_first_of("eE"); std::string mant = e == std::string::npos ? s : s.substr(0, e), ex = e == std::string::npos ? "" : s.substr(e);
                        round_up_digits(mant);
                        if (kind == 'e') { /* 9.99e+x -> 10.0e+x: renormalise */
                            size_t d = mant.find('.');
                            if ((d == std::string::npos ? mant.size() : d) > 1) {
                                mant.erase(mant.size() - (digits ? 1 : 0)); /* drop one fraction digit */
                                if (d != std::string::npos) { mant.erase(d, 1); mant.insert(1, "."); } else mant.resize(1);
                                int x = atoi(ex.c_str() + 1) + 1; char eb[16]; snprintf(eb, sizeof eb, "e%+03d", x); ex = eb;
                                if (!digits && alt) mant += '.';
                            }
                        }
                        s = mant + ex;
                    }
                }
            }
        }
        return s;
    };
    std::string s;
    if (lower == 'f') s = fixed_or_exp('f', p);
    else if (lower == 'e') s = fixed_or_exp('e', p);
    else { /* g: exponent X of the e form decides; P = p */
        std::string e = fixed_or_exp('e', p - 1);
        size_t ep = e.find_first_of("eE"); int x = atoi(e.c_str() + ep + 1);
        if (x < -4 || x >= p) s = e; else s = fixed_or_exp('f', p - 1 - x);
        if (!alt) { /* crop trailing zeros of the fraction */
            size_t epos = s.find_first_of("eE"); std::string mant = epos == std::string::npos ? s : s.substr(0, epos), ex = epos == std::string::npos ? "" : s.substr(epos);
            if (mant.find('.') != std::string::npos) { while (!mant.empty() && mant.back() == '0') mant.pop_back(); if (!mant.empty() && mant.back() == '.') mant.pop_back(); }
            s = mant + ex;
        }
    }
    /* exponent digits: the host writes at least two; the legacy option asks for three */
    size_t ep = s.find_first_of("eE");
    if (ep != std::string::npos && (options & 0x10)) {
        size_t d = ep + 2; size_t n = s.size() - d; if (n < 3) s.insert(d, 3 - n, '0');
    }
    if (conv == 'E' || conv == 'G' || conv == 'F') for (auto &c : s) c = (char)toupper((unsigned char)c);
    return s;
}
template <class C> static void pad(Sink &o, int n, C c) { while (n-- > 0) sink_put(o, &c, sizeof c); }
template <class C> static void emit_narrow(Sink &o, const char *s, size_t n) {
    if (sizeof(C) == 1) { sink_put(o, s, n); return; }
    for (size_t i = 0; i < n; ++i) { C c = (C)(u8)s[i]; sink_put(o, &c, sizeof c); }
}
template <class C> static void emit_wide(Sink &o, const char16_t *s, size_t n, bool &ok) {
    if (sizeof(C) == 2) { sink_put(o, s, n * 2); return; }
    for (size_t i = 0; i < n; ++i) { /* "C" locale: wctomb fails above 255 */
        if (s[i] > 255) { ok = false; return; }
        char c = (char)s[i]; sink_put(o, &c, 1);
    }
}
template <class C> static bool format_engine(unsigned long long options, const C *fmt, u64 va_p, Sink &o, const char *fname) {
    VaReader va{va_p};
    const bool wide_out = sizeof(C) == 2, legacy_wide = options & 4;
    for (const C *p = fmt; *p; ++p) {
        if (*p != '%') { const C *q = p; while (q[1] && q[1] != '%') ++q; sink_put(o, p, (size_t)(q - p + 1) * sizeof(C)); p = q; continue; }
        const C *spec = p++;
        if (*p == '%') { C c = '%'; sink_put(o, &c, sizeof c); continue; }
        { const C *q = p; while (*q == '-' || *q == '+' || *q == ' ' || *q == '#' || (*q >= '0' && *q <= '9') || *q == '.') ++q;
          if (*q == '%' && q != p) { C c = '%'; sink_put(o, &c, sizeof c); p = q; continue; } } /* "%5%": one '%', no padding */
        int flags = 0;
        for (;; ++p) { if (*p == '-') flags |= FL_LEFT; else if (*p == '+') flags |= FL_SIGN; else if (*p == ' ') flags |= FL_SPACE; else if (*p == '#') flags |= FL_ALT; else if (*p == '0') flags |= FL_ZERO; else break; }
        int width = 0, precision = -1;
        if (*p == '*') { width = (int)(i32)va.next(); if (width < 0) { flags |= FL_LEFT; width = -width; } ++p; }
        else while (*p >= '0' && *p <= '9') width = width * 10 + (*p++ - '0');
        if (*p == '.') { ++p; precision = 0; if (*p == '*') { precision = (int)(i32)va.next(); if (precision < 0) precision = -1; ++p; } else while (*p >= '0' && *p <= '9') precision = precision * 10 + (*p++ - '0'); }
        int len = LEN_NONE;
        switch (*p) {
            case 'h': if (p[1] == 'h') { len = LEN_HH; p += 2; } else { len = LEN_H; ++p; } break;
            case 'l': if (p[1] == 'l') { len = LEN_LL; p += 2; } else { len = LEN_L; ++p; } break;
            case 'L': len = LEN_BIG_L; ++p; break;
            case 'w': len = LEN_W; ++p; break;
            case 'j': len = LEN_J; ++p; break;
            case 'z': len = LEN_Z; ++p; break;
            case 't': len = LEN_T; ++p; break;
            case 'I':
                if (p[1] == '6' && p[2] == '4') { len = LEN_I64; p += 3; }
                else if (p[1] == '3' && p[2] == '2') { len = LEN_I32; p += 3; }
                else { len = LEN_I64; ++p; } /* I alone: pointer size */
                break;
            default: break;
        }
        const C conv = *p;
        if (!conv) { set_errno(U_EINVAL); invalid(fname, "incomplete format specification"); return false; }
        std::string body; std::u16string wbody; bool is_wide_body = false, negative = false, numeric = false, string_like = false;
        std::string prefix;
        switch (conv) {
            case 'd': case 'i': case 'u': case 'o': case 'x': case 'X': {
                numeric = true; const int bits = int_bits(len); u64 v = va.next();
                if (bits < 64) v &= (1ULL << bits) - 1;
                const bool is_signed = conv == 'd' || conv == 'i';
                if (is_signed) { i64 sv = bits == 64 ? (i64)v : bits == 32 ? (i64)(i32)v : bits == 16 ? (i64)(int16_t)v : (i64)(int8_t)v; negative = sv < 0; v = negative ? (u64)(-(sv + 1)) + 1 : (u64)sv; }
                char b[80]; const char *fmtc = conv == 'o' ? "%llo" : conv == 'x' ? "%llx" : conv == 'X' ? "%llX" : "%llu";
                snprintf(b, sizeof b, fmtc, (unsigned long long)v); body = b;
                if (precision >= 0) { if (precision == 0 && v == 0) body.clear(); while ((int)body.size() < precision) body.insert(0, "0"); }
                if (conv == 'o' && (flags & FL_ALT) && (body.empty() || body[0] != '0')) body.insert(0, "0");
                if ((conv == 'x' || conv == 'X') && (flags & FL_ALT) && v) prefix = conv == 'x' ? "0x" : "0X";
                if (is_signed) prefix = negative ? "-" : (flags & FL_SIGN) ? "+" : (flags & FL_SPACE) ? " " : "";
                if (precision >= 0) flags &= ~FL_ZERO;
                break;
            }
            case 'p': {
                numeric = true; char b[40]; u64 v = va.next(); snprintf(b, sizeof b, "%016llX", (unsigned long long)v); body = b; /* '#' adds nothing */
                break;
            }
            case 'e': case 'E': case 'f': case 'F': case 'g': case 'G': case 'a': case 'A': {
                if (conv == 'F' && (options & 8)) continue; /* legacy msvcrt: no %F, the specification writes nothing */
                numeric = true; double v = f64_of(va.next());
                if ((options & 8) && (std::isnan(v) || std::isinf(v))) { u64 bits; memcpy(&bits, &v, 8); negative = bits >> 63; body = legacy_special(v, (char)conv, precision, flags, options); }
                else if (special_double(v, (char)conv, options, precision, body, negative)) { flags &= ~FL_ZERO; }
                else { negative = std::signbit(v); body = format_double(v, (char)conv, precision, flags, options); }
                prefix = negative ? "-" : (flags & FL_SIGN) ? "+" : (flags & FL_SPACE) ? " " : "";
                if ((conv == 'a' || conv == 'A') && body.size() > 1 && (body[1] == 'x' || body[1] == 'X')) { prefix += body.substr(0, 2); body.erase(0, 2); }
                break;
            }
            case 'c': case 'C': {
                string_like = true; u64 v = va.next();
                bool wide_char = conv == 'C' ? !wide_out || !legacy_wide : len == LEN_L || len == LEN_W ? true : len == LEN_H || len == LEN_HH ? false : wide_out && legacy_wide;
                if (conv == 'C' && wide_out && legacy_wide) wide_char = false; /* legacy %C in wide output: narrow */
                if (wide_char) { char16_t c = (char16_t)v; wbody.assign(1, c); is_wide_body = true; }
                else { char c = (char)v; body.assign(1, c); }
                precision = -1;
                break;
            }
            case 's': case 'S': case 'Z': {
                string_like = true; u64 v = va.next();
                bool wide_str;
                if (conv == 'Z') { /* ANSI_STRING / UNICODE_STRING */
                    wide_str = len == LEN_L || len == LEN_W ? true : len == LEN_H ? false : (wide_out && legacy_wide);
                    if (!v) { body = "(null)"; break; }
                    const u16 length = *(const u16 *)(uintptr_t)v; const u64 buffer = *(const u64 *)(uintptr_t)(v + 8);
                    if (!buffer) { body = "(null)"; break; }
                    if (wide_str) { wbody.assign(W(buffer), length / 2); is_wide_body = true; } else body.assign(S(buffer), length);
                    break;
                }
                if (len == LEN_L || len == LEN_W) wide_str = true;
                else if (len == LEN_H || len == LEN_HH) wide_str = false;
                else if (conv == 'S') wide_str = !(wide_out && legacy_wide) ? !wide_out || !legacy_wide : false;
                else wide_str = wide_out && legacy_wide;
                if (conv == 'S') wide_str = wide_out ? !legacy_wide ? true : false : true;
                if (conv == 's' && wide_out && !legacy_wide && len == LEN_NONE) wide_str = false;
                if (!v) { body = "(null)"; is_wide_body = false; }
                else if (wide_str) {
                    const char16_t *s = W(v); size_t n = 0; while ((precision < 0 || (int)n < precision) && s[n]) ++n;
                    wbody.assign(s, n); is_wide_body = true;
                } else {
                    const char *s = S(v); size_t n = 0; while ((precision < 0 || (int)n < precision) && s[n]) ++n;
                    body.assign(s, n);
                }
                if (!v && precision >= 0 && (int)body.size() > precision) body.resize((size_t)precision);
                break;
            }
            case 'n':
                set_errno(U_EINVAL); invalid(fname, "%n is disabled (_set_printf_count_output not enabled)"); return false;
            default:
                (void)spec; set_errno(U_EINVAL); invalid(fname, "invalid conversion specifier"); return false;
        }
        const size_t content = (is_wide_body ? wbody.size() : body.size()) + prefix.size();
        int padding = width > (int)content ? width - (int)content : 0;
        if (!(flags & FL_LEFT) && !((flags & FL_ZERO) && numeric)) pad<C>(o, padding, (C)' ');
        emit_narrow<C>(o, prefix.data(), prefix.size());
        if (!(flags & FL_LEFT) && (flags & FL_ZERO) && numeric) pad<C>(o, padding, (C)'0');
        if (is_wide_body) { bool ok = true; emit_wide<C>(o, wbody.data(), wbody.size(), ok); if (!ok) { set_errno(U_EILSEQ); return false; } }
        else emit_narrow<C>(o, body.data(), body.size());
        if (flags & FL_LEFT) pad<C>(o, padding, (C)' ');
        (void)string_like;
    }
    return true;
}
bool format(unsigned long long options, const char *fmt, u64 va, Sink &out) { return format_engine<char>(options, fmt, va, out, "printf"); }
bool format_wide(unsigned long long options, const char16_t *fmt, u64 va, Sink &out) { return format_engine<char16_t>(options, fmt, va, out, "wprintf"); }

/* __stdio_common_vsprintf(options, buffer, count, format, locale, va_list) and the wide / _s forms: UCRT result rules */
template <class C> struct BufferSink { C *buffer; size_t count, used; };
template <class C> static void buffer_put(void *u, const void *chars, size_t bytes) {
    BufferSink<C> *b = (BufferSink<C> *)u; const C *c = (const C *)chars; size_t n = bytes / sizeof(C);
    for (size_t i = 0; i < n && b->used < b->count; ++i) b->buffer[b->used++] = c[i];
}
template <class C> static int common_vsprintf(unsigned long long options, C *buffer, size_t count, const C *fmt, u64 va, const char *fname, bool *invalid_format) {
    if (!fmt) { set_errno(U_EINVAL); invalid(fname, "null format"); return -1; }
    if (count && !buffer) { set_errno(U_EINVAL); invalid(fname, "null buffer"); return -1; }
    BufferSink<C> b{buffer, buffer ? count : 0, 0};
    Sink s{buffer_put<C>, &b, 0, false};
    bool ok = sizeof(C) == 1 ? format(options, (const char *)fmt, va, s) : format_wide(options, (const char16_t *)fmt, va, s);
    if (invalid_format) *invalid_format = !ok;
    const size_t total = s.written / sizeof(C);
    int result = ok ? (total > INT_MAX ? -1 : (int)total) : -1;
    if (!buffer) return result;
    const bool fits = total <= count;
    if (options & 1) { /* legacy vsprintf null termination */
        if (!count && result != 0) return -1;
        if (!ok) return -1;
        if (total < count) { buffer[total] = 0; return result; }
        if (total == count) return result;
        return -1;
    }
    if (options & 2) { /* C99 snprintf */
        if (!count) return result;
        if (result < 0) { buffer[0] = 0; return result; }
        if (total >= count) buffer[count - 1] = 0; else buffer[total] = 0;
        return result;
    }
    if (!count) return -1;
    if (!ok) { buffer[b.used < count ? b.used : count - 1] = 0; return -1; }
    if (!fits || total == count) { buffer[count - 1] = 0; return -2; }
    buffer[total] = 0; return result;
}
static u64 g_vsprintf(u64 options, u64 buffer, u64 count, u64 fmt, u64 locale, u64 va) {
    (void)locale; return ret_int(common_vsprintf<char>(options, SW(buffer), (size_t)count, S(fmt), va, "__stdio_common_vsprintf", nullptr));
}
static u64 g_vswprintf(u64 options, u64 buffer, u64 count, u64 fmt, u64 locale, u64 va) {
    (void)locale; return ret_int(common_vsprintf<char16_t>(options, WW(buffer), (size_t)count, W(fmt), va, "__stdio_common_vswprintf", nullptr));
}
template <class C> static int common_vsprintf_s(unsigned long long options, C *buffer, size_t count, const C *fmt, u64 va, const char *fname) {
    if (!fmt) { set_errno(U_EINVAL); invalid(fname, "null format"); return -1; }
    if (!buffer || !count) { set_errno(U_EINVAL); invalid(fname, "null or empty buffer"); return -1; }
    int r = common_vsprintf<C>(options & ~2ULL & ~1ULL, buffer, count, fmt, va, fname, nullptr);
    if (r < 0) buffer[0] = 0;
    if (r == -2) { set_errno(U_ERANGE); invalid(fname, "buffer too small"); return -1; }
    return r;
}
static u64 g_vsprintf_s(u64 options, u64 buffer, u64 count, u64 fmt, u64 locale, u64 va) {
    (void)locale; return ret_int(common_vsprintf_s<char>(options, SW(buffer), (size_t)count, S(fmt), va, "__stdio_common_vsprintf_s"));
}
static u64 g_vswprintf_s(u64 options, u64 buffer, u64 count, u64 fmt, u64 locale, u64 va) {
    (void)locale; return ret_int(common_vsprintf_s<char16_t>(options, WW(buffer), (size_t)count, W(fmt), va, "__stdio_common_vswprintf_s"));
}

/* ---------------------------------------------------------------- scanf engine (string source) */
struct ScanSource { const char *p; size_t left; int get() { if (!left || !*p) return -1; --left; return (u8)*p++; } void unget(int c) { if (c >= 0) { --p; ++left; } } };
int scan_string(unsigned long long options, const char *input, size_t input_count, const char *fmt, u64 va_p) {
    ScanSource in{input, input_count}; VaReader va{va_p}; int assigned = 0; bool any_input = false;
    const bool secure = options & 1;
    for (const char *f = fmt; *f; ++f) {
        if (*f >= 0 && *f < 128 && (CTYPE[(int)*f] & C_SPACE)) { int c; do c = in.get(); while (c >= 0 && c < 128 && (CTYPE[c] & C_SPACE)); in.unget(c); continue; }
        if (*f != '%') { int c = in.get(); if (c != (u8)*f) { in.unget(c); return c < 0 && !any_input ? -1 : assigned; } any_input = true; continue; }
        ++f;
        if (*f == '%') { int c; do c = in.get(); while (c >= 0 && c < 128 && (CTYPE[c] & C_SPACE)); if (c != '%') { in.unget(c); return c < 0 && !any_input ? -1 : assigned; } continue; }
        bool suppress = false; if (*f == '*') { suppress = true; ++f; }
        int width = 0; while (*f >= '0' && *f <= '9') width = width * 10 + (*f++ - '0');
        int len = LEN_NONE;
        if (*f == 'h') { if (f[1] == 'h') { len = LEN_HH; f += 2; } else { len = LEN_H; ++f; } }
        else if (*f == 'l') { if (f[1] == 'l') { len = LEN_LL; f += 2; } else { len = LEN_L; ++f; } }
        else if (*f == 'L') { len = LEN_BIG_L; ++f; }
        else if (*f == 'I') { if (f[1] == '6' && f[2] == '4') { len = LEN_I64; f += 3; } else if (f[1] == '3' && f[2] == '2') { len = LEN_I32; f += 3; } else { len = LEN_I64; ++f; } }
        else if (*f == 'z' || *f == 'j' || *f == 't') { len = LEN_I64; ++f; }
        const char conv = *f;
        if (!conv) return assigned;
        if (conv != 'c' && conv != '[' && conv != 'n') { int c; do c = in.get(); while (c >= 0 && c < 128 && (CTYPE[c] & C_SPACE)); in.unget(c); }
        if (conv == 'n') { if (!suppress) { u64 dst = va.next(); size_t consumed = (size_t)(in.p - input); if (len == LEN_LL || len == LEN_I64) *(i64 *)(uintptr_t)dst = (i64)consumed; else if (len == LEN_H) *(int16_t *)(uintptr_t)dst = (int16_t)consumed; else *(i32 *)(uintptr_t)dst = (i32)consumed; } continue; }
        std::string tok; const int limit = width ? width : INT_MAX;
        if (conv == 'd' || conv == 'i' || conv == 'u' || conv == 'o' || conv == 'x' || conv == 'X') {
            int c = in.get();
            if ((c == '-' || c == '+') && (int)tok.size() < limit) { tok += (char)c; c = in.get(); }
            int base = conv == 'o' ? 8 : conv == 'x' || conv == 'X' ? 16 : conv == 'i' ? 0 : 10;
            if ((base == 16 || base == 0) && c == '0' && (int)tok.size() < limit) {
                tok += '0'; c = in.get();
                if ((c == 'x' || c == 'X') && (int)tok.size() < limit) { tok += (char)c; c = in.get(); base = 16; } else if (base == 0) base = 8;
            }
            if (base == 0) base = 10;
            while (c >= 0 && (int)tok.size() < limit && digit_value(c) < base) { tok += (char)c; c = in.get(); }
            in.unget(c);
            const bool has_digit = tok.find_first_of("0123456789abcdefABCDEF") != std::string::npos;
            if (!has_digit) return c < 0 && !any_input ? -1 : assigned;
            any_input = true;
            if (!suppress) {
                const bool is_signed = conv == 'd' || conv == 'i';
                int bits = int_bits(len);
                u64 v = parse_integer<char>(tok.c_str(), nullptr, base, 64, is_signed);
                u64 dst = va.next();
                if (bits == 64) *(u64 *)(uintptr_t)dst = v; else if (bits == 32) *(u32 *)(uintptr_t)dst = (u32)v; else if (bits == 16) *(u16 *)(uintptr_t)dst = (u16)v; else *(u8 *)(uintptr_t)dst = (u8)v;
                ++assigned;
            }
            continue;
        }
        if (conv == 'e' || conv == 'E' || conv == 'f' || conv == 'F' || conv == 'g' || conv == 'G' || conv == 'a' || conv == 'A') {
            int c = in.get();
            while (c >= 0 && (int)tok.size() < limit && (isdigit(c) || c == '.' || c == 'e' || c == 'E' || c == '+' || c == '-' || c == 'x' || c == 'X' || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') || c == 'p' || c == 'P' || c == 'i' || c == 'n' || c == 'I' || c == 'N' || c == 't' || c == 'y')) { tok += (char)c; c = in.get(); }
            in.unget(c);
            char *end = nullptr; double v = strtod(tok.c_str(), &end);
            if (tok.empty() || end == tok.c_str()) return c < 0 && !any_input ? -1 : assigned;
            /* give back what the conversion did not use */
            for (size_t k = (size_t)(end - tok.c_str()); k < tok.size(); ++k) in.unget(1);
            any_input = true;
            if (!suppress) { u64 dst = va.next(); if (len == LEN_L || len == LEN_BIG_L || len == LEN_LL) *(double *)(uintptr_t)dst = v; else *(float *)(uintptr_t)dst = (float)v; ++assigned; }
            continue;
        }
        if (conv == 's' || conv == 'c' || conv == '[') {
            bool set[256] = {}; bool invert = false;
            if (conv == '[') {
                ++f; if (*f == '^') { invert = true; ++f; }
                if (*f == ']') { set[(u8)']'] = true; ++f; }
                while (*f && *f != ']') { if (f[1] == '-' && f[2] && f[2] != ']') { for (int k = (u8)f[0]; k <= (u8)f[2]; ++k) set[k] = true; f += 3; } else set[(u8)*f++] = true; }
                if (!*f) return assigned;
            }
            const int want = conv == 'c' ? (width ? width : 1) : limit;
            u64 dst = suppress ? 0 : va.next(); u64 size = (!suppress && secure) ? (u32)va.next() : ~0ULL;
            int c = in.get(); int n = 0;
            while (c >= 0 && n < want) {
                if (conv == 's' && c < 128 && (CTYPE[c] & C_SPACE)) break;
                if (conv == '[' && set[c] == invert) break;
                if (!suppress) { if ((u64)n + (conv == 'c' ? 0 : 1) >= size + (conv == 'c' ? 0 : 0) && (u64)n >= size - (conv == 'c' ? 0 : 1)) { if (size) SW(dst)[0] = 0; set_errno(U_ENOMEM); return assigned; } SW(dst)[n] = (char)c; }
                ++n; c = in.get();
            }
            in.unget(c);
            if (!n) return c < 0 && !any_input ? -1 : assigned;
            any_input = true;
            if (!suppress) { if (conv != 'c') SW(dst)[n] = 0; ++assigned; }
            continue;
        }
        set_errno(U_EINVAL); invalid("sscanf", "unsupported conversion"); return assigned;
    }
    return assigned;
}
static u64 g_vsscanf(u64 options, u64 buffer, u64 count, u64 fmt, u64 locale, u64 va) {
    (void)locale;
    if (!buffer || !fmt) { set_errno(U_EINVAL); invalid("__stdio_common_vsscanf", "null argument"); return ret_int(-1); }
    return ret_int(scan_string(options, S(buffer), (size_t)count, S(fmt), va));
}

/* ---------------------------------------------------------------- RTTI (vcruntime rtti.cpp semantics, image-relative) */
struct Pmd { i32 mdisp, pdisp, vdisp; };
struct Bcd { i32 type; u32 contained; Pmd where; u32 attributes; i32 hierarchy; };
struct Chd { u32 signature, attributes, count; i32 array; };
struct Col { u32 signature, offset, cd_offset; i32 type, hierarchy, self; };
enum { BCD_NOTVISIBLE = 1, BCD_AMBIGUOUS = 2, BCD_PRIVORPROTBASE = 4, BCD_HASPCHD = 0x40, CHD_MULTINH = 1, CHD_VIRTINH = 2 };
static const u64 IMAGE_BASE = 0x140000000ULL;
static inline const Col *col_of(u64 object) { return *(const Col **)(uintptr_t)(*(const u64 *)(uintptr_t)object - 8); }
static inline u64 base_of(const Col *c) { return c->signature == 0 ? IMAGE_BASE : (u64)(uintptr_t)c - (u64)(i64)c->self; }
static inline const char *td_name(u64 td) { return (const char *)(uintptr_t)(td + 16); }
static inline bool types_equal(u64 a, u64 b) { return a == b || !strcmp(td_name(a), td_name(b)); }
static u64 complete_object(u64 in) {
    const Col *c = col_of(in);
    u64 obj = in - c->offset;
    if (c->cd_offset) obj -= (i64)*(const i32 *)(uintptr_t)(in - c->cd_offset);
    return obj;
}
static i64 pmd_offset(u64 object, const Pmd &p) {
    i64 r = 0;
    if (p.pdisp >= 0) { r = p.pdisp; r += *(const i32 *)(uintptr_t)(*(const u64 *)(uintptr_t)(object + r) + p.vdisp); }
    return r + p.mdisp;
}
#define BCD_AT(ib, chd, i) ((const Bcd *)(uintptr_t)((ib) + ((const i32 *)(uintptr_t)((ib) + (chd)->array))[i]))
static const Bcd *find_si(const Col *c, u64 src, u64 target, u64 ib) {
    const Chd *h = (const Chd *)(uintptr_t)(ib + c->hierarchy);
    for (int pass = 0; pass < 2; ++pass)
        for (u32 i = 0; i < h->count; ++i) {
            const Bcd *b = BCD_AT(ib, h, i); u64 bt = ib + b->type;
            if (pass ? strcmp(td_name(bt), td_name(target)) : bt != target) continue;
            for (u32 j = i + 1; j < h->count; ++j) {
                const Bcd *sb = BCD_AT(ib, h, j);
                if (sb->attributes & BCD_PRIVORPROTBASE) return nullptr;
                u64 st = ib + sb->type;
                if (pass ? !strcmp(td_name(st), td_name(src)) : st == src) return b;
            }
            return nullptr;
        }
    return nullptr;
}
static const Bcd *find_mi(u64 complete, const Col *c, u64 src, i64 src_offset, u64 target, u64 ib) {
    const Chd *h = (const Chd *)(uintptr_t)(ib + c->hierarchy);
    const Bcd *target_bcd = nullptr, *source_bcd = nullptr; u32 n_target = 0, i_target = ~0u;
    for (u32 i = 0; i < h->count; ++i) {
        const Bcd *b = BCD_AT(ib, h, i);
        if (i - i_target > n_target && types_equal(ib + b->type, target)) {
            if (source_bcd) return (b->attributes & (BCD_NOTVISIBLE | BCD_AMBIGUOUS)) || (source_bcd->attributes & BCD_NOTVISIBLE) ? nullptr : b;
            target_bcd = b; i_target = i; n_target = b->contained;
        }
        if (types_equal(ib + b->type, src) && pmd_offset(complete, b->where) == src_offset) {
            if (target_bcd) {
                if (i - i_target <= n_target) {
                    if (!(target_bcd->attributes & BCD_HASPCHD)) return i_target == 0 && (b->attributes & BCD_NOTVISIBLE) ? nullptr : target_bcd;
                    const Chd *th = (const Chd *)(uintptr_t)(ib + target_bcd->hierarchy);
                    return BCD_AT(ib, th, i - i_target)->attributes & BCD_NOTVISIBLE ? nullptr : target_bcd;
                }
                return (target_bcd->attributes & (BCD_NOTVISIBLE | BCD_AMBIGUOUS)) || (b->attributes & BCD_NOTVISIBLE) ? nullptr : target_bcd;
            }
            source_bcd = b;
        }
    }
    return nullptr;
}
static const Bcd *find_vi(u64 complete, const Col *c, u64 src, i64 src_offset, u64 target, u64 ib) {
    const Chd *h = (const Chd *)(uintptr_t)(ib + c->hierarchy);
    const Bcd *down = nullptr, *cross_src = nullptr, *cross_tgt = nullptr, *target_bcd = nullptr;
    u32 n_target = 0, i_target = ~0u; bool down_allowed = true; i64 down_offset = -1;
    for (u32 i = 0; i < h->count; ++i) {
        const Bcd *b = BCD_AT(ib, h, i);
        if (i - i_target > n_target && types_equal(ib + b->type, target)) {
            if (!(b->attributes & (BCD_NOTVISIBLE | BCD_AMBIGUOUS))) cross_tgt = b;
            target_bcd = b; i_target = i; n_target = b->contained;
        }
        if (types_equal(ib + b->type, src) && pmd_offset(complete, b->where) == src_offset) {
            if (i - i_target <= n_target) {
                if (down_allowed) {
                    bool direct_public;
                    if (!(target_bcd->attributes & BCD_HASPCHD)) { if (i_target == 0 && (b->attributes & BCD_NOTVISIBLE)) down_allowed = false; direct_public = true; }
                    else {
                        const Chd *th = (const Chd *)(uintptr_t)(ib + target_bcd->hierarchy); const Bcd *sit = BCD_AT(ib, th, i - i_target);
                        if (sit->attributes & BCD_NOTVISIBLE) down_allowed = false;
                        direct_public = !(sit->attributes & BCD_PRIVORPROTBASE);
                    }
                    if (down_allowed && direct_public) {
                        i64 off = pmd_offset(complete, target_bcd->where);
                        if (down && down_offset != off) return nullptr;
                        down = target_bcd; down_offset = off;
                    }
                }
            } else if (!(b->attributes & (BCD_NOTVISIBLE | BCD_PRIVORPROTBASE))) cross_src = b;
        }
    }
    if (down_allowed && down) return down;
    if (cross_src && cross_tgt) return cross_tgt;
    return nullptr;
}
/* void *__RTDynamicCast(void *in, LONG vf_delta, void *src_type, void *target_type, BOOL is_reference) */
static u64 g_rt_dynamic_cast(u64 in, u64 vf_delta, u64 src, u64 target, u64 is_reference) {
    if (!in) return 0;
    const u64 complete = complete_object(in); const Col *c = col_of(in); const u64 ib = base_of(c);
    const Chd *h = (const Chd *)(uintptr_t)(ib + c->hierarchy);
    const Bcd *b;
    if (!(h->attributes & CHD_MULTINH)) b = find_si(c, src, target, ib);
    else {
        u64 p = in - (u64)(i64)(i32)vf_delta; i64 delta = (i64)(p - complete);
        b = (h->attributes & CHD_VIRTINH) ? find_vi(complete, c, src, delta, target, ib) : find_mi(complete, c, src, delta, target, ib);
    }
    if (!b) { if ((i32)is_reference && hooks.raise) hooks.raise("std::bad_cast", "Bad dynamic_cast!"); return 0; }
    return complete + (u64)pmd_offset(complete, b->where);
}
/* void *__RTtypeid(void *in) */
static u64 g_rt_typeid(u64 in) {
    if (!in) { if (hooks.raise) hooks.raise("std::bad_typeid", "Attempted a typeid of nullptr pointer!"); return 0; }
    const Col *c = col_of(in); return base_of(c) + (u64)(i64)c->type;
}
/* int __std_type_info_compare(const __std_type_info_data *, const __std_type_info_data *): data = {undecorated name, decorated name} */
static u64 g_type_info_compare(u64 a, u64 b) {
    if (a == b) return 0;
    return ret_int(strcmp(S(a + 8) + 1, S(b + 8) + 1));
}
/* const char *__std_type_info_name(__std_type_info_data *, __type_info_node *): the undecorated name, computed once and
   kept in the data's first field. Names of classes, structs, unions and enums in namespaces are produced here; a name
   this undecorator does not handle stops the run through the invalid-parameter path. */
static std::mutex type_name_lock;
static bool undecorate(const char *d, std::string &out) {
    /* ".?AVname@ns1@ns2@@" -> "class ns2::ns1::name" */
    if (d[0] != '.' || d[1] != '?' || d[2] != 'A') return false;
    const char *kind = d[3] == 'V' ? "class " : d[3] == 'U' ? "struct " : d[3] == 'T' ? "union " : d[3] == 'W' && d[4] == '4' ? "enum " : nullptr;
    if (!kind) return false;
    const char *p = d + (d[3] == 'W' ? 5 : 4);
    std::vector<std::string> parts;
    while (*p && *p != '@') {
        const char *q = p; while (*q && *q != '@') { if (*q == '?' || *q == '$') return false; ++q; }
        parts.emplace_back(p, (size_t)(q - p)); p = *q ? q + 1 : q;
    }
    if (parts.empty()) return false;
    out = kind;
    for (size_t i = parts.size(); i-- > 0;) { out += parts[i]; if (i) out += "::"; }
    return true;
}
static u64 g_type_info_name(u64 data, u64 node) {
    (void)node;
    std::lock_guard<std::mutex> lock(type_name_lock);
    u64 *cached = (u64 *)(uintptr_t)data;
    if (*cached) return *cached;
    std::string name;
    if (!undecorate(S(data + 8), name)) { invalid("__std_type_info_name", S(data + 8)); return 0; }
    char *copy = (char *)malloc(name.size() + 1); memcpy(copy, name.c_str(), name.size() + 1);
    *cached = (u64)(uintptr_t)copy; return *cached;
}
static u64 g_type_info_destroy_list(u64 node) { (void)node; return 0; } /* names stay until the process ends */

/* ---------------------------------------------------------------- the table */
#define I(name, fn) {name, INTEGER, (void *)(fn)}
static const Entry TABLE[] = {
    I("isalnum", g_isalnum), I("isalpha", g_isalpha), I("iscntrl", g_iscntrl), I("isdigit", g_isdigit), I("islower", g_islower),
    I("isprint", g_isprint), I("ispunct", g_ispunct), I("isspace", g_isspace), I("isupper", g_isupper), I("isxdigit", g_isxdigit),
    I("tolower", g_tolower), I("toupper", g_toupper),
    I("strcmp", g_strcmp), I("strncmp", g_strncmp), I("strcoll", g_strcoll), I("strcpy", g_strcpy), I("strncpy", g_strncpy),
    I("strncat", g_strncat), I("strcspn", g_strcspn), I("strpbrk", g_strpbrk), I("strchr", g_strchr), I("strrchr", g_strrchr),
    I("strstr", g_strstr), I("strcpy_s", g_strcpy_s), I("strncpy_s", g_strncpy_s), I("strlen", g_strlen),
    I("wcslen", g_wcslen), I("wcsnlen", g_wcsnlen), I("wcsncmp", g_wcsncmp), I("wcsrchr", g_wcsrchr), I("wcsstr", g_wcsstr),
    I("wcsncpy_s", g_wcsncpy_s), I("lstrlenA", g_lstrlenA), I("lstrlenW", g_lstrlenW),
    I("atoi", g_atoi), I("strtol", g_strtol), I("strtoul", g_strtoul), I("wcstoull", g_wcstoull),
    {"strtod", D_INTEGERS, (void *)g_strtod},
    I("abs", g_abs), I("labs", g_abs), I("llabs", g_llabs), I("MulDiv", g_muldiv),
    I("_byteswap_uint64", g_bswap64), I("_byteswap_ulong", g_bswap32), I("_byteswap_ushort", g_bswap16),
    I("srand", g_srand), I("rand", g_rand),
    I("calloc", g_calloc), I("realloc", g_realloc), I("_aligned_malloc", g_aligned_malloc), I("_aligned_free", g_aligned_free),
    I("_set_new_mode", g_set_new_mode), I("_get_heap_handle", g_get_heap_handle), I("LocalFree", g_local_free),
    I("_errno", g_errno_fn), I("strerror", g_strerror), I("strerror_s", g_strerror_s), I("_controlfp_s", g_controlfp_s),
    I("_configthreadlocale", g_configthreadlocale), I("setlocale", g_setlocale), I("localeconv", g_localeconv),
    I("_set_fmode", g_set_fmode), I("__p__commode", g_p_commode),
    I("_time64", g_time64), I("_localtime64", g_localtime64), I("_localtime64_s", g_localtime64_s), I("_gmtime64", g_gmtime64),
    I("_gmtime64_s", g_gmtime64_s), I("_mktime64", g_mktime64), I("clock", g_clock), I("strftime", g_strftime),
    {"_difftime64", D_INTEGERS, (void *)g_difftime64},
    I("__stdio_common_vsprintf", g_vsprintf), I("__stdio_common_vsprintf_s", g_vsprintf_s),
    I("__stdio_common_vswprintf", g_vswprintf), I("__stdio_common_vswprintf_s", g_vswprintf_s), I("__stdio_common_vsscanf", g_vsscanf),
    I("__RTDynamicCast", g_rt_dynamic_cast), I("__RTtypeid", g_rt_typeid), I("__std_type_info_compare", g_type_info_compare),
    I("__std_type_info_name", g_type_info_name), I("__std_type_info_destroy_list", g_type_info_destroy_list),
};
#undef I
/* floating-point functions: the host's libm (the same IEEE operations; transcendental results may differ from the UCRT's
   in the last place, which the original's own use of them tolerates) */
static float f_copysignf(float a, float b) { return copysignf(a, b); }
static const Entry MATH[] = {
    {"acosf", F_F, (void *)(float (*)(float))acosf}, {"asinf", F_F, (void *)(float (*)(float))asinf}, {"atanf", F_F, (void *)(float (*)(float))atanf},
    {"ceilf", F_F, (void *)(float (*)(float))ceilf}, {"cosf", F_F, (void *)(float (*)(float))cosf}, {"expf", F_F, (void *)(float (*)(float))expf},
    {"exp2f", F_F, (void *)(float (*)(float))exp2f}, {"floorf", F_F, (void *)(float (*)(float))floorf}, {"log10f", F_F, (void *)(float (*)(float))log10f},
    {"log2f", F_F, (void *)(float (*)(float))log2f}, {"logf", F_F, (void *)(float (*)(float))logf}, {"roundf", F_F, (void *)(float (*)(float))roundf},
    {"sinf", F_F, (void *)(float (*)(float))sinf}, {"sqrtf", F_F, (void *)(float (*)(float))sqrtf}, {"tanf", F_F, (void *)(float (*)(float))tanf},
    {"truncf", F_F, (void *)(float (*)(float))truncf},
    {"atan2f", F_FF, (void *)(float (*)(float, float))atan2f}, {"copysignf", F_FF, (void *)f_copysignf}, {"fmaxf", F_FF, (void *)(float (*)(float, float))fmaxf},
    {"fmodf", F_FF, (void *)(float (*)(float, float))fmodf}, {"powf", F_FF, (void *)(float (*)(float, float))powf}, {"nextafterf", F_FF, (void *)(float (*)(float, float))nextafterf},
    {"acos", D_D, (void *)(double (*)(double))acos}, {"asin", D_D, (void *)(double (*)(double))asin}, {"atan", D_D, (void *)(double (*)(double))atan},
    {"ceil", D_D, (void *)(double (*)(double))ceil}, {"cos", D_D, (void *)(double (*)(double))cos}, {"cosh", D_D, (void *)(double (*)(double))cosh},
    {"exp", D_D, (void *)(double (*)(double))exp}, {"fabs", D_D, (void *)(double (*)(double))fabs}, {"floor", D_D, (void *)(double (*)(double))floor},
    {"log", D_D, (void *)(double (*)(double))log}, {"log10", D_D, (void *)(double (*)(double))log10}, {"sin", D_D, (void *)(double (*)(double))sin},
    {"sinh", D_D, (void *)(double (*)(double))sinh}, {"sqrt", D_D, (void *)(double (*)(double))sqrt}, {"tan", D_D, (void *)(double (*)(double))tan},
    {"tanh", D_D, (void *)(double (*)(double))tanh},
    {"atan2", D_DD, (void *)(double (*)(double, double))atan2}, {"fmod", D_DD, (void *)(double (*)(double, double))fmod},
    {"pow", D_DD, (void *)(double (*)(double, double))pow}, {"nextafter", D_DD, (void *)(double (*)(double, double))nextafter},
    {"strtof", D_INTEGERS, nullptr}, /* placeholder kept out of lookup: strtof returns a float (see below) */
};
const Entry *lookup(const char *name) {
    for (const Entry &e : TABLE) if (!strcmp(e.name, name)) return &e;
    for (const Entry &e : MATH) if (e.fn && !strcmp(e.name, name)) return &e;
    return nullptr;
}
const Entry *entries(size_t *count) { *count = sizeof TABLE / sizeof TABLE[0]; return TABLE; }
/* strtof is not on the pass-through allow-list (it is an adapter of the executor, b_strtof): kept for the tests */
float strtof_owned(u64 s, u64 e) { return g_strtof(s, e); }
}
