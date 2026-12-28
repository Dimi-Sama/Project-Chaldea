/* Guest non-local jumps for lifted MSVC x64 code; see guest_nlj.h.
 *
 * What the original runtime does, and what is done here on guest state only:
 *
 *   __intrinsic_setjmp   stores Frame, the nonvolatile registers, the caller's RSP/RIP after the call and the
 *                        floating-point control state in the buffer, returns 0.
 *   longjmp              value 0 becomes 1. Frame == 0: registers are restored from the buffer and execution
 *                        continues at Rip. Frame != 0: RtlUnwindEx(Frame, Rip, STATUS_LONGJUMP, value) walks the
 *                        frames from longjmp's caller to the frame whose establisher is Frame and calls the
 *                        language handler of each frame that has an unwind handler:
 *                          __GSHandlerCheck        checks the frame's stack cookie;
 *                          __CxxFrameHandler3      abandoned frame: __FrameUnwindToEmptyState (all unwind-map
 *                                                  actions from the frame's current state); target frame:
 *                                                  __FrameUnwindToState(state of the target Rip). The /EHs
 *                                                  short cut of that handler does not apply to STATUS_LONGJUMP;
 *                          __C_specific_handler    runs the __finally blocks whose scope holds the control pc.
 *                        At the target the registers are loaded from the buffer, RAX = value.
 *
 * Supported here: both variants, GS and FH3 frames, any number of nested and repeated contexts per thread.
 * Reported, never skipped (the jump is refused before anything is changed): a __finally block or an unknown
 * handler on the way, a host adapter / catch block / cleanup between the jump and its target, a context that
 * is unknown, modified or whose activation is gone.
 *
 * Liveness of a context. A context is usable while the activation that called setjmp is live. The registry
 * keeps, per guest thread, every captured context with the stack position and return address of its owner
 * activation. Contexts whose saved RSP lies below the current stack pointer belong to frames that have
 * returned and are dropped at every capture and jump; a jump then needs the owner activation to be found on
 * the guest stack by the virtual unwinder, at the recorded entry stack pointer, in the recorded function,
 * with the recorded return address. (An activation of the same function entered again from the same call
 * site at the same depth after the owner returned is not told apart from the owner if it has not captured
 * yet; the original machine does not tell them apart either.)
 */
#include "eh_instr.h"
#include "guest_eh.h"
#include "guest_nlj.h"

#define STATUS_FIELDS_END 0x5e /* Spare (+5e, 2 bytes) is not written by setjmp and not compared */

enum { RAX = 0x00, RDX = 0x10, RBX = 0x18, RSP = 0x20, RBP = 0x28, RSI = 0x30, RDI = 0x38, R12 = 0xa0, RIP_OFF = 0x288, MXCSR = 0x1094 };
#define XMM(n) (0x1200 + 0x40 * (n))

typedef struct {
    u64 buf, rsp, rip, entry_sp, owner_ret;
    u32 owner;
    u8 image[GNLJ_BUFFER_BYTES];
} nrec;

typedef struct {
    u32 function;
    u64 control_pc, establisher, caller_rip, caller_rsp;
    /* plan made by the validation pass */
    int cxx;            /* run the unwind map of fi down to target */
    u64 fi;             /* FuncInfo */
    i32 target;
} nframe;

struct gnlj_thread {
    nrec ctx[GNLJ_MAX_CONTEXTS];
    int n;
    nframe frames[GNLJ_MAX_FRAMES];
    gnlj_stats st;
};

static gnlj_host H;
#ifdef GNLJ_MUTATIONS
int gnlj_mutation;
#define MUT(x) (gnlj_mutation == (x))
#else
#define MUT(x) 0
#endif
static u64 pdata, cookie_va, image_size;
static u32 n_pdata;

static u32 rd32(u64 a) { return M32(a); }
static i32 rdi32(u64 a) { return (i32)M32(a); }
static u64 rd64(u64 a) { return M64(a); }

static void ev(cpu_t *s, int kind, u64 a, u64 b, u64 c, int n, int m) {
    if (H.event) {
        gnlj_event e = {kind, a, b, c, n, m};
        H.event(s, &e);
    }
}

