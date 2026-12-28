/* The game's C++ exceptions and jumps: guest_eh.c and guest_nlj.c against the Rust ones (src/runtime-rs/src/guest/eh, jumps.rs).
 *
 * No game data. Each world is a made-up program: headers, an exception directory, functions with random prologs, states, try
 * blocks, catch blocks, cleanups, cookies, types; some of them damaged. A small interpreter plays the functions on a guest
 * stack: they call each other, throw, throw again, call back through the host, capture and jump. Both versions play the same
 * world from the same state, and everything that can be seen is written down: every event, the registers after every call,
 * the stack, the counters. Then the two are compared.
 *
 * eh_compare <part> <first seed> <worlds>: general, deep (nesting up to the limits), damaged */
#include <csetjmp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#define LIFT_HAVE_STDINT
extern "C" {
#include "eh_instr.h"
#include "guest_eh.h"
#include "guest_nlj.h"
#include "guest_msvcp.h"
}

#define FUNCTIONS(X) X(geh_init) X(geh_thread_bytes) X(geh_thread_init) X(geh_reset) X(geh_get_stats) X(geh_set_root_catch) X(geh_escaped) \
    X(geh_exception_type) X(geh_escaped_destroy) X(geh_callback) X(geh_callback_n) X(geh_throw) X(geh_walk) X(gnlj_init) \
    X(gnlj_thread_bytes) X(gnlj_thread_init) X(gnlj_get_stats) X(gnlj_status_text) X(gnlj_setjmp) X(gnlj_longjmp) \
    X(gmsvcp_init) X(gmsvcp_lookup) X(gmsvcp_calls)
extern "C" {
#define X(f) extern decltype(f) c_##f;
FUNCTIONS(X)
#undef X
}
struct Api {
#define X(f) decltype(&f) f;
    FUNCTIONS(X)
#undef X
};
#define X(f) c_##f,
static const Api C_API = {FUNCTIONS(X)};
#undef X
#define X(f) f,
static const Api RUST_API = {FUNCTIONS(X)};
#undef X
static const Api *api;

static uint64_t rng_state;
static uint64_t next() {
    uint64_t z = rng_state += 0x9e3779b97f4a7c15ull;
    z = (z ^ z >> 30) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ z >> 27) * 0x94d049bb133111ebull;
    return z ^ z >> 31;
}
static unsigned below(unsigned n) { return (unsigned)(next() % n); }
static bool chance(unsigned percent) { return below(100) < percent; }

enum { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI };
static unsigned reg(int i) { return i < 8 ? 8u * i : 0x40u + 8u * i; }
#define G(i) R64(reg(i))
#define V(n) R128(0x1200 + 0x40 * (n))
#define RIP 0x288
#define MXCSR 0x1094

/* ---- the made-up program ---- */
static const u64 ROOT = 0x00C0FFEE0000BEEFull;
static const u32 IMAGE = 0x80000, FN_BYTES = 0x800, FN_BASE = 0x1000, EXTRA = 0xF000, DATA = 0x10000;
static const u32 H_CXX = 0x500, H_GS = 0x510, H_GS_CXX = 0x520, H_SEH = 0x530, H_ODD = 0x540, COOKIE_AT = 0x600;
static const u32 AT_SLOT = 0x20, AT_COOKIE = 0x28, AT_OBJECT = 0x30, AT_CAUGHT = 0x70, AT_SAVES = 0x90;
static u8 *image, *stack_memory, *heap;
static const unsigned STACK = 0x200000, BUFFERS = 12;
#define VA(rva) ((u64)image + (rva))
static void w32(u32 rva, u32 v) { memcpy(image + rva, &v, 4); }
static void w64(u32 rva, u64 v) { memcpy(image + rva, &v, 8); }

struct Op { int op, info; u32 value; };
struct Site { u32 pc; bool resume; };
struct Region { /* a piece of code with a frame of its own */
    u32 begin; int fn, kind; /* 0 function, 1 catch block, 2 cleanup, 3 destructor, 4 copy constructor, 5 a jump to an import */
    u32 next; /* catch block: where the function goes on */
    std::vector<Site> sites;
};
struct Fn {
    u32 begin; std::vector<Op> prolog; int frame_register; u32 frame_offset, info; int handler; bool chained;
    std::vector<int> saved; std::vector<int> saved_vectors;
};
struct Frames { u32 begin, end, unwind; };
static std::vector<Region> regions;
static std::vector<Fn> fns;
static std::vector<Frames> directory;
static std::vector<u32> throwables, error_infos;
static u32 data_at;
static u32 data(u32 bytes, u32 align = 4) { data_at = (data_at + align - 1) & ~(align - 1); u32 at = data_at; data_at += bytes; if (data_at > IMAGE) { printf("the made-up image is too small\n"); exit(2); } return at; }
static Region *region_at(u64 va) {
    for (auto &r : regions) if (VA(r.begin) == va) return &r;
    return nullptr;
}

