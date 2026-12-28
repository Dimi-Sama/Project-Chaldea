/* The game's text streams: guest_msvcp_streams.inc against the Rust ones (src/runtime-rs/src/guest/streams.rs).
 *
 * No game data. The objects are made here, laid out as the game's: streams with their virtual base, and buffers of a class of
 * the "game" with its own virtual functions, which refuse characters, end early, or let a C++ exception pass. Both versions get
 * the same random calls on the same memory; every answer, every call back and all of the memory are compared after each one.
 * An address of a library's own object differs between the two: it is compared as "an address".
 *
 * streams_compare <first seed> <scenarios> */
#include <atomic>
#include <cmath>
#include <csetjmp>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#define LIFT_HAVE_STDINT
extern "C" {
#include "eh_instr.h"
#include "guest_streams.h"
}
#include "guest_crt.h"

/* ---- what the runner gives (guest_runner.h, whole_boot.cpp), small */
enum { RAX = 0, RCX = 8, RDX = 0x10, RSP = 0x20, R8_ = 0x80, R9_ = 0x88, XMM0_ = 0x1200 };
struct GT { u64 cur_ret = 0; int cur_imp = -1; };
typedef void (*adapter)(GT *, cpu_t *);
#define GUEST_IMAGE_BASE 0x140000000ull
#define HOSTFN_BASE 0x600000000000ull
#define HF_LIMIT 65536
static struct imp { const char *name; } IMPORTS[] = {{"?_Lock@?$basic_streambuf@DU?$char_traits@D@std@@@std@@UEAAXXZ"}, {"other"}};
static imp *find_import(u32 slot) { return slot == 1 ? &IMPORTS[0] : slot == 2 ? &IMPORTS[1] : nullptr; }
static bool in_image(u64) { return false; } /* its code is not in memory here: see thunk() */
static u64 rva_or(u64 a) { return a; }
static struct { char symbol[256]; u64 ret; } stop;

static std::vector<u64> lines;
static void put(u64 v) { lines.push_back(v); }
static u64 hash(const void *p, size_t n) { const u8 *b = (const u8 *)p; u64 h = 1469598103934665603ull; while (n--) h = (h ^ *b++) * 1099511628211ull; return h; }
static jmp_buf out;
static u64 stops, logs, passed, calls_back;
static void guest_abort(cpu_t *, const char *, unsigned long long) { put(0xDEAD); put(hash(stop.symbol, strlen(stop.symbol))); ++stops; longjmp(out, 1); }
static void blogf(const char *f, ...) { (void)f; ++logs; put(0x106); }
static std::vector<adapter> host_functions;
static u64 add_host_function(adapter f) { host_functions.push_back(f); return HOSTFN_BASE + 16 * (host_functions.size() - 1); }
static void hostfn(GT *t, cpu_t *s, unsigned i, u64) { host_functions[i](t, s); }
static int game_code(cpu_t *s, u64 pc, u64 at, const u64 *a, int n, u64 *result);
#define geh_callback_n game_code
#include "guest_msvcp_streams.inc"
#undef geh_callback_n
u64 gms::host_function(const char *, adapter fn) { return add_host_function(fn); }

static uint64_t rng_state;
static uint64_t next() { uint64_t z = rng_state += 0x9e3779b97f4a7c15ull; z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull; z = (z ^ z >> 27) * 0x94d049bb133111ebull; return z ^ z >> 31; }
static unsigned below(unsigned n) { return (unsigned)(next() % n); }
static bool chance(unsigned percent) { return below(100) < percent; }

