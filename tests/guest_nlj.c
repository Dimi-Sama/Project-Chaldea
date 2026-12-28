/* Owned tests of the guest non-local jump runtime (src/guest/boot/executor/guest_nlj.c).
 *
 * No game data: the "image" is a synthetic PE header with an exception directory built here, and the guest
 * functions are hand-written in the shape LiftPcode.java emits, compiled with the production call-site
 * protocol (boot_instr.h: entry hook, return note after every call, pending check, landing pad with resume
 * cases). The guest exception runtime (guest_eh.c) is the pinned production file; it supplies the virtual
 * unwinder and the funclet calls.
 *
 * The suite runs once on the faithful runtime (every check must hold) and once per injected fault
 * (GNLJ_MUTATIONS): a fault the checks do not notice fails the test.
 */
#define LIFT_HAVE_STDINT
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "boot_instr.h"
#include "guest_eh.h"
#include "guest_nlj.h"

#define BASE 0x4000000000ULL
#define VA(rva) (BASE + (rva))
#define IMG(rva) ((u8 *)(BASE + (rva)))
#define IMAGE_BYTES 0x10000u
#define ROOT 0x00C0FFEE0000BEEFULL
#define COOKIE 0x00002B992DDFA232ULL

enum { RAX = 0x00, RCX = 0x08, RDX = 0x10, RBX = 0x18, RSP = 0x20, RBP = 0x28, RSI = 0x30, RDI = 0x38, R8 = 0x80, R12 = 0xa0, R13 = 0xa8, R14 = 0xb0, R15 = 0xb8, RIP = 0x288, MXCSR = 0x1094 };
#define XMM(n) (0x1200 + 0x40 * (n))
enum { H_CXX = 0x3000, H_GS = 0x3010, H_SEH = 0x3020, H_UNKNOWN = 0x3030 };
enum { SLOT_SETJMP = 0x2000, SLOT_LONGJMP = 0x2008, SLOT_CALLBACK = 0x2010 };

#define PUSH(v) do { R64(RSP) -= 8; M64(R64(RSP)) = (v); } while (0)
#define POP(dst) do { (dst) = M64(R64(RSP)); R64(RSP) += 8; } while (0)
#define RET() do { R64(RIP) = M64(R64(RSP)); R64(RSP) += 8; return; } while (0)

typedef struct { u64 gpr[8], rsp; u128 xmm[10]; u32 mxcsr; } snap;
typedef struct { unsigned rva; u64 sp0; } shadow;

static struct {
    /* scenario inputs */
    u64 chain[16];
    int chain_pos, jump_idx, jump_auto, clobber, gs_corrupt, seh_inside;
    u64 jump_buf, inner_mode, global_buf, bad_lo, bad_hi;
    u32 jump_value;
    /* observations */
    u64 bufs[8], value[8], cxx_est, cxx_owner_slot;
    int n_bufs, resumes[8], shadow_at_capture[8], shadow_at_resume[8], shadow_top_ok[8];
    snap cap[8], res[8];
    int jump_count, owner_normal, after, landings, bad_resume, enters[0x40], total_enters;
    struct { int id; u64 est; } clean[16];
    int n_clean;
    shadow sh[256];
    int n_shadow;
    /* host side */
    void *nlj;
    jmp_buf abort_jb;
    int abort_status, unchanged;
    u64 abort_detail;
    char fatal[200];
} G;

static int checks, failures, quiet;
#define CHECK(c) do { ++checks; if (!(c)) { ++failures; if (!quiet) printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)
static void host_abort(int status, u64 detail);

/* ---- production hooks of the call-site protocol ---- */
void lift_enter_boot(cpu_t *s, unsigned rva, unsigned long long sp0) { /* the runner's shadow stack of live frames */
    (void)s;
    G.enters[(rva >> 8) & 0x3f]++;
    if (++G.total_enters > 100000) host_abort(-2, rva); /* an injected fault made the guest loop */
    while (G.n_shadow && G.sh[G.n_shadow - 1].sp0 <= sp0) G.n_shadow--;
    G.sh[G.n_shadow].rva = rva;
    G.sh[G.n_shadow++].sp0 = sp0;
}
void lift_note_mt(cpu_t *s, int what) {
    if (what == 1) G.landings++;
    if (what == 2)
        while (G.n_shadow && G.sh[G.n_shadow - 1].sp0 < R64(RSP)) G.n_shadow--;
}
void lift_eh_bad_resume(cpu_t *s, unsigned rva) { (void)s; (void)rva; G.bad_resume++; }

static void take(cpu_t *s, snap *o) {
    static const int g[8] = {RBX, RBP, RSI, RDI, R12, R13, R14, R15};
    for (int i = 0; i < 8; ++i) o->gpr[i] = R64(g[i]);
    for (int i = 0; i < 10; ++i) o->xmm[i] = R128(XMM(6 + i));
    o->rsp = R64(RSP);
    o->mxcsr = R32(MXCSR);
}

static void host_abort(int status, u64 detail) {
    G.abort_status = status;
    G.abort_detail = detail;
    longjmp(G.abort_jb, 1);
}

static void f_setjmp_thunk(cpu_t *s);
static void f_longjmp_thunk(cpu_t *s);
static void f_callback_thunk(cpu_t *s);

/* ---- guest functions ---- */

/* 0x1000 owner(rcx = chain start, r8 = mode). mode 1: Frame 0 (no unwinding); 2: call again after a jump
 * until the value reaches 3; 4: jump to its own context itself; 8: write the Spare word of the buffer first.
 * push rbx; sub rsp, 0x150; buffer at rsp+0x40 */
