/* Generic host side of a translated-code runner (Tracks R4, R5): everything a fixture needs to execute lifted
 * functions of the image, with nothing about a particular subsystem.
 *
 *   - the image mapped non-executable at its original base;
 *   - per guest thread (struct GT): CPU state, guest stack, TEB stand-in with a TLS copy, exception dispatch
 *     state, trace and allocation tracker, shadow stack of the unwinder self-test, counters;
 *   - guest address -> lifted function resolver, with a reserved range of guest-callable HOST functions
 *     (HOSTFN_BASE + 16 * index) so host code can sit behind guest function pointers and vftable slots;
 *   - typed import adapters, hooks of the guest exception runtime, guest calls from the host (gcall);
 *   - bookkeeping of indirect control transfers (sites, vftables, slots, targets, adjustor thunks).
 *
 * Before including it a fixture includes host_trace.h (or a header that does) and its generated image profile
 * (TLS_*, VFT_STD_*, TI_STD_* macros). The lifted code is compiled with -include stl_instr.h.
 * Include it in exactly one translation unit.
 */
#ifndef GUEST_RUNNER_H
#define GUEST_RUNNER_H

#include <atomic>
#include <csetjmp>
#include <thread>
#include <unordered_map>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifdef _WIN32
#include <windows.h>
#else
#include "win32_compat.h"
#endif

extern "C" {
#define LIFT_HAVE_STDINT
#include "stl_instr.h"
#include "lift_rt.h"
#ifdef FGO_GAME_MODULE
#include "../game_module.h"
#else
#include "lift_funcs.h"
#endif
#include "guest_eh.h"
#include "guest_msvcp.h"
}
#include "lift_userops.h"
#define GUEST_IMAGE_BASE 0x140000000ULL
#define GUEST_IMAGE_SIZE 0x2039000u
#define ROOT_SENTINEL 0x00C0FFEE0000BEEFULL
#define HOSTFN_BASE 0x00007E5700000000ULL /* guest-callable host functions: HOSTFN_BASE + 16 * index */
#define STACK_SIZE (1u << 20)
/* capacities a fixture may raise before including this file */
#ifndef RUNNER_MAX_ATEXIT
#define RUNNER_MAX_ATEXIT 64
#endif
#ifndef RUNNER_HF_LIMIT
#define RUNNER_HF_LIMIT 4096
#endif

enum { RAX = 0x0, RCX = 0x8, RDX = 0x10, RBX = 0x18, RSP = 0x20, RBP = 0x28, RSI = 0x30, RDI = 0x38,
       R8_ = 0x80, R9_ = 0x88, R12_ = 0xa0, R13_ = 0xa8, R14_ = 0xb0, R15_ = 0xb8, GS_BASE = 0x118, XMM0_ = 0x1200 };
enum { H_GS_HANDLER_CHECK = 0x112efd8, H_GS_HANDLER_CHECK_EH = 0x112f054 }; /* statically linked CRT handlers */
enum { RVA_INIT_THREAD_HEADER = 0x112fa84 }; /* _Init_thread_header: slow path of a thread-safe static */

static int verbose = 1;
static bool runner_selftest = true; /* walk the guest frames at every import call and compare with the shadow stack */
struct GT;
/* hooks a fixture may set before the first guest call */
static void (*runner_hostfn_ext)(GT *t, cpu_t *s, unsigned index, u64 ret);     /* host functions from HF_FIXTURE on */
static void (*runner_import_hook)(GT *t, cpu_t *s, int import_index);           /* before every import call; [RSP] = return address */
static bool (*runner_callother_ext)(cpu_t *s, const char *op, void *out, int out_size, int nargs, const void **args); /* true = handled */
static bool (*runner_indirect_ext)(GT *t, cpu_t *s, u64 target, u32 site);      /* indirect target outside the table; true = call served */

/* ---- per guest thread ---- */
struct Shadow { unsigned rva; u64 sp0; u64 reg[8]; };

struct GT {
    cpu_t cpu;
    tr::Ctx ctx;
    int id = 0;
    unsigned char *stack = nullptr;
    u64 teb[0x40] = {};             /* stand-in for the thread environment block: [0x58] = TLS array */
    u64 tls_slots[64] = {};
    unsigned char *tls_block = nullptr;
    jmp_buf jb;
    char abort_msg[512] = "";
    const char *handler_type = "";  /* declared type of the selected handler */
    int in_guest = 0, terminated = 0;
    u64 cur_ret = 0;                /* return address of the import call being served */
    int cur_imp = -1;               /* index in IMPORTS of the import call being served */
    /* the import this thread is inside right now (-1: none), its first argument and a count of import calls, for diagnostics
       that look at a thread from outside it (the load watch); plain relaxed values */
    int live_imp = -1;
    u64 live_arg = 0, live_seq = 0;
    u32 host_tid = 0;               /* GetCurrentThreadId of the host thread running it, from its first import call */
    u64 thrown = 0, thrown_ti = 0, ref_slot = 0;
    long exc_msgs_live = 0;
    Shadow shadow[4096];
    int n_shadow = 0;
    u64 n_enter = 0, n_dcall = 0, n_landing = 0, n_icall = 0, n_hostfn = 0, guest_calls = 0, abi_violations = 0, escaped = 0,
        st_walks = 0, st_frames = 0, st_chained = 0, st_mismatch = 0, st_leaf = 0, funclet_calls = 0, violations = 0,
        n_malloc = 0, n_malloc_failed = 0, n_free = 0, cs_enter = 0, cs_contended = 0, cv_sleep = 0, cv_wake = 0,
        atexit_registered = 0;
    u64 *imp_calls = nullptr;
    /* Track R5 */
    void *fixture = nullptr;        /* per-thread state of the embedding fixture */
    u64 min_sp = ~0ULL;             /* lowest guest stack pointer seen at a function entry */
    u64 n_memchr = 0, n_memchr_found = 0;
    struct Site { unsigned rva; unsigned char kind; u64 calls; } sites[512];
    int n_sites = 0;
    struct Target { u64 addr; u64 calls; } targets[512];
    int n_targets = 0;
    struct Vft { u64 addr; u64 calls; unsigned slots; } vfts[128];
    int n_vfts = 0;
    u64 n_virtual = 0, n_thunk_adjust = 0, n_unresolved = 0, n_lock = 0;
};
static GT *gt_of(cpu_t *s) { return (GT *)s->eh.user; }

