#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
/* Contract test of the owned Microsoft C runtime subset (src/guest/boot/executor/guest_crt.cpp, guest_stdio.cpp).
 *
 * Every case calls the owned implementation the way the executor does (Microsoft x64 arguments as u64, a Microsoft
 * va_list = consecutive 8-byte slots) and records "case => result". On Windows the same case also runs on the system's
 * own Universal CRT and the two results must be identical; `guest_crt_tests --write-golden <file>` writes the UCRT's
 * results. On Linux the owned results are compared with that golden file (tests/data/guest_crt_golden.txt), which was
 * produced by the UCRT on Windows. No game data is involved.
 *
 *   guest_crt_tests [golden-file]          compare (Windows: with the UCRT; elsewhere: with the golden file)
 *   guest_crt_tests --write-golden <file>  (Windows) write the UCRT's results
 */
#include "guest_crt.h"
#include "guest_stdio.h"
#include <cmath>
#include <cerrno>
#include <ctime>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <map>
#include <typeinfo>
#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <windows.h>
extern "C" int __cdecl __stdio_common_vsprintf(unsigned __int64, char *, size_t, const char *, _locale_t, va_list);
extern "C" int __cdecl __stdio_common_vswprintf(unsigned __int64, wchar_t *, size_t, const wchar_t *, _locale_t, va_list);
extern "C" int __cdecl __stdio_common_vsscanf(unsigned __int64, const char *, size_t, const char *, _locale_t, va_list);
extern "C" void *__cdecl __RTDynamicCast(void *, long, void *, void *, int);
#else
#include <fcntl.h>
#include <unistd.h>
#endif

typedef unsigned long long u64;
static int failures, cases;
static std::vector<std::pair<std::string, std::string>> results; /* case, owned result */
static std::map<std::string, std::string> golden;
static bool have_golden, write_golden;
static FILE *golden_out;

static std::string esc(const std::string &s) {
    std::string r; char b[8];
    for (unsigned char c : s) { if (c < 32 || c > 126 || c == '\\') { snprintf(b, sizeof b, "\\x%02x", c); r += b; } else r += (char)c; }
    return r;
}
/* records one case: the owned result, compared with the reference (UCRT on Windows, golden elsewhere) */
static void check(const std::string &label, const std::string &owned, const std::string *reference) {
    ++cases;
    static std::map<std::string, int> seen; /* unique: the label and how many cases of that label came before */
    const std::string name = esc(label) + " @" + std::to_string(seen[label]++);
    const std::string o = esc(owned);
    if (write_golden) { fprintf(golden_out, "%s\t%s\n", name.c_str(), reference ? esc(*reference).c_str() : "(no reference)"); return; }
    std::string ref;
    if (reference) ref = esc(*reference);
    else if (have_golden) {
        auto it = golden.find(name);
        if (it == golden.end()) { ++failures; printf("MISSING from the golden file: %s\n", name.c_str()); return; }
        ref = it->second; if (ref == "(no reference)") return;
    }
    else return;
    if (o != ref) { ++failures; printf("MISMATCH %s\n   owned:     %s\n   reference: %s\n", name.c_str(), o.c_str(), ref.c_str()); }
}

/* ---- the owned functions, through the table as the executor calls them */
template <class F> static F fn(const char *name) {
    const gcrt::Entry *e = gcrt::lookup(name);
    if (!e) e = gstdio::lookup(name);
    if (!e) { printf("no owned entry for %s\n", name); exit(2); }
    return (F)e->fn;
}
typedef u64 (*I6)(u64, u64, u64, u64, u64, u64);
static int invalid_calls;
static void on_invalid(const char *f, const char *d) { ++invalid_calls; (void)f; (void)d; }
static void on_raise(const char *type, const char *message) { printf("raise %s: %s\n", type, message); }

/* a Microsoft va_list: the slots */
struct Va { u64 slot[16]; int n = 0; Va &i(long long v) { slot[n++] = (u64)v; return *this; } Va &d(double v) { memcpy(&slot[n++], &v, 8); return *this; } Va &p(const void *v) { slot[n++] = (u64)(uintptr_t)v; return *this; } };

static void printf_case(unsigned long long options, size_t count, const char *fmt, const Va &va) {
    char name[256]; snprintf(name, sizeof name, "sprintf[o=%llx,n=%zu] %s #%d", options, count, fmt, va.n);
    std::string owned_s, ref_s;
    {
        std::vector<char> buf(count ? count : 1, '#');
        int r = (int)fn<I6>("__stdio_common_vsprintf")(options, count ? (u64)(uintptr_t)buf.data() : 0, count, (u64)(uintptr_t)fmt, 0, (u64)(uintptr_t)va.slot);
        char t[32]; snprintf(t, sizeof t, "%d|", r); owned_s = t; owned_s.append(buf.data(), count);
    }
#ifdef _WIN32
    {
        std::vector<char> buf(count ? count : 1, '#');
        int r = __stdio_common_vsprintf(options, count ? buf.data() : nullptr, count, fmt, nullptr, (va_list)va.slot);
        char t[32]; snprintf(t, sizeof t, "%d|", r); ref_s = t; ref_s.append(buf.data(), count);
    }
    check(name, owned_s, &ref_s);
#else
    check(name, owned_s, nullptr);
#endif
}
static void wprintf_case(unsigned long long options, size_t count, const char16_t *fmt, const char *label, const Va &va) {
    char name[256]; snprintf(name, sizeof name, "swprintf[o=%llx,n=%zu] %s #%d", options, count, label, va.n);
    std::string owned_s, ref_s;
    {
        std::vector<char16_t> buf(count ? count : 1, u'#');
        int r = (int)fn<I6>("__stdio_common_vswprintf")(options, (u64)(uintptr_t)buf.data(), count, (u64)(uintptr_t)fmt, 0, (u64)(uintptr_t)va.slot);
        char t[32]; snprintf(t, sizeof t, "%d|", r); owned_s = t; for (size_t i = 0; i < count; ++i) { char h[8]; snprintf(h, sizeof h, "%04x ", buf[i]); owned_s += h; }
    }
#ifdef _WIN32
    {
        std::vector<wchar_t> buf(count ? count : 1, L'#');
        int r = __stdio_common_vswprintf(options, buf.data(), count, (const wchar_t *)fmt, nullptr, (va_list)va.slot);
        char t[32]; snprintf(t, sizeof t, "%d|", r); ref_s = t; for (size_t i = 0; i < count; ++i) { char h[8]; snprintf(h, sizeof h, "%04x ", buf[i]); ref_s += h; }
    }
    check(name, owned_s, &ref_s);
#else
    check(name, owned_s, nullptr);
#endif
}

