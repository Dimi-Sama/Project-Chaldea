/* MSVCP140 throw-helper adapters for lifted code (Track R4); see guest_msvcp.h. */
#include "eh_instr.h"
#include "guest_msvcp.h"

static gmsvcp_profile P;
#ifdef GEH_MUTATIONS
int gmsvcp_mutation_wrong_type;
#endif

void gmsvcp_init(const gmsvcp_profile *p) { P = *p; }

static int str_eq(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

/* throw T(message): what = owned copy, do_free = 1 (std::exception(const char *)) */
static void raise_with_message(cpu_t *s, const gmsvcp_exc *x, const char *symbol, u64 ret) {
    if (!x->vftable || !x->throw_info) { P.unsupported(s, symbol, ret); return; }
    u64 frame = (R64(0x20) - 0x80) & ~0xFULL, obj = frame + 0x20;
    const char *text = (const char *)R64(0x8);
    M64(obj) = P.image_base + x->vftable;
    M64(obj + 8) = (u64)P.message_copy(s, text);
    M64(obj + 16) = 1;
    geh_throw(s, obj, P.image_base + x->throw_info, ret, frame);
}

static void x_length_error(cpu_t *s, u64 ret) {
#ifdef GEH_MUTATIONS
    if (gmsvcp_mutation_wrong_type) { raise_with_message(s, &P.out_of_range, "?_Xlength_error@std@@YAXPEBD@Z", ret); return; }
#endif
    raise_with_message(s, &P.length_error, "?_Xlength_error@std@@YAXPEBD@Z", ret);
}
static void x_out_of_range(cpu_t *s, u64 ret) { raise_with_message(s, &P.out_of_range, "?_Xout_of_range@std@@YAXPEBD@Z", ret); }
static void x_invalid_argument(cpu_t *s, u64 ret) { raise_with_message(s, &P.invalid_argument, "?_Xinvalid_argument@std@@YAXPEBD@Z", ret); }

/* throw std::bad_alloc(): what = a static string, do_free = 0 (std::exception(const char *, int)) */
static void x_bad_alloc(cpu_t *s, u64 ret) {
    static const char text[] = "bad allocation";
    if (!P.bad_alloc.vftable || !P.bad_alloc.throw_info) { P.unsupported(s, "?_Xbad_alloc@std@@YAXXZ", ret); return; }
    u64 frame = (R64(0x20) - 0x80) & ~0xFULL, obj = frame + 0x20;
    M64(obj) = P.image_base + P.bad_alloc.vftable;
    M64(obj + 8) = (u64)text;
    M64(obj + 16) = 0;
    geh_throw(s, obj, P.image_base + P.bad_alloc.throw_info, ret, frame);
}

static struct { const char *name; gmsvcp_fn fn; unsigned long long calls; } ADAPTERS[] = {
    {"?_Xlength_error@std@@YAXPEBD@Z", x_length_error, 0},
    {"?_Xout_of_range@std@@YAXPEBD@Z", x_out_of_range, 0},
    {"?_Xinvalid_argument@std@@YAXPEBD@Z", x_invalid_argument, 0},
    {"?_Xbad_alloc@std@@YAXXZ", x_bad_alloc, 0},
};
#define N_ADAPTERS (sizeof ADAPTERS / sizeof ADAPTERS[0])

/* one trampoline per adapter so the call counter needs no lookup */
#define TRAMP(i) static void tramp##i(cpu_t *s, u64 ret) { __atomic_fetch_add(&ADAPTERS[i].calls, 1, __ATOMIC_RELAXED); ADAPTERS[i].fn(s, ret); }
TRAMP(0) TRAMP(1) TRAMP(2) TRAMP(3)
static const gmsvcp_fn TRAMPS[] = {tramp0, tramp1, tramp2, tramp3};

gmsvcp_fn gmsvcp_lookup(const char *decorated) {
    for (unsigned i = 0; i < N_ADAPTERS; ++i)
        if (str_eq(ADAPTERS[i].name, decorated)) return TRAMPS[i];
    return 0;
}

unsigned long long gmsvcp_calls(const char *decorated) {
    for (unsigned i = 0; i < N_ADAPTERS; ++i)
        if (str_eq(ADAPTERS[i].name, decorated)) return __atomic_load_n(&ADAPTERS[i].calls, __ATOMIC_RELAXED);
    return 0;
}