static void violation(GT *t, const char *fmt, ...) { /* a line the comparison always rejects */
    char buf[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    t->violations++;
    fprintf(t->ctx.out, "!! %s\n", buf);
}

static void note(GT *t, const char *fmt, ...) { /* commentary, not compared */
    if (!verbose) return;
    va_list ap;
    va_start(ap, fmt);
    fputs("# ", t->ctx.out);
    vfprintf(t->ctx.out, fmt, ap);
    va_end(ap);
    fputc('\n', t->ctx.out);
}

static void guest_abort(cpu_t *s, const char *what, unsigned long long detail) {
    GT *t = gt_of(s);
    snprintf(t->abort_msg, sizeof t->abort_msg, "%s (0x%llx)", what, detail);
    if (!t->in_guest) {
        fprintf(stderr, "abort outside guest call: %s\n", t->abort_msg);
        exit(3);
    }
    longjmp(t->jb, 1);
}

/* ---- per-thread instrumentation hooks of the lifted code ---- */
static const unsigned saved_gpr[] = {RBX, RBP, RSI, RDI, R12_, R13_, R14_, R15_};
static const unsigned char saved_idx[] = {3, 5, 6, 7, 12, 13, 14, 15};

extern "C" void lift_enter_mt(cpu_t *s, unsigned rva, unsigned, unsigned long long sp0) {
    GT *t = gt_of(s);
    t->n_enter++;
    if (sp0 < t->min_sp) t->min_sp = sp0;
    /* shadow stack: ground truth for the unwinder self-test */
    while (t->n_shadow && t->shadow[t->n_shadow - 1].sp0 <= sp0) t->n_shadow--;
    if (t->n_shadow < 4096) {
        Shadow *e = &t->shadow[t->n_shadow++];
        e->rva = rva;
        e->sp0 = sp0;
        for (int i = 0; i < 8; ++i) e->reg[i] = R64(saved_gpr[i]);
    }
}
extern "C" void lift_note_mt(cpu_t *s, int what) {
    GT *t = gt_of(s);
    if (what == 0) t->n_dcall++;
    else if (what == 1) t->n_landing++;
    else /* 2: a guest call returned (boot_instr.h): its frame, and everything below it, is gone */
        while (t->n_shadow && t->shadow[t->n_shadow - 1].sp0 < R64(RSP)) t->n_shadow--;
}

struct SelfTest { GT *t; int idx; };
static int selftest_frame(const geh_walk_frame *w, void *user) {
    SelfTest *st = (SelfTest *)user;
    GT *t = st->t;
    if (st->idx < 0) return 0;
    Shadow *e = &t->shadow[st->idx--];
    int bad = w->caller_rsp != e->sp0 + 8 || (w->function && w->function != e->rva);
    for (int i = 0; i < 8; ++i)
        if (w->caller_gpr[saved_idx[i]] != e->reg[i]) bad = 1;
    t->st_frames++;
    t->st_chained += w->chained;
    if (!w->function) t->st_leaf++;
    if (bad) {
        t->st_mismatch++;
        violation(t, "unwinder self-test mismatch fn=%x record=%x pc=%llx", e->rva, w->record, (unsigned long long)(w->control_pc - GUEST_IMAGE_BASE));
    }
    return 1;
}
static void selftest(cpu_t *s, u64 control_pc) {
    GT *t = gt_of(s);
    while (t->n_shadow && t->shadow[t->n_shadow - 1].sp0 < R64(RSP)) t->n_shadow--;
    SelfTest st = {t, t->n_shadow - 1};
    t->st_walks++;
    geh_walk(s, control_pc, selftest_frame, &st);
}

/* ---- guest code address -> lifted function ---- */
#ifdef FGO_GAME_MODULE
/* The translated functions are in a library of their own (game_module.h), bound before anything resolves an address. */
static fgo_game_function *TABLE;
static unsigned N_TABLE;
#else
static struct fn {
    unsigned rva;
    void (*f)(cpu_t *);
} TABLE[] = {
#define LIFT_FN(rva, sym) {rva, sym},
#define LIFT_EXTERN(rva, sym)
#include "lift_table.h"
#undef LIFT_FN
#undef LIFT_EXTERN
};
#define N_TABLE (sizeof TABLE / sizeof TABLE[0])
extern "C" {
#define LIFT_FN(rva, sym)
#define LIFT_EXTERN(rva, sym) void sym(cpu_t *s) { guest_abort(s, "function outside the lifted closure", rva); }
#include "lift_table.h"
#undef LIFT_FN
#undef LIFT_EXTERN
}
#endif

static void (*resolve(unsigned long long guest))(cpu_t *) {
    unsigned long long rva = guest - GUEST_IMAGE_BASE;
    unsigned lo = 0, hi = N_TABLE;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (TABLE[mid].rva < rva) lo = mid + 1;
        else hi = mid;
    }
    return (lo < N_TABLE && TABLE[lo].rva == rva) ? TABLE[lo].f : 0;
}