/* Independent semantic checks: typed inputs, exact return value, termination, untouched tail and both buffer guards.
   These expectations do not come from the historical golden file. Windows also checks the UCRT against them. */
static void wprintf_contract_case(unsigned long long options, size_t count, const char16_t *fmt, const Va &va,
                                  const char16_t *expected_text) {
    const size_t length = gcrt::wlen(expected_text);
    std::vector<char16_t> expected(count + 2, u'#');
    const size_t copied = count ? (length < count ? length : count - 1) : 0;
    for (size_t i = 0; i < copied; ++i) expected[i + 1] = expected_text[i];
    if (count) expected[copied + 1] = 0;
    const int expected_result = options & 2 ? (int)length : !count ? -1 : length >= count ? -2 : (int)length;
    auto describe = [](int result, const auto &buffer) {
        std::string text = std::to_string(result) + "|";
        for (auto c : buffer) { char h[8]; snprintf(h, sizeof h, "%04x ", (unsigned)c); text += h; }
        return text;
    };
    const std::string reference = describe(expected_result, expected);
    char label[128]; snprintf(label, sizeof label, "swprintf typed contract[o=%llx,n=%zu]", options, count);
    std::vector<char16_t> buffer(count + 2, u'#');
    int result = (int)fn<I6>("__stdio_common_vswprintf")(options, (u64)(uintptr_t)(buffer.data() + 1), count,
                    (u64)(uintptr_t)fmt, 0, (u64)(uintptr_t)va.slot);
    check(label, describe(result, buffer), &reference);
#ifdef _WIN32
    std::vector<wchar_t> native(count + 2, L'#');
    result = __stdio_common_vswprintf(options, native.data() + 1, count, (const wchar_t *)fmt, nullptr, (va_list)va.slot);
    check(std::string(label) + " UCRT", describe(result, native), &reference);
#endif
}