static void f_owner(cpu_t *s) {
    LIFT_ENTER(0x1000);
    PUSH(R64(RBX));
    R64(RSP) -= 0x150;
    M64(R64(RSP) + 0x20) = R64(RCX);
    M64(R64(RSP) + 0x30) = R64(R8);
    M64(R64(RSP) + 0x38) = (u64)G.n_bufs;
    R64(RBX) = 0xB0B0000000000000ULL | R64(RCX);
    G.bufs[G.n_bufs] = R64(RSP) + 0x40;
    take(s, &G.cap[G.n_bufs]);
    G.shadow_at_capture[G.n_bufs++] = G.n_shadow;
    R64(RCX) = R64(RSP) + 0x40;
    R64(RDX) = (M64(R64(RSP) + 0x30) & 1) ? 0 : R64(RSP);
    PUSH(VA(0x1035));
    DCALL(f_setjmp_thunk, 0x1030);
L_1035:
    if (R32(RAX) != 0) goto L_1080;
L_1040:
    if (M64(R64(RSP) + 0x30) & 4) goto L_1060;
    G.chain_pos = (int)M64(R64(RSP) + 0x20) + 1;
    R64(RAX) = G.chain[M64(R64(RSP) + 0x20)];
    PUSH(VA(0x1050));
    CALL_IND(s, R64(RAX), 0x104b);
L_1050:
    G.owner_normal++;
    goto L_10c0;
L_1060:
    if (M64(R64(RSP) + 0x30) & 8) M16(R64(RSP) + 0x40 + 0x5e) = 0xffff;
    R64(RCX) = R64(RSP) + 0x40;
    R64(RDX) = 9;
    PUSH(VA(0x1068));
    DCALL(f_longjmp_thunk, 0x1063);
L_1068:
    G.after++;
    goto L_10c0;
L_1080: {
    int k = (int)M64(R64(RSP) + 0x38);
    take(s, &G.res[k]);
    G.resumes[k]++;
    G.value[k] = R64(RAX);
    G.shadow_at_resume[k] = G.n_shadow;
    G.shadow_top_ok[k] = G.n_shadow && G.sh[G.n_shadow - 1].rva == 0x1000 && G.sh[G.n_shadow - 1].sp0 == lift_sp0;
}
    if ((M64(R64(RSP) + 0x30) & 2) && R32(RAX) < 3) goto L_1040;
    R64(RAX) = 0x1000 + (u64)R32(RAX);
L_10c0:
    R64(RSP) += 0x150;
    POP(R64(RBX));
    RET();
lift_eh: LIFT_EH_BEGIN(0x1000)
    LIFT_EH_RESUME(VA(0x1035), L_1035)
    LIFT_EH_END(0x1000)
}

/* 0x1100 plain frame: push rsi; sub rsp, 0x30 */
static void f_mid(cpu_t *s) {
    LIFT_ENTER(0x1100);
    PUSH(R64(RSI));
    R64(RSP) -= 0x30;
    R64(RSI) = 0x5151515151515151ULL;
    PUSH(VA(0x1125));
    CALL_IND(s, G.chain[G.chain_pos++], 0x1120);
L_1125:
    G.after++;
    R64(RSP) += 0x30;
    POP(R64(RSI));
    RET();
lift_eh: LIFT_EH_BEGIN(0x1100)
    LIFT_EH_END(0x1100)
}

/* 0x1200 calls longjmp. sub rsp, 0x28 */
static void f_thrower(cpu_t *s) {
    LIFT_ENTER(0x1200);
    R64(RSP) -= 0x28;
    if (G.clobber) { /* a frame that is abandoned never restores what it changed */
        static const int g[8] = {RBX, RBP, RSI, RDI, R12, R13, R14, R15};
        for (int i = 0; i < 8; ++i) R64(g[i]) = 0xBAD0000000000000ULL + (u64)i;
        for (int i = 6; i < 16; ++i) R128(XMM(i)) = (u128)0xBADBADBADULL << 32;
        R32(MXCSR) = 0x9fc0;
    }
    R64(RCX) = G.jump_buf ? G.jump_buf : G.bufs[G.jump_idx];
    R64(RDX) = 0xFFFFFFFF00000000ULL | (G.jump_auto ? (u32)++G.jump_count : G.jump_value); /* only EDX is the argument */
    PUSH(VA(0x1215));
    DCALL(f_longjmp_thunk, 0x1210);
L_1215:
    G.after++;
    R64(RSP) += 0x28;
    RET();
lift_eh: LIFT_EH_BEGIN(0x1200)
    LIFT_EH_END(0x1200)
}

/* 0x1300 frame with FH3 states (compiled /EHs): push rdi; sub rsp, 0x40; unwind help slot at rsp+0x20 */
static void f_cxx(cpu_t *s) {
    LIFT_ENTER(0x1300);
    PUSH(R64(RDI));
    R64(RSP) -= 0x40;
    M64(R64(RSP) + 0x20) = (u64)-2LL;
    G.cxx_est = R64(RSP);
    PUSH(VA(0x134d));
    CALL_IND(s, G.chain[G.chain_pos++], 0x1348);
L_134d:
    G.after++;
    R64(RSP) += 0x40;
    POP(R64(RDI));
    RET();
lift_eh: LIFT_EH_BEGIN(0x1300)
    LIFT_EH_END(0x1300)
}

/* 0x1400 owner with FH3 states: setjmp is called in state 0, the chain in state 1.
 * push rbx; sub rsp, 0x150; unwind help slot at rsp+0x38; buffer at rsp+0x40 */
static void f_owner_cxx(cpu_t *s) {
    LIFT_ENTER(0x1400);
    PUSH(R64(RBX));
    R64(RSP) -= 0x150;
    M64(R64(RSP) + 0x38) = (u64)-2LL;
    M64(R64(RSP) + 0x20) = R64(RSP);
    G.bufs[G.n_bufs++] = R64(RSP) + 0x40;
    R64(RCX) = R64(RSP) + 0x40;
    R64(RDX) = R64(RSP);
    PUSH(VA(0x1435));
    DCALL(f_setjmp_thunk, 0x1430);
L_1435:
    if (R32(RAX) != 0) goto L_1480;
    G.chain_pos = 1;
    PUSH(VA(0x1465));
    CALL_IND(s, G.chain[0], 0x1460);
L_1465:
    G.owner_normal++;
    goto L_14a0;
L_1480:
    G.resumes[0]++;
    G.cxx_owner_slot = M64(M64(R64(RSP) + 0x20) + 0x38);
    R64(RAX) = 0x2000 + (u64)R32(RAX);
L_14a0:
    R64(RSP) += 0x150;
    POP(R64(RBX));
    RET();
lift_eh: LIFT_EH_BEGIN(0x1400)
    LIFT_EH_RESUME(VA(0x1435), L_1435)
    LIFT_EH_END(0x1400)
}

