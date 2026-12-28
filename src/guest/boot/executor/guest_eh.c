/* Guest-level C++ exception runtime for lifted MSVC x64 code (Track R3) - generic part.
 *
 * It re-implements, on guest state only, what the Windows x64 unwinder and __CxxFrameHandler3 do for a
 * C++ throw:
 *
 *   translated frame -> guest throw -> unwind metadata lookup (.pdata, UNWIND_INFO, FuncInfo)
 *     -> search phase (frame by frame: IP-to-state, try block ranges, type matching)
 *     -> catch object construction -> cleanup phase (unwind map actions = cleanup funclets)
 *     -> catch funclet -> exception object destruction -> continuation in the frame that owns the handler
 *
 * Everything the original program can observe stays in guest form: frames are walked on the guest stack with
 * the image's own unwind codes, nonvolatile registers are restored from the guest frames, the per-frame
 * "unwind help" slot (state at +0, try-block high-water mark at +4) is read and written as the original
 * runtime does, funclets get the establisher frame in RDX and run below the throwing frames, so the
 * exception object (which lives in the throwing frame) stays valid until its handler has finished.
 *
 * The host C stack is not unwound here. geh_throw returns with cpu->eh.pending set; the lifted call sites
 * return frame by frame until the frame whose entry stack pointer equals eh.target_sp (see eh_instr.h).
 *
 * Track R4: all dispatch state is per guest thread (struct geh_thread, reached through cpu->eh.thread); the
 * only process-wide data is the immutable image description. Host frames that sit between guest frames (a
 * typed host adapter that called back into guest code) are crossed with a recorded boundary context, and the
 * host caller of the outermost guest frame can take an exception no guest frame handles (root catch).
 */
#include "eh_instr.h"
#include "guest_eh.h"

#define MAX_CATCH 64
#define MAX_EXC 64
#define SENT_TAG 0x0EC0DE0000000000ULL
#define SENT_KIND(a) ((a) & 0xFFFFFFFFFFF00000ULL)
#define SENT_CATCH (SENT_TAG | 0x100000ULL) /* + index of the active catch block */
#define SENT_CALL (SENT_TAG | 0x200000ULL)  /* cleanup funclet, destructor or copy constructor */
#define SENT_HOST (SENT_TAG | 0x300000ULL)  /* + index of the host boundary: guest code called back by a host adapter */
#define MAX_HOST 32

enum { RAX = 0, RCX = 1, RDX = 2, RBX = 3, RSP = 4, RBP = 5, RSI = 6, RDI = 7 };
static const unsigned short GPR[16] = {0x00, 0x08, 0x10, 0x18, 0x20, 0x28, 0x30, 0x38, 0x80, 0x88, 0x90, 0x98, 0xa0, 0xa8, 0xb0, 0xb8};
#define XMM(n) (0x1200 + 0x40 * (n))
#define RIP_OFF 0x288

typedef struct {
    u64 rip, rsp;
    u64 gpr[16];
    u128 xmm[16];
} gctx;

typedef struct {
    gctx ctx, caller;   /* state in this frame at its control pc; state in its caller after the return */
    u32 begin;          /* function the control pc belongs to (0 for a leaf frame without unwind data) */
    u32 record;         /* begin of the RUNTIME_FUNCTION record holding the control pc */
    int chained;        /* that record is a chained one (a later part of a function with a split prolog) */
    u64 est;            /* establisher frame of this unwind record */
    int uflags;         /* UNW_FLAG_EHANDLER 1, UNW_FLAG_UHANDLER 2 */
    int hkind;
    u64 hdata;          /* language-specific data */
} gframe;

typedef struct {
    u64 object, tinfo;
    int live;
} gexc;

typedef struct {
    gexc *exc;
    gctx target;        /* state of the frame that owns the handler: where the walk continues above the funclet */
} gcatch;

typedef struct {
    u64 addr;
    u32 magic, unwind_map, n_try, try_map, n_ip, ip_map, es_types;
    i32 max_state, disp_help, flags;
} gfunc;

typedef struct {
    int depth, try_index, handler_index;
    gfunc fi;
    u64 est;            /* establisher frame of the parent function (what funclets receive in RDX) */
    i32 try_low;
    int catchable_index; /* position of the matched entry in the thrown type's catchable list (0 = the type itself) */
    u32 adjectives, type, handler, catchable;
    i32 disp_obj;
} gfound;

typedef struct {
    gctx ctx;           /* guest state of the frame that called the host adapter, after that call returned */
} ghost;

/* Everything the dispatch of one guest thread needs. Nothing here is shared between threads. */
struct geh_thread {
    gexc excs[MAX_EXC];
    gcatch catches[MAX_CATCH];
    int n_catch;
    ghost hostb[MAX_HOST];
    int n_host;
    int root_catch;     /* the host caller of the outermost guest frame behaves like catch (...) */
    gexc *escaped;      /* exception handed to that host caller, alive until geh_escaped_destroy */
    u64 escaped_sp_base;
    geh_stats st;
};
#define T(s) ((struct geh_thread *)(s)->eh.thread)
#define S (T(s)->st)

/* process-wide, written once by geh_init: host hooks and the image's exception directory */
static geh_host H;
static u64 pdata, cookie_va;
static u32 n_pdata;
#ifdef GEH_MUTATIONS
int geh_mutation;
#define MUT(x) (geh_mutation == (x))
#else
#define MUT(x) 0
#endif