static void printf_tests() {
    static const char16_t wide_hello[] = u"hello";
    const double nan_ind = [] { volatile double z = 0.0; return z / z; }();
    const double ties[] = {0.125, 0.375, 2.5, 0.5, 1.5, 1.005, 2.675, 0.045, 1e-310, 123456789.5, 9.995, 9.9999995, 0.0, -0.0, 1.0 / 3.0, 6.02214076e23, -1.25e-7,
                           1e300, 3.141592653589793, 0.000123456, 100.0, 1e15, 1e16, 1e17, 5e-5};
    const char *dfmt[] = {"%f", "%.2f", "%.1f", "%.0f", "%#.0f", "%e", "%.2e", "%.0e", "%E", "%g", "%.3g", "%.0g", "%#g", "%G", "%10.3f", "%-12.4e|", "%+f", "% g", "%010.2f", "%.15g", "%.17g", "%a", "%.3a", "%A", "%.20f"};
    for (const char *f : dfmt) for (double v : ties) printf_case(0x6, 64, f, Va().d(v));
    for (unsigned long long o : {0x0ULL, 0x6ULL, 0x26ULL, 0x8ULL, 0x10ULL})
        for (double v : {(double)INFINITY, -(double)INFINITY, nan_ind, -nan_ind, 1.5, 0.125}) for (const char *f : {"%f", "%e", "%g", "%5.1f", "%-8F|", "%010e", "%E", "%a"}) printf_case(o, 64, f, Va().d(v));
    const long long ints[] = {0, 1, -1, 42, -42, 2147483647LL, -2147483648LL, 4294967295LL, 0x7fffffffffffffffLL, (long long)0x8000000000000000ULL, 65535, -32768, 255, -128, 0x123456789aLL};
    const char *ifmt[] = {"%d", "%i", "%u", "%x", "%X", "%o", "%#x", "%#o", "%5d", "%-5d|", "%05d", "%+d", "% d", "%.3d", "%.0d", "%8.3d", "%ld", "%lu", "%lld", "%llu", "%I64d", "%I64x", "%I32d", "%Id", "%hd", "%hu", "%hhd", "%hhu", "%zd", "%zu", "%jd", "%td", "%llx", "%#llX", "%-+8d|", "%p", "%#p", "%20p|", "%c"};
    for (const char *f : ifmt) for (long long v : ints) if (strcmp(f, "%c") || (v >= 32 && v < 127)) printf_case(0x6, 64, f, Va().i(v));
    printf_case(0x6, 64, "%s|%10s|%-10s|%.3s|%5.2s", Va().p("abcdef").p("xy").p("left").p("truncate").p("zz"));
    printf_case(0x6, 64, "%s %s", Va().p(nullptr).p("x"));
    printf_case(0x6, 64, "%.3s|%8s", Va().p(nullptr).p(nullptr));
    printf_case(0x6, 64, "%ls|%S|%ws|%hs|%.2ls", Va().p(wide_hello).p(wide_hello).p(wide_hello).p("narrow").p(wide_hello));
    printf_case(0x6, 64, "%c%c%C%lc", Va().i('a').i('b').i('W').i('Z'));
    printf_case(0x6, 64, "%*d|%-*d|%.*f|%*.*s|", Va().i(6).i(42).i(6).i(42).i(3).d(3.14159).i(8).i(2).p("abc"));
    printf_case(0x6, 64, "%%|%5%|", Va());
    printf_case(0x6, 64, "%d %s %f %x %c %e", Va().i(-7).p("mix").d(-2.5).i(0xbeef).i('q').d(12345.678));
    /* buffer size and termination rules, every option set */
    for (unsigned long long o : {0x0ULL, 0x1ULL, 0x2ULL, 0x4ULL, 0x6ULL, 0x5ULL})
        for (size_t n : {(size_t)0, (size_t)1, (size_t)4, (size_t)5, (size_t)6, (size_t)32}) {
            printf_case(o, n, "hello", Va());
            printf_case(o, n, "%d-%s", Va().i(12).p("ab"));
            printf_case(o, n, "", Va());
        }
    /* wide output, legacy and standard specifiers */
    for (unsigned long long o : {0x4ULL, 0x6ULL, 0x2ULL, 0x0ULL}) {
        /* Without option 4, %s is narrow and %S is UTF-16. The original fixture passed "nar" to %S, reading beyond
           that literal. Keep the old golden's observed code units as an explicit terminated UTF-16 input, never as
           an assumption about adjacent literals. The readable typed cases below establish the actual contract. */
        static const char16_t historical_standard_s[] = {0x616e, 0x0072, 0x0072, 0};
        const bool legacy = (o & 4) != 0;
        const void *first = legacy ? (const void *)wide_hello : (const void *)"h";
        const void *second = legacy ? (const void *)"nar" : (const void *)historical_standard_s;
        wprintf_case(o, 32, u"%s|%S|%c|%C|%d", "%s|%S|%c|%C|%d", Va().p(first).p(second).i('w').i('n').i(-5));
        wprintf_case(o, 32, u"%hs|%ls|%hc|%lc", "%hs|%ls|%hc|%lc", Va().p("nar").p(wide_hello).i('x').i('y'));
        wprintf_case(o, 8, u"%d%d%d", "%d%d%d", Va().i(123).i(456).i(789));
        wprintf_case(o, 32, u"%5.2f|%x|%p", "%5.2f|%x|%p", Va().d(2.345).i(255).p((void *)0x1234));
        for (size_t count : {(size_t)0, (size_t)1, (size_t)8, (size_t)16, (size_t)17, (size_t)32}) {
            const void *typed_first = legacy ? (const void *)wide_hello : (const void *)"hello";
            const void *typed_second = legacy ? (const void *)"nar" : (const void *)u"nar";
            wprintf_contract_case(o, count, u"%s|%S|%c|%C|%d", Va().p(typed_first).p(typed_second).i('w').i('n').i(-5),
                                  u"hello|nar|w|n|-5");
            wprintf_contract_case(o, count, u"%hs|%ls|%hc|%lc", Va().p("nar").p(wide_hello).i('x').i('y'),
                                  u"nar|hello|x|y");
        }
    }
}

static void strtox_tests() {
    typedef u64 (*I3)(u64, u64, u64);
    const char *inputs[] = {"0", "123", "-123", "  +42abc", "2147483647", "2147483648", "-2147483648", "-2147483649", "4294967295", "4294967296",
                            "0x1A", "0X1aG", "0x", "010", "-0x80000000", "99999999999999999999", "  \t\n7", "abc", "", "-", "+0", "1e5", "0b101", "z"};
    const int bases[] = {0, 10, 16, 8, 2, 36};
    for (const char *in : inputs) for (int b : bases) {
        char name[160];
        for (int k = 0; k < 2; ++k) {
            const char *f = k ? "strtoul" : "strtol";
            snprintf(name, sizeof name, "%s(\"%s\",%d)", f, in, b);
            char *end = nullptr; *gcrt::guest_errno() = 0;
            u64 r = fn<I3>(f)((u64)(uintptr_t)in, (u64)(uintptr_t)&end, (u64)b);
            char o[96]; snprintf(o, sizeof o, "%u end+%d errno=%d", (unsigned)r, (int)(end - in), *gcrt::guest_errno());
#ifdef _WIN32
            char *e2 = nullptr; errno = 0; unsigned r2 = k ? (unsigned)strtoul(in, &e2, b) : (unsigned)strtol(in, &e2, b);
            char ref[96]; snprintf(ref, sizeof ref, "%u end+%d errno=%d", r2, (int)(e2 - in), errno);
            std::string rs = ref; check(name, o, &rs);
#else
            check(name, o, nullptr);
#endif
        }
        if (b == 10) {
            snprintf(name, sizeof name, "atoi(\"%s\")", in);
            *gcrt::guest_errno() = 0; u64 r = fn<u64 (*)(u64)>("atoi")((u64)(uintptr_t)in);
            char o[64]; snprintf(o, sizeof o, "%d", (int)(unsigned)r);
#ifdef _WIN32
            char ref[64]; snprintf(ref, sizeof ref, "%d", atoi(in)); std::string rs = ref; check(name, o, &rs);
#else
            check(name, o, nullptr);
#endif
        }
    }
}

static void ctype_tests() {
    const char *names[] = {"isalnum", "isalpha", "iscntrl", "isdigit", "islower", "isprint", "ispunct", "isspace", "isupper", "isxdigit", "tolower", "toupper"};
#ifdef _WIN32
    int (*native[])(int) = {isalnum, isalpha, iscntrl, isdigit, islower, isprint, ispunct, isspace, isupper, isxdigit, tolower, toupper};
#endif
    for (unsigned k = 0; k < 12; ++k) {
        std::string o, r;
        for (int c = -1; c <= 255; ++c) {
            char b[16]; snprintf(b, sizeof b, "%x,", (unsigned)fn<u64 (*)(u64)>(names[k])((u64)(unsigned)c)); o += b;
#ifdef _WIN32
            snprintf(b, sizeof b, "%x,", (unsigned)native[k](c)); r += b;
#endif
        }
#ifdef _WIN32
        check(names[k], o, &r);
#else
        check(names[k], o, nullptr);
#endif
    }
}