static std::vector<u32> types;
static u32 make_type(const char *name) { u32 at = data(16 + (u32)strlen(name) + 1, 8); strcpy((char *)image + at + 16, name); return at; }
static u32 table_v, table_w;
static u32 dtor, copier, thunk;
static u32 make_throwable(bool plain) { /* plain: no virtual bases, for the library's errors */
    unsigned n = 1 + below(4);
    u32 list = data(4 + 4 * n), info = data(16);
    w32(list, n);
    for (unsigned i = 0; i < n; ++i) {
        u32 c = data(28);
        bool simple = chance(35);
        w32(c, (simple ? 1 : 0) | (chance(10) ? 2 : 0) | (chance(30) ? 4 : 0) | (chance(5) ? 0x10 : 0));
        w32(c + 4, types[below((unsigned)types.size())]);
        w32(c + 8, 8 * below(3));
        w32(c + 12, plain || chance(60) ? (u32)-1 : simple ? 8 * below(2) : 8 + 8 * below(2));
        w32(c + 16, 4 * below(4));
        w32(c + 20, chance(50) ? 8 : 4 * (1 + below(6)));
        w32(c + 24, chance(40) ? copier : 0);
        w32(list + 4 + 4 * i, c);
    }
    w32(info, chance(75) ? 0 : below(8));
    w32(info + 4, chance(60) ? dtor : 0);
    w32(info + 12, list);
    return info;
}

/* one function: a tree of cleanups and try blocks */
struct Build {
    int fn; u32 code_end, funclets_at;
    struct State { int to; u32 action; }; std::vector<State> states;
    struct Handler { u32 adjectives, type; int object; u32 code; };
    struct Block { int low, high, catch_high; std::vector<Handler> handlers; }; std::vector<Block> blocks;
    struct Point { u32 at; int state; }; std::vector<Point> points;
    std::vector<u32> catch_codes;

    u32 funclet() { u32 at = funclets_at; funclets_at += 0x40; return at; }
    void emit(u32 &cursor, int state) { points.push_back({cursor, state}); cursor += 4; }
    void site(size_t region, u32 &cursor, bool resume) { regions[region].sites.push_back({cursor, resume}); cursor += 4; }
    void body(size_t region, u32 &cursor, u32 end, int state, int depth) {
        for (int n = 1 + (int)below(3); n > 0 && cursor + 0x30 < end; --n) {
            site(region, cursor, false);
            unsigned what = below(100);
            if (depth >= 3 || states.size() > 24) continue;
            if (what < 35) {
                int s = (int)states.size();
                u32 action = 0;
                if (chance(80) && funclets_at + 0x40 <= code_end) {
                    action = funclet();
                    regions.push_back({action, fn, 2, 0, {{action + 0x20, false}}});
                }
                states.push_back({state, action});
                emit(cursor, s); body(region, cursor, end, s, depth + 1); emit(cursor, state);
            } else if (what < 85 && funclets_at + 0x40 <= code_end) {
                int low = (int)states.size();
                states.push_back({state, 0});
                emit(cursor, low); body(region, cursor, end, low, depth + 1); emit(cursor, state);
                u32 next = cursor; site(region, cursor, true);
                Block b; b.low = low; b.high = (int)states.size() - 1;
                int c = (int)states.size();
                states.push_back({state, 0});
                size_t place = blocks.size();
                bool before = chance(50);
                if (before) blocks.push_back(b);
                for (int k = 1 + (int)below(3); k > 0 && funclets_at + 0x40 <= code_end; --k) {
                    Handler h;
                    h.type = chance(20) ? 0 : types[below((unsigned)types.size())];
                    h.adjectives = (chance(50) ? 8 : 0) | (chance(40) ? 7 : 0) | (chance(5) ? 0x80 : 0);
                    h.object = h.type && chance(75) ? (int)AT_CAUGHT : 0;
                    h.code = funclet();
                    regions.push_back({h.code, fn, 1, next, {}});
                    size_t inner = regions.size() - 1;
                    u32 at = h.code; points.push_back({at, c}); at += 0x14;
                    body(inner, at, h.code + 0x40 + 0x10, c, depth + 1);
                    b.handlers.push_back(h);
                }
                b.catch_high = (int)states.size() - 1;
                if (before) blocks[place] = b; else blocks.push_back(b);
            }
        }
    }
    u32 write(u32 slot) {
        u32 map = data(8 * (u32)states.size() + 8);
        for (size_t i = 0; i < states.size(); ++i) { w32(map + 8 * (u32)i, (u32)states[i].to); w32(map + 8 * (u32)i + 4, states[i].action); }
        u32 tries = data(20 * (u32)blocks.size() + 4);
        for (size_t i = 0; i < blocks.size(); ++i) {
            const Block &b = blocks[i];
            u32 list = data(20 * (u32)b.handlers.size() + 4), t = tries + 20 * (u32)i;
            w32(t, (u32)b.low); w32(t + 4, (u32)b.high); w32(t + 8, (u32)b.catch_high); w32(t + 12, (u32)b.handlers.size()); w32(t + 16, list);
            for (size_t k = 0; k < b.handlers.size(); ++k) {
                const Handler &h = b.handlers[k]; u32 at = list + 20 * (u32)k;
                w32(at, h.adjectives); w32(at + 4, h.type); w32(at + 8, (u32)h.object); w32(at + 12, h.code); w32(at + 16, 0x38);
            }
        }
        /* by address, the function first */
        for (size_t i = 1; i < points.size(); ++i) for (size_t k = i; k && points[k].at < points[k - 1].at; --k) std::swap(points[k], points[k - 1]);
        u32 ip = data(8 * (u32)points.size() + 4);
        for (size_t i = 0; i < points.size(); ++i) { w32(ip + 8 * (u32)i, points[i].at); w32(ip + 8 * (u32)i + 4, (u32)points[i].state); }
        u32 magic = 0x19930520 + below(3), at = data(40);
        u32 f[10] = {magic, (u32)states.size(), map, (u32)blocks.size(), tries, (u32)points.size(), ip, slot, 0, 1u | (chance(4) ? 4u : 0u)};
        memcpy(image + at, f, sizeof f);
        return at;
    }
};