/* ---- the game's memory and its class of buffers */
static const u32 ARENA = 0x4000, STREAM = 0x100, BUFFER = 0x100;
static const int STREAMS = 6, BUFFERS = 4, TEXT = 96;
static u8 *arena;
static GT thread_record;
static u64 stream_at(int i) { return (u64)arena + STREAM * (u64)i; }
static u64 buffer_at(int i) { return (u64)arena + 0x800 + BUFFER * (u64)i; }     /* +0x70: what the class adds */
static u64 text_at(int i) { return (u64)arena + 0x1000 + 0x100 * (u64)i; }        /* what it reads, then what it wrote */
static u64 table_at(int i) { return (u64)arena + 0x2000 + 0x80 * (u64)i; }        /* tables of functions, one for each buffer */
static const u64 BASES = 0x2800, SCRATCH = 0x2900, CALLBACK_NODES = 0x2a00, STACK_TOP = 0x3c00;
static const u64 CODE = GUEST_IMAGE_BASE + 0x1000; /* the class's functions: CODE + 16 * slot; the callback: CODE + 0x400 */
static bool rust;
static int trouble; /* percent */
static adapter find(const char *name) { return rust ? (adapter)fgo_guest_streams_lookup(name) : gms::lookup(name); }
#define SB(name) name "?$basic_streambuf@DU?$char_traits@D@std@@@std@@"
#define IS(name) name "?$basic_istream@DU?$char_traits@D@std@@@std@@"
#define OS(name) name "?$basic_ostream@DU?$char_traits@D@std@@@std@@"
#define BI(name) name "?$basic_ios@DU?$char_traits@D@std@@@std@@"

static int game_code(cpu_t *s, u64 pc, u64 at, const u64 *a, int n, u64 *result) {
    ++calls_back;
    put(0xCA); put(pc); put(at); put((u64)n); for (int i = 0; i < n; ++i) put(a[i]);
    if (trouble && chance(2)) { s->eh.pending = 1; ++passed; return 1; } /* a C++ exception */
    u64 r = 0;
    if (at == CODE + 0x400) { *result = 0; return 0; }
    const unsigned slot = (unsigned)(at - CODE) / 16;
    const u64 sb = a[0], more = sb + 0x70; /* the class's own: how much it may still give, how much it wrote */
    const int i = (int)((sb - buffer_at(0)) / BUFFER);
    auto through = [&](unsigned off) -> u64 { return M64(sb + off); };
    switch (slot) {
        case 3: /* overflow: room for some more, or the character straight away */
            if (chance((unsigned)trouble)) { r = (u32)-1; break; }
            r = (u32)a[1];
            if (M32(more + 4) < 64) M8(text_at(i) + TEXT + M32(more + 4)++) = (u8)a[1];
            break;
        case 6: case 7: /* underflow, uflow: the next few characters into view */
            if (!M32(more) || chance((unsigned)trouble)) { r = (u32)-1; break; }
            {
                u32 count = 1 + below(M32(more) < 5 ? M32(more) : 5), start = TEXT - M32(more);
                M32(more) -= count;
                M64(through(0x18)) = text_at(i) + start; M64(through(0x38)) = text_at(i) + start; M32(through(0x50)) = count;
                r = M8(text_at(i) + start);
                if (slot == 7) { M64(through(0x38)) += 1; M32(through(0x50)) -= 1; }
            }
            break;
        case 10: M64(a[1]) = 0x1234; M64(a[1] + 8) = a[2]; M64(a[1] + 16) = a[3] << 32 | a[4]; r = a[1]; break;
        case 13: r = chance((unsigned)trouble) ? (u32)-1 : 0; break;
        case 14: break;
        default: r = 0;
    }
    *result = r;
    return 0;
}
/* an address of ours, or of the library */
static u64 seen(u64 v) { return v >= 0x10000 && v < 0x800000000000ull && !(v >= (u64)arena && v < (u64)arena + ARENA) && !(v >= CODE && v < CODE + 0x1000) ? 0xADD5 : v; }
static cpu_t cpu;
static u64 call(const char *name, u64 a = 0, u64 b = 0, u64 c = 0, u64 d = 0) {
    cpu_t *s = &cpu;
    adapter f = find(name);
    if (!f) { printf("FAIL no such import: %s\n", name); exit(1); }
    R64(RAX) = 0xAAAA; R64(RCX) = a; R64(RDX) = b; R64(R8_) = c; R64(R9_) = d; R64(RSP) = (u64)arena + STACK_TOP;
    thread_record.cur_ret = 0x140001234ull + below(256); thread_record.cur_imp = (int)below(100);
    const u64 ret = thread_record.cur_ret; const int imp = thread_record.cur_imp;
    f(&thread_record, s);
    put(ret == thread_record.cur_ret && imp == thread_record.cur_imp);
    put((u64)s->eh.pending); put(s->eh.pending ? 0 : seen(R64(RAX))); s->eh.pending = 0;
    return R64(RAX);
}
static void put_memory() {
    u64 h = 1469598103934665603ull;
    for (u32 i = 0; i < ARENA; i += 8) { u64 v; memcpy(&v, arena + i, 8); if (i < 0x1000 || i >= 0x2000) v = seen(v); h = (h ^ v) * 1099511628211ull; h ^= h >> 31; }
    put(h);
    put(M32(M64((u64)arena + SCRATCH + 0xF0) + 8)); /* references of the locale */
}
static u64 ios_of(u64 stream) { return stream + (u64)(i64)(i32)M32(M64(stream) + 4); }