static void scanf_tests() {
    struct Out { int i[4]; unsigned u; long long ll; double d; float f; char s[32]; char c[4]; char set[32]; int n; };
    const char *cases[][2] = {{"12 34", "%d %d"}, {"-7x", "%dx"}, {"0x1f 077", "%i %i"}, {"abc def", "%s %s"}, {"3.5 2e3", "%f %lf"},
                              {"key=value", "%[^=]=%s"}, {"12345", "%3d%d"}, {"   9", "%d"}, {"", "%d"}, {"x", "%d"}, {"ab", "%c%c"},
                              {"100 200", "%d %n%d"}, {"ff", "%x"}, {"1 2 3", "%*d %d %d"}, {"9999999999", "%lld"}};
    for (auto &c : cases) {
        Out a; memset(&a, 0, sizeof a);
        Va va; const char *f = c[1];
        /* destinations, in the order the format consumes them */
        int ints = 0, strs = 0;
        for (const char *p = f; *p; ++p) {
            if (*p != '%') continue; ++p; if (*p == '%') continue; bool sup = *p == '*'; if (sup) continue;
            while (*p >= '0' && *p <= '9') ++p;
            bool l = false, ll = false; if (*p == 'l') { l = true; ++p; if (*p == 'l') { ll = true; ++p; } }
            if (*p == 'd' || *p == 'i' || *p == 'x' || *p == 'n') { if (ll) va.p(&a.ll); else va.p(&a.i[ints++ & 3]); }
            else if (*p == 'f') va.p(l ? (void *)&a.d : (void *)&a.f);
            else if (*p == 's' || *p == '[') { va.p(strs++ ? a.s : a.set); if (*p == '[') while (*p && *p != ']') ++p; }
            else if (*p == 'c') va.p(&a.c[strs++ & 3]);
        }
        int r = gcrt::scan_string(0, c[0], (size_t)-1, f, (u64)(uintptr_t)va.slot);
        char name[96], o[300]; snprintf(name, sizeof name, "sscanf(\"%s\",\"%s\")", c[0], f);
        snprintf(o, sizeof o, "%d|%d,%d,%d,%d|%lld|%g|%g|%s|%s|%c%c", r, a.i[0], a.i[1], a.i[2], a.i[3], a.ll, a.d, (double)a.f, a.s, a.set, a.c[0] ? a.c[0] : '.', a.c[1] ? a.c[1] : '.');
#ifdef _WIN32
        Out b; memset(&b, 0, sizeof b);
        Va vb = va; for (int k = 0; k < vb.n; ++k) vb.slot[k] = vb.slot[k] - (u64)(uintptr_t)&a + (u64)(uintptr_t)&b;
        int rr = __stdio_common_vsscanf(0, c[0], (size_t)-1, f, nullptr, (va_list)vb.slot);
        char ref[300]; snprintf(ref, sizeof ref, "%d|%d,%d,%d,%d|%lld|%g|%g|%s|%s|%c%c", rr, b.i[0], b.i[1], b.i[2], b.i[3], b.ll, b.d, (double)b.f, b.s, b.set, b.c[0] ? b.c[0] : '.', b.c[1] ? b.c[1] : '.');
        std::string rs = ref; check(name, o, &rs);
#else
        check(name, o, nullptr);
#endif
    }
}

/* RTTI: classes of this test, compiled with the Microsoft ABI on Windows; the owned cast against the vcruntime one */
struct RBase { virtual ~RBase() {} int b = 1; };
struct RLeft : RBase { int l = 2; };
struct ROther { virtual ~ROther() {} int o = 3; };
struct RMulti : RLeft, ROther { int m = 4; };
struct RVBase { virtual ~RVBase() {} int v = 5; };
struct RV1 : virtual RVBase { int a = 6; };
struct RV2 : virtual RVBase { int c = 7; };
struct RDiamond : RV1, RV2 { int d = 8; };
static void rtti_tests() {
#ifdef _WIN32
    typedef u64 (*Cast)(u64, u64, u64, u64, u64);
    Cast owned = fn<Cast>("__RTDynamicCast");
    RLeft left; RMulti multi; RDiamond diamond; RBase base;
    struct C { const char *name; void *in; long delta; const std::type_info *src, *dst; } cs[] = {
        {"RBase*->RLeft* (left)", (RBase *)&left, 0, &typeid(RBase), &typeid(RLeft)},
        {"RBase*->RLeft* (base)", &base, 0, &typeid(RBase), &typeid(RLeft)},
        {"RBase*->RMulti*", (RBase *)&multi, 0, &typeid(RBase), &typeid(RMulti)},
        {"ROther*->RLeft* (cross)", (ROther *)&multi, 0, &typeid(ROther), &typeid(RLeft)},
        {"ROther*->RMulti*", (ROther *)&multi, 0, &typeid(ROther), &typeid(RMulti)},
        {"RVBase*->RDiamond*", (RVBase *)&diamond, 0, &typeid(RVBase), &typeid(RDiamond)},
        {"RVBase*->RV2*", (RVBase *)&diamond, 0, &typeid(RVBase), &typeid(RV2)},
        /* RV1 has no vfptr of its own: the compiler passes the virtual base's vfptr and the distance to it */
        {"RV1*->RV2* (cross)", (RVBase *)(RV1 *)&diamond, (long)((char *)(RVBase *)(RV1 *)&diamond - (char *)(RV1 *)&diamond), &typeid(RV1), &typeid(RV2)},
        {"RLeft*->ROther* (left)", (RLeft *)&left, 0, &typeid(RLeft), &typeid(ROther)},
    };
    for (auto &c : cs) {
        if (getenv("GUEST_CRT_TRACE")) { printf("  rtti case %s\n", c.name); fflush(stdout); }
        u64 o = owned((u64)(uintptr_t)c.in, (u64)c.delta, (u64)(uintptr_t)c.src, (u64)(uintptr_t)c.dst, 0);
        void *r = __RTDynamicCast(c.in, c.delta, (void *)c.src, (void *)c.dst, 0);
        char a[64], b[64]; snprintf(a, sizeof a, "%lld", o ? (long long)(o - (u64)(uintptr_t)c.in) : -999999); snprintf(b, sizeof b, "%lld", r ? (long long)((u64)(uintptr_t)r - (u64)(uintptr_t)c.in) : -999999);
        std::string rs = b; check(std::string("rtti ") + c.name, a, &rs);
    }
    typedef u64 (*Tid)(u64);
    RBase *pb = &left; u64 t = fn<Tid>("__RTtypeid")((u64)(uintptr_t)pb);
    check("rtti typeid(left)", t == (u64)(uintptr_t)&typeid(*pb) ? "same" : "different", new std::string("same"));
#endif
}