static u32 rd32(u64 a) { return M32(a); }
static i32 rdi32(u64 a) { return (i32)M32(a); }
static u64 rd64(u64 a) { return M64(a); }

static void ev(cpu_t *s, int kind, u64 a, u64 b, u64 c, int n, int m, const char *text) {
    if (H.event) {
        geh_event e = {kind, a, b, c, n, m, text ? text : ""};
        H.event(s, &e);
    }
}

void geh_init(const geh_host *host) {
    H = *host;
    u64 b = H.image_base, opt = b + rd32(b + 0x3c) + 24;
    pdata = b + rd32(opt + 112 + 8 * 3);
    n_pdata = rd32(opt + 112 + 8 * 3 + 4) / 12;
    u32 lc = rd32(opt + 112 + 8 * 10);
    cookie_va = lc ? rd64(b + lc + 0x58) : 0; /* IMAGE_LOAD_CONFIG_DIRECTORY64.SecurityCookie */
}

unsigned long long geh_thread_bytes(void) { return sizeof(struct geh_thread); }

void geh_thread_init(cpu_t *s, void *storage) {
    __builtin_memset(storage, 0, sizeof(struct geh_thread));
    s->eh.thread = storage;
    s->eh.pending = 0;
}

void geh_reset(cpu_t *s) {
    struct geh_thread *t = T(s);
    t->n_catch = 0;
    t->n_host = 0;
    t->escaped = 0;
    for (int i = 0; i < MAX_EXC; ++i) t->excs[i].live = 0;
    s->eh.pending = 0;
}

void geh_set_root_catch(cpu_t *s, int on) { T(s)->root_catch = on; }

const geh_stats *geh_get_stats(cpu_t *s) { return &S; }

/* ---- RUNTIME_FUNCTION lookup and virtual unwind (the role of RtlLookupFunctionEntry / RtlVirtualUnwind) ---- */

static u64 lookup(u64 pc) {
    u64 rva = pc - H.image_base;
    u32 lo = 0, hi = n_pdata;
    while (lo < hi) {
        u32 mid = (lo + hi) / 2;
        if (rd32(pdata + 12 * mid + 4) <= rva) lo = mid + 1;
        else hi = mid;
    }
    return (lo < n_pdata && rd32(pdata + 12 * lo) <= rva) ? pdata + 12 * lo : 0;
}

/* Applies the unwind codes of one UNWIND_INFO. off = offset of the control pc in the function, used to skip
 * codes of prolog instructions that have not run yet; all = ignore off (chained records). */
static void apply_codes(cpu_t *s, u64 ui, u32 off, int all, gctx *c, u64 frame_base) {
    unsigned ncodes = M8(ui + 2), freg = M8(ui + 3) & 15, foff = (M8(ui + 3) >> 4) * 16;
    for (unsigned i = 0; i < ncodes;) {
        unsigned coff = M8(ui + 4 + 2 * i), op = M8(ui + 5 + 2 * i) & 15, info = M8(ui + 5 + 2 * i) >> 4, n = 1;
        u64 arg = 0, ext = ui + 4 + 2 * (i + 1);
        switch (op) {
            case 0: break;                                                  /* UWOP_PUSH_NONVOL */
            case 1: if (info == 0) { arg = (u64)M16(ext) * 8; n = 2; } else { arg = rd32(ext); n = 3; } break; /* ALLOC_LARGE */
            case 2: arg = info * 8 + 8; break;                              /* ALLOC_SMALL */
            case 3: break;                                                  /* SET_FPREG */
            case 4: arg = (u64)M16(ext) * 8; n = 2; break;                  /* SAVE_NONVOL */
            case 5: arg = rd32(ext); n = 3; break;                          /* SAVE_NONVOL_FAR */
            case 8: arg = (u64)M16(ext) * 16; n = 2; break;                 /* SAVE_XMM128 */
            case 9: arg = rd32(ext); n = 3; break;                          /* SAVE_XMM128_FAR */
            default: H.fatal(s, "unsupported unwind operation (epilog codes or machine frame)", op); return;
        }
        if (all || off >= coff) {
            S.unwind_codes_applied++;
            switch (op) {
                case 0: c->gpr[info] = rd64(c->rsp); c->rsp += 8; break;
                case 1: case 2: c->rsp += arg; break;
                case 3: c->rsp = c->gpr[freg] - foff; break;
                case 4: case 5: c->gpr[info] = rd64(frame_base + arg); break;
                case 8: case 9: c->xmm[info] = M128(frame_base + arg); break;
            }
        }
        i += n;
    }
}