/* 0x1500 frame with a stack cookie (__GSHandlerCheck): sub rsp, 0x38; cookie at rsp+0x20 */
static void f_gs(cpu_t *s) {
    LIFT_ENTER(0x1500);
    R64(RSP) -= 0x38;
    M64(R64(RSP) + 0x20) = COOKIE ^ R64(RSP) ^ (G.gs_corrupt ? 0x10 : 0);
    PUSH(VA(0x1525));
    CALL_IND(s, G.chain[G.chain_pos++], 0x1520);
L_1525:
    G.after++;
    R64(RSP) += 0x38;
    RET();
lift_eh: LIFT_EH_BEGIN(0x1500)
    LIFT_EH_END(0x1500)
}

/* 0x1600 frame with __C_specific_handler: one call inside a __try/__finally, one inside a __try/__except */
static void f_seh(cpu_t *s) {
    LIFT_ENTER(0x1600);
    R64(RSP) -= 0x28;
    if (!G.seh_inside) goto L_1640;
    PUSH(VA(0x1625));
    CALL_IND(s, G.chain[G.chain_pos++], 0x1620);
L_1625:
    G.after++;
    goto L_1650;
L_1640:
    PUSH(VA(0x1645));
    CALL_IND(s, G.chain[G.chain_pos++], 0x1640);
L_1645:
    G.after++;
L_1650:
    R64(RSP) += 0x28;
    RET();
lift_eh: LIFT_EH_BEGIN(0x1600)
    LIFT_EH_END(0x1600)
}

/* 0x1700 frame with a language handler this runtime does not know */
static void f_unknown(cpu_t *s) {
    LIFT_ENTER(0x1700);
    R64(RSP) -= 0x28;
    PUSH(VA(0x1725));
    CALL_IND(s, G.chain[G.chain_pos++], 0x1720);
L_1725:
    G.after++;
    R64(RSP) += 0x28;
    RET();
lift_eh: LIFT_EH_BEGIN(0x1700)
    LIFT_EH_END(0x1700)
}

/* 0x1800.. cleanup funclets (rdx = establisher frame) */
static void clean(cpu_t *s, int id) {
    G.clean[G.n_clean].id = id;
    G.clean[G.n_clean++].est = R64(RDX);
}
static void f_clean_a(cpu_t *s) { LIFT_ENTER(0x1800); clean(s, 'A'); RET(); }
static void f_clean_b(cpu_t *s) { LIFT_ENTER(0x1810); clean(s, 'B'); RET(); }
static void f_clean_c(cpu_t *s) { LIFT_ENTER(0x1820); clean(s, 'C'); RET(); }
static void f_clean_d(cpu_t *s) { LIFT_ENTER(0x1830); clean(s, 'D'); RET(); }

/* 0x1900 calls the next function through a host adapter (an import that calls back) */
static void f_hostcb(cpu_t *s) {
    LIFT_ENTER(0x1900);
    R64(RSP) -= 0x28;
    R64(RCX) = G.chain[G.chain_pos++];
    PUSH(VA(0x1915));
    DCALL(f_callback_thunk, 0x1910);
L_1915:
    G.after++;
    R64(RSP) += 0x28;
    RET();
lift_eh: LIFT_EH_BEGIN(0x1900)
    LIFT_EH_END(0x1900)
}

/* 0x1a00 setter(rcx): 0 = capture into the global buffer and return, 1 = jump to the global buffer */
static void f_setter(cpu_t *s) {
    LIFT_ENTER(0x1a00);
    R64(RSP) -= 0x28;
    if (R64(RCX)) goto L_1a20;
    R64(RCX) = G.global_buf;
    R64(RDX) = R64(RSP);
    PUSH(VA(0x1a15));
    DCALL(f_setjmp_thunk, 0x1a10);
L_1a15:
    goto L_1a40;
L_1a20:
    R64(RCX) = G.global_buf;
    R64(RDX) = 7;
    PUSH(VA(0x1a35));
    DCALL(f_longjmp_thunk, 0x1a30);
L_1a35:
    G.after++;
L_1a40:
    R64(RSP) += 0x28;
    RET();
lift_eh: LIFT_EH_BEGIN(0x1a00)
    LIFT_EH_RESUME(VA(0x1a15), L_1a15)
    LIFT_EH_END(0x1a00)
}

/* 0x1b00 a function without unwind data calls setjmp */
static void f_leaf(cpu_t *s) {
    LIFT_ENTER(0x1b00);
    R64(RCX) = G.global_buf;
    R64(RDX) = 0;
    PUSH(VA(0x1b10));
    DCALL(f_setjmp_thunk, 0x1b0b);
L_1b10:
    RET();
lift_eh: LIFT_EH_BEGIN(0x1b00)
    LIFT_EH_END(0x1b00)
}

/* 0x1b80 setjmp with a Frame argument that is not the caller's establisher frame */
static void f_badframe(cpu_t *s) {
    LIFT_ENTER(0x1b80);
    R64(RSP) -= 0x28;
    R64(RCX) = G.global_buf;
    R64(RDX) = R64(RSP) + 8;
    PUSH(VA(0x1ba5));
    DCALL(f_setjmp_thunk, 0x1ba0);
L_1ba5:
    R64(RSP) += 0x28;
    RET();
lift_eh: LIFT_EH_BEGIN(0x1b80)
    LIFT_EH_END(0x1b80)
}

/* 0x1c00 calls setter(0), then setter(1): the second activation is not the one that captured */
static void f_caller2(cpu_t *s) {
    LIFT_ENTER(0x1c00);
    R64(RSP) -= 0x28;
    R64(RCX) = 0;
    PUSH(VA(0x1c15));
    DCALL(f_setter, 0x1c10);
L_1c15:
    R64(RCX) = 1;
    PUSH(VA(0x1c25));
    DCALL(f_setter, 0x1c20);
L_1c25:
    G.after++;
    R64(RSP) += 0x28;
    RET();
lift_eh: LIFT_EH_BEGIN(0x1c00)
    LIFT_EH_END(0x1c00)
}

/* 0x1d00 many(rcx = buffers, rdx = count): captures count contexts in one live frame, returns the count */
static void f_many(cpu_t *s) {
    LIFT_ENTER(0x1d00);
    R64(RSP) -= 0x38;
    M64(R64(RSP) + 0x20) = R64(RCX);
    M64(R64(RSP) + 0x28) = R64(RDX);
    M64(R64(RSP) + 0x30) = 0;
L_1d10:
    if (M64(R64(RSP) + 0x30) == M64(R64(RSP) + 0x28)) goto L_1d40;
    R64(RCX) = M64(R64(RSP) + 0x20) + 0x100 * M64(R64(RSP) + 0x30);
    R64(RDX) = R64(RSP);
    PUSH(VA(0x1d25));
    DCALL(f_setjmp_thunk, 0x1d20);
L_1d25:
    M64(R64(RSP) + 0x30) += 1;
    goto L_1d10;
L_1d40:
    R64(RAX) = M64(R64(RSP) + 0x30);
    R64(RSP) += 0x38;
    RET();
lift_eh: LIFT_EH_BEGIN(0x1d00)
    LIFT_EH_RESUME(VA(0x1d25), L_1d25)
    LIFT_EH_END(0x1d00)
}