/* streams: the owned layer and the UCRT on the same file contents and the same operation sequence */
static std::string fixture_directory;
static std::vector<std::string> fixture_files;
static void fixture_failure(const char *operation, const std::string &path, unsigned long error, const char *domain = "errno") {
    fprintf(stderr, "guest_crt fixture failure: operation=%s %s=%lu path=\"%s\" scratch=\"%s\" (retained)\n",
            operation, domain, error, path.c_str(), fixture_directory.c_str());
    exit(2);
}
static std::string temp_path(const char *tag) {
    if (fixture_directory.empty()) {
#ifdef _WIN32
        char base[4096]; DWORD length = GetTempPathA(sizeof base, base);
        if (!length || length >= sizeof base) fixture_failure("GetTempPathA", "", GetLastError(), "win32");
        std::string root(base, length);
        if (root.back() != '/' && root.back() != '\\') root += '/';
        for (unsigned attempt = 0; attempt < 128; ++attempt) {
            const std::string candidate = root + "fgo_guest_crt_" + std::to_string(GetCurrentProcessId()) + "_" +
                                          std::to_string(GetTickCount64()) + "_" + std::to_string(attempt);
            if (CreateDirectoryA(candidate.c_str(), nullptr)) { fixture_directory = candidate; break; }
            DWORD error = GetLastError();
            if (error != ERROR_ALREADY_EXISTS) fixture_failure("CreateDirectoryA", candidate, error, "win32");
        }
        if (fixture_directory.empty()) fixture_failure("CreateDirectoryA", root, ERROR_ALREADY_EXISTS, "win32");
#else
        const char *configured = getenv("TMPDIR");
        std::string root = configured && *configured ? configured : "/tmp";
        if (root[0] != '/') fixture_failure("absolute-TMPDIR-required", root, EINVAL);
        if (root.back() != '/') root += '/';
        const std::string pattern = root + "fgo_guest_crt_XXXXXX";
        std::vector<char> candidate(pattern.begin(), pattern.end()); candidate.push_back(0);
        if (!mkdtemp(candidate.data())) fixture_failure("mkdtemp", pattern, errno);
        fixture_directory = candidate.data();
#endif
    }
    const std::string path = fixture_directory + "/" + tag + ".bin";
    bool known = false; for (const auto &file : fixture_files) if (file == path) known = true;
    if (!known) fixture_files.push_back(path);
    return path;
}
static void cleanup_fixtures() {
    for (const auto &path : fixture_files)
        if (remove(path.c_str()) && errno != ENOENT) fixture_failure("remove", path, errno);
    if (fixture_directory.empty()) return;
#ifdef _WIN32
    if (!RemoveDirectoryA(fixture_directory.c_str())) fixture_failure("RemoveDirectoryA", fixture_directory, GetLastError(), "win32");
#else
    if (rmdir(fixture_directory.c_str())) fixture_failure("rmdir", fixture_directory, errno);
#endif
    fixture_directory.clear(); fixture_files.clear();
}
static void write_file(const std::string &p, const std::string &data) {
    FILE *f = fopen(p.c_str(), "wb"); if (!f) fixture_failure("fopen-write", p, errno);
    int error = fwrite(data.data(), 1, data.size(), f) != data.size() ? (errno ? errno : EIO) : 0;
    if (fclose(f) && !error) error = errno ? errno : EIO;
    if (error) fixture_failure("write-file", p, error);
}
static std::string read_file(const std::string &p) {
    std::string d; FILE *f = fopen(p.c_str(), "rb"); if (!f) fixture_failure("fopen-read", p, errno);
    char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f))) d.append(b, n);
    int error = ferror(f) ? (errno ? errno : EIO) : 0;
    if (fclose(f) && !error) error = errno ? errno : EIO;
    if (error) fixture_failure("read-file", p, error);
    return d;
}
/* one scripted sequence: 'c' fgetc, 'u' ungetc('Q'), 'r' fread 7, 'R' fread 5000, 't' ftell, 's' fseek(3,SET), 'S' fseek(-2,CUR), 'e' fseek(0,END),
   'g' fgets 10, 'p' buffer pointers (count), 'w' fputs "ab\ncd", 'W' fwrite 6000, 'f' fflush, 'E' feof/ferror, 'x' rewind */