static u32 write_unwind(const std::vector<Op> &prolog, int frame_register, u32 frame_offset, unsigned flags) {
    std::vector<u8> c;
    for (size_t i = prolog.size(); i-- > 0;) {
        const Op &o = prolog[i];
        c.push_back((u8)(4 * (i + 1))); c.push_back((u8)(o.op | o.info << 4));
        u32 v = o.value; int size = 0;
        switch (o.op) {
            case 1: if (o.info) size = 4; else { v /= 8; size = 2; } break;
            case 4: v /= 8; size = 2; break;
            case 8: v /= 16; size = 2; break;
            case 5: case 9: size = 4; break;
        }
        for (int k = 0; k < size; ++k) c.push_back((u8)(v >> 8 * k));
    }
    u32 at = data(4 + (u32)c.size() + 2 + 80);
    image[at] = (u8)(1 | flags << 3); image[at + 1] = (u8)(4 * prolog.size()); image[at + 2] = (u8)(c.size() / 2);
    image[at + 3] = (u8)(frame_register | frame_offset / 16 << 4);
    memcpy(image + at + 4, c.data(), c.size());
    return at;
}
static u32 after_codes(u32 unwind) { return unwind + 4 + 2 * ((image[unwind + 2] + 1u) & ~1u); }
static void cookie_data(u32 at) {
    if (chance(70)) { w32(at, AT_COOKIE | 1); return; }
    w32(at, 4 | 1); w32(at + 4, AT_COOKIE + 8); w32(at + 8, 8); /* aligned frame: ((frame + n) & -8), cookie at 0 of it - the interpreter puts it there */
}
static void add_directory(u32 begin, u32 end, u32 unwind) { directory.push_back({begin, end, unwind}); }

static void make_function(int id, unsigned part) {
    Fn f; f.begin = FN_BASE + FN_BYTES * (u32)id; f.frame_register = 0; f.frame_offset = 0; f.info = 0;
    unsigned kind = below(100);
    f.handler = kind < 70 ? (chance(30) ? GEH_H_GS_CXX3 : GEH_H_CXX3) : kind < 80 ? GEH_H_GS : kind < 96 ? GEH_H_NONE : kind < 98 || part != 2 ? GEH_H_SEH : GEH_H_UNKNOWN;
    if (part == 1) f.handler = GEH_H_CXX3;
    static const int keep[] = {RBX, RBP, RSI, RDI, 12, 13, 14, 15};
    bool framed = chance(40);
    for (int r : keep) if (chance(30) || (framed && r == RBP)) { f.prolog.push_back({0, r, 0}); f.saved.push_back(r); }
    if (chance(30)) f.prolog.push_back({2, (int)below(16), 0}), f.prolog.back().value = 8u * (u32)f.prolog.back().info + 8;
    u32 alloc = AT_SAVES + 0x100 + 8 * below(8);
    f.prolog.push_back({1, chance(30) ? 1 : 0, alloc});
    if (framed) { f.frame_register = RBP; f.frame_offset = 16 * below(8); f.prolog.push_back({3, 0, 0}); }
    u32 save = AT_SAVES;
    for (int r : {(int)RSI, (int)RDI, 12, 13}) {
        bool have = false; for (int q : f.saved) have |= q == r;
        if (!have && chance(25)) { f.prolog.push_back({chance(30) ? 5 : 4, r, save}); save += 8; f.saved.push_back(r); }
    }
    save = (save + 15) & ~15u;
    for (int x = 6; x < 12; ++x) if (chance(20)) { f.prolog.push_back({chance(30) ? 9 : 8, x, save}); save += 16; f.saved_vectors.push_back(x); }
    f.chained = chance(25);
    size_t own = regions.size();
    regions.push_back({f.begin, id, 0, 0, {}});
    Build b; b.fn = id; b.funclets_at = f.begin + 0x200; b.code_end = f.begin + FN_BYTES;
    size_t first = regions.size();
    bool cxx = f.handler == GEH_H_CXX3 || f.handler == GEH_H_GS_CXX3;
    u32 cursor = f.begin + 0x60;
    b.points.push_back({f.begin, -1});
    if (cxx) while (cursor < f.begin + 0x100 || chance(50)) { if (cursor + 0x60 > f.begin + 0x1f0) break; b.body(own, cursor, f.begin + 0x1f0, -1, 0); }
    else for (int i = 0; i < 6; ++i) { regions[own].sites.push_back({cursor, false}); cursor += 0x30; }
    if (cxx) { f.info = b.write(AT_SLOT); if (part == 2 && chance(6)) { /* not another place for the tables or more try blocks: neither version checks those, and both would read anywhere, or turn in circles */
        const u32 field = below(10); w32(f.info + 4 * (field == 2 || field == 4 ? 3 : field), (field >= 2 && field <= 4) || below(2) ? 0 : rng_state & 0xff); } }
    static const u32 handler_rva[] = {0, H_CXX, H_GS, H_GS_CXX, H_SEH, H_ODD};
    unsigned flags = f.handler ? (chance(92) || part == 1 ? 3 : 1 + below(2)) : 0;
    u32 unwind = write_unwind(f.prolog, f.frame_register, f.frame_offset, flags), at = after_codes(unwind);
    if (f.handler) {
        w32(at, handler_rva[f.handler]);
        if (cxx) w32(at + 4, f.info);
        if (f.handler == GEH_H_GS) cookie_data(at + 4);
        if (f.handler == GEH_H_GS_CXX3) cookie_data(at + 8);
        if (f.handler == GEH_H_SEH) { /* scopes: some __finally, some __except */
            u32 n = 1 + below(3); w32(at + 4, n);
            for (u32 i = 0; i < n; ++i) {
                u32 from = f.begin + 0x60 + 0x30 * below(6) - 8 * below(2);
                w32(at + 8 + 16 * i, from); w32(at + 12 + 16 * i, from + 0x30 * (1 + below(3))); w32(at + 16 + 16 * i, 1);
                w32(at + 20 + 16 * i, chance(35) ? 0 : regions[own].sites[below(6)].pc);
            }
        }
    }
    if (part == 2 && chance(3)) image[unwind] = (u8)((image[unwind] & ~7) | 2);
    if (part == 2 && chance(3)) image[unwind + 5] = (u8)((image[unwind + 5] & 0xf0) | 10);
    u32 split = f.begin + 0x100;
    add_directory(f.begin, f.chained ? split : f.begin + 0x200, unwind);
    if (f.chained) {
        std::vector<Op> more; if (chance(60)) more.push_back({4, 14, AT_SAVES + 0xF0});
        u32 u = write_unwind(more, f.frame_register, f.frame_offset, 4), r = after_codes(u);
        image[u + 1] = 0;
        if (chance(30)) { u32 v = write_unwind({}, f.frame_register, f.frame_offset, 4), q = after_codes(v); image[v + 1] = 0; w32(q, f.begin); w32(q + 4, split); w32(q + 8, unwind); w32(r, f.begin); w32(r + 4, split); w32(r + 8, v); }
        else { w32(r, f.begin); w32(r + 4, split); w32(r + 8, unwind); }
        add_directory(split, f.begin + 0x200, u);
    }
    static const std::vector<Op> small = {{0, RBP, 0}, {2, 3, 32}};
    for (size_t i = first; i < regions.size(); ++i) {
        bool own_handler = regions[i].kind == 1;
        u32 u = write_unwind(small, 0, 0, own_handler ? 3 : 0);
        if (own_handler) { w32(after_codes(u), H_CXX); w32(after_codes(u) + 4, f.info); }
        add_directory(regions[i].begin, regions[i].begin + 0x40, u);
    }
    fns.push_back(f);
}