/* ---- guest calls ---- */
/* Calls a lifted function with the Microsoft x64 convention expressed in guest state.
 * 0 = returned normally, 1 = aborted, 2 = an exception no guest frame handled reached the host caller.
 * A hardware fault raised by translated code (an invalid memory access the original program performs too) is
 * not intercepted: it ends the process, as it ends the original. */
static u64 through_thunk(GT *t, u64 target);

static int gcall(GT *t, unsigned long long target, const u64 *a, int nargs, u64 *ret, Outcome *o) {
    cpu_t *s = &t->cpu;
    target = through_thunk(t, target);
    void (*f)(cpu_t *) = resolve(target);
    if (!f) {
        snprintf(o->what, sizeof o->what, "entry %llx not lifted", target - GUEST_IMAGE_BASE);
        o->aborted = true;
        return 1;
    }
    u64 sp = ((u64)(t->stack + STACK_SIZE - 0x200)) & ~0xFULL;
    for (int i = 4; i < nargs; ++i) *(u64 *)(sp + 0x20 + 8 * (i - 4)) = a[i]; /* stack arguments above the home space */
    sp -= 8;
    *(u64 *)sp = ROOT_SENTINEL;
    R64(RSP) = sp;
    R64(RCX) = nargs > 0 ? a[0] : 0;
    R64(RDX) = nargs > 1 ? a[1] : 0;
    R64(R8_) = nargs > 2 ? a[2] : 0;
    R64(R9_) = nargs > 3 ? a[3] : 0;
    R64(RAX) = 0xA5A5A5A5A5A5A5A5ULL;
    R64(GS_BASE) = (u64)t->teb;
    for (unsigned i = 0; i < 8; ++i) R64(saved_gpr[i]) = 0x5AFE000000000000ULL + i;
    for (unsigned i = 6; i < 16; ++i) R128(XMM0_ + 0x40 * i) = ((u128)0x5AFEULL << 64) | i;
    geh_reset(s);
    geh_set_root_catch(s, 1);
    t->n_shadow = 0;
    t->guest_calls++;
    t->terminated = 0;
    t->abort_msg[0] = 0;
    t->thrown = t->ref_slot = 0;
    bool was_tracing = t->ctx.tracing;
    t->in_guest = 1;
    if (setjmp(t->jb)) {
        t->in_guest = 0;
        t->ctx.tracing = was_tracing;
        o->aborted = true;
        snprintf(o->what, sizeof o->what, "%s", t->abort_msg);
        return 1;
    }
    f(s);
    t->in_guest = 0;
    int rc = 0;
    if (s->eh.pending) {
        u64 obj = 0, ti = 0;
        if (!geh_escaped(s, &obj, &ti)) {
            violation(t, "exception pending at the host boundary without an escaped exception record");
            s->eh.pending = 0;
        } else {
            /* the host caller is the handler: it reads the object the way a catch (const std::exception &) would */
            const char *name = geh_exception_type(ti, 0);
            o->threw = true;
            snprintf(o->type, sizeof o->type, "%s", name ? name : "?");
            const char *what = (const char *)M64(obj + 8);
            snprintf(o->what, sizeof o->what, "%s", what ? what : "Unknown exception");
            t->escaped++;
            t->in_guest = 1;
            if (setjmp(t->jb)) {
                t->in_guest = 0;
                o->aborted = true;
                snprintf(o->what, sizeof o->what, "%s", t->abort_msg);
                return 1;
            }
            geh_escaped_destroy(s);
            t->in_guest = 0;
            rc = 2;
        }
    }
    int bad = 0;
    if (R64(RSP) != sp + 8) bad = 1;
    for (unsigned i = 0; i < 8; ++i)
        if (R64(saved_gpr[i]) != 0x5AFE000000000000ULL + i) bad = 1;
    for (unsigned i = 6; i < 16; ++i)
        if (R128(XMM0_ + 0x40 * i) != (((u128)0x5AFEULL << 64) | i)) bad = 1;
    if (bad) {
        t->abi_violations++;
        violation(t, "ABI violation after guest call %llx (rc %d)", target - GUEST_IMAGE_BASE, rc);
    }
    if (ret) *ret = R64(RAX);
    return rc;
}