template <class Ops> static std::string run_script(Ops &io, const char *script) {
    std::string out; char b[8192];
    for (const char *p = script; *p; ++p) {
        char t[64]; t[0] = 0;
        switch (*p) {
            case 'c': snprintf(t, sizeof t, "c%d ", io.getc()); break;
            case 'u': snprintf(t, sizeof t, "u%d ", io.ungetc('Q')); break;
            case 'r': { size_t n = io.read(b, 7); out += "r" + std::to_string(n) + ":" + std::string(b, n) + " "; break; }
            case 'R': { size_t n = io.read(b, 5000); unsigned h = 0; for (size_t i = 0; i < n; ++i) h = h * 31 + (unsigned char)b[i]; snprintf(t, sizeof t, "R%zu/%08x ", n, h); break; }
            case 't': snprintf(t, sizeof t, "t%lld ", io.tell()); break;
            case 's': snprintf(t, sizeof t, "s%d ", io.seek(3, SEEK_SET)); break;
            case 'S': snprintf(t, sizeof t, "S%d ", io.seek(-2, SEEK_CUR)); break;
            case 'e': snprintf(t, sizeof t, "e%d ", io.seek(0, SEEK_END)); break;
            case 'g': { char *r = io.gets(b, 10); out += r ? "g:" + std::string(b) + " " : "g-null "; break; }
            case 'p': snprintf(t, sizeof t, "p%d ", io.count()); break;
            case 'w': snprintf(t, sizeof t, "w%d ", io.puts("ab\ncd")); break;
            case 'W': { std::string big(6000, 'z'); for (size_t i = 0; i < big.size(); i += 100) big[i] = '\n'; snprintf(t, sizeof t, "W%zu ", io.write(big.data(), big.size())); break; }
            case 'f': snprintf(t, sizeof t, "f%d ", io.flush()); break;
            case 'E': snprintf(t, sizeof t, "E%d,%d ", io.eof() ? 1 : 0, io.error() ? 1 : 0); break;
            case 'x': io.rewind(); snprintf(t, sizeof t, "x "); break;
            case 'D': out += io.dump() + " "; break;
        }
        out += t;
    }
    return out;
}
struct OwnedIo {
    void *s;
    int getc() { return gstdio::fgetc(s); } int ungetc(int c) { return gstdio::ungetc(c, s); }
    size_t read(char *b, size_t n) { return gstdio::fread(b, 1, n, s); } long long tell() { return gstdio::ftell(s); }
    int seek(long long o, int w) { return gstdio::fseek(s, o, w); } char *gets(char *b, int n) { return gstdio::fgets(b, n, s); }
    int count() { char **base, **ptr; int *cnt; gstdio::buffer_pointers(s, &base, &ptr, &cnt); return *cnt; }
    int puts(const char *t) { return gstdio::fputs(t, s); } size_t write(const char *b, size_t n) { return gstdio::fwrite(b, 1, n, s); }
    int flush() { return gstdio::fflush(s); } int eof() { return gstdio::feof(s); } int error() { return gstdio::ferror(s); } void rewind() { gstdio::rewind(s); }
    std::string dump() { char **base, **ptr; int *cnt; gstdio::buffer_pointers(s, &base, &ptr, &cnt); char b[96]; snprintf(b, sizeof b, "[off%d cnt%d fl%x bs%d low%lld]", (int)(*ptr - *base), *cnt, ((int *)s)[5], ((int *)s)[8], gstdio::host_os().seek(((int *)s)[6], 0, SEEK_CUR)); return b; }
};
static void close_owned_fixture(OwnedIo &io, const std::string &path) {
    int error = io.error() ? (*gcrt::guest_errno() ? *gcrt::guest_errno() : EIO) : 0;
    if (gstdio::fclose(io.s) && !error) error = *gcrt::guest_errno() ? *gcrt::guest_errno() : EIO;
    if (error) fixture_failure("owned-stream-io", path, error, "guest_errno");
}
#ifdef _WIN32
struct NativeIo {
    FILE *f;
    int getc() { return fgetc(f); } int ungetc(int c) { return ::ungetc(c, f); }
    size_t read(char *b, size_t n) { return fread(b, 1, n, f); } long long tell() { return _ftelli64(f); }
    int seek(long long o, int w) { return _fseeki64(f, o, w); } char *gets(char *b, int n) { return fgets(b, n, f); }
    int count() { char **base, **ptr; int *cnt; _get_stream_buffer_pointers(f, &base, &ptr, &cnt); return *cnt; }
    int puts(const char *t) { return fputs(t, f); } size_t write(const char *b, size_t n) { return fwrite(b, 1, n, f); }
    int flush() { return fflush(f); } int eof() { return feof(f); } int error() { return ferror(f); } void rewind() { ::rewind(f); }
    std::string dump() { char **base, **ptr; int *cnt; _get_stream_buffer_pointers(f, &base, &ptr, &cnt); char b[96]; snprintf(b, sizeof b, "[off%d cnt%d fl%x bs%d low%lld]", (int)(*ptr - *base), *cnt, ((int *)f)[5], ((int *)f)[8], _lseeki64(_fileno(f), 0, SEEK_CUR)); return b; }
};
static void close_native_fixture(NativeIo &io, const std::string &path) {
    int error = io.error() ? (errno ? errno : EIO) : 0;
    if (fclose(io.f) && !error) error = errno ? errno : EIO;
    if (error) fixture_failure("native-stream-io", path, error);
}
#endif
static void stream_tests() {
    std::string crlf; for (int i = 0; i < 700; ++i) crlf += "line " + std::to_string(i) + "\r\n";
    std::string boundary(4095, 'a'); boundary += "\r\nZ\r\r\nend\r";     /* a CR at the end of the first 4096-byte block */
    std::string lf; for (int i = 0; i < 300; ++i) lf += "unix " + std::to_string(i) + "\n";
    std::string ctrlz = "before\r\n\x1a" "after\r\n";
    struct Data { const char *tag; std::string bytes; } datas[] = {{"crlf", crlf}, {"boundary", boundary}, {"lf", lf}, {"ctrlz", ctrlz}};
    const char *scripts[] = {"ccccuccttcR", "rtrtsrtSrtert", "gggtgtpctp", "RRRtEcE", "cpucpcpttxcc", "tsucrt", "rrrrrrrrRt", "DcDrDRDtD", "rDrrrrrrrDRDt"};
    for (auto &d : datas) for (const char *mode : {"rb", "rt", "r"}) for (const char *script : scripts) {
        const std::string path = temp_path(d.tag); write_file(path, d.bytes);
        char name[160]; snprintf(name, sizeof name, "stream %s %s %s", d.tag, mode, script);
#ifdef _WIN32
        int fd = _open(path.c_str(), _O_RDONLY | _O_BINARY);
#else
        int fd = open(path.c_str(), O_RDONLY);
#endif
        if (fd < 0) fixture_failure("open-owned-stream", path, errno);
        OwnedIo o{gstdio::open(fd, mode)}; if (!o.s) fixture_failure("owned-stream-open", path, *gcrt::guest_errno(), "guest_errno");
        std::string a = run_script(o, script); close_owned_fixture(o, path);
#ifdef _WIN32
        FILE *f = fopen(path.c_str(), mode); if (!f) fixture_failure("fopen-native-stream", path, errno);
        NativeIo n{f}; std::string b = run_script(n, script); close_native_fixture(n, path);
        check(name, a, &b);
#else
        check(name, a, nullptr);
#endif
    }
    /* writing: text and binary, then the file contents */
    const char *wscripts[] = {"wwtWtwft", "Wwwtff", "wtstwt"};
    for (const char *mode : {"wb", "wt", "w", "w+b", "w+t", "a", "ab"}) for (const char *script : wscripts) {
        const std::string path = temp_path("write");
        char name[160]; snprintf(name, sizeof name, "write %s %s", mode, script);
        write_file(path, "seed\n");
        const bool append = mode[0] == 'a', update = strchr(mode, '+') != nullptr;
#ifdef _WIN32
        int fd = _open(path.c_str(), (update ? _O_RDWR : _O_WRONLY) | _O_BINARY | _O_CREAT | (append ? _O_APPEND : _O_TRUNC), _S_IREAD | _S_IWRITE);
#else
        int fd = open(path.c_str(), (update ? O_RDWR : O_WRONLY) | O_CREAT | (append ? O_APPEND : O_TRUNC), 0644);
#endif
        if (fd < 0) fixture_failure("open-owned-stream", path, errno);
        OwnedIo o{gstdio::open(fd, mode)}; if (!o.s) fixture_failure("owned-stream-open", path, *gcrt::guest_errno(), "guest_errno");
        std::string a = run_script(o, script); close_owned_fixture(o, path); a += "|" + esc(read_file(path));
#ifdef _WIN32
        write_file(path, "seed\n");
        FILE *f = fopen(path.c_str(), mode); if (!f) fixture_failure("fopen-native-stream", path, errno);
        NativeIo n{f}; std::string b = run_script(n, script); close_native_fixture(n, path); b += "|" + esc(read_file(path));
        check(name, a, &b);
#else
        check(name, a, nullptr);
#endif
    }
}