void gnlj_init(const gnlj_host *host) {
    H = *host;
    u64 b = H.image_base, opt = b + rd32(b + 0x3c) + 24;
    image_size = rd32(opt + 56);
    pdata = b + rd32(opt + 112 + 8 * 3);
    n_pdata = rd32(opt + 112 + 8 * 3 + 4) / 12;
    u32 lc = rd32(opt + 112 + 8 * 10);
    cookie_va = lc ? rd64(b + lc + 0x58) : 0; /* IMAGE_LOAD_CONFIG_DIRECTORY64.SecurityCookie */
}

unsigned long long gnlj_thread_bytes(void) { return sizeof(struct gnlj_thread); }
void gnlj_thread_init(void *thread) { __builtin_memset(thread, 0, sizeof(struct gnlj_thread)); }
const gnlj_stats *gnlj_get_stats(const void *thread) { return &((const struct gnlj_thread *)thread)->st; }

const char *gnlj_status_text(int status) {
    static const char *const text[GNLJ_STATUS_COUNT] = {
        "ok",
        "jump buffer is not 256 bytes of aligned, usable guest memory",
        "setjmp caller cannot own a context (no unwind record, or Frame is not its establisher frame)",
        "too many live jump contexts or guest frames",
        "longjmp to a buffer with no live context on this thread",
        "longjmp to a buffer modified since setjmp",
        "longjmp to a context whose activation has returned",
        "longjmp across a host adapter, catch block or cleanup",
        "longjmp across a termination handler or an unknown language handler",
        "longjmp across a frame with a broken stack cookie",
        "longjmp across a frame with unusable unwind metadata",
        "exception left a cleanup run by longjmp",
        "longjmp buffer holds an x87 control word the translator cannot represent"};
    return status >= 0 && status < GNLJ_STATUS_COUNT ? text[status] : "?";
}

static int reject(cpu_t *s, struct gnlj_thread *t, int status, int op, u64 buf, u64 detail, u64 *out) {
    t->st.rejected[status]++;
    if (out) *out = detail;
    ev(s, GNLJ_EV_REJECT, buf, detail, 0, status, op);
    return status;
}

/* contexts of frames that have returned: their saved stack pointer is below the current one */
static void prune(cpu_t *s, struct gnlj_thread *t) {
    u64 sp = R64(RSP);
    int k = 0;
    for (int i = 0; i < t->n; ++i) {
        if (t->ctx[i].rsp < sp && !MUT(GNLJ_MUT_NO_PRUNE)) { t->st.pruned++; continue; }
        if (k != i) t->ctx[k] = t->ctx[i];
        ++k;
    }
    t->n = k;
    t->st.live = (u32)k;
}

static nrec *find(struct gnlj_thread *t, u64 buf) {
    for (int i = 0; i < t->n; ++i)
        if (t->ctx[i].buf == buf) return &t->ctx[i];
    return 0;
}

static int first_frame(const geh_walk_frame *w, void *user) {
    *(geh_walk_frame *)user = *w;
    return 0;
}

int gnlj_setjmp(cpu_t *s, void *thread, u64 buf, u64 frame, u64 return_pc) {
    struct gnlj_thread *t = (struct gnlj_thread *)thread;
    if (!buf || (buf & 15) || (H.span_ok && !H.span_ok(s, buf, GNLJ_BUFFER_BYTES, 1))) return reject(s, t, GNLJ_E_BUFFER, 0, buf, buf, 0);
    geh_walk_frame w;
    __builtin_memset(&w, 0, sizeof w);
    if (geh_walk(s, return_pc, first_frame, &w) < 1 || !w.function || (frame && frame != w.establisher))
        return reject(s, t, GNLJ_E_CALLER, 0, buf, return_pc, 0);
    prune(s, t);
    nrec *r = find(t, buf);
    if (r) t->st.recaptures++;
    else {
        if (t->n == GNLJ_MAX_CONTEXTS) return reject(s, t, GNLJ_E_CAPACITY, 0, buf, (u64)t->n, 0);
        r = &t->ctx[t->n++];
    }
    M64(buf + 0x00) = frame;
    M64(buf + 0x08) = R64(RBX);
    M64(buf + 0x10) = R64(RSP);
    M64(buf + 0x18) = R64(RBP);
    M64(buf + 0x20) = R64(RSI);
    M64(buf + 0x28) = R64(RDI);
    for (int i = 0; i < 4; ++i) M64(buf + 0x30 + 8 * (u64)i) = R64(R12 + 8 * i);
    M64(buf + 0x50) = return_pc;
    M32(buf + 0x58) = R32(MXCSR);
    M16(buf + 0x5c) = GNLJ_FPCSR_DEFAULT;
    for (int i = 6; i < 16; ++i) M128(buf + 0x60 + 16 * (u64)(i - 6)) = R128(XMM(i));
    r->buf = buf;
    r->rsp = R64(RSP);
    r->rip = return_pc;
    r->owner = w.function;
    r->entry_sp = w.caller_rsp - 8;
    r->owner_ret = w.caller_rip;
    __builtin_memcpy(r->image, GADDR(buf), GNLJ_BUFFER_BYTES);
    t->st.captures++;
    t->st.live = (u32)t->n;
    if (t->st.live > t->st.max_live) t->st.max_live = t->st.live;
    ev(s, GNLJ_EV_CAPTURE, buf, r->owner, return_pc, t->n, 0);
    R64(RAX) = 0;
    return GNLJ_OK;
}