/* ---- host objects behind guest synchronisation primitives (keyed by guest address) ---- */
static SRWLOCK sync_lock = SRWLOCK_INIT;
struct SyncObj { u64 addr; CRITICAL_SECTION cs; CONDITION_VARIABLE cv; };
static std::unordered_map<u64, SyncObj *> *sync_objs;
static int n_sync;
static SyncObj *sync_of(u64 addr) {
    AcquireSRWLockExclusive(&sync_lock);
    if (!sync_objs) sync_objs = new std::unordered_map<u64, SyncObj *>;
    SyncObj *&r = (*sync_objs)[addr];
    if (!r) {
        r = (SyncObj *)calloc(1, sizeof *r);
        r->addr = addr;
        InitializeCriticalSection(&r->cs);
        InitializeConditionVariable(&r->cv);
        n_sync++;
    }
    SyncObj *o = r;
    ReleaseSRWLockExclusive(&sync_lock);
    return o;
}

/* ---- functions registered by the guest for process exit ---- */
static u64 atexit_fns[RUNNER_MAX_ATEXIT];
static std::atomic<int> n_atexit{0};

/* ---- import adapters ---- */
typedef void (*adapter)(GT *, cpu_t *);

static void imp_malloc(GT *t, cpu_t *s) {
    size_t n = (size_t)R64(RCX);
    t->n_malloc++;
    void *p = tr::alloc(n);
    if (!p) t->n_malloc_failed++;
    R64(RAX) = (u64)p;
}
static void imp_free(GT *t, cpu_t *s) {
    void *p = (void *)R64(RCX);
    if (!p) return;
    t->n_free++;
    tr::release(p);
}

/* _callnewh(size): 0, as no new-handler is ever installed. */
static void imp_callnewh(GT *, cpu_t *s) { R64(RAX) = 0; }

static void imp_memcpy(GT *, cpu_t *s) { R64(RAX) = (u64)memcpy((void *)R64(RCX), (void *)R64(RDX), (size_t)R64(R8_)); }
static void imp_memmove(GT *, cpu_t *s) { R64(RAX) = (u64)memmove((void *)R64(RCX), (void *)R64(RDX), (size_t)R64(R8_)); }
static void imp_memset(GT *, cpu_t *s) { R64(RAX) = (u64)memset((void *)R64(RCX), (int)R32(RDX), (size_t)R64(R8_)); }
static void imp_memcmp(GT *, cpu_t *s) { R64(RAX) = (u32)memcmp((void *)R64(RCX), (void *)R64(RDX), (size_t)R64(R8_)); }
static void imp_strlen(GT *, cpu_t *s) { R64(RAX) = (u64)strlen((const char *)R64(RCX)); }

/* void *memchr(const void *buf, int c, size_t n): first byte equal to (unsigned char)c among the first n, else null.
 * The argument is an int of which only the low byte counts; the count is a full 64-bit size. */
static void imp_memchr(GT *t, cpu_t *s) {
    const unsigned char *buf = (const unsigned char *)R64(RCX);
    unsigned char c = (unsigned char)R32(RDX);
    size_t n = (size_t)R64(R8_);
    const void *r = memchr(buf, c, n);
    t->n_memchr++;
    t->n_memchr_found += r != nullptr;
    R64(RAX) = (u64)r;
}

/* vcruntime: struct __std_exception_data { const char *_What; bool _DoFree; }. The message copies live in the
 * runtime library, outside what the allocation trace of either program records; they are only counted. */
static char *message_copy(cpu_t *s, const char *text) {
    size_t n = strlen(text) + 1;
    char *c = (char *)malloc(n);
    memcpy(c, text, n);
    gt_of(s)->exc_msgs_live++;
    return c;
}
static void imp_std_exception_copy(GT *, cpu_t *s) {
    u64 from = R64(RCX), to = R64(RDX);
    const char *what = (const char *)M64(from);
    if (M8(from + 8) && what) {
        M64(to) = (u64)message_copy(s, what);
        M8(to + 8) = 1;
    } else {
        M64(to) = (u64)what;
        M8(to + 8) = 0;
    }
}
static void imp_std_exception_destroy(GT *t, cpu_t *s) {
    u64 d = R64(RCX);
    if (M8(d + 8)) {
        free((void *)M64(d));
        t->exc_msgs_live--;
    }
    M8(d + 8) = 0;
    M64(d) = 0;
}

static void imp_cxx_throw(GT *t, cpu_t *s) { geh_throw(s, R64(RCX), R64(RDX), t->cur_ret, 0); }
static void imp_std_terminate(GT *t, cpu_t *s) {
    tr::line("terminate");
    t->terminated = 1;
    guest_abort(s, "__std_terminate called by guest code", 0);
}
static void imp_invalid_parameter(GT *t, cpu_t *s) { guest_abort(s, "_invalid_parameter_noinfo_noreturn", t->cur_ret); }
static void imp_purecall(GT *t, cpu_t *s) { guest_abort(s, "_purecall", t->cur_ret); }

/* critical sections and condition variables: host primitives keyed by the guest object's address */
static void imp_init_cs(GT *, cpu_t *s) {
    sync_of(R64(RCX));
    R64(RAX) = 1;
}
static void imp_enter_cs(GT *t, cpu_t *s) {
    SyncObj *o = sync_of(R64(RCX));
    t->cs_enter++;
    if (!TryEnterCriticalSection(&o->cs)) {
        t->cs_contended++;
        EnterCriticalSection(&o->cs);
    }
}
static void imp_leave_cs(GT *, cpu_t *s) { LeaveCriticalSection(&sync_of(R64(RCX))->cs); }
static void imp_delete_cs(GT *, cpu_t *s) { (void)s; } /* the host object stays until the process ends */
static void imp_close_handle(GT *, cpu_t *s) { R64(RAX) = 1; }