static void make_world(unsigned part) {
    memset(image, 0, IMAGE);
    regions.clear(); fns.clear(); directory.clear(); throwables.clear(); error_infos.clear(); types.clear();
    regions.reserve(2000);
    data_at = DATA;
    w32(0x3c, 0x80);
    const u32 opt = 0x80 + 24, config = data(0x100, 8);
    w32(opt + 56, IMAGE);
    w32(opt + 112 + 8 * 10, part == 2 && chance(5) ? 0 : config);
    w64(config + 0x58, VA(COOKIE_AT)); w64(COOKIE_AT, next());
    table_v = data(64, 8); for (int i = 0; i < 16; ++i) w32(table_v + 4 * (u32)i, 8 * below(2));
    table_w = data(64, 8); for (int i = 0; i < 8; ++i) w64(table_w + 8 * (u32)i, VA(table_v));
    for (const char *name : {".?AVbase@@", ".?AVchild@@", ".?AVchild@@", ".H", ".PEAX", ".?AVother@@"}) types.push_back(make_type(name));
    if (chance(20)) types.push_back(make_type(""));
    static const std::vector<Op> small = {{2, 4, 0x28}};
    auto extra = [&](int kind, u32 at) { regions.push_back({at, -1, kind, 0, {{at + 0x20, false}}}); if (kind != 5) add_directory(at, at + 0x40, write_unwind(small, 0, 0, 0)); return at; };
    int n = 2 + (int)below(5);
    for (int i = 0; i < n; ++i) make_function(i, part);
    dtor = extra(3, EXTRA); copier = extra(4, EXTRA + 0x40); thunk = extra(5, EXTRA + 0x80);
    for (int i = 0; i < 4; ++i) throwables.push_back(make_throwable(false)), error_infos.push_back(make_throwable(true));
    for (size_t i = 1; i < directory.size(); ++i) for (size_t k = i; k && directory[k].begin < directory[k - 1].begin; --k) std::swap(directory[k], directory[k - 1]);
    u32 table = data(12 * (u32)directory.size());
    for (size_t i = 0; i < directory.size(); ++i) memcpy(image + table + 12 * i, &directory[i], 12);
    w32(opt + 112 + 8 * 3, table); w32(opt + 112 + 8 * 3 + 4, 12 * (u32)directory.size());
}