/* 0x1e00 calls a second owner (nested context), adds 0x10000 to its result */
static void f_tramp(cpu_t *s) {
    LIFT_ENTER(0x1e00);
    R64(RSP) -= 0x28;
    R64(RCX) = (u64)G.chain_pos;
    R64(R8) = G.inner_mode;
    PUSH(VA(0x1e15));
    DCALL(f_owner, 0x1e10);
L_1e15:
    G.after += 0x100;
    R64(RAX) += 0x10000;
    R64(RSP) += 0x28;
    RET();
lift_eh: LIFT_EH_BEGIN(0x1e00)
    LIFT_EH_END(0x1e00)
}

/* 0x1f00 returns 0x77 */
static void f_returner(cpu_t *s) {
    LIFT_ENTER(0x1f00);
    R64(RSP) -= 0x28;
    R64(RAX) = 0x77;
    R64(RSP) += 0x28;
    RET();
}

/* import thunks: jmp [iat] */
static void f_setjmp_thunk(cpu_t *s) {
    LIFT_ENTER(0x2100);
    { IMPORT_CALL(s, SLOT_SETJMP); return; }
lift_eh: LIFT_EH_BEGIN(0x2100)
    LIFT_EH_END(0x2100)
}
static void f_longjmp_thunk(cpu_t *s) {
    LIFT_ENTER(0x2110);
    { IMPORT_CALL(s, SLOT_LONGJMP); return; }
lift_eh: LIFT_EH_BEGIN(0x2110)
    LIFT_EH_END(0x2110)
}
static void f_callback_thunk(cpu_t *s) {
    LIFT_ENTER(0x2120);
    { IMPORT_CALL(s, SLOT_CALLBACK); return; }
lift_eh: LIFT_EH_BEGIN(0x2120)
    LIFT_EH_END(0x2120)
}

static const struct { u32 rva; void (*f)(cpu_t *); } TABLE[] = {
    {0x1000, f_owner}, {0x1100, f_mid}, {0x1200, f_thrower}, {0x1300, f_cxx}, {0x1400, f_owner_cxx}, {0x1500, f_gs},
    {0x1600, f_seh}, {0x1700, f_unknown}, {0x1800, f_clean_a}, {0x1810, f_clean_b}, {0x1820, f_clean_c}, {0x1830, f_clean_d},
    {0x1900, f_hostcb}, {0x1a00, f_setter}, {0x1b00, f_leaf}, {0x1b80, f_badframe}, {0x1c00, f_caller2}, {0x1d00, f_many},
    {0x1e00, f_tramp}, {0x1f00, f_returner}};

static void (*resolve(u64 va))(cpu_t *) {
    for (unsigned i = 0; i < sizeof TABLE / sizeof TABLE[0]; ++i)
        if (VA(TABLE[i].rva) == va) return TABLE[i].f;
    return 0;
}

void call_indirect(cpu_t *s, u64 target, u32 site) {
    void (*f)(cpu_t *) = resolve(target);
    (void)site;
    if (!f) { snprintf(G.fatal, sizeof G.fatal, "indirect target %llx", (unsigned long long)target); host_abort(-1, target); }
    f(s);
}

/* The import seam as the production runner has it: the import "returns" first, then the adapter runs on the
 * caller's state. A refused capture or jump stops the guest (here: back to the test), and the test checks
 * that the refusal changed neither the guest registers nor the pending state. */
void import_call(cpu_t *s, u32 slot) {
    u64 ret = M64(R64(RSP)), detail = 0, r = 0;
    int status = 0;
    R64(RSP) += 8;
    cpu_t before = *s;
    if (slot == SLOT_SETJMP) status = gnlj_setjmp(s, G.nlj, R64(RCX), R64(RDX), ret);
    else if (slot == SLOT_LONGJMP) status = gnlj_longjmp(s, G.nlj, R64(RCX), R32(RDX), ret, &detail);
    else if (slot == SLOT_CALLBACK) {
        if (geh_callback(s, ret, R64(RCX), 0, 0, 0, 0, &r)) return; /* a jump or an exception is passing this adapter */
        R64(RAX) = r;
        return;
    }
    if (status) {
        G.unchanged = !memcmp(before.r, s->r, sizeof before.r) && before.eh.pending == s->eh.pending;
        host_abort(status, detail);
    }
}

/* ---- hooks of the exception runtime ---- */
static void eh_call(cpu_t *s, u64 addr) {
    void (*f)(cpu_t *) = resolve(addr);
    if (!f) { snprintf(G.fatal, sizeof G.fatal, "funclet %llx", (unsigned long long)addr); host_abort(-1, addr); }
    f(s);
}
static int eh_kind(u32 rva) { return rva == H_CXX ? GEH_H_CXX3 : rva == H_GS ? GEH_H_GS : rva == H_SEH ? GEH_H_SEH : GEH_H_UNKNOWN; }
static void eh_terminate(cpu_t *s, const char *why) { (void)s; snprintf(G.fatal, sizeof G.fatal, "terminate: %s", why); host_abort(-1, 0); }
static void eh_fatal(cpu_t *s, const char *what, u64 detail) { (void)s; snprintf(G.fatal, sizeof G.fatal, "fatal: %s", what); host_abort(-1, detail); }
static int span_ok(cpu_t *s, u64 addr, u64 bytes, int write) { (void)s; (void)write; return !(addr + bytes > G.bad_lo && addr < G.bad_hi); }

/* ---- the synthetic image ---- */
static u32 n_pdata, ui_at = 0x5000;
static void w32(u32 rva, u32 v) { memcpy(IMG(rva), &v, 4); }
static void w64(u32 rva, u64 v) { memcpy(IMG(rva), &v, 8); }