/* onexit registration: the host keeps the guest function addresses and calls them at guest process exit */
static void imp_register_onexit(GT *t, cpu_t *s) {
    int k = n_atexit.fetch_add(1);
    if (k < RUNNER_MAX_ATEXIT) atexit_fns[k] = R64(RDX);
    t->atexit_registered++;
    R64(RAX) = 0;
}
static void imp_crt_atexit(GT *t, cpu_t *s) {
    int k = n_atexit.fetch_add(1);
    if (k < RUNNER_MAX_ATEXIT) atexit_fns[k] = R64(RCX);
    t->atexit_registered++;
    R64(RAX) = 0;
}

/* host functions the guest reaches through function pointers it obtained from GetProcAddress */
enum { HF_INIT_CV, HF_SLEEP_CV_CS, HF_WAKE_ALL_CV, HF_NEW_HANDLER_RECOVERS, HF_COUNT, HF_FIXTURE = 16, HF_LIMIT = RUNNER_HF_LIMIT };
static void hostfn(GT *t, cpu_t *s, unsigned index, u64 ret) {
    t->n_hostfn++;
    if (index >= HF_FIXTURE && runner_hostfn_ext) { runner_hostfn_ext(t, s, index, ret); return; }
    switch (index) {
        case HF_INIT_CV: sync_of(R64(RCX)); break;
        case HF_SLEEP_CV_CS: {
            SyncObj *cv = sync_of(R64(RCX)), *cs = sync_of(R64(RDX));
            t->cv_sleep++;
            R64(RAX) = (u64)SleepConditionVariableCS(&cv->cv, &cs->cs, (DWORD)R32(R8_));
            break;
        }
        case HF_WAKE_ALL_CV: t->cv_wake++; WakeAllConditionVariable(&sync_of(R64(RCX))->cv); break;
        default: guest_abort(s, "host function index", index);
    }
}
static struct imp {
    unsigned slot;
    const char *mod, *name;
    adapter fn;
    gmsvcp_fn msvcp;
} IMPORTS[] = {
#define IMP(slot, mod, name) {slot, mod, name, 0, 0},
#include "imports_table.h"
#undef IMP
};
#define N_IMPORTS (sizeof IMPORTS / sizeof IMPORTS[0])

static void bind_imports(void) {
    static const struct { const char *name; adapter fn; } known[] = {
        {"malloc", imp_malloc}, {"free", imp_free}, {"_callnewh", imp_callnewh},
        {"memcpy", imp_memcpy}, {"memmove", imp_memmove}, {"memset", imp_memset}, {"memcmp", imp_memcmp}, {"strlen", imp_strlen},
        {"memchr", imp_memchr},
        {"__std_exception_copy", imp_std_exception_copy}, {"__std_exception_destroy", imp_std_exception_destroy},
        {"_CxxThrowException", imp_cxx_throw}, {"__std_terminate", imp_std_terminate},
        {"_invalid_parameter_noinfo_noreturn", imp_invalid_parameter}, {"_purecall", imp_purecall},
        {"__vcrt_InitializeCriticalSectionEx", imp_init_cs}, {"EnterCriticalSection", imp_enter_cs}, {"LeaveCriticalSection", imp_leave_cs},
        {"DeleteCriticalSection", imp_delete_cs}, {"CloseHandle", imp_close_handle},
        {"_register_onexit_function", imp_register_onexit}, {"_crt_atexit", imp_crt_atexit}};
    for (unsigned i = 0; i < N_IMPORTS; ++i) {
        for (unsigned k = 0; k < sizeof known / sizeof known[0]; ++k)
            if (!strcmp(IMPORTS[i].name, known[k].name)) IMPORTS[i].fn = known[k].fn;
        if (!_stricmp(IMPORTS[i].mod, "MSVCP140.dll")) IMPORTS[i].msvcp = gmsvcp_lookup(IMPORTS[i].name);
    }
}

/* The slots are close together (one table of the image, 8 bytes each): their numbers index them directly. The game makes tens
   of thousands of such calls for a frame. */
static struct imp *find_import(u32 slot) {
    enum { SPAN = 1024 };
    static const struct Near {
        unsigned first = IMPORTS[0].slot;
        unsigned short at[SPAN] = {};
        Near() { for (unsigned i = 0; i < N_IMPORTS; ++i) { const unsigned k = (IMPORTS[i].slot - first) / 8; if (k < SPAN && !((IMPORTS[i].slot - first) & 7)) at[k] = (unsigned short)(i + 1); } }
    } near_table;
    const unsigned k = (slot - near_table.first) / 8;
    if (k < SPAN && near_table.at[k] && IMPORTS[near_table.at[k] - 1].slot == slot) return &IMPORTS[near_table.at[k] - 1];
    unsigned lo = 0, hi = N_IMPORTS;
    while (lo < hi) {
        unsigned mid = (lo + hi) / 2;
        if (IMPORTS[mid].slot < slot) lo = mid + 1;
        else hi = mid;
    }
    return (lo < N_IMPORTS && IMPORTS[lo].slot == slot) ? &IMPORTS[lo] : 0;
}