static void misc_tests() {
    typedef u64 (*I1)(u64); typedef u64 (*I2)(u64, u64); typedef u64 (*I3)(u64, u64, u64);
    /* rand: the UCRT generator */
    fn<I1>("srand")(12345); std::string o; for (int i = 0; i < 8; ++i) o += std::to_string(fn<u64 (*)()>("rand")()) + ",";
#ifdef _WIN32
    srand(12345); std::string r; for (int i = 0; i < 8; ++i) r += std::to_string(rand()) + ",";
    check("rand", o, &r);
#else
    check("rand", o, nullptr);
#endif
    /* strcmp family: -1 / 0 / +1 */
    const char *pairs[][2] = {{"abc", "abd"}, {"abd", "abc"}, {"abc", "abc"}, {"", "a"}, {"\xff", "a"}, {"abc", "ab"}};
    for (auto &p : pairs) {
        char name[64]; snprintf(name, sizeof name, "strcmp(%s,%s)", esc(p[0]).c_str(), esc(p[1]).c_str());
        long long a = (long long)fn<I2>("strcmp")((u64)(uintptr_t)p[0], (u64)(uintptr_t)p[1]);
        char t[32]; snprintf(t, sizeof t, "%lld", a);
#ifdef _WIN32
        char u[32]; int (*volatile native_strcmp)(const char *, const char *) = strcmp; snprintf(u, sizeof u, "%lld", (long long)native_strcmp(p[0], p[1])); std::string rs = u; check(name, t, &rs);
#else
        check(name, t, nullptr);
#endif
    }
    /* strcpy_s / strncpy_s results */
    char buf[8]; invalid_calls = 0;
    u64 e1 = fn<I3>("strcpy_s")((u64)(uintptr_t)buf, sizeof buf, (u64)(uintptr_t)"1234567");
    u64 e2 = fn<I3>("strcpy_s")((u64)(uintptr_t)buf, sizeof buf, (u64)(uintptr_t)"12345678");
    u64 e3 = fn<u64 (*)(u64, u64, u64, u64)>("strncpy_s")((u64)(uintptr_t)buf, sizeof buf, (u64)(uintptr_t)"abcdefghij", ~0ULL);
    char t[96]; snprintf(t, sizeof t, "%llu %llu %llu '%s' invalid=%d", e1, e2, e3, buf, invalid_calls);
    check("strcpy_s family", t, new std::string("0 34 80 'abcdefg' invalid=1"));
    /* time: localtime / gmtime / mktime against the UCRT */
    const long long times[] = {0, 86399, 1700000000LL, 1681870541LL, 2000000000LL, 32535244799LL};
    for (long long tv : times) {
        int m[9]; memset(m, 0, sizeof m);
        u64 e = fn<I2>("_gmtime64_s")((u64)(uintptr_t)m, (u64)(uintptr_t)&tv);
        char a[128]; snprintf(a, sizeof a, "%llu %d %d %d %d %d %d %d %d %d", e, m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8]);
#ifdef _WIN32
        struct tm g; errno_t ge = _gmtime64_s(&g, &tv);
        char b[128]; snprintf(b, sizeof b, "%d %d %d %d %d %d %d %d %d %d", ge, g.tm_sec, g.tm_min, g.tm_hour, g.tm_mday, g.tm_mon, g.tm_year, g.tm_wday, g.tm_yday, g.tm_isdst);
        std::string rs = b; check("gmtime64_s " + std::to_string(tv), a, &rs);
#else
        check("gmtime64_s " + std::to_string(tv), a, nullptr);
#endif
    }
    {
        int m[9] = {30, 15, 10, 5, 3, 123, 0, 0, 0};
        char out[128]; for (const char *f : {"%Y-%m-%d %H:%M:%S", "%c", "%x %X", "%a %A %b %B %j %p %I %y %w", "%#c", "%#x", "%#d %#m %#H", "%%"}) {
            u64 n = fn<u64 (*)(u64, u64, u64, u64)>("strftime")((u64)(uintptr_t)out, sizeof out, (u64)(uintptr_t)f, (u64)(uintptr_t)m);
            std::string a = std::to_string(n) + ":" + out;
#ifdef _WIN32
            struct tm h = {}; h.tm_sec = 30; h.tm_min = 15; h.tm_hour = 10; h.tm_mday = 5; h.tm_mon = 3; h.tm_year = 123; char b[128]; size_t bn = strftime(b, sizeof b, f, &h);
            std::string rs = std::to_string(bn) + ":" + b; check(std::string("strftime ") + f, a, &rs);
#else
            check(std::string("strftime ") + f, a, nullptr);
#endif
        }
    }
    /* _controlfp_s: the abstract control word read back after each change (restored afterwards) */
    {
        typedef u64 (*Cfp)(u64, u64, u64); Cfp cfp = fn<Cfp>("_controlfp_s");
        unsigned saved = 0; cfp((u64)(uintptr_t)&saved, 0, 0);
        std::string a, b;
        const unsigned changes[][2] = {{0, 0}, {0x1000000, 0x3000000}, {0x2000000, 0x3000000}, {0x300, 0x300}, {0x100, 0x300}, {0x10, 0x10}, {0, 0x8001f}};
        for (auto &c : changes) { unsigned w = 0; cfp((u64)(uintptr_t)&w, c[0], c[1]); a += std::to_string(w) + ","; }
        cfp(0, saved, 0x8001f | 0x300 | 0x3000000);
#ifdef _WIN32
        for (auto &c : changes) { unsigned w = 0; _controlfp_s(&w, c[0], c[1]); b += std::to_string(w) + ","; }
        unsigned dummy; _controlfp_s(&dummy, saved, 0x8001f | 0x300 | 0x3000000);
        check("_controlfp_s", a, &b);
#else
        check("_controlfp_s", a, nullptr);
#endif
    }
}