/* prolog: [push reg;] sub rsp, alloc. handler 0 = no language handler. */
static void add_function(u32 begin, u32 end, int push_reg, u32 alloc, u32 handler, const u32 *lang, int n_lang) {
    u8 *p = IMG(ui_at), codes[8];
    int n = 0;
    if (alloc > 128) { codes[n++] = 16; codes[n++] = 1; codes[n++] = (u8)(alloc / 8); codes[n++] = (u8)(alloc / 8 >> 8); }
    else { codes[n++] = 16; codes[n++] = (u8)(2 | ((alloc - 8) / 8) << 4); }
    if (push_reg >= 0) { codes[n++] = 2; codes[n++] = (u8)(push_reg << 4); }
    p[0] = (u8)(1 | (handler ? 3 : 0) << 3);
    p[1] = 16;
    p[2] = (u8)(n / 2);
    p[3] = 0;
    memcpy(p + 4, codes, (size_t)n);
    u32 off = 4 + 2 * (u32)((n / 2 + 1) & ~1);
    if (handler) {
        w32(ui_at + off, handler);
        for (int i = 0; i < n_lang; ++i) w32(ui_at + off + 4 + 4 * (u32)i, lang[i]);
        off += 4 + 4 * (u32)n_lang;
    }
    w32(0x4000 + 12 * n_pdata, begin);
    w32(0x4000 + 12 * n_pdata + 4, end);
    w32(0x4000 + 12 * n_pdata + 8, ui_at);
    ++n_pdata;
    ui_at += (off + 15) & ~15u;
}

static void funcinfo(u32 at, u32 max_state, u32 unwind_map, u32 n_ip, u32 ip_map, u32 disp_help, u32 flags) {
    w32(at, 0x19930522); w32(at + 4, max_state); w32(at + 8, unwind_map); w32(at + 12, 0); w32(at + 16, 0);
    w32(at + 20, n_ip); w32(at + 24, ip_map); w32(at + 28, disp_help); w32(at + 32, 0); w32(at + 36, flags);
}

static int build_image(void) {
    if (VirtualAlloc((void *)BASE, IMAGE_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) != (void *)BASE) return 0;
    w32(0x3c, 0x80);
    memcpy(IMG(0x80), "PE\0\0", 4);
    u32 opt = 0x80 + 24;
    w32(opt + 56, IMAGE_BYTES);
    w32(opt + 112 + 8 * 10, 0x7000);    /* load configuration */
    w64(0x7000 + 0x58, VA(0x7800));     /* SecurityCookie */
    w64(0x7800, COOKIE);
    /* FuncInfo of 0x1300: states 0 and 1, actions A (state 0) and B (state 1), /EHs flag set */
    w32(0x6100, (u32)-1); w32(0x6104, 0x1800); w32(0x6108, 0); w32(0x610c, 0x1810);
    { static const u32 ip[] = {0x1300, (u32)-1, 0x1320, 0, 0x1340, 1, 0x1370, (u32)-1}; memcpy(IMG(0x6140), ip, sizeof ip); }
    funcinfo(0x6000, 2, 0x6100, 4, 0x6140, 0x20, 1);
    /* FuncInfo of 0x1400: setjmp in state 0, chain in state 1, actions C (state 0) and D (state 1) */
    w32(0x6300, (u32)-1); w32(0x6304, 0x1820); w32(0x6308, 0); w32(0x630c, 0x1830);
    { static const u32 ip[] = {0x1400, (u32)-1, 0x1420, 0, 0x1450, 1, 0x1470, 0, 0x14c0, (u32)-1}; memcpy(IMG(0x6340), ip, sizeof ip); }
    funcinfo(0x6200, 2, 0x6300, 5, 0x6340, 0x38, 1);
    static const u32 fi_1300[] = {0x6000}, fi_1400[] = {0x6200}, gs[] = {0x20};
    /* scope table: a __finally over the first call, an __except over the second */
    static const u32 scopes[] = {2, 0x1618, 0x1630, 0x1850, 0, 0x1638, 0x1650, 1, 0x1660};
    add_function(0x1000, 0x1100, 3, 0x150, 0, 0, 0);
    add_function(0x1100, 0x1200, 6, 0x30, 0, 0, 0);
    add_function(0x1200, 0x1300, -1, 0x28, 0, 0, 0);
    add_function(0x1300, 0x1400, 7, 0x40, H_CXX, fi_1300, 1);
    add_function(0x1400, 0x1500, 3, 0x150, H_CXX, fi_1400, 1);
    add_function(0x1500, 0x1600, -1, 0x38, H_GS, gs, 1);
    add_function(0x1600, 0x1700, -1, 0x28, H_SEH, scopes, 9);
    add_function(0x1700, 0x1800, -1, 0x28, H_UNKNOWN, 0, 0);
    add_function(0x1900, 0x1a00, -1, 0x28, 0, 0, 0);
    add_function(0x1a00, 0x1b00, -1, 0x28, 0, 0, 0);
    add_function(0x1b80, 0x1c00, -1, 0x28, 0, 0, 0);
    add_function(0x1c00, 0x1d00, -1, 0x28, 0, 0, 0);
    add_function(0x1d00, 0x1e00, -1, 0x38, 0, 0, 0);
    add_function(0x1e00, 0x1f00, -1, 0x28, 0, 0, 0);
    add_function(0x1f00, 0x2000, -1, 0x28, 0, 0, 0);
    w32(opt + 112 + 8 * 3, 0x4000);
    w32(opt + 112 + 8 * 3 + 4, 12 * n_pdata);
    return 1;
}

/* ---- one guest thread and the outermost call ---- */
typedef struct { cpu_t cpu; u8 *stack; void *nlj; } gthread;
#define STACK_BYTES 0x40000