static void frame_at(cpu_t *s, const gctx *c, gframe *f) {
    u64 rf = lookup(c->rip);
    f->ctx = *c;
    f->caller = *c;
    f->uflags = 0;
    f->hkind = GEH_H_NONE;
    f->hdata = 0;
    if (!rf) { /* leaf function: no frame, the return address is at RSP */
        if (c->rip - H.image_base >= 0x80000000ULL) H.fatal(s, "frame walk reached an address outside the guest image", c->rip);
        f->begin = f->record = 0;
        f->chained = 0;
        f->est = c->rsp;
    } else {
        u64 ui = H.image_base + rd32(rf + 8);
        u32 off = (u32)(c->rip - H.image_base) - rd32(rf);
        unsigned ver = M8(ui) & 7, flags = M8(ui) >> 3, prolog = M8(ui + 1), freg = M8(ui + 3) & 15, foff = (M8(ui + 3) >> 4) * 16;
        f->begin = f->record = rd32(rf);
        f->chained = 0;
        if (ver != 1) H.fatal(s, "unsupported UNWIND_INFO version", ver);
        f->est = c->rsp;
        if (freg) {
            int established = off >= prolog;
            for (unsigned i = 0; !established && i < M8(ui + 2); ++i) /* in the prolog: has the frame register been set? */
                if ((M8(ui + 5 + 2 * i) & 15) == 3 && off >= M8(ui + 4 + 2 * i)) established = 1;
            if (established) f->est = c->gpr[freg] - foff;
        }
        apply_codes(s, ui, off, off >= prolog, &f->caller, f->est);
        while (flags & 4) { /* chained unwind info: continue with the parent record */
            u64 crf = ui + 4 + 2 * ((M8(ui + 2) + 1) & ~1u);
            f->begin = rd32(crf);
            f->chained = 1;
            ui = H.image_base + rd32(crf + 8);
            flags = M8(ui) >> 3;
            apply_codes(s, ui, 0, 1, &f->caller, f->est);
        }
        if (flags & 3) {
            u64 p = ui + 4 + 2 * ((M8(ui + 2) + 1) & ~1u);
            f->uflags = flags & 3;
            f->hkind = H.handler_kind(rd32(p));
            f->hdata = p + 4;
        }
    }
    f->caller.rip = rd64(f->caller.rsp);
    f->caller.rsp += 8;
}

/* Moves from a frame to the next older one. 0: ordinary caller; 1: the frame is a catch funclet called by this
 * runtime, *k = its catch block, next = the frame that owns the handler; 2: outermost guest frame;
 * 3: the frame was called by this runtime as a cleanup / destructor / copy constructor; 4: the frame was called
 * back by a host adapter, *k = its boundary record, next = the guest frame that called the adapter. */
static int step(cpu_t *s, const gframe *f, gctx *next, int *k) {
    u64 r = f->caller.rip;
    if (r == H.root_sentinel) return 2;
    if (SENT_KIND(r) == SENT_CATCH) {
        *k = (int)(r & 0xFFFFF);
        *next = T(s)->catches[*k].target;
        return 1;
    }
    if (SENT_KIND(r) == SENT_CALL) return 3;
    if (SENT_KIND(r) == SENT_HOST) { /* a host adapter called this guest frame: continue in the adapter's guest caller */
        if (MUT(GEH_MUT_STOP_AT_HOST)) return 2;
        *k = (int)(r & 0xFFFFF);
        *next = T(s)->hostb[*k].ctx;
        /* The adapter may itself have been reached from a host boundary with no guest frame in between: a
         * callee of a host callback that is only a jump to an import (a vftable slot naming an import thunk). */
        while (SENT_KIND(next->rip) == SENT_HOST) *next = T(s)->hostb[next->rip & 0xFFFFF].ctx;
        if (next->rip == H.root_sentinel) return 2;
        return 4;
    }
    *next = f->caller;
    return 0;
}

/* ---- FuncInfo (FH3) ---- */

static int funcinfo(cpu_t *s, const gframe *f, gfunc *fi) {
    u64 a = H.image_base + rd32(f->hdata);
    fi->addr = a;
    fi->magic = rd32(a);
    fi->max_state = rdi32(a + 4);
    fi->unwind_map = rd32(a + 8);
    fi->n_try = rd32(a + 12);
    fi->try_map = rd32(a + 16);
    fi->n_ip = rd32(a + 20);
    fi->ip_map = rd32(a + 24);
    fi->disp_help = rdi32(a + 28);
    fi->es_types = fi->magic >= 0x19930521 ? rd32(a + 32) : 0;
    fi->flags = fi->magic >= 0x19930522 ? rdi32(a + 36) : 0;
    if (fi->magic < 0x19930520 || fi->magic > 0x19930522) H.fatal(s, "language data is not an FH3 FuncInfo", a);
    return 1;
}

#define TRY(fi, i) (H.image_base + (fi)->try_map + 20ULL * (i))        /* tryLow, tryHigh, catchHigh, nCatches, handlers */
#define HND(t, i) (H.image_base + rd32((t) + 16) + 20ULL * (i))          /* adjectives, type, dispCatchObj, handler, dispFrame */

/* __StateFromIp: the control pc is used as is. A call's return address always lies in the state region of the
 * call (the compiler pads with a NOP where it would not; measured for every call of the image). */
static i32 state_from_ip(const gfunc *fi, u64 pc) {
    u32 rva = (u32)(pc - H.image_base), i;
    u64 m = H.image_base + fi->ip_map;
    for (i = 0; i < fi->n_ip; ++i)
        if (rva < rd32(m + 8 * i)) break;
#ifdef GEH_MUTATIONS
    if (MUT(GEH_MUT_STATE_OFF_BY_ONE) && i > 1) --i;
#endif
    return i == 0 ? -1 : rdi32(m + 8 * (i - 1) + 4);
}

static u32 parent_rva(const gfunc *fi) { return fi->n_ip ? rd32(H.image_base + fi->ip_map) : 0; }

/* _GetEstablisherFrame: a catch funclet has its own unwind record; the frame of the function it belongs to was
 * passed to it in RDX and is found in the funclet's frame at HandlerType.dispFrame. */