extern "C" void import_call(cpu_t *s, u32 slot) {
    GT *t = gt_of(s);
    struct imp *im = find_import(slot);
    if (!im) guest_abort(s, "import slot not in table", slot);
    t->cur_imp = (int)(im - IMPORTS);
    if (runner_import_hook) runner_import_hook(t, s, t->cur_imp);
    if (!im->fn && !im->msvcp) {
        snprintf(t->abort_msg, sizeof t->abort_msg, "import without adapter: %s!%s", im->mod, im->name);
        if (t->in_guest) longjmp(t->jb, 1);
        exit(3);
    }
    t->imp_calls[im - IMPORTS]++;
    t->cur_ret = M64(R64(RSP)); /* the import "returns": pop the return address the guest call pushed */
    R64(RSP) += 8;
    if (runner_selftest) selftest(s, t->cur_ret);
    bool was = t->ctx.tracing;
    if (!t->host_tid) t->host_tid = (u32)GetCurrentThreadId();
    const int outer_imp = t->live_imp;
    __atomic_store_n(&t->live_arg, R64(RCX), __ATOMIC_RELAXED);
    __atomic_store_n(&t->live_seq, t->live_seq + 1, __ATOMIC_RELAXED);
    __atomic_store_n(&t->live_imp, t->cur_imp, __ATOMIC_RELAXED);
    if (im->msvcp) im->msvcp(s, t->cur_ret);
    else im->fn(t, s);
    __atomic_store_n(&t->live_imp, outer_imp, __ATOMIC_RELAXED);
    t->ctx.tracing = was;
}

/* Decodes "sub rcx, imm8; jmp rel32": the adjustor thunk a secondary vftable uses for a function whose
 * implementation expects the pointer to the whole object. Returns the jump target, 0 if it is something else. */
static u64 adjustor_thunk(u64 target, int *adjust) {
    if (target < GUEST_IMAGE_BASE || target >= GUEST_IMAGE_BASE + GUEST_IMAGE_SIZE - 16) return 0;
    const unsigned char *b = (const unsigned char *)target;
    if (b[0] != 0x48 || b[1] != 0x83 || b[2] != 0xE9 || b[4] != 0xE9) return 0;
    *adjust = -(int)(signed char)b[3];
    return target + 9 + (long long)*(const int *)(b + 5);
}

static void note_vftable(GT *t, u64 vft, int slot) {
    int v = -1;
    for (int i = 0; i < t->n_vfts; ++i)
        if (t->vfts[i].addr == vft) { v = i; break; }
    if (v < 0 && t->n_vfts < 128) { v = t->n_vfts++; t->vfts[v].addr = vft; t->vfts[v].calls = 0; t->vfts[v].slots = 0; }
    if (v >= 0) { t->vfts[v].calls++; t->vfts[v].slots |= 1u << slot; }
}

/* An adjustor thunk is ordinary translated code and adjusts the pointer itself. This only counts the transfer. */
static u64 through_thunk(GT *t, u64 target) {
    int adjust = 0;
    u64 through = adjustor_thunk(target, &adjust);
    if (!through) return target;
    t->n_thunk_adjust++;
    return target;
}

/* Bookkeeping of indirect control transfers: which call sites ran, of which kind (decoded from the original
 * instruction bytes at the site), which vftables and slots they read, which targets they reached. */
static void note_indirect(GT *t, cpu_t *s, u64 target, u32 site) {
    int k = -1;
    for (int i = 0; i < t->n_sites; ++i)
        if (t->sites[i].rva == site) { k = i; break; }
    if (k < 0 && t->n_sites < 512) {
        const unsigned char *b = (const unsigned char *)(GUEST_IMAGE_BASE + site);
        if ((b[0] & 0xF0) == 0x40) ++b; /* REX */
        unsigned char kind = 0;         /* 0 other, 1 call [reg+disp] (virtual style), 2 jmp [reg+disp], 3 call/jmp reg, 4 through a global pointer */
        if (b[0] == 0xFF) {
            unsigned mod = b[1] >> 6, op = (b[1] >> 3) & 7, rm = b[1] & 7;
            if (mod == 3) kind = 3;
            else if (mod == 0 && rm == 5) kind = 4;
            else kind = op == 2 ? 1 : op == 4 ? 2 : 0;
        }
        k = t->n_sites++;
        t->sites[k].rva = site;
        t->sites[k].kind = kind;
        t->sites[k].calls = 0;
    }
    if (k >= 0) {
        t->sites[k].calls++;
        if (t->sites[k].kind == 1 || t->sites[k].kind == 2) { /* the vftable is what the base register holds */
            const unsigned char *b = (const unsigned char *)(GUEST_IMAGE_BASE + site);
            unsigned rex = (b[0] & 0xF0) == 0x40 ? *b++ : 0, mod = b[1] >> 6, rm = b[1] & 7;
            if (rm != 4) {
                static const unsigned short GPR[16] = {0x00, 0x08, 0x10, 0x18, 0x20, 0x28, 0x30, 0x38, 0x80, 0x88, 0x90, 0x98, 0xa0, 0xa8, 0xb0, 0xb8};
                u64 vft = R64(GPR[rm | ((rex & 1) << 3)]);
                long long disp = mod == 1 ? (signed char)b[2] : mod == 2 ? *(const int *)(b + 2) : 0;
                if (disp >= 0 && disp < 256 && M64(vft + disp) == target) {
                    t->n_virtual++;
                    note_vftable(t, vft, (int)(disp / 8));
                }
            }
        }
    }
    int g = -1;
    for (int i = 0; i < t->n_targets; ++i)
        if (t->targets[i].addr == target) { g = i; break; }
    if (g < 0 && t->n_targets < 512) { g = t->n_targets++; t->targets[g].addr = target; t->targets[g].calls = 0; }
    if (g >= 0) t->targets[g].calls++;
}