/* ---- playing it ---- */
static std::vector<u64> lines;
static void put(u64 v) { lines.push_back(v); }
static void put_text(const char *t) { u64 h = 1469598103934665603ull; if (!t) h = 0; else for (; *t; ++t) h = (h ^ (u8)*t) * 1099511628211ull; put(h); }
static u64 hash(const void *p, size_t n) { const u8 *b = (const u8 *)p; u64 h = 1469598103934665603ull; for (size_t i = 0; i + 8 <= n; i += 8) { u64 v; memcpy(&v, b + i, 8); h = (h ^ v) * 1099511628211ull; h ^= h >> 29; } return h; }
static cpu_t cpu;
static jmp_buf out;
static void *jumps_thread;
static int budget, depth, play_part;
static u64 most_depth, played, stops, captures_resumed, catches_resumed, thunks, stopped_texts[64]; static int n_texts;
static bool counting;

static void leave(cpu_t *s, const char *why, u64 detail) {
    (void)s; put(0xDEAD); put_text(why); put(detail);
    if (counting) { ++stops; u64 h = lines[lines.size() - 2]; int i = 0; while (i < n_texts && stopped_texts[i] != h) ++i; if (i == n_texts && n_texts < 64) stopped_texts[n_texts++] = h; }
    longjmp(out, 1);
}
static void put_registers(cpu_t *s) { put(hash(s->r, 0x100)); put(hash(s->r + 0x1200, 0x400)); put(G(RSP)); put(R64(RIP)); put(R32(MXCSR)); }
static const char *const HELPERS[] = {"?_Xlength_error@std@@YAXPEBD@Z", "?_Xout_of_range@std@@YAXPEBD@Z", "?_Xinvalid_argument@std@@YAXPEBD@Z", "?_Xbad_alloc@std@@YAXXZ"};
static u64 helped;
static void on_event(cpu_t *s, const geh_event *e) {
    if (e->kind == GEH_EV_THROW && M64(e->a) == VA(0x700 + 24) && !M64(e->a + 16)) { put_text((const char *)M64(e->a + 8)); M64(e->a + 8) = 0; } /* each version has its own "bad allocation" */
    put(0xE0 + (u64)e->kind); put(e->a); put(e->b); put(e->c); put((u64)e->n); put((u64)e->m); put_text(e->text); if (e->kind >= GEH_EV_CATCH) put_registers(s); }
static void on_jump_event(cpu_t *s, const gnlj_event *e) { if (e->kind == GNLJ_EV_CLEANUP) put(hash((void *)G(RSP), 0x800)); put(0xF0 + (u64)e->kind); put(e->a); put(e->b); put(e->c); put((u64)e->n); put((u64)e->m); }
static int on_kind(u32 rva) { return rva == H_CXX ? GEH_H_CXX3 : rva == H_GS ? GEH_H_GS : rva == H_GS_CXX ? GEH_H_GS_CXX3 : rva == H_SEH ? GEH_H_SEH : GEH_H_UNKNOWN; }
static int on_span(cpu_t *s, u64 at, u64 bytes, int write) { (void)s; put(0x5A); put(at); put(bytes); put((u64)write); return at != (u64)heap + 0x100 * (BUFFERS - 1); }
static int on_frame(const geh_walk_frame *w, void *user) {
    put(0x3A); put(w->function); put(w->record); put((u64)w->chained); put(w->control_pc); put(w->establisher); put(w->caller_rip); put(w->caller_rsp); put(hash(w->caller_gpr, 128));
    return --*(int *)user != 0;
}
static u64 callee() { return VA(regions[below(100) < 8 ? regions.size() - 1 : 0].kind == 5 ? thunk : fns[below((unsigned)fns.size())].begin); }