static void thread_init(gthread *t) {
    memset(&t->cpu, 0, sizeof t->cpu);
    t->stack = (u8 *)VirtualAlloc(0, STACK_BYTES, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    geh_thread_init(&t->cpu, calloc(1, (size_t)geh_thread_bytes()));
    t->nlj = calloc(1, (size_t)gnlj_thread_bytes());
    gnlj_thread_init(t->nlj);
}

static void scenario(void) { /* everything but the image, the threads and the global buffer */
    u64 global = G.global_buf;
    memset(&G, 0, sizeof G);
    G.global_buf = global;
    G.jump_value = 5;
}

/* 0 = returned normally (*ret = RAX, ABI checked); otherwise the status the guest was stopped with */
static int run(gthread *t, u32 rva, u64 rcx, u64 r8, u64 lift, u64 *ret) {
    static const int g[8] = {RBX, RBP, RSI, RDI, R12, R13, R14, R15};
    cpu_t *s = &t->cpu;
    u64 sp = (((u64)(t->stack + STACK_BYTES - 0x400)) & ~0xFULL) + lift - 8;
    M64(sp) = ROOT;
    R64(RSP) = sp;
    R64(RCX) = rcx;
    R64(R8) = r8;
    R64(RAX) = 0xA5A5A5A5A5A5A5A5ULL;
    R32(MXCSR) = 0x1f80;
    for (int i = 0; i < 8; ++i) R64(g[i]) = 0x5AFE000000000000ULL + (u64)i;
    for (int i = 6; i < 16; ++i) R128(XMM(i)) = ((u128)0x5AFEULL << 64) | (u64)i;
    geh_reset(s);
    G.nlj = t->nlj;
    G.n_shadow = 0;
    G.abort_status = 0;
    if (setjmp(G.abort_jb)) return G.abort_status;
    resolve(VA(rva))(s);
    CHECK(!s->eh.pending);
    CHECK(R64(RSP) == sp + 8);
    for (int i = 0; i < 8; ++i) CHECK(R64(g[i]) == 0x5AFE000000000000ULL + (u64)i);
    for (int i = 6; i < 16; ++i) CHECK(R128(XMM(i)) == (((u128)0x5AFEULL << 64) | (u64)i));
    CHECK(R32(MXCSR) == 0x1f80);
    CHECK(G.n_shadow >= 1 && G.sh[0].rva == rva); /* callees are dropped as they return; the outermost entry is all that is left */
    if (G.n_shadow) { lift_note_mt(s, 2); CHECK(G.n_shadow == 0); }
    if (ret) *ret = R64(RAX);
    return 0;
}

static int same(const snap *a, const snap *b) { return !memcmp(a->gpr, b->gpr, sizeof a->gpr) && a->rsp == b->rsp && !memcmp(a->xmm, b->xmm, sizeof a->xmm) && a->mxcsr == b->mxcsr; }

static gthread t1, t2;
static u8 *heap;

static void suite(void) {
    u64 ret = 0;
    gnlj_thread_init(t1.nlj);
    gnlj_thread_init(t2.nlj);
    memset(&G, 0, sizeof G);
    G.global_buf = (u64)heap;
    const gnlj_stats *st = gnlj_get_stats(t1.nlj);

    /* 1. ordinary call and return: a context is captured and never used */
    scenario();
    G.chain[0] = VA(0x1100); G.chain[1] = VA(0x1100); G.chain[2] = VA(0x1f00);
    CHECK(run(&t1, 0x1000, 0, 0, 0, &ret) == 0 && ret == 0x77);
    CHECK(G.owner_normal == 1 && G.resumes[0] == 0 && G.after == 2 && G.landings == 0 && G.enters[0x10] == 1);
    CHECK(st->captures == 1 && st->jumps == 0);
    {   /* the buffer in the original layout */
        u64 b = G.bufs[0];
        CHECK(M64(b) == G.cap[0].rsp && M64(b + 0x10) == G.cap[0].rsp && M64(b + 0x50) == VA(0x1035));
        CHECK(M64(b + 0x08) == G.cap[0].gpr[0] && M64(b + 0x18) == G.cap[0].gpr[1] && M64(b + 0x20) == G.cap[0].gpr[2] && M64(b + 0x28) == G.cap[0].gpr[3]);
        CHECK(M64(b + 0x30) == G.cap[0].gpr[4] && M64(b + 0x48) == G.cap[0].gpr[7]);
        CHECK(M32(b + 0x58) == 0x1f80 && M16(b + 0x5c) == GNLJ_FPCSR_DEFAULT);
        CHECK(M128(b + 0x60) == G.cap[0].xmm[0] && M128(b + 0xf0) == G.cap[0].xmm[9]);
    }

    /* 2. jump across two plain frames: same activation continues, registers and stack as captured */
    scenario();
    G.clobber = 1;
    G.chain[0] = VA(0x1100); G.chain[1] = VA(0x1100); G.chain[2] = VA(0x1200);
    CHECK(run(&t1, 0x1000, 0, 0, 0, &ret) == 0 && ret == 0x1005);
    CHECK(G.resumes[0] == 1 && G.value[0] == 5 && G.owner_normal == 0 && G.after == 0);
    CHECK(G.enters[0x10] == 1);                         /* no second activation of the owner */
    CHECK(same(&G.cap[0], &G.res[0]));
    CHECK(G.shadow_at_resume[0] == G.shadow_at_capture[0] && G.shadow_top_ok[0]);
    CHECK(G.landings == 5 && G.bad_resume == 0);        /* thunk, thrower, two frames, owner */
    CHECK(st->jumps == 1 && st->jumps_unwinding == 1 && st->frames_abandoned == 3);

    /* 3. value 0 arrives as 1 */
    scenario();
    G.jump_value = 0;
    G.chain[0] = VA(0x1200);
    CHECK(run(&t1, 0x1000, 0, 0, 0, &ret) == 0 && ret == 0x1001 && G.value[0] == 1);

    /* 4. repeated jumps to one context (1, 2, 3), each from a fresh call chain of the same activation */
    scenario();
    G.jump_auto = 1;
    G.chain[0] = VA(0x1100); G.chain[1] = VA(0x1200);
    CHECK(run(&t1, 0x1000, 0, 2, 0, &ret) == 0 && ret == 0x1003);
    CHECK(G.resumes[0] == 3 && G.enters[0x10] == 1 && G.enters[0x12] == 3 && G.after == 0 && same(&G.cap[0], &G.res[0]));

    /* 5. the owner jumps to its own context */
    scenario();
    CHECK(run(&t1, 0x1000, 0, 4, 0, &ret) == 0 && ret == 0x1009 && G.resumes[0] == 1 && G.after == 0);

    /* 6. nested contexts: jump to the inner one, the outer activation then returns normally */
    scenario();
    G.chain[0] = VA(0x1e00); G.chain[1] = VA(0x1100); G.chain[2] = VA(0x1200);
    G.jump_idx = 1;
    CHECK(run(&t1, 0x1000, 0, 0, 0, &ret) == 0 && ret == 0x11005);
    CHECK(G.n_bufs == 2 && G.resumes[1] == 1 && G.resumes[0] == 0 && G.owner_normal == 1 && G.after == 0x100);
    CHECK(same(&G.cap[1], &G.res[1]) && G.shadow_at_resume[1] == G.shadow_at_capture[1] && G.shadow_top_ok[1]);

    /* 7. nested contexts: jump to the outer one, abandoning the inner owner */
    scenario();
    G.clobber = 1;
    G.chain[0] = VA(0x1e00); G.chain[1] = VA(0x1100); G.chain[2] = VA(0x1200);
    G.jump_idx = 0;
    CHECK(run(&t1, 0x1000, 0, 0, 0, &ret) == 0 && ret == 0x1005);
    CHECK(G.resumes[0] == 1 && G.resumes[1] == 0 && G.owner_normal == 0 && G.after == 0);
    CHECK(same(&G.cap[0], &G.res[0]) && G.shadow_at_resume[0] == G.shadow_at_capture[0] && G.shadow_top_ok[0]);

    /* 8. C++ frame on the way: its unwind map runs, youngest state first, with its establisher frame */
    scenario();
    G.chain[0] = VA(0x1100); G.chain[1] = VA(0x1300); G.chain[2] = VA(0x1200);
    u64 cleanups = st->cleanups;
    CHECK(run(&t1, 0x1000, 0, 0, 0, &ret) == 0 && ret == 0x1005 && G.after == 0);
    CHECK(G.n_clean == 2 && G.clean[0].id == 'B' && G.clean[1].id == 'A' && G.clean[0].est == G.cxx_est && G.clean[1].est == G.cxx_est);
    CHECK(M32(G.cxx_est + 0x20) == (u32)-1 && st->cleanups == cleanups + 2);
    CHECK(same(&G.cap[0], &G.res[0]) && G.shadow_top_ok[0]);

    /* 9. Frame 0: the variant that restores without unwinding runs no cleanup */
    scenario();
    G.chain[0] = VA(0x1300); G.chain[1] = VA(0x1200);
    u64 unwinding = st->jumps_unwinding;
    CHECK(run(&t1, 0x1000, 0, 1, 0, &ret) == 0 && ret == 0x1005 && G.n_clean == 0 && st->jumps_unwinding == unwinding);
    CHECK(M64(G.bufs[0]) == 0);

    /* 10. C++ owner: unwound to the state of the continuation only (D, not C) */
    scenario();
    G.chain[0] = VA(0x1100); G.chain[1] = VA(0x1200);
    CHECK(run(&t1, 0x1400, 0, 0, 0, &ret) == 0 && ret == 0x2005 && G.resumes[0] == 1);
    CHECK(G.n_clean == 1 && G.clean[0].id == 'D' && (u32)G.cxx_owner_slot == 0);

    /* 11. stack cookie frame: checked, intact */
    scenario();
    G.chain[0] = VA(0x1500); G.chain[1] = VA(0x1200);
    u64 gs_checks = st->gs_checks;
    CHECK(run(&t1, 0x1000, 0, 0, 0, &ret) == 0 && ret == 0x1005 && st->gs_checks == gs_checks + 1);

    /* 12. broken cookie: refused before any cleanup of a younger or older frame ran */
    scenario();
    G.gs_corrupt = 1;
    G.chain[0] = VA(0x1300); G.chain[1] = VA(0x1500); G.chain[2] = VA(0x1300); G.chain[3] = VA(0x1200);
    CHECK(run(&t1, 0x1000, 0, 0, 0, &ret) == GNLJ_E_COOKIE && G.unchanged && G.n_clean == 0 && G.abort_detail == 0x1500);

    /* 13. __finally on the way: refused; an __except scope is not a termination handler */
    scenario();
    G.seh_inside = 1;
    G.chain[0] = VA(0x1300); G.chain[1] = VA(0x1600); G.chain[2] = VA(0x1200);
    CHECK(run(&t1, 0x1000, 0, 0, 0, &ret) == GNLJ_E_HANDLER && G.unchanged && G.n_clean == 0 && G.abort_detail == 0x1600);
    scenario();
    G.chain[0] = VA(0x1600); G.chain[1] = VA(0x1200);
    CHECK(run(&t1, 0x1000, 0, 0, 0, &ret) == 0 && ret == 0x1005);

    /* 14. unknown language handler on the way */
    scenario();
    G.chain[0] = VA(0x1700); G.chain[1] = VA(0x1200);
    CHECK(run(&t1, 0x1000, 0, 0, 0, &ret) == GNLJ_E_HANDLER && G.unchanged);

    /* 15. host adapter between the jump and its target */
    scenario();
    G.chain[0] = VA(0x1900); G.chain[1] = VA(0x1200);
    CHECK(run(&t1, 0x1000, 0, 0, 0, &ret) == GNLJ_E_BOUNDARY && G.unchanged && G.abort_detail == 0x1200);

    /* 16. context of a frame that has returned, used from above it: dropped, then unknown */
    scenario();
    CHECK(run(&t1, 0x1a00, 0, 0, 0, &ret) == 0);
    G.jump_buf = G.global_buf;
    u64 pruned = st->pruned;
    CHECK(run(&t1, 0x1200, 0, 0, 0x100, &ret) == GNLJ_E_UNKNOWN && G.unchanged && st->pruned > pruned);

    /* 17. context of a frame that has returned, used from below it: the owner activation is not on the stack */
    scenario();
    CHECK(run(&t1, 0x1a00, 0, 0, 0, &ret) == 0);
    G.jump_buf = G.global_buf;
    G.chain[0] = VA(0x1100); G.chain[1] = VA(0x1200);
    G.chain_pos = 1;
    CHECK(run(&t1, 0x1100, 0, 0, 0, &ret) == GNLJ_E_STALE && G.unchanged);

    /* 18. same function, same stack position, another activation (different return address) */
    scenario();
    CHECK(run(&t1, 0x1c00, 0, 0, 0, &ret) == GNLJ_E_STALE && G.unchanged && G.abort_detail == 0x1a00);

    /* 19. never captured; captured on another guest thread */
    scenario();
    G.jump_buf = G.global_buf + 0x100 * 290;
    CHECK(run(&t1, 0x1200, 0, 0, 0, &ret) == GNLJ_E_UNKNOWN && G.unchanged);
    scenario();
    CHECK(run(&t1, 0x1a00, 0, 0, 0, &ret) == 0);
    G.jump_buf = G.global_buf;
    CHECK(run(&t2, 0x1200, 0, 0, 0, &ret) == GNLJ_E_UNKNOWN && G.unchanged && gnlj_get_stats(t2.nlj)->rejected[GNLJ_E_UNKNOWN] == 1);

    /* 20. buffer changed after the capture; x87 control word the translator cannot represent */
    scenario();
    G.chain[0] = VA(0x1f00);
    CHECK(run(&t1, 0x1a00, 0, 0, 0, &ret) == 0);
    M64(G.global_buf + 0x50) += 5;
    CHECK(run(&t1, 0x1a00, 1, 0, 0, &ret) == GNLJ_E_MODIFIED && G.unchanged);
    CHECK(run(&t1, 0x1a00, 0, 0, 0, &ret) == 0);
    M16(G.global_buf + 0x5c) = 0x0e7f;
    CHECK(run(&t1, 0x1a00, 1, 0, 0, &ret) == GNLJ_E_FPCSR && G.unchanged);
    scenario(); /* Spare (+5e) is not part of the context: setjmp never writes it, a change is not a modification */
    CHECK(run(&t1, 0x1000, 0, 12, 0, &ret) == 0 && ret == 0x1009 && G.resumes[0] == 1);

    /* 21. invalid buffers: null, misaligned, outside usable memory; nothing is written */
    scenario();
    G.global_buf = 0;
    CHECK(run(&t1, 0x1a00, 0, 0, 0, &ret) == GNLJ_E_BUFFER && G.unchanged);
    CHECK(run(&t1, 0x1a00, 1, 0, 0, &ret) == GNLJ_E_BUFFER && G.unchanged);
    G.global_buf = (u64)heap + 0x100 * 280 + 8;
    memset(heap + 0x100 * 280, 0xEE, 0x200);
    CHECK(run(&t1, 0x1a00, 0, 0, 0, &ret) == GNLJ_E_BUFFER && G.unchanged);
    G.global_buf = (u64)heap + 0x100 * 280;
    G.bad_lo = G.global_buf + 0xf0; G.bad_hi = G.bad_lo + 0x10;
    CHECK(run(&t1, 0x1a00, 0, 0, 0, &ret) == GNLJ_E_BUFFER && G.unchanged);
    CHECK(run(&t1, 0x1a00, 1, 0, 0, &ret) == GNLJ_E_BUFFER && G.unchanged);
    { int clean = 1; for (int i = 0; i < 0x200; ++i) clean &= heap[0x100 * 280 + i] == 0xEE; CHECK(clean); }
    G.bad_lo = G.bad_hi = 0;
    G.global_buf = (u64)heap;

    /* 22. callers that cannot own a context */
    scenario();
    CHECK(run(&t1, 0x1b00, 0, 0, 0, &ret) == GNLJ_E_CALLER && G.unchanged);
    CHECK(run(&t1, 0x1b80, 0, 0, 0, &ret) == GNLJ_E_CALLER && G.unchanged);

    /* 23. capacity: 256 live contexts in one frame are kept, one more is refused */
    {
        cpu_t *s = &t1.cpu;
        /* run() passes rcx and r8 only; the count goes in through the register directly */
        u64 sp = (((u64)(t1.stack + STACK_BYTES - 0x400)) & ~0xFULL) - 8;
        for (int count = 256; count <= 257; ++count) {
            scenario();
            M64(sp) = ROOT; R64(RSP) = sp; R64(RCX) = (u64)heap; R64(RDX) = (u64)count;
            geh_reset(s); G.nlj = t1.nlj; G.abort_status = 0;
            volatile int status = 0;
            if (setjmp(G.abort_jb)) status = G.abort_status;
            else f_many(s);
            if (count == 256) CHECK(status == 0 && R64(RAX) == 256 && st->max_live == 256);
            else CHECK(status == GNLJ_E_CAPACITY && G.unchanged);
        }
    }

    /* 24. a call chain with no jump at all still behaves as before */
    scenario();
    G.chain[0] = VA(0x1100); G.chain[1] = VA(0x1300); G.chain[2] = VA(0x1500); G.chain[3] = VA(0x1600); G.chain[4] = VA(0x1f00);
    G.chain_pos = 1;
    CHECK(run(&t1, 0x1100, 0, 0, 0, &ret) == 0 && ret == 0x77 && G.after == 4 && G.n_clean == 0 && G.landings == 0);

    CHECK(G.fatal[0] == 0);
    for (int i = 1; i < GNLJ_STATUS_COUNT; ++i) CHECK(gnlj_status_text(i)[0] && strcmp(gnlj_status_text(i), "?"));
    if (G.fatal[0] && !quiet) printf("unexpected: %s\n", G.fatal);
}

int main(void) {
    if (!build_image()) { printf("cannot place the synthetic image at %llx\n", (unsigned long long)BASE); return 2; }
    geh_host eh = {BASE, ROOT, eh_call, eh_kind, 0, eh_terminate, eh_fatal};
    geh_init(&eh);
    gnlj_host nh = {BASE, eh_kind, span_ok, 0};
    gnlj_init(&nh);
    thread_init(&t1);
    thread_init(&t2);
    heap = (u8 *)VirtualAlloc(0, 0x100 * 300, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    suite();
    const gnlj_stats *st = gnlj_get_stats(t1.nlj);
    printf("guest_nlj: %d checks, %d failures; captures %llu, jumps %llu (%llu unwinding), frames abandoned %llu, cleanups %llu\n", checks, failures,
           (unsigned long long)st->captures, (unsigned long long)st->jumps, (unsigned long long)st->jumps_unwinding,
           (unsigned long long)st->frames_abandoned, (unsigned long long)st->cleanups);
    int undetected = 0, faithful = failures;
#ifdef GNLJ_MUTATIONS
    quiet = 1;
    for (int m = 1; m < GNLJ_MUT_COUNT; ++m) {
        failures = 0;
        gnlj_mutation = m;
        suite();
        printf("guest_nlj: injected fault %d %s (%d checks failed)\n", m, failures ? "detected" : "NOT DETECTED", failures);
        undetected += !failures;
    }
    gnlj_mutation = 0;
    printf("guest_nlj: %d of %d injected faults detected\n", GNLJ_MUT_COUNT - 1 - undetected, GNLJ_MUT_COUNT - 1);
#endif
    return faithful || undetected ? 1 : 0;
}