int main(int argc, char **argv) {
    gcrt::set_hooks({on_invalid, on_raise});
    setvbuf(stdout, nullptr, _IONBF, 0);
    const char *golden_path = nullptr;
    if (argc == 3 && !strcmp(argv[1], "--write-golden")) {
#ifndef _WIN32
        printf("--write-golden needs the Windows UCRT\n"); return 2;
#endif
        write_golden = true; golden_out = fopen(argv[2], "wb"); if (!golden_out) { printf("cannot write %s\n", argv[2]); return 2; }
    } else if (argc == 2) golden_path = argv[1];
#ifndef _WIN32
    if (!golden_path) golden_path = "tests/data/guest_crt_golden.txt";
#endif
    if (golden_path) {
        FILE *g = fopen(golden_path, "rb");
        if (g) { char line[16384]; while (fgets(line, sizeof line, g)) { char *tab = strchr(line, '\t'); if (!tab) continue; *tab = 0; size_t n = strlen(tab + 1); while (n && (tab[1 + n - 1] == '\n' || tab[1 + n - 1] == '\r')) tab[1 + --n] = 0; golden[line] = tab + 1; } fclose(g); have_golden = true; }
        else { printf("no golden file %s\n", golden_path); return 2; }
    }
    const bool trace = getenv("GUEST_CRT_TRACE") != nullptr;
    if (trace) puts("[printf]"); printf_tests();
    if (trace) puts("[strtox]"); strtox_tests();
    if (trace) puts("[ctype]"); ctype_tests();
    if (trace) puts("[scanf]"); scanf_tests();
    if (trace) puts("[rtti]"); rtti_tests();
    if (trace) puts("[streams]"); stream_tests();
    if (trace) puts("[misc]"); misc_tests();
    if (write_golden) {
        int error = ferror(golden_out) ? (errno ? errno : EIO) : 0;
        if (fclose(golden_out) && !error) error = errno ? errno : EIO;
        if (error) fixture_failure("write-golden", argv[2], error);
        cleanup_fixtures(); printf("golden: %d cases written\n", cases); return 0;
    }
    if (!failures) cleanup_fixtures();
    else if (!fixture_directory.empty()) fprintf(stderr, "guest_crt retained scratch: %s\n", fixture_directory.c_str());
    printf("guest_crt: %d cases, %d mismatch(es)%s\n", cases, failures, have_golden ? " (golden file)" : "");
    return failures ? 1 : 0;
}