static bool table_first(u32 info) {
    u32 list, n, c, pdisp; memcpy(&list, image + info + 12, 4); memcpy(&n, image + list, 4);
    for (u32 i = 0; i < n; ++i) { memcpy(&c, image + list + 4 + 4 * i, 4); memcpy(&pdisp, image + c + 12, 4); if (!pdisp) return true; }
    return false;
}
static void play(cpu_t *s, u64 at);
/* What the code does at a place: pc = where it goes on, frame = the frame's address, object = room for what it throws. */
static void act(cpu_t *s, u64 pc, u64 frame, u64 object, bool catching) {
    unsigned what = below(100);
    bool more = budget > 0 && depth < (play_part == 1 ? 700 : 24);
    --budget;
    if (play_part == 1 && more) what = catching ? (chance(60) ? 5 : chance(85) ? 35 : 50) : chance(50) ? 25 : chance(80) ? 5 : 45;
    if (!more) what = 90 + below(10);
    if (what < 24) { /* a call */
        G(RSP) -= 8; M64(G(RSP)) = pc;
        play(s, VA(fns[below((unsigned)fns.size())].begin));
    } else if (what < 44 || (what < 60 && catching)) {
        if (chance(12)) { /* an error of the C++ library */
            static const char *const texts[] = {"vector too long", "", "invalid string position"};
            G(RCX) = (u64)texts[below(3)];
            if (counting) ++helped;
            api->gmsvcp_lookup(HELPERS[below(4)])(s, pc);
        } else if (what < 32 || !catching) {
            const u32 info = throwables[below((unsigned)throwables.size())];
            /* a null pointer may be thrown, but not as a type whose table of virtual bases is that first word */
            const bool null = chance(20) && !table_first(info);
            for (int i = 0; i < 8; ++i) M64(object + 8 * (u64)i) = i ? VA(table_v) : null ? 0 : VA(table_w);
            u64 floor = chance(60) ? 0 : chance(50) ? G(RSP) - 0x40 : G(RSP) + 0x40;
            api->geh_throw(s, object, VA(info), pc, floor);
        } else api->geh_throw(s, 0, 0, pc, 0);
    } else if (what < 62) { /* the host calls the game back */
        u64 a[12], result = 0x1111; for (auto &v : a) v = next();
        u64 to = chance(12) ? VA(thunk) : callee();
        int passing, n = (int)below(12);
        if (chance(50)) passing = api->geh_callback(s, pc, to, a[0], a[1], a[2], a[3], chance(80) ? &result : nullptr);
        else passing = api->geh_callback_n(s, pc, to, a, n, &result);
        put(0xCB); put((u64)passing); put(result);
    } else if (what < 72) { /* setjmp */
        u64 buffer = (u64)heap + 0x100 * (u64)below(BUFFERS) + (chance(2) ? 1 + below(15) : 0);
        if (chance(1)) buffer = 0;
        int status = api->gnlj_setjmp(s, jumps_thread, buffer, chance(75) ? frame : chance(80) ? 0 : frame + 8, pc);
        put(0x51); put((u64)status);
        if (!status) put(hash((void *)buffer, 0x100));
    } else if (what < 90) { /* longjmp */
        u64 buffer = (u64)heap + 0x100 * (u64)below(BUFFERS), detail = 0x2222;
        if (chance(2)) M8(buffer + below(0x100)) ^= 0x10;
        int status = api->gnlj_longjmp(s, jumps_thread, buffer, below(3), pc, chance(90) ? &detail : nullptr);
        put(0x52); put((u64)status); put(detail);
        if (status == GNLJ_E_CLEANUP && !s->eh.pending) leave(s, "cleanup", detail);
    } else if (what < 97) {
        int frames = chance(70) ? -1 : 1 + (int)below(3);
        put((u64)api->geh_walk(s, pc, on_frame, &frames));
    }
    put_registers(s);
}
/* 1: the frame is left; 0: it goes on. */
static int landing(cpu_t *s, const Region &r, u64 entry) {
    if (!s->eh.pending) return 0;
    put(0x1A); put(s->eh.target_sp); put(s->eh.target_fn); put(s->eh.resume_pc);
    if (s->eh.target_sp != entry) return 1;
    if (s->eh.target_fn != r.begin) leave(s, "resumed in another function", r.begin);
    s->eh.pending = 0;
    if (counting) ++*(G(RAX) == s->eh.resume_pc ? &catches_resumed : &captures_resumed);
    return 0;
}
static void play_function(cpu_t *s, const Region &r, const Fn &f) {
    const u64 entry = G(RSP);
    u64 frame = 0; unsigned done = 0;
    for (const Op &o : f.prolog) {
        if (chance(2)) { int all = -1; put((u64)api->geh_walk(s, VA(f.begin + 4 * done), on_frame, &all)); } /* in the middle of the prolog */
        ++done;
        switch (o.op) {
            case 0: G(RSP) -= 8; M64(G(RSP)) = G(o.info); break;
            case 1: case 2: G(RSP) -= o.value; frame = G(RSP); break;
            case 3: G(RBP) = G(RSP) + f.frame_offset; break;
            case 4: case 5: M64(frame + o.value) = G(o.info); break;
            case 8: case 9: M128(frame + o.value) = V(o.info); break;
        }
    }
    M64(frame + AT_SAVES + 0xF0) = G(14);
    M64(frame + AT_SLOT) = (u64)-2ll;
    if (f.handler == GEH_H_GS || f.handler == GEH_H_GS_CXX3) {
        u64 ui = 0; for (auto &d : directory) if (d.begin == f.begin) ui = d.unwind;
        u32 g = after_codes((u32)ui) + (f.handler == GEH_H_GS ? 4 : 8);
        u32 place; memcpy(&place, image + g, 4);
        u64 base = frame; if (place & 4) base = (frame + AT_COOKIE + 8) & (u64)-8;
        u64 cookie; memcpy(&cookie, image + COOKIE_AT, 8);
        M64(base + (place & ~7u)) = cookie ^ base ^ (play_part == 2 && chance(4) ? 2 : 0);
    }
    for (int q : f.saved) if (q != RBP || !f.frame_register) G(q) = next();
    for (int x : f.saved_vectors) V(x) = (u128)next() << 64 | next();
    if (f.frame_register && chance(60)) G(RSP) -= 16 * (1 + below(12)); /* alloca */
    const u64 stack = G(RSP);
    for (int n = 1 + (int)below(4); n > 0 && !r.sites.empty(); --n) {
        act(s, VA(r.sites[below((unsigned)r.sites.size())].pc), frame, frame + AT_OBJECT, false);
        if (landing(s, r, entry)) return;
        if (G(RSP) != stack) leave(s, "stack", G(RSP) - stack);
    }
    for (const Op &o : f.prolog) { if (o.op == 4 || o.op == 5) G(o.info) = M64(frame + o.value); if (o.op == 8 || o.op == 9) V(o.info) = M128(frame + o.value); }
    G(RSP) = entry;
    int pushes = 0; for (const Op &o : f.prolog) if (o.op == 0) G(o.info) = M64(entry - 8 * (u64)++pushes);
    G(RAX) = next();
}
static void play_piece(cpu_t *s, const Region &r) {
    const u64 entry = G(RSP);
    put(0x70 + (u64)r.kind); put(G(RCX)); put(G(RDX)); put(G(8)); put(M64(entry));
    if (r.kind == 5) { /* only a jump to an import: the import runs on the caller's state */
        if (counting) ++thunks;
        u64 back = M64(entry); G(RSP) += 8;
        act(s, back, 0, (u64)stack_memory + 0x100, false);
        if (s->eh.pending) return;
        G(RSP) = entry;
        return;
    }
    u64 frame;
    if (r.kind <= 2) { M64(entry + 0x10) = G(RDX); frame = entry - 0x28; M64(entry - 8) = G(RBP); G(RBP) = G(RDX); }
    else frame = entry - 0x28;
    G(RSP) = frame;
    unsigned busy = r.kind == 1 ? 80 : 25;
    if (!r.sites.empty())
        for (int n = r.kind == 1 ? 1 + (int)below(3) : 1; n > 0; --n) {
            if (!chance(busy)) continue;
            act(s, VA(r.sites[below((unsigned)r.sites.size())].pc), frame, (u64)stack_memory + 0x200 + 0x40 * (u64)below(64), r.kind == 1);
            if (landing(s, r, entry)) return;
            if (G(RSP) != frame) leave(s, "stack of a piece", G(RSP) - frame);
        }
    if (r.kind <= 2) G(RBP) = M64(entry - 8);
    G(RSP) = entry;
    G(RAX) = r.kind == 1 ? VA(r.next) : next();
}
static void play(cpu_t *s, u64 at) {
    const Region *r = region_at(at);
    if (!r) leave(s, "no such code", at);
    if (counting && (u64)depth > most_depth) most_depth = (u64)depth;
    ++depth;
    if (r->kind == 0) play_function(s, *r, fns[(size_t)r->fn]); else play_piece(s, *r);
    --depth;
    if (!s->eh.pending) { R64(RIP) = M64(G(RSP)); G(RSP) += 8; }
}