/* ---- unwind metadata of one frame ---- */

static u64 record_of(u32 begin) { /* RUNTIME_FUNCTION whose BeginAddress is begin */
    u32 lo = 0, hi = n_pdata;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (rd32(pdata + 12 * (u64)mid) < begin) lo = mid + 1;
        else hi = mid;
    }
    return (lo < n_pdata && rd32(pdata + 12 * (u64)lo) == begin) ? pdata + 12 * (u64)lo : 0;
}

/* __StateFromIp */
static i32 state_from_ip(u64 fi, u64 pc) {
    u32 rva = (u32)(pc - H.image_base), n = rd32(fi + 20), i;
    u64 m = H.image_base + rd32(fi + 24);
    for (i = 0; i < n; ++i)
        if (rva < rd32(m + 8 * (u64)i)) break;
    return i == 0 ? -1 : rdi32(m + 8 * (u64)(i - 1) + 4);
}

static i32 current_state(const nframe *f) {
    i32 cur = rdi32(f->establisher + rdi32(f->fi + 28));
    return cur == -2 ? state_from_ip(f->fi, f->control_pc) : cur;
}

/* Validation of one frame on the way (is_target: the frame that continues). Nothing is modified. */
static int plan_frame(cpu_t *s, struct gnlj_thread *t, nframe *f, int is_target, u64 target_pc) {
    f->cxx = 0;
    if (!f->function) return GNLJ_OK; /* leaf: no unwind data, no handler */
    u64 rf = record_of(f->function);
    if (!rf) return GNLJ_E_METADATA;
    u64 ui = H.image_base + rd32(rf + 8);
    unsigned flags = M8(ui) >> 3;
    if ((M8(ui) & 7) != 1 || (flags & 4)) return GNLJ_E_METADATA; /* a function's primary record is never a chained one */
    if (!(flags & 2)) return GNLJ_OK;                              /* no unwind handler */
    u64 p = ui + 4 + 2 * (u64)((M8(ui + 2) + 1) & ~1u);
    int kind = H.handler_kind(rd32(p));
    u64 data = p + 4, pc_rva = f->control_pc - H.image_base;
    if (kind == GEH_H_NONE) return GNLJ_OK;
    if (kind == GEH_H_SEH) {
        /* scope table: {begin, end, handler, jump target}; jump target 0 = __finally */
        u32 n = rd32(data);
        for (u32 i = 0; i < n; ++i) {
            u64 e = data + 4 + 16 * (u64)i;
            if (pc_rva < rd32(e) || pc_rva >= rd32(e + 4)) continue;
            if (is_target && target_pc - H.image_base >= rd32(e) && target_pc - H.image_base < rd32(e + 4)) break;
            if (!rd32(e + 12) && !MUT(GNLJ_MUT_IGNORE_FINALLY)) return GNLJ_E_HANDLER;
            if (is_target && target_pc - H.image_base == rd32(e + 12)) break;
        }
        return GNLJ_OK;
    }
    if (kind != GEH_H_GS && kind != GEH_H_CXX3 && kind != GEH_H_GS_CXX3) return GNLJ_E_HANDLER;
    if (kind != GEH_H_CXX3) { /* __GSHandlerCheck / __GSHandlerCheck_EH */
        u64 gs = kind == GEH_H_GS ? data : data + 4, fb = f->establisher;
        i32 co = rdi32(gs);
        if (co & 4) fb = (f->establisher + (i64)rdi32(gs + 4)) & (u64) - (i64)rdi32(gs + 8);
        t->st.gs_checks++;
        if ((!cookie_va || (rd64(fb + (u64)(co & ~7)) ^ fb) != rd64(cookie_va)) && !MUT(GNLJ_MUT_SKIP_GS)) return GNLJ_E_COOKIE;
        if (kind == GEH_H_GS) return GNLJ_OK;
    }
    u64 fi = H.image_base + rd32(data);
    u32 magic = rd32(fi);
    i32 max_state = rdi32(fi + 4);
    if (magic < 0x19930520 || magic > 0x19930522) return GNLJ_E_METADATA;
    if (!max_state) return GNLJ_OK; /* nothing to unwind */
    f->fi = fi;
    f->target = is_target && !MUT(GNLJ_MUT_TARGET_STATE) ? state_from_ip(fi, target_pc) : -1;
    if (f->target < -1 || f->target >= max_state) return GNLJ_E_METADATA;
    u64 map = H.image_base + rd32(fi + 8);
    i32 cur = current_state(f);
    for (int guard = 0; cur != -1 && cur > f->target; ++guard) { /* the chain the execution pass will follow */
        if (cur < 0 || cur >= max_state || guard > max_state) return GNLJ_E_METADATA;
        cur = rdi32(map + 8 * (u64)cur);
    }
    f->cxx = 1;
    (void)s;
    return GNLJ_OK;
}