static u64 parent_frame(const gfunc *fi, const gframe *f, i32 ip_state) {
    for (u32 i = fi->n_try; i > 0; --i) {
        u64 t = TRY(fi, i - 1);
        if (ip_state > rdi32(t + 4) && ip_state <= rdi32(t + 8)) {
            u32 n = rd32(t + 12);
            for (u32 k = 0; k < n; ++k)
                if (rd32(HND(t, k) + 12) == f->begin) return rd64(f->est + rd32(HND(t, k) + 16));
        }
    }
    return f->est;
}

static const char *type_name(u64 td) { return td ? (const char *)GADDR(td + 16) : ""; }

static int str_eq(const char *a, const char *b) {
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

/* __TypeMatch */
static int type_match(u32 adjectives, u32 ht_type, u64 ct, u32 throw_attr) {
    u64 b = H.image_base;
    const char *hn = type_name(ht_type ? b + ht_type : 0);
    if (!ht_type || !hn[0]) return 1;                               /* catch (...) */
    u32 props = rd32(ct), ct_type = rd32(ct + 4);
    if ((adjectives & 0x80) && (props & 0x10)) return 1;            /* std::bad_alloc compatibility */
    if (ht_type != ct_type && !str_eq(hn, type_name(b + ct_type))) return 0;
    return (!(props & 2) || (adjectives & 8)) &&                    /* by-reference-only type needs a reference handler */
           (!(throw_attr & 1) || (adjectives & 1)) &&               /* const */
           (!(throw_attr & 4) || (adjectives & 4)) &&               /* unaligned */
           (!(throw_attr & 2) || (adjectives & 2));                 /* volatile */
}

static void gs_check(cpu_t *s, const gframe *f, u64 gs) {
    i32 co = rdi32(gs);
    u64 fb = f->est;
    if (co & 4) fb = (f->est + (i64)rdi32(gs + 4)) & (u64) - (i64)rdi32(gs + 8);
    int ok = cookie_va && ((rd64(fb + (co & ~7)) ^ fb) == rd64(cookie_va));
    S.gs_checks++;
    ev(s, GEH_EV_GS_CHECK, f->begin, 0, 0, ok, 0, 0);
    if (!ok) H.fatal(s, "stack cookie of a frame is not intact (frame base or metadata wrong)", f->begin);
}

static void noexcept_violation(cpu_t *s) {
    ev(s, GEH_EV_TERMINATE, 0, 0, 0, 0, 0, "noexcept");
    S.terminates++;
    H.terminate(s, "exception left a noexcept function");
}

/* FindHandler for one frame. */
static int cxx_search(cpu_t *s, const gexc *e, const gframe *f, gfound *F, i32 *state_out, i32 *ip_out) {
    gfunc fi;
    funcinfo(s, f, &fi);
    i32 ip_state = state_from_ip(&fi, f->ctx.rip);
    *state_out = ip_state;
    *ip_out = ip_state;
    if (fi.es_types) H.fatal(s, "dynamic exception specification list is not supported", fi.addr);
    if (!fi.n_try) {
        if (fi.flags & 4) noexcept_violation(s);
        return 0;
    }
    u64 est = parent_frame(&fi, f, ip_state);
    if (est != f->est) S.funclet_frames_searched++;
    /* state used for the search: the larger of the IP state and the high-water mark kept in the frame, which
     * a throw from inside one of this function's catch blocks has raised (so its own try is not re-entered) */
    u64 slot = est + fi.disp_help;
    i32 cur = ip_state, mark = rdi32(slot + 4);
    if (MUT(GEH_MUT_NO_TRY_HIGHWATER)) mark = -1;
    if (cur > mark) {
        M32(slot) = (u32)cur;
        M32(slot + 4) = (u32)cur;
        S.slot_writes += 2;
    } else cur = mark;
    *state_out = cur;
    /* __GetRangeOfTrysToCheck: inside a catch block only the try blocks nested in that catch block count */
    u64 in_catch = 0;
    for (u32 i = fi.n_try; i > 0; --i) {
        u64 t = TRY(&fi, i - 1);
        if (ip_state > rdi32(t + 4) && ip_state <= rdi32(t + 8)) { in_catch = t; break; }
    }
    u64 ti = e->tinfo, b = H.image_base;
    u32 attr = rd32(ti);
    u64 cta = b + rd32(ti + 12);
    i32 n_ct = rdi32(cta);
    for (u32 i = 0; i < fi.n_try; ++i) {
        u64 t = TRY(&fi, i);
        i32 lo = rdi32(t), hi = rdi32(t + 4);
        if (in_catch && (lo <= rdi32(in_catch + 4) || hi > rdi32(in_catch + 8))) continue;
        if (cur < lo || cur > hi) continue;
        u32 n = rd32(t + 12);
        for (u32 k = 0; k < n; ++k) {
            u64 h = HND(t, k);
            u32 adj = rd32(h), ht = rd32(h + 4);
            for (i32 c = 0; c < n_ct; ++c) {
                u64 ct = b + rd32(cta + 4 + 4 * c);
                int m = type_match(adj, ht, ct, attr);
                if (MUT(GEH_MUT_HANDLER_FIRST)) m = 1;
                if (MUT(GEH_MUT_NO_BASE_MATCH) && c > 0 && ht) m = 0;
                S.type_tests++;
                ev(s, GEH_EV_TYPE_TEST, ht ? b + ht : 0, b + rd32(ct + 4), 0, m, 0, type_name(ht ? b + ht : 0));
                if (!m) continue;
                S.type_matches++;
                F->try_index = (int)i;
                F->handler_index = (int)k;
                F->fi = fi;
                F->est = est;
                F->try_low = lo;
                F->adjectives = adj;
                F->type = ht;
                F->disp_obj = rdi32(h + 8);
                F->handler = rd32(h + 12);
                F->catchable = (u32)(ct - b);
                F->catchable_index = (int)c;
                return 1;
            }
        }
    }
    /* FI_EHNOEXCEPT: nothing in this function takes the exception. A catch funclet's frame is only part of
     * the function; the verdict falls when the walk reaches the function's own frame. */
    if ((fi.flags & 4) && est == f->est) noexcept_violation(s);
    return 0;
}

/* ---- guest code called by the runtime ---- */

static int call_guest(cpu_t *s, u64 addr, u64 rcx, u64 rdx, u64 r8, u64 sp_base, u64 sentinel, u64 *ret) {
    u64 sp = sp_base - 8;
    M64(sp) = sentinel;
    R64(GPR[RSP]) = sp;
    R64(GPR[RCX]) = rcx;
    R64(GPR[RDX]) = rdx;
    R64(GPR[8]) = r8;
    H.call(s, addr);
    if (s->eh.pending) return 1; /* an exception thrown inside left through this call; its dispatch did the bookkeeping */
    if (R64(GPR[RSP]) != sp + 8) H.fatal(s, "guest routine called by the exception runtime returned with a wrong stack pointer", addr);
    if (ret) *ret = R64(GPR[RAX]);
    return 0;
}

static u64 adjust_pointer(u64 p, u64 ct) { /* __AdjustPointer with the catchable type's PMD */
    i32 mdisp = rdi32(ct + 8), pdisp = rdi32(ct + 12), vdisp = rdi32(ct + 16);
    u64 r = p + mdisp;
    if (pdisp >= 0) r += (i64)rdi32(rd64(p + pdisp) + vdisp) + pdisp;
    return r;
}

static void destroy_exception(cpu_t *s, gexc *x, u64 sp_base) {
    u32 dtor = x->tinfo ? rd32(x->tinfo + 4) : 0;
    u64 cta = H.image_base + rd32(x->tinfo + 12);
    x->live = 0;
    S.exceptions_destroyed++;
    ev(s, GEH_EV_DESTROY, x->object, dtor, 0, 0, 0, type_name(H.image_base + rd32(H.image_base + rd32(cta + 4) + 4)));
    if (dtor && !MUT(GEH_MUT_SKIP_EXC_DESTROY))
        if (call_guest(s, H.image_base + dtor, x->object, 0, 0, sp_base, SENT_CALL, 0))
            H.fatal(s, "exception left an exception object's destructor", dtor);
}

static int referenced(cpu_t *s, const gexc *x) {
    struct geh_thread *t = T(s);
    for (int i = 0; i < t->n_catch; ++i)
        if (t->catches[i].exc == x) return 1;
    return 0;
}

/* __BuildCatchObject */
static void build_catch_object(cpu_t *s, const gexc *e, const gfound *F, u64 sp_base) {
    u64 b = H.image_base, ct = b + F->catchable;
    if (!F->type || !type_name(b + F->type)[0] || !F->disp_obj) return;
    u64 buf = F->est + F->disp_obj;
    u32 props = rd32(ct), size = rd32(ct + 20), copy = rd32(ct + 24);
    S.catch_objects++;
    if (MUT(GEH_MUT_SKIP_CATCH_OBJECT)) return;
    if (F->adjectives & 8) {                       /* reference: the handler gets the address of the thrown object */
        M64(buf) = adjust_pointer(e->object, ct);
        S.catch_by_reference++;
        ev(s, GEH_EV_CATCH_OBJECT, buf, M64(buf), 0, 0, 0, 0);
    } else if (props & 1) {                        /* simple type: bitwise, pointers adjusted */
        __builtin_memmove(GADDR(buf), GADDR(e->object), size);
        if (size == 8 && M64(buf)) M64(buf) = adjust_pointer(M64(buf), ct);
        S.catch_by_value_bitwise++;
        ev(s, GEH_EV_CATCH_OBJECT, buf, size, 0, 1, 0, 0);
    } else if (!copy) {
        __builtin_memmove(GADDR(buf), GADDR(adjust_pointer(e->object, ct)), size);
        S.catch_by_value_bitwise++;
        ev(s, GEH_EV_CATCH_OBJECT, buf, size, 0, 1, 0, 0);
    } else {                                       /* copy constructor (with the "most derived" flag for virtual bases) */
        S.catch_by_value_copy_ctor++;
        ev(s, GEH_EV_CATCH_OBJECT, buf, copy, 0, 2, 0, 0);
        if (call_guest(s, b + copy, buf, adjust_pointer(e->object, ct), (props & 4) ? 1 : 0, sp_base, SENT_CALL, 0))
            H.fatal(s, "exception left a catch object's copy constructor", copy);
    }
}

/* __FrameUnwindToState: run the unwind map from the frame's current state down to target. */
static void unwind_to_state(cpu_t *s, const gframe *f, u64 est, const gfunc *fi, i32 target, u64 sp_base) {
    u64 slot = est + fi->disp_help, map = H.image_base + fi->unwind_map;
    i32 cur = rdi32(slot);
    if (cur == -2) cur = state_from_ip(fi, f->ctx.rip);
    while (cur != -1 && cur > target) {
        if (cur < 0 || cur >= fi->max_state) H.fatal(s, "unwind state outside the unwind map", fi->addr);
        i32 nxt = rdi32(map + 8 * (u64)cur);
        u32 action = rd32(map + 8 * (u64)cur + 4);
        S.states_unwound++;
        if (action && !MUT(GEH_MUT_SKIP_CLEANUP)) {
            M32(slot) = (u32)nxt;
            S.slot_writes++;
            S.cleanups++;
            ev(s, GEH_EV_CLEANUP, parent_rva(fi), action, 0, cur, nxt, 0);
            if (call_guest(s, H.image_base + action, H.image_base + action, est, 0, sp_base, SENT_CALL, 0))
                H.fatal(s, "exception left a cleanup funclet", action);
        }
        cur = nxt;
    }
    M32(slot) = (u32)cur;
    S.slot_writes++;
}

/* __FrameUnwindToEmptyState: a whole function frame is emptied; a catch funclet's frame only gives up the
 * states of its own catch block (the rest belongs to the parent frame, unwound when the walk reaches it). */
static void unwind_to_empty(cpu_t *s, const gframe *f, const gfunc *fi, u64 sp_base) {
    i32 ip_state = state_from_ip(fi, f->ctx.rip), target = -1;
    u64 est = parent_frame(fi, f, ip_state);
    for (u32 i = fi->n_try; i > 0; --i) {
        u64 t = TRY(fi, i - 1);
        if (ip_state > rdi32(t + 4) && ip_state <= rdi32(t + 8)) { target = rdi32(t + 4); break; }
    }
    unwind_to_state(s, f, est, fi, target, sp_base);
}

static void capture(cpu_t *s, gctx *c) {
    for (int i = 0; i < 16; ++i) {
        c->gpr[i] = R64(GPR[i]);
        c->xmm[i] = R128(XMM(i));
    }
    c->rsp = R64(GPR[RSP]);
}

static void restore_nonvolatile(cpu_t *s, const gctx *c) {
    static const unsigned char nv[] = {RBX, RBP, RSI, RDI, 12, 13, 14, 15};
    if (MUT(GEH_MUT_NO_REG_RESTORE)) return;
    for (unsigned i = 0; i < sizeof nv; ++i) R64(GPR[nv[i]]) = c->gpr[nv[i]];
    for (int i = 6; i < 16; ++i) R128(XMM(i)) = c->xmm[i];
}

/* Frame walk without an exception, for checking the virtual unwinder against ground truth the host has. */
int geh_walk(cpu_t *s, u64 control_pc, int (*cb)(const geh_walk_frame *, void *), void *user) {
    gctx c;
    gframe f;
    int n = 0, k;
    /* a routine the runtime itself called (for example a destructor that tail-calls an import): no guest frame */
    if (control_pc == H.root_sentinel || SENT_KIND(control_pc) == SENT_CATCH || SENT_KIND(control_pc) == SENT_CALL ||
        SENT_KIND(control_pc) == SENT_HOST) return 0;
    capture(s, &c);
    c.rip = control_pc;
    for (;;) {
        geh_walk_frame w;
        frame_at(s, &c, &f);
        w.function = f.begin;
        w.record = f.record;
        w.chained = f.chained;
        w.control_pc = c.rip;
        w.establisher = f.est;
        w.caller_rip = f.caller.rip;
        w.caller_rsp = f.caller.rsp;
        for (int i = 0; i < 16; ++i) w.caller_gpr[i] = f.caller.gpr[i];
        ++n;
        if (!cb(&w, user)) return n;
        int r = step(s, &f, &c, &k);
        if (r && r != 4) return n; /* host frames between guest frames are crossed */
    }
}

void geh_throw(cpu_t *s, u64 object, u64 throw_info, u64 control_pc, u64 stack_floor) {
    struct geh_thread *t = T(s);
    gexc *excs = t->excs;
    gcatch *catches = t->catches;
#define n_catch (t->n_catch)
    gexc *e = 0;
    int rethrow = !object && !throw_info, k = 0;
    S.throws++;
    if (rethrow) {
        S.rethrows++;
        if (!n_catch) { ev(s, GEH_EV_TERMINATE, 0, 0, 0, 0, 0, "rethrow"); S.terminates++; H.terminate(s, "rethrow without an exception being handled"); return; }
        e = catches[n_catch - 1].exc;
    } else {
        for (int i = 0; i < MAX_EXC && !e; ++i)
            if (!excs[i].live) e = &excs[i];
        if (!e) { H.fatal(s, "too many live exceptions", MAX_EXC); return; }
        e->object = object;
        e->tinfo = throw_info;
        e->live = 1;
    }
    if (!e->tinfo) { H.fatal(s, "throw without ThrowInfo", control_pc); return; }
    {
        u64 cta = H.image_base + rd32(e->tinfo + 12);
        ev(s, GEH_EV_THROW, e->object, e->tinfo, control_pc, rethrow, 0, type_name(H.image_base + rd32(H.image_base + rd32(cta + 4) + 4)));
    }
    gctx start, c;
    capture(s, &start);
    start.rip = control_pc;
    u64 floor = stack_floor && stack_floor < start.rsp ? stack_floor : start.rsp;
    u64 sp_base = (floor - 0x100) & ~0xFULL; /* funclets run below everything still in use */

    /* ---- search phase: nothing is destroyed until a handler is known ---- */
    gfound F;
    gframe f;
    int found = 0, depth = 0, to_root = 0;
    c = start;
    for (;; ++depth) {
        i32 st = -2, ipst = -2;
        frame_at(s, &c, &f);
        S.frames_searched++;
        S.chained_frames += f.chained;
        if (f.uflags & 1) {
            if (f.hkind == GEH_H_GS) gs_check(s, &f, f.hdata);
            else if (f.hkind == GEH_H_GS_CXX3) gs_check(s, &f, f.hdata + 4);
            if (f.hkind == GEH_H_CXX3 || f.hkind == GEH_H_GS_CXX3) found = cxx_search(s, e, &f, &F, &st, &ipst);
            else if (f.hkind == GEH_H_SEH) { H.fatal(s, "structured exception handling frame in the path of a C++ exception", f.begin); return; }
            else if (f.hkind == GEH_H_UNKNOWN) { H.fatal(s, "unknown language-specific handler", f.begin); return; }
        }
        ev(s, GEH_EV_FRAME, f.begin, c.rip - H.image_base, (u64)(i64)ipst, st, f.hkind, 0);
        if (found) break;
        int r = step(s, &f, &c, &k);
        if (r == 4) S.host_frames_crossed++;
        if (r == 2 && t->root_catch) { to_root = 1; break; }
        if (r == 2) { ev(s, GEH_EV_TERMINATE, 0, 0, 0, 0, 0, "unhandled"); S.terminates++; H.terminate(s, "no handler for a thrown C++ exception"); return; }
        if (r == 3) { ev(s, GEH_EV_TERMINATE, 0, 0, 0, 0, 0, "in-cleanup"); S.terminates++; H.terminate(s, "exception left a cleanup, destructor or copy constructor during exception handling"); return; }
    }
    F.depth = depth;
    if (to_root) {
        S.root_catches++;
        ev(s, GEH_EV_ROOT_CATCH, e->object, e->tinfo, 0, depth + 1, 0, 0);
    } else {
        S.catches++;
        if (!F.type || !type_name(H.image_base + F.type)[0]) S.catch_all++;
        else S.typed_catches++;
        if (F.catchable_index > 0 && F.type && type_name(H.image_base + F.type)[0]) S.base_class_matches++;
        ev(s, GEH_EV_CATCH, parent_rva(&F.fi), F.handler, (F.type && F.disp_obj) ? F.est + F.disp_obj : 0, F.try_index, F.handler_index,
           type_name(F.type ? H.image_base + F.type : 0));

        /* ---- the catch object is built before anything is unwound ---- */
        build_catch_object(s, e, &F, sp_base);
    }

    /* ---- cleanup phase: youngest frame first, up to the try block of the handler ---- */
    c = start;
    for (depth = 0;; ++depth) {
        frame_at(s, &c, &f);
        S.frames_unwound++;
        S.chained_frames += f.chained;
        if (f.uflags & 2) {
            if (f.hkind == GEH_H_GS) gs_check(s, &f, f.hdata);
            else if (f.hkind == GEH_H_GS_CXX3) gs_check(s, &f, f.hdata + 4);
            if (f.hkind == GEH_H_CXX3 || f.hkind == GEH_H_GS_CXX3) {
                gfunc fi;
                funcinfo(s, &f, &fi);
                if (fi.max_state && !(to_root && MUT(GEH_MUT_ROOT_NO_CLEANUP))) {
                    if (depth == F.depth && !to_root) unwind_to_state(s, &f, F.est, &fi, F.try_low, sp_base);
                    else unwind_to_empty(s, &f, &fi, sp_base);
                }
            }
        }
        if (depth == F.depth && !to_root) break;
        int r = step(s, &f, &c, &k);
        if (r == 4) { /* the host adapter between these guest frames is abandoned: it returns when it sees eh.pending */
            t->n_host = k;
            ev(s, GEH_EV_HOST_FRAME, f.begin, (u64)k, 0, 0, 0, 0);
            continue;
        }
        if (r == 2 && to_root) break;
        if (r == 1) { /* the walk leaves a catch block that was still running: its exception dies unless it is the one in flight */
            gexc *x = catches[k].exc;
            if (k != n_catch - 1) { H.fatal(s, "catch blocks left out of order", (u64)k); return; }
            n_catch--;
            int kill = (x != e || MUT(GEH_MUT_DESTROY_ON_RETHROW)) && x->live && !referenced(s, x);
            S.boundaries_crossed++;
            ev(s, GEH_EV_BOUNDARY, 0, 0, 0, kill, 0, 0);
            if (kill) destroy_exception(s, x, sp_base);
        } else if (r) { H.fatal(s, "cleanup phase walked past the frame found by the search phase", f.begin); return; }
    }

    if (to_root) { /* ---- no guest handler: the host caller of the outermost guest frame takes the exception ---- */
        t->escaped = e;
        t->escaped_sp_base = sp_base;
        t->n_host = 0;
        restore_nonvolatile(s, &f.caller);
        R64(GPR[RSP]) = f.caller.rsp;
        s->eh.target_sp = 0;       /* no guest frame resumes: every host frame of lifted code returns */
        s->eh.target_fn = 0;
        s->eh.resume_pc = 0;
        s->eh.pending = 1;
        return;
    }

    /* ---- catch block ---- */
    if (n_catch >= MAX_CATCH) { H.fatal(s, "too many nested catch blocks", MAX_CATCH); return; }
    int me = n_catch++;
    catches[me].exc = e;
    catches[me].target = f.ctx;
    restore_nonvolatile(s, &f.ctx);
    u64 cont = 0;
    ev(s, GEH_EV_CATCH_ENTER, parent_rva(&F.fi), F.handler, 0, F.try_index, F.handler_index, 0);
    if (call_guest(s, H.image_base + F.handler, H.image_base + F.handler, F.est, 0, sp_base, SENT_CATCH | (u64)me, &cont)) return;
    ev(s, GEH_EV_CATCH_RETURN, cont, F.handler, 0, 0, 0, 0);
    if (me != n_catch - 1) { H.fatal(s, "catch block bookkeeping out of order", (u64)me); return; }
    n_catch--;
    if (!referenced(s, e)) destroy_exception(s, e, sp_base);
    M64(F.est + F.fi.disp_help) = (u64)-2LL; /* state -2 (use the IP map again), try-block mark -1 */
    S.slot_writes++;

    /* ---- continuation: guest state of the frame that owns the handler ---- */
    if (MUT(GEH_MUT_BAD_CONTINUATION)) cont += 2;
    restore_nonvolatile(s, &f.ctx);
    R64(GPR[RSP]) = f.ctx.rsp - (MUT(GEH_MUT_RSP_OFF) ? 16 : 0);
    R64(GPR[RAX]) = cont;
    R64(RIP_OFF) = cont;
    s->eh.target_sp = f.caller.rsp - 8;
    s->eh.target_fn = f.begin;
    s->eh.resume_pc = cont;
#ifdef GEH_MUTATIONS
    if (MUT(GEH_MUT_WRONG_FRAME)) {
        gframe up;
        frame_at(s, &f.caller, &up);
        s->eh.target_sp = up.caller.rsp - 8;
        s->eh.target_fn = up.begin;
    }
#endif
    s->eh.pending = 1;
    S.resumes++;
    ev(s, GEH_EV_RESUME, f.begin, cont, f.ctx.rsp, 0, 0, 0);
#undef n_catch
}

/* ---- host boundary ---- */

int geh_escaped(cpu_t *s, u64 *object, u64 *throw_info) {
    struct geh_thread *t = T(s);
    if (!t->escaped) return 0;
    if (object) *object = t->escaped->object;
    if (throw_info) *throw_info = t->escaped->tinfo;
    return 1;
}

const char *geh_exception_type(u64 throw_info, int index) {
    u64 cta = H.image_base + rd32(throw_info + 12);
    if (index < 0 || index >= rdi32(cta)) return 0;
    return type_name(H.image_base + rd32(H.image_base + rd32(cta + 4 + 4 * (u64)index) + 4));
}

void geh_escaped_destroy(cpu_t *s) {
    struct geh_thread *t = T(s);
    gexc *e = t->escaped;
    if (!e) return;
    u64 rsp = R64(GPR[RSP]);
    t->escaped = 0;
    s->eh.pending = 0;
    if (e->live) destroy_exception(s, e, t->escaped_sp_base);
    R64(GPR[RSP]) = rsp;
}

/* A typed host adapter calls back into guest code. The adapter stands where a frame of the imported function
 * would be: the callee runs below the adapter's guest caller, and its return address names a boundary record
 * holding that caller's context, so the unwinder can continue above the host frame.
 * Returns 0 when the callback returned (*ret = RAX), 1 when an exception thrown inside is propagating to a
 * frame above the adapter: the adapter must then return at once, without touching guest state. */
int geh_callback(cpu_t *s, u64 control_pc, u64 addr, u64 a1, u64 a2, u64 a3, u64 a4, u64 *ret) {
    u64 a[4] = {a1, a2, a3, a4};
    return geh_callback_n(s, control_pc, addr, a, 4, ret);
}

/* The same with any number of integer arguments: the fifth and later ones go to the callee's stack frame,
 * above the home space, as a compiled caller would have stored them. */
int geh_callback_n(cpu_t *s, u64 control_pc, u64 addr, const u64 *a, int nargs, u64 *ret) {
    struct geh_thread *t = T(s);
    u64 a1 = nargs > 0 ? a[0] : 0, a2 = nargs > 1 ? a[1] : 0, a3 = nargs > 2 ? a[2] : 0, a4 = nargs > 3 ? a[3] : 0;
    if (t->n_host >= MAX_HOST) { H.fatal(s, "too many nested host callbacks", MAX_HOST); return 1; }
    int k = t->n_host++;
    ghost *h = &t->hostb[k];
    capture(s, &h->ctx);
    h->ctx.rip = control_pc;
    u64 sp = ((h->ctx.rsp - 0x200) & ~0xFULL) - 8;
    M64(sp) = SENT_HOST | (u64)k;
    for (int i = 4; i < nargs && i < 40; ++i) M64(sp + 0x28 + 8 * (u64)(i - 4)) = a[i];
    R64(GPR[RSP]) = sp;
    R64(GPR[RCX]) = a1;
    R64(GPR[RDX]) = a2;
    R64(GPR[8]) = a3;
    R64(GPR[9]) = a4;
    S.host_callbacks++;
    H.call(s, addr);
    if (s->eh.pending) return 1;
    if (R64(GPR[RSP]) != sp + 8) H.fatal(s, "guest callback returned to its host adapter with a wrong stack pointer", addr);
    static const unsigned char nv[] = {RBX, RBP, RSI, RDI, 12, 13, 14, 15};
    for (unsigned i = 0; i < sizeof nv; ++i)
        if (R64(GPR[nv[i]]) != h->ctx.gpr[nv[i]]) H.fatal(s, "guest callback did not preserve a nonvolatile register", addr);
    R64(GPR[RSP]) = h->ctx.rsp;
    t->n_host = k;
    if (ret) *ret = R64(GPR[RAX]);
    return 0;
}