static u64 sum_eh[sizeof(geh_stats) / 8], sum_jumps[sizeof(gnlj_stats) / 8];
static void play_world(uint64_t seed, unsigned part) {
    cpu_t *s = &cpu;
    static const Api *twins[] = {&C_API, &RUST_API};
    api = twins[counting];
    lines.clear();
    rng_state = seed;
    make_world(part);
    memset(stack_memory, 0, STACK); memset(heap, 0, 0x100 * BUFFERS); memset(&cpu, 0, sizeof cpu);
    geh_host host = {(u64)image, ROOT, play, on_kind, on_event, [](cpu_t *c, const char *why) { leave(c, why, 0); }, leave};
    api->geh_init(&host);
    gnlj_host jumps = {(u64)image, on_kind, on_span, on_jump_event};
    api->gnlj_init(&jumps);
    gmsvcp_profile errors = {(u64)image, {0x700, error_infos[0]}, {0x708, error_infos[1]}, {0x710, chance(3) ? 0 : error_infos[2]}, {0x718, error_infos[3]},
        [](cpu_t *, const char *text) { put_text(text); return (char *)0x5555; }, [](cpu_t *c, const char *symbol, u64 pc) { leave(c, symbol, pc); }};
    api->gmsvcp_init(&errors);
    static void *memory[2][2];
    void **mine = memory[counting];
    if (!mine[0]) { mine[0] = malloc((size_t)api->geh_thread_bytes()); mine[1] = malloc((size_t)api->gnlj_thread_bytes()); }
    memset(mine[0], 0xAA, (size_t)api->geh_thread_bytes()); memset(mine[1], 0xAA, (size_t)api->gnlj_thread_bytes());
    s->eh.pending = 1;
    api->geh_thread_init(s, mine[0]); put((u64)s->eh.pending);
    api->gnlj_thread_init(jumps_thread = mine[1]);
    static int round; /* after a jump out, a local would be lost */
    for (round = 0; round < 6; ++round) {
        for (int i = 0; i < 16; ++i) { G(i) = next(); V(i) = (u128)next() << 64 | next(); }
        R32(MXCSR) = 0x1f80 | below(4) << 13;
        budget = part == 1 ? 1500 : 60; depth = 0; play_part = (int)part;
        u64 top = ((u64)stack_memory + STACK - 0x1000) & ~15ull;
        if (chance(30)) top -= 0x400; /* contexts of the round before are above or below */
        G(RSP) = top - 8; M64(top - 8) = ROOT;
        s->eh.pending = (int)below(2);
        api->geh_reset(s); put((u64)s->eh.pending);
        api->geh_set_root_catch(s, chance(part == 1 ? 90 : 70));
        if (!setjmp(out)) {
            put((u64)api->geh_walk(s, ROOT, on_frame, nullptr));
            play(s, VA(fns[0].begin));
            put(0x99);
            put_registers(s);
            if (s->eh.pending) {
                u64 object = 0, info = 0;
                put((u64)api->geh_escaped(s, &object, &info)); put(object); put(info);
                for (int i = -1; i < 5; ++i) put_text(info ? api->geh_exception_type(info, i) : "");
                put((u64)api->geh_escaped(s, nullptr, nullptr));
                api->geh_escaped_destroy(s); put_registers(s); put((u64)s->eh.pending);
                put((u64)api->geh_escaped(s, &object, &info));
                api->geh_escaped_destroy(s);
            }
        }
        if (counting) ++played;
        put(hash(stack_memory, STACK)); put(hash(heap, 0x100 * BUFFERS)); put(s->eh.target_sp); put(s->eh.target_fn); put(s->eh.resume_pc);
        const geh_stats *a = api->geh_get_stats(s); const gnlj_stats *b = api->gnlj_get_stats(jumps_thread);
        for (size_t i = 0; i < sizeof *a / 8; ++i) put(((const u64 *)a)[i]);
        for (size_t i = 0; i < sizeof *b / 8; ++i) put(((const u64 *)b)[i]);
    }
    if (counting) {
        const geh_stats *a = api->geh_get_stats(s); const gnlj_stats *b = api->gnlj_get_stats(jumps_thread);
        for (size_t i = 0; i < sizeof *a / 8; ++i) sum_eh[i] += ((const u64 *)a)[i];
        for (size_t i = 0; i < sizeof *b / 8; ++i) sum_jumps[i] += ((const u64 *)b)[i];
    }
}