/* __FrameUnwindToState: unwind-map actions from the frame's current state down to f->target */
static int unwind_frame(cpu_t *s, struct gnlj_thread *t, const nframe *f, u64 control_pc) {
    u64 slot = f->establisher + rdi32(f->fi + 28), map = H.image_base + rd32(f->fi + 8);
    i32 cur = current_state(f);
    while (cur != -1 && cur > f->target) {
        i32 nxt = rdi32(map + 8 * (u64)cur);
        u32 action = rd32(map + 8 * (u64)cur + 4);
        t->st.states_unwound++;
        if (action && !MUT(GNLJ_MUT_SKIP_CLEANUP)) {
            M32(slot) = (u32)nxt;
            t->st.cleanups++;
            ev(s, GNLJ_EV_CLEANUP, f->function, action, 0, cur, nxt);
            /* The funclet gets its own address in RCX and the establisher frame in RDX, and runs below the
             * frame that called longjmp: everything above is still intact, as during a C++ unwind. */
            if (geh_callback(s, control_pc, H.image_base + action, H.image_base + action, f->establisher, 0, 0, 0)) return GNLJ_E_CLEANUP;
        }
        cur = nxt;
    }
    M32(slot) = (u32)cur;
    return GNLJ_OK;
}

typedef struct {
    struct gnlj_thread *t;
    const nrec *r;
    int n, found, overflow;
} nwalk;

static int walk_frame(const geh_walk_frame *w, void *user) {
    nwalk *x = (nwalk *)user;
    if (x->n == GNLJ_MAX_FRAMES) { x->overflow = 1; return 0; }
    nframe *f = &x->t->frames[x->n++];
    f->function = w->function;
    f->control_pc = w->control_pc;
    f->establisher = w->establisher;
    f->caller_rip = w->caller_rip;
    f->caller_rsp = w->caller_rsp;
    if (w->caller_rsp - 8 < x->r->entry_sp) return 1; /* a frame below the owner */
    x->found = w->caller_rsp - 8 == x->r->entry_sp && w->function == x->r->owner && w->caller_rip == x->r->owner_ret;
    return 0;
}