/* an implementation of the game's own: references that run out are noted, and it stays */
static u64 other_locale() { const u64 at = (u64)arena + SCRATCH + 0xC0; M64(at) = 0; M32(at + 8) = chance(50) ? 1 : 5; return at; }
static u64 counts[64];
static void prepare() {
    memset(arena, 0, ARENA); memset(&cpu, 0, sizeof cpu);
    trouble = chance(50) ? 0 : 1 + (int)below(12);
    for (int i = 0; i < 3; ++i) M32((u64)arena + BASES + 16 * (u64)i + 4) = i == 0 ? 0x10 : i == 1 ? 0x18 : 0x20;
    M64((u64)arena + SCRATCH + 0xF0) = call("?_Getgloballocale@locale@std@@CAPEAV_Locimp@12@XZ");
    static const char *const words[] = {"0", "12", "-7", "+44", "0x1F", "0xg", "077", "2147483647", "2147483648", "-2147483648", "-2147483649", "99999999999999999999", "+", "-", "abc", "zz", "9a", "00000000000000000000000000000000000000000000001"};
    for (int i = 0; i < BUFFERS; ++i) {
        std::string text;
        while (text.size() < (size_t)TEXT) { text += words[below(18)]; for (unsigned k = below(3); k > 0; --k) text += " \t\n\r\v,"[below(6)]; if (chance(5)) text += (char)below(256); }
        memcpy((void *)text_at(i), text.data(), (size_t)TEXT);
        const u64 sb = buffer_at(i);
        memset((void *)sb, 0xCC, 0x68);
        put(call(SB("??0") "IEAA@XZ", sb) == sb);
        const u64 library = M64(sb);
        if (i == 1) M64(M64(sb + 0x60) + 8) = other_locale();
        for (unsigned k = 0; k < 15; ++k) M64(table_at(i) + 8 * k) = CODE + 16 * k;
        M64(table_at(i) + 72) = M64(library + 72);                                      /* xsputn: the base's */
        for (unsigned k = 1; k < 3; ++k) if (chance(70)) M64(table_at(i) + 8 * k) = M64(library + 8 * k);
        if (chance(80)) M64(sb) = table_at(i);
        M32(sb + 0x70) = chance(15) ? 0 : 8 + below(TEXT - 8);
        if (chance(60)) { /* room to write */
            M64(sb + 0x10) = M64(sb + 0x30) = text_at(i) + TEXT + 64; M32(sb + 0x4c) = below(80);
        }
    }
    for (int i = 0; i < STREAMS; ++i) {
        const u64 st = stream_at(i), sb = chance(92) ? buffer_at((int)below(BUFFERS)) : 0;
        const bool own = chance(40); /* the library makes the virtual base; otherwise the game's class did */
        const int base = i < 2 ? 0 : i < 4 ? 1 : 2;
        memset((void *)st, 0xCC, STREAM); /* whatever was there */
        if (!own) { M64(st) = (u64)arena + BASES + 16 * (u64)base; call(BI("??0") "IEAA@XZ", ios_of(st)); if (chance(30)) for (int at : {8, 0x28, 0x30, 0x38, 0x50}) M64(ios_of(st) + at) = 0x7777; }
        const u64 standard = chance(10) ? 0x100 : 0; /* only the low byte counts; 1 stops the program: step() */
        if (base == 2) { if (!own) M64(st + 0x10) = (u64)arena + BASES + 16 + 0; call("??0?$basic_iostream@DU?$char_traits@D@std@@@std@@QEAA@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@@Z", st, sb, own); }
        else if (base == 0) call(IS("??0") "QEAA@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@_N@Z", st, sb, standard, own);
        else call(OS("??0") "QEAA@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@_N@Z", st, sb, standard, own);
        put((u64)(i32)M32(M64(st) + 4));
    }
    put_memory();
}
static void step() {
    const u64 is = stream_at(chance(60) ? (int)below(2) : 4 + (int)below(2)), os = stream_at(2 + (int)below(2)), sb = buffer_at((int)below(BUFFERS)), any = stream_at((int)below(STREAMS));
    const u64 ios = ios_of(any), scratch = (u64)arena + SCRATCH;
    static const u64 values[] = {0, 1, (u64)-1, 0x7fffffff, 0x80000000, 0x8000000000000000ull, 0x7fffffffffffffffull, 12345, 255};
    const u64 number = chance(50) ? values[below(9)] : next() >> below(64);
    const unsigned what = below(46);
    ++counts[what];
    put(0x57 + (u64)what);
    u64 r = 0;
    switch (what) {
        case 0: r = call("??7ios_base@std@@QEBA_NXZ", ios); break;
        case 1: r = call("??Bios_base@std@@QEBA_NXZ", ios); break;
        case 2: r = call("?good@ios_base@std@@QEBA_NXZ", ios); break;
        case 3: r = call("?flags@ios_base@std@@QEBAHXZ", ios); break;
        case 4: r = call("?width@ios_base@std@@QEBA_JXZ", ios); break;
        case 5: r = call("?width@ios_base@std@@QEAA_J_J@Z", ios, chance(10) ? 0 - (next() >> below(64)) % 5000000000000ull : below(30)); break;
        case 6: { M64(scratch + 0x40) = 0x77; if (chance(40)) M64(ios_of(any) + 0x40) ? (void)(M64(M64(ios_of(any) + 0x40) + 8) = other_locale()) : (void)0; if (chance(25)) break; r = call(SB("?getloc@") "QEBA?AVlocale@2@XZ", sb, scratch + 0x60); put(seen(r)); r = call("?imbue@ios_base@std@@QEAA?AVlocale@2@AEBV32@@Z", ios, scratch + 0x40, scratch + 0x60); break; }
        case 7: r = call(BI("?setstate@") "QEAAXH_N@Z", ios, below(8), next()); break;
        case 8: r = call(BI("?widen@") "QEBADD@Z", ios, next()); break;
        case 9: r = call(SB("?gptr@") "IEBAPEADXZ", sb); break;
        case 10: r = call(SB("?pptr@") "IEBAPEADXZ", sb); break;
        case 11: if ((i32)M32(sb + 0x4c) > 0 && M64(M64(sb + 0x40))) r = call(SB("?_Pninc@") "IEAAPEADXZ", sb); break;
        case 12: r = call(SB("?sputc@") "QEAAHD@Z", sb, next()); break;
        case 13: r = call(SB("?sputn@") "QEAA_JPEBD_J@Z", sb, text_at((int)below(BUFFERS)), chance(8) ? (u64)-3 : below(40)); break;
        case 14: r = call(SB("?sgetc@") "QEAAHXZ", sb); break;
        case 15: r = call(SB("?sbumpc@") "QEAAHXZ", sb); break;
        case 16: r = call(SB("?snextc@") "QEAAHXZ", sb); break;
        case 17: r = call(SB("?swap@") "IEAAXAEAV12@@Z", sb, buffer_at((int)below(BUFFERS))); break;
        case 18: r = call(IS("?_Ipfx@") "QEAA_N_N@Z", is, chance(50)); break;
        case 19: case 20: r = call(IS("?get@") "QEAAHXZ", is); break;
        case 21: r = call(IS("?peek@") "QEAAHXZ", is); break;
        case 22: case 23: case 24: M32(scratch) = 0x5a5a; r = call(IS("??5") "QEAAAEAV01@AEAH@Z", is, scratch); put(M32(scratch)); break;
        case 25: r = call(IS("?swap@") "IEAAXAEAV12@@Z", is, stream_at((int)below(2)));
            /* the states change places, the buffers do not */
            for (int i = 0; i < STREAMS; ++i) if (!M64(ios_of(stream_at(i)) + 0x48)) M32(ios_of(stream_at(i)) + 0x10) |= 4;
            break;
        case 26: r = call(OS("?_Osfx@") "QEAAXXZ", os); break;
        case 27: r = call(OS("?write@") "QEAAAEAV12@PEBD_J@Z", os, text_at((int)below(BUFFERS)), chance(8) ? (u64)-3 : below(40)); break;
        case 28: r = call(OS("?put@") "QEAAAEAV12@D@Z", os, next()); break;
        case 29: case 30: r = call(OS("??6") "QEAAAEAV01@H@Z", os, number); break;
        case 31: case 32: r = call(OS("??6") "QEAAAEAV01@_J@Z", os, number); break;
        case 33: r = call(OS("??6") "QEAAAEAV01@_K@Z", os, number); break;
        case 34: case 35: case 36: case 37: { /* floats: any kind of value */
            cpu_t *s = &cpu; double v = chance(20) ? (double)(i64)below(2000) / 8 : chance(10) ? INFINITY : chance(10) ? -NAN : std::ldexp((double)(i64)next(), (int)below(140) - 130);
            float f = (float)v; u64 bits = 0; const bool wide = what > 35;
            if (wide) memcpy(&bits, &v, 8); else memcpy(&bits, &f, 4);
            R64(XMM0_ + 0x40) = bits;
            r = call(wide ? OS("??6") "QEAAAEAV01@N@Z" : OS("??6") "QEAAAEAV01@M@Z", os); break; }
        case 38: r = call(OS("??6") "QEAAAEAV01@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@@Z", os, chance(90) ? sb : 0); break;
        case 39: r = call(OS("?tellp@") "QEAA?AV?$fpos@U_Mbstatet@@@2@XZ", os, scratch + 0x80); break;
        case 40: /* the game's inline functions */
            M32(ios + 0x18) = (u32)(next() & 0x3fff & ~(chance(50) ? 0x3000u : 0u)); break;
        case 41: M64(ios + 0x20) = chance(90) ? below(20) : 40 + below(80); M8(ios + 0x58) = (u8)" *0x"[below(4)]; break;
        case 42: if (!M64(ios + 0x48) && chance(70)) M64(ios + 0x48) = sb;
            M32(ios + 0x10) = (chance(80) ? 0 : 1 + below(7)) | (M64(ios + 0x48) ? 0u : 4u); break; /* clear() keeps badbit without a buffer */
        case 43:
            if (chance(3)) { /* a standard stream: refused */
                static const u64 spare = stream_at(STREAMS);
                if (chance(50)) call(IS("??0") "QEAA@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@_N@Z", spare, sb, 1, 1);
                else call(OS("??0") "QEAA@PEAV?$basic_streambuf@DU?$char_traits@D@std@@@1@_N@Z", spare, sb, 0x201, 1);
            }
            if (chance(10)) M64(ios + 0x30) = chance(50) ? 0x600 : 0;
            M64(ios + 0x50) = chance(50) || any == stream_at(3) ? 0 : any == stream_at(2) || chance(50) ? stream_at(3) : stream_at(2); break; /* never in a circle */
        case 44: M32(ios + 0x14) = chance(85) ? 0 : 1 + below(7);
            if (chance(30)) { u64 node = (u64)arena + CALLBACK_NODES; M64(node) = chance(50) ? node + 32 : 0; M32(node + 8) = 5; M64(node + 16) = CODE + 0x400; M32(node + 40) = 9; M64(node + 48) = CODE + 0x400; M64(ios + 0x38) = chance(60) ? node : 0; }
            break;
        case 45: M32(sb + 0x70) = below(TEXT); M32(sb + 0x74) = 0; break;
    }
    put(seen(r));
    put_memory();
}
static u64 cerr_uses;
static void library_objects() {
    const u64 at = (u64)arena + SCRATCH;
    memset(arena + SCRATCH, 0, 0xF0);
    for (const char *name : {"?id@?$codecvt@DDU_Mbstatet@@@std@@2V0locale@2@A", "?id@?$codecvt@_WDU_Mbstatet@@@std@@2V0locale@2@A", "?_BADOFF@std@@3_JB", "?cerr@std@@3V?$basic_ostream@DU?$char_traits@D@std@@@1@A", "?cout@std@@3HA"}) {
        const u64 object = rust ? fgo_guest_streams_data(name) : gms::data_object(name);
        put(object != 0);
        if (object) for (int i = 0; i < (name[1] == 'c' ? 13 : 1); ++i) put(name[1] == 'i' ? 0 : seen(M64(object + 8 * (u64)i)));
        if (name[1] == 'i') { put(call("??Bid@locale@std@@QEAA_KXZ", object)); put(M64(object)); }
    }
    M64(at) = 0; const u64 id = call("??Bid@locale@std@@QEAA_KXZ", at); put(id == call("??Bid@locale@std@@QEAA_KXZ", at)); put(id == M64(at)); static u64 last[2]; put(!last[rust] || id == last[rust] + 1); last[rust] = id;
    const u64 classic = call("?classic@locale@std@@SAAEBV12@XZ"), imp = call("?_Getgloballocale@locale@std@@CAPEAV_Locimp@12@XZ");
    put(M64(classic)); put(M64(classic + 8) == imp); put(seen(M64(imp))); put(M32(imp + 8)); for (int i = 2; i < 7; ++i) if (i != 5) put(M64(imp + 8 * (u64)i)); put(M8(M64(imp + 40)));
    for (u64 yes : {0, 1, 0x100}) { put(call("?_Init@locale@std@@CAPEAV_Locimp@12@_N@Z", yes) == imp); put(M32(imp + 8)); }
    call("?_Incref@facet@locale@std@@UEAAXXZ", imp); put(M32(imp + 8)); put(call("?_Decref@facet@locale@std@@UEAAPEAV_Facet_base@3@XZ", imp));
    for (int kind : {0, 3, 3, 9}) put(call("??0_Lockit@std@@QEAA@H@Z", at + 8, (u64)kind) == at + 8), put(M32(at + 8)), call("??1_Lockit@std@@QEAA@XZ", at + 8);
    call("??0_Lockit@std@@QEAA@H@Z", at + 8, 2); call("??0_Lockit@std@@QEAA@H@Z", at + 16, 2); call("??1_Lockit@std@@QEAA@XZ", at + 16); call("??1_Lockit@std@@QEAA@XZ", at + 8);
    /* the facet: through its own table */
    put(call("?_Getcat@?$codecvt@DDU_Mbstatet@@@std@@SA_KPEAPEBVfacet@locale@2@PEBV42@@Z", 0)); M64(at + 24) = 0;
    put(call("?_Getcat@?$codecvt@DDU_Mbstatet@@@std@@SA_KPEAPEBVfacet@locale@2@PEBV42@@Z", at + 24));
    const u64 facet = M64(at + 24); call("?_Getcat@?$codecvt@DDU_Mbstatet@@@std@@SA_KPEAPEBVfacet@locale@2@PEBV42@@Z", at + 24); put(M64(at + 24) == facet);
    put(M32(facet + 8)); call("?_Incref@facet@locale@std@@UEAAXXZ", facet); call("?_Incref@facet@locale@std@@UEAAXXZ", facet);
    put(call("?_Decref@facet@locale@std@@UEAAPEAV_Facet_base@3@XZ", facet));
    put(call("?always_noconv@codecvt_base@std@@QEBA_NXZ", facet));
    M64(at + 32) = table_at(0); M64(table_at(0) + 24) = HOSTFN_BASE + 16 * (u64)(rust ? 0 : 0); /* a class of the game's */
    cpu_t *s = &cpu;
    for (int slot = 3; slot < 10; ++slot) {
        const u64 f = M64(M64(facet) + 8 * (u64)slot), stack = (u64)arena + STACK_TOP;
        for (int i = 0; i < 8; ++i) M64(stack + 0x20 + 8 * (u64)i) = at + 0x80 + 8 * (u64)i;
        if (slot == 9) M64(stack + 0x20) = below(8);
        R64(RCX) = facet; R64(RDX) = at; R64(R8_) = 1000; R64(R9_) = 1000 + below(12); R64(RSP) = stack;
        hostfn(&thread_record, s, (unsigned)((f - HOSTFN_BASE) / 16), 0); put(R64(RAX));
    }
    put(hash(arena + SCRATCH + 0x80, 0x40));
    put(call("?_Decref@facet@locale@std@@UEAAPEAV_Facet_base@3@XZ", facet) == facet);
    R64(RCX) = facet; R64(RDX) = 1; hostfn(&thread_record, s, (unsigned)((M64(M64(facet)) - HOSTFN_BASE) / 16), 0); put(R64(RAX) == facet);
    { /* another facet, that stays; and what the functions say */
        u64 *mid = (u64 *)(at + 0x40); *mid = 0;
        call("?_Getcat@?$codecvt@DDU_Mbstatet@@@std@@SA_KPEAPEBVfacet@locale@2@PEBV42@@Z", at + 0x40);
        const u64 other = M64(at + 0x40), stack = (u64)arena + STACK_TOP;
        R64(RCX) = other; R64(RDX) = 0; hostfn(&thread_record, s, (unsigned)((M64(M64(other)) - HOSTFN_BASE) / 16), 0); put(R64(RAX) == other); put(M32(other + 8));
        for (int slot = 3; slot < 10; ++slot) {
            for (int i = 0; i < 8; ++i) M64(stack + 0x20 + 8 * (u64)i) = at + 0x80 + 8 * (u64)i;
            memset((void *)(at + 0x80), 0x33, 0x40); R64(RAX) = 0x99; R64(RCX) = other; R64(RDX) = at; R64(R8_) = 1000; R64(R9_) = 1008; R64(RSP) = stack;
            hostfn(&thread_record, s, (unsigned)((M64(M64(other) + 8 * (u64)slot) - HOSTFN_BASE) / 16), 0); put(R64(RAX)); put(hash((void *)(at + 0x80), 0x40));
        }
    }
    /* the base's own virtual functions, by the table that the library's constructor gives */
    const u64 sb = buffer_at(0); call(SB("??0") "IEAA@XZ", sb);
    for (int slot = 1; slot < 15; ++slot) { if (slot == 9) continue; R64(RAX) = 5; R64(RCX) = sb; R64(RDX) = at + 0x80; R64(R8_) = 7; hostfn(&thread_record, s, (unsigned)((M64(M64(sb) + 8 * (u64)slot) - HOSTFN_BASE) / 16), 0); put(R64(RAX)); }
    put(hash(arena + SCRATCH + 0x80, 0x40));
    call(SB("??1") "UEAA@XZ", sb); put(M64(sb + 0x60)); put(M32(imp + 8));
    call(SB("??0") "IEAA@XZ", sb);
    /* std::cerr */
    const u64 cerr_ = rust ? fgo_guest_streams_data("?cerr@std@@3V?$basic_ostream@DU?$char_traits@D@std@@@1@A") : gms::data_object("?cerr@std@@3V?$basic_ostream@DU?$char_traits@D@std@@@1@A");
    put(call(OS("??6") "QEAAAEAV01@H@Z", cerr_, 42) == cerr_); put(call(OS("?put@") "QEAAAEAV12@D@Z", cerr_, ' ') == cerr_); put(M32(ios_of(cerr_) + 0x10));
    memcpy((void *)(at + 0x80), "abc", 4); call(OS("?write@") "QEAAAEAV12@PEBD_J@Z", cerr_, at + 0x80, 3);
    for (u64 one : {(u64)(u32)-1, (u64)'!'}) { R64(RCX) = M64(ios_of(cerr_) + 0x48); R64(RDX) = one; hostfn(&thread_record, s, (unsigned)((M64(M64(M64(ios_of(cerr_) + 0x48)) + 24) - HOSTFN_BASE) / 16), 0); put(R64(RAX)); }
    if (rust) ++cerr_uses;
}
static void finish() {
    for (int i = 0; i < STREAMS; ++i) { call(BI("??1") "UEAA@XZ", ios_of(stream_at(i))); put_memory(); }
    for (int i = 0; i < BUFFERS; ++i) call(SB("??1") "UEAA@XZ", buffer_at(i));
    put_memory();
}
static std::string error_text;
static int rust_call(void *t, cpu_t *s, u64 fn, const u64 *a, int n, u64 *result) {
    GT *g = (GT *)t; const GT saved = *g; int ok = 1;
    if (fn >= HOSTFN_BASE && fn < HOSTFN_BASE + 16 * HF_LIMIT) {
        auto at = [&](int i) { return i < n ? a[i] : 0; };
        R64(RCX) = at(0); R64(RDX) = at(1); R64(R8_) = at(2); R64(R9_) = at(3);
        hostfn(g, s, (unsigned)((fn - HOSTFN_BASE) / 16), saved.cur_ret); *result = R64(RAX);
    } else ok = !game_code(s, saved.cur_ret, fn, a, n, result);
    *g = saved; return ok;
}
static void play(uint64_t seed) {
    lines.clear(); rng_state = seed;
    static int i;
    for (i = 0; i < 40; ++i) {
        if (!setjmp(out)) {
            if (i == 0) prepare(); else if (i == 1 && seed % 16 == 0) library_objects(); else if (i == 39) finish(); else step();
        } else cpu.eh.pending = 0;
    }
}
int main(int argc, char **argv) {
    const uint64_t first = argc > 1 ? strtoull(argv[1], nullptr, 0) : 0, runs = argc > 2 ? strtoull(argv[2], nullptr, 0) : 60000;
    arena = (u8 *)calloc(1, ARENA + 16); arena += -(uintptr_t)arena & 15;
    gms::init(); gms::init();
    static const fgo_guest_streams_host host = {rust_call, [](u64) { return 0; },
        [](void *t, cpu_t *s, const char *what) { snprintf(stop.symbol, sizeof stop.symbol, "MSVCP140.dll!%s", what); stop.ret = ((GT *)t)->cur_ret; guest_abort(s, "", 0); },
        [](void *, const char *text) { blogf("%s", text); }, [](const char *, fgo_guest_adapter fn) { return add_host_function((adapter)fn); },
        [](const void *b, size_t n) { error_text.append((const char *)b, n); }};
    fgo_guest_streams_init(&host); fgo_guest_streams_init(&host);
    if (fgo_guest_streams_lookup("nothing") || gms::lookup("nothing")) return 1;
    for (const auto &a : gms::ADAPTERS) if (!fgo_guest_streams_lookup(a.name)) { printf("FAIL missing in Rust: %s\n", a.name); return 1; }
    std::vector<u64> expected; u64 compared = 0;
    for (uint64_t n = 0; n < runs; ++n) {
        const uint64_t seed = first + n;
        rust = false; play(seed); expected.swap(lines);
        rust = true; play(seed); compared += lines.size();
        if (lines != expected) {
            size_t i = 0; while (i < lines.size() && i < expected.size() && lines[i] == expected[i]) ++i;
            printf("FAIL scenario %llu, line %zu of %zu and %zu\n  before:", (unsigned long long)seed, i, expected.size(), lines.size());
            for (size_t k = i > 16 ? i - 16 : 0; k < i; ++k) printf(" %llx", (unsigned long long)lines[k]);
            printf("\n  C++: "); for (size_t k = i; k < i + 6 && k < expected.size(); ++k) printf(" %llx", (unsigned long long)expected[k]);
            printf("\n  Rust:"); for (size_t k = i; k < i + 6 && k < lines.size(); ++k) printf(" %llx", (unsigned long long)lines[k]);
            printf("\n"); return 1;
        }
    }
    bool poor = false; for (int i = 0; i < 46; ++i) poor |= counts[i] < 1000;
    poor |= stops < 100 || logs < 100 || passed < 100 || error_text.size() != 7 * cerr_uses || error_text.substr(0, 14) != "42 abc!42 abc!";
    printf("streams: %llu scenarios, %llu values compared, 0 differences; called back %llu times, %llu exceptions passed, stopped %llu times, %llu notes, %zu characters of std::cerr\n",
        (unsigned long long)runs, (unsigned long long)compared, (unsigned long long)calls_back, (unsigned long long)passed, (unsigned long long)stops, (unsigned long long)logs, error_text.size());
    if (poor) printf("FAIL too little was played\n");
    return poor;
}