int main(int argc, char **argv) {
    const char *name = argc > 1 ? argv[1] : "general";
    unsigned part = !strcmp(name, "deep") ? 1 : !strcmp(name, "damaged") ? 2 : 0;
    uint64_t first = argc > 2 ? strtoull(argv[2], nullptr, 0) : 1, worlds = argc > 3 ? strtoull(argv[3], nullptr, 0) : part == 1 ? 150 : 2500;
    image = (u8 *)calloc(1, IMAGE + 0x1000); stack_memory = (u8 *)calloc(1, STACK); heap = (u8 *)calloc(1, 0x100 * BUFFERS + 16);
    heap += -(uintptr_t)heap & 15; image += -(uintptr_t)image & 0xfff;
    for (int i = -1; i <= GNLJ_STATUS_COUNT; ++i) if (strcmp(gnlj_status_text(i), c_gnlj_status_text(i))) { printf("FAIL status text %d\n", i); return 1; }
    if (gmsvcp_lookup("nothing") || c_gmsvcp_lookup("nothing")) return 1;
    std::vector<u64> expected; u64 compared = 0;
    for (uint64_t w = 0; w < worlds; ++w) {
        uint64_t seed = (first + w) * 0x2545F4914F6CDD1Dull + part;
        counting = false; play_world(seed, part);
        expected.swap(lines);
        counting = true; play_world(seed, part);
        compared += lines.size();
        if (lines != expected) {
            size_t i = 0; while (i < lines.size() && i < expected.size() && lines[i] == expected[i]) ++i;
            printf("FAIL %s world %llu (of %zu and %zu lines, line %zu)\n  before:", name, (unsigned long long)(first + w), expected.size(), lines.size(), i);
            for (size_t k = i > 14 ? i - 14 : 0; k < i; ++k) printf(" %llx", (unsigned long long)lines[k]);
            printf("\n  C:   "); for (size_t k = i; k < i + 8 && k < expected.size(); ++k) printf(" %llx", (unsigned long long)expected[k]);
            printf("\n  Rust:"); for (size_t k = i; k < i + 8 && k < lines.size(); ++k) printf(" %llx", (unsigned long long)lines[k]);
            printf("\n"); return 1;
        }
    }
    static const char *const eh_names[] = {"throws", "rethrows", "frames_searched", "frames_unwound", "type_tests", "type_matches", "catches", "catch_all", "typed_catches",
        "cleanups", "states_unwound", "exceptions_destroyed", "gs_checks", "catch_objects", "funclet_frames_searched", "boundaries_crossed", "resumes", "terminates", "unwind_codes",
        "slot_writes", "chained_frames", "base_class_matches", "catch_by_reference", "catch_bitwise", "catch_copy_ctor", "root_catches", "host_callbacks", "host_frames_crossed"};
    static const char *const jump_names[] = {"captures", "recaptures", "jumps", "jumps_unwinding", "frames_abandoned", "cleanups", "states_unwound", "gs_checks", "pruned"};
    printf("%s: %llu worlds, %llu runs, %llu values compared, 0 differences\n ", name, (unsigned long long)worlds, (unsigned long long)played, (unsigned long long)compared);
    bool poor = false;
    for (size_t i = 0; i < sizeof eh_names / sizeof *eh_names; ++i) { printf(" %s=%llu", eh_names[i], (unsigned long long)sum_eh[i]); poor |= part != 1 && sum_eh[i] < 40; }
    printf("\n  jumps:");
    for (size_t i = 0; i < sizeof jump_names / sizeof *jump_names; ++i) { printf(" %s=%llu", jump_names[i], (unsigned long long)sum_jumps[i]); poor |= part == 0 && sum_jumps[i] < 40; }
    for (int i = 1; i < GNLJ_STATUS_COUNT; ++i) printf(" refused%d=%llu", i, (unsigned long long)sum_jumps[8 + i]);
    printf("\n  resumed after a catch %llu, after a jump %llu; imports called directly %llu; stopped %llu times for %d reasons; depth %llu\n", (unsigned long long)catches_resumed,
        (unsigned long long)captures_resumed, (unsigned long long)thunks, (unsigned long long)stops, n_texts, (unsigned long long)most_depth);
    for (const char *name : HELPERS) if (gmsvcp_calls(name) != c_gmsvcp_calls(name) || !gmsvcp_calls(name)) { printf("FAIL calls of %s\n", name); return 1; }
    printf("  errors of the C++ library %llu\n", (unsigned long long)helped);
    if (poor) printf("FAIL too little was played\n");
    return poor;
}