extern "C" void call_indirect(cpu_t *s, u64 target, u32 site) {
    GT *t = gt_of(s);
    note_indirect(t, s, target, site);
    if (target >= HOSTFN_BASE && target < HOSTFN_BASE + 16 * HF_LIMIT) { /* a host function behind a guest function pointer */
        u64 ret = t->cur_ret = M64(R64(RSP));
        R64(RSP) += 8;
        /* self-test scaffolding: frames of callees that have returned are below the caller's stack pointer */
        while (t->n_shadow && t->shadow[t->n_shadow - 1].sp0 < R64(RSP)) t->n_shadow--;
        hostfn(t, s, (unsigned)((target - HOSTFN_BASE) / 16), ret);
        return;
    }
    target = through_thunk(t, target);
    void (*f)(cpu_t *) = resolve(target);
    if (!f) {
        if (runner_indirect_ext && runner_indirect_ext(t, s, target, site)) return;
        t->n_unresolved++;
        guest_abort(s, "indirect target is not a lifted function", target);
    }
    t->n_icall++;
    f(s);
}
extern "C" void gl_call(cpu_t *s, u32 slot) { guest_abort(s, "graphics call", slot); }
extern "C" void unresolved_jump(cpu_t *s, u64 target) { guest_abort(s, "jump-table value outside the recovered cases", target); }
extern "C" void guest_fault(cpu_t *s, const char *what) { guest_abort(s, what, 0); }
/* LOCK / UNLOCK bracket the read-modify-write of a lock-prefixed guest instruction. The lifter does not emit
 * host atomics yet, so the runtime makes the bracket exclusive with one process-wide lock: lock-prefixed
 * instructions are atomic with respect to each other, on any host. (A plain store racing with one is not
 * excluded, which the original instruction would do.) */
static SRWLOCK guest_lock_prefix = SRWLOCK_INIT;
extern "C" void callother(cpu_t *s, const char *op, void *out, int out_size, int nargs, const void **args) {
    if (op[0] == 'L' && !strcmp(op, "LOCK")) {
        gt_of(s)->n_lock++;
        AcquireSRWLockExclusive(&guest_lock_prefix);
        return;
    }
    if (op[0] == 'U' && !strcmp(op, "UNLOCK")) {
        ReleaseSRWLockExclusive(&guest_lock_prefix);
        return;
    }
    if (lift_userop(op, out, out_size, nargs, args)) return; /* SSE operations the P-code leaves opaque */
    if (runner_callother_ext && runner_callother_ext(s, op, out, out_size, nargs, args)) return;
    guest_abort(s, op, 0);
}
extern "C" void lift_eh_bad_resume(cpu_t *s, unsigned rva) {
    violation(gt_of(s), "bad resume in %x: continuation %llx is not a resume point of the target frame", rva, (unsigned long long)s->eh.resume_pc);
    guest_abort(s, "resume address is not a continuation of the target function", s->eh.resume_pc);
}

/* ---- hooks of the generic exception runtime ---- */
static void eh_call(cpu_t *s, u64 addr) {
    void (*f)(cpu_t *) = resolve(addr);
    if (!f) guest_abort(s, "exception runtime needs a function outside the lifted closure", addr);
    gt_of(s)->funclet_calls++;
    f(s);
}

static int eh_handler_kind(u32 rva) {
    if (rva == H_GS_HANDLER_CHECK) return GEH_H_GS;
    if (rva == H_GS_HANDLER_CHECK_EH) return GEH_H_GS_CXX3;
    const unsigned char *p = (const unsigned char *)(GUEST_IMAGE_BASE + rva);
    if (p[0] == 0xFF && p[1] == 0x25) { /* jmp [rip+disp]: import thunk, classified by the import's name */
        struct imp *im = find_import(rva + 6 + *(int *)(p + 2));
        if (im && !strcmp(im->name, "__CxxFrameHandler3")) return GEH_H_CXX3;
        if (im && !strcmp(im->name, "__C_specific_handler")) return GEH_H_SEH;
    }
    return GEH_H_UNKNOWN;
}