int gnlj_longjmp(cpu_t *s, void *thread, u64 buf, u32 value, u64 control_pc, u64 *detail) {
    struct gnlj_thread *t = (struct gnlj_thread *)thread;
    if (!buf || (buf & 15) || (H.span_ok && !H.span_ok(s, buf, GNLJ_BUFFER_BYTES, 0))) return reject(s, t, GNLJ_E_BUFFER, 1, buf, buf, detail);
    prune(s, t);
    nrec *r = find(t, buf);
    if (!r) return reject(s, t, GNLJ_E_UNKNOWN, 1, buf, buf, detail);
    if (M16(buf + 0x5c) != GNLJ_FPCSR_DEFAULT) return reject(s, t, GNLJ_E_FPCSR, 1, buf, M16(buf + 0x5c), detail);
    if ((__builtin_memcmp(GADDR(buf), r->image, STATUS_FIELDS_END) || __builtin_memcmp(GADDR(buf + 0x60), r->image + 0x60, GNLJ_BUFFER_BYTES - 0x60)) &&
        !MUT(GNLJ_MUT_NO_COMPARE))
        return reject(s, t, GNLJ_E_MODIFIED, 1, buf, buf, detail);
    u64 frame = M64(buf), base = H.image_base;
    if (MUT(GNLJ_MUT_UNWIND_SAFE)) frame = 1;

    /* ---- the frames from longjmp's caller to the owner activation ---- */
    nwalk x = {t, r, 0, 0, 0};
    geh_walk(s, control_pc, walk_frame, &x);
    if (x.overflow) return reject(s, t, GNLJ_E_CAPACITY, 1, buf, (u64)x.n, detail);
    if (!x.found && MUT(GNLJ_MUT_NO_LIVENESS) && x.n) x.found = 1;
    if (!x.found) {
        /* The walk passed the owner's stack position without meeting the owner: its activation is gone. A walk
         * that ended earlier left the guest frames through the host (a funclet call of the exception runtime). */
        int passed = x.n && t->frames[x.n - 1].caller_rsp - 8 >= r->entry_sp;
        return reject(s, t, passed ? GNLJ_E_STALE : GNLJ_E_BOUNDARY, 1, buf, x.n ? t->frames[x.n - 1].function : 0, detail);
    }
    for (int i = 0; i < x.n - 1; ++i) /* every abandoned frame was entered by an ordinary guest call */
        if (t->frames[i].caller_rip - base >= image_size && !MUT(GNLJ_MUT_CROSS_HOST)) return reject(s, t, GNLJ_E_BOUNDARY, 1, buf, t->frames[i].function, detail);
    if ((u32)x.n > t->st.max_frames) t->st.max_frames = (u32)x.n;

    /* ---- validation: every handler on the way is one this runtime performs. Nothing has changed yet. ---- */
    if (frame)
        for (int i = 0; i < x.n; ++i) {
            int st = plan_frame(s, t, &t->frames[i], i == x.n - 1, r->rip);
            if (st) return reject(s, t, st, 1, buf, t->frames[i].function, detail);
        }

    /* ---- unwind: youngest frame first, the owner down to the state of the continuation ---- */
    if (frame) {
        t->st.jumps_unwinding++;
        for (int i = 0; i < x.n; ++i)
            if (t->frames[i].cxx && unwind_frame(s, t, &t->frames[i], control_pc)) return reject(s, t, GNLJ_E_CLEANUP, 1, buf, t->frames[i].function, detail);
    }

    /* ---- the saved context ---- */
    R64(RSP) = M64(buf + 0x10);
    if (!MUT(GNLJ_MUT_NO_REG_RESTORE)) {
        R64(RBX) = M64(buf + 0x08);
        R64(RBP) = M64(buf + 0x18);
        R64(RSI) = M64(buf + 0x20);
        R64(RDI) = M64(buf + 0x28);
        for (int i = 0; i < 4; ++i) R64(R12 + 8 * i) = M64(buf + 0x30 + 8 * (u64)i);
        R32(MXCSR) = M32(buf + 0x58);
        for (int i = 6; i < 16; ++i) R128(XMM(i)) = M128(buf + 0x60 + 16 * (u64)(i - 6));
    }
    R64(RAX) = value || MUT(GNLJ_MUT_ZERO_VALUE) ? value : 1;
    R64(RIP_OFF) = r->rip;
    s->eh.target_sp = r->entry_sp + (MUT(GNLJ_MUT_WRONG_FRAME) ? 8 : 0);
    s->eh.target_fn = r->owner;
    s->eh.resume_pc = r->rip;
    s->eh.pending = 1;
    t->st.jumps++;
    t->st.frames_abandoned += (u64)(x.n - 1);
    ev(s, GNLJ_EV_JUMP, buf, r->owner, r->rip, x.n - 1, (int)(value ? value : 1));
    return GNLJ_OK;
}