static void eh_event(cpu_t *s, const geh_event *e) {
    GT *t = gt_of(s);
    bool was = t->ctx.tracing;
    t->ctx.tracing = false;
    switch (e->kind) {
        case GEH_EV_THROW:
            t->thrown = e->a;
            t->thrown_ti = e->b;
            note(t, "%s %s throwinfo=%llx return address=%llx", e->n ? "rethrow" : "throw", e->text, (unsigned long long)(e->b - GUEST_IMAGE_BASE),
                 (unsigned long long)(e->c - GUEST_IMAGE_BASE));
            break;
        case GEH_EV_FRAME: note(t, "search frame fn=%llx pc=%llx ipstate=%d state=%d handler_kind=%d", (unsigned long long)e->a, (unsigned long long)e->b, (int)(i64)e->c, e->n, e->m); break;
        case GEH_EV_GS_CHECK: if (!e->n) violation(t, "stack cookie broken fn=%llx", (unsigned long long)e->a); break;
        case GEH_EV_TYPE_TEST: note(t, "type test handler=%s catchable=%s -> %d", e->text[0] ? e->text : "(...)", (const char *)(e->b + 16), e->n); break;
        case GEH_EV_CATCH:
            t->ref_slot = e->c;
            note(t, "selected fn=%llx try=%d handler#%d=%llx type=%s", (unsigned long long)e->a, e->n, e->m, (unsigned long long)e->b, e->text[0] ? e->text : "(...)");
            t->handler_type = e->text;
            break;
        case GEH_EV_CATCH_OBJECT: note(t, "catch object mode=%d", e->n); break;
        case GEH_EV_CLEANUP:
            note(t, "cleanup fn=%llx funclet %llx state %d -> %d", (unsigned long long)e->a, (unsigned long long)e->b, e->n, e->m);
            break;
        case GEH_EV_BOUNDARY: note(t, "left an active catch block, its exception %s", e->n ? "is destroyed" : "stays alive"); break;
        case GEH_EV_DESTROY: note(t, "destroy exception %s dtor=%llx", e->text, (unsigned long long)e->b); break;
        case GEH_EV_CATCH_ENTER:
            /* The compared event, printed where a native handler body would print it (the cleanup phase is over):
             * declared handler type, dynamic type, and the message read the way the handler reads it, through
             * its catch object when it has one. */
            {
                u64 obj = t->thrown;
                if (t->ref_slot) {
                    obj = M64(t->ref_slot);
                    if (obj != t->thrown) {
                        violation(t, "catch object is not the thrown object");
                        obj = t->thrown;
                    }
                }
                const char *what = (const char *)M64(obj + 8);
                tr::line("catch %s obj=%s what=%s", t->handler_type[0] ? t->handler_type : "...", geh_exception_type(t->thrown_ti, 0),
                         what ? what : "Unknown exception");
            }
            break;
        case GEH_EV_CATCH_RETURN: note(t, "catch funclet %llx returned continuation %llx", (unsigned long long)e->b, (unsigned long long)(e->a - GUEST_IMAGE_BASE)); break;
        case GEH_EV_RESUME: note(t, "resume fn=%llx at %llx", (unsigned long long)e->a, (unsigned long long)(e->b - GUEST_IMAGE_BASE)); break;
        case GEH_EV_TERMINATE: tr::line("terminate %s", e->text); break;
        case GEH_EV_ROOT_CATCH: note(t, "no guest handler: %d guest frames unwind, the host caller takes the exception", e->n); break;
        case GEH_EV_HOST_FRAME: note(t, "host adapter frame %d abandoned (below it: fn=%llx)", (int)e->b, (unsigned long long)e->a); break;
    }
    t->ctx.tracing = was;
}

static void eh_terminate(cpu_t *s, const char *why) {
    gt_of(s)->terminated = 1;
    guest_abort(s, why, 0);
}
static void eh_fatal(cpu_t *s, const char *what, u64 detail) {
    violation(gt_of(s), "runtime fatal: %s (%llx)", what, (unsigned long long)detail);
    guest_abort(s, what, detail);
}

/* ---- guest threads ---- */
static GT *new_guest_thread(int id, const char *trace_path) {
    GT *t = new GT;
    t->id = id;
    t->ctx.out = fopen(trace_path, "wb");
    if (!t->ctx.out) { fprintf(stderr, "cannot write %s\n", trace_path); exit(2); }
    if (getenv("STL_DEBUG")) setvbuf(t->ctx.out, 0, _IONBF, 0); /* keep the trace of a crashing run */
    t->stack = (unsigned char *)VirtualAlloc(0, STACK_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    memset(&t->cpu, 0, sizeof t->cpu);
    t->cpu.eh.user = t;
    geh_thread_init(&t->cpu, calloc(1, (size_t)geh_thread_bytes()));
    /* thread-local storage as the loader builds it: a copy of the image's TLS template, reached through the
     * TLS array of the thread environment block (GS:[0x58]) at the module's index */
    size_t raw = (size_t)(TLS_RAW_END - TLS_RAW_BEGIN);
    t->tls_block = (unsigned char *)calloc(1, raw + TLS_ZERO_FILL + 64);
    memcpy(t->tls_block, (void *)TLS_RAW_BEGIN, raw);
    t->tls_slots[*(unsigned *)TLS_INDEX_VA] = (u64)t->tls_block;
    t->teb[0x58 / 8] = (u64)t->tls_slots;
    /* NT_TIB fields compiled code reads directly: stack base and limit, and the block's own linear address
     * (GS:[0x30]), which the C runtime's startup lock uses as the identity of the thread */
    t->teb[0x08 / 8] = (u64)(t->stack + STACK_SIZE);
    t->teb[0x10 / 8] = (u64)t->stack;
    t->teb[0x30 / 8] = (u64)t->teb;
    t->imp_calls = (u64 *)calloc(N_IMPORTS, sizeof(u64));
    return t;
}

#endif
