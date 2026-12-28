/* Guest non-local jumps for lifted MSVC x64 code: __intrinsic_setjmp / longjmp of VCRUNTIME140 on guest state.
 *
 * Generic like guest_eh: nothing here knows a function address of the image. The module sits on the public
 * interface of the guest exception runtime (geh_walk, geh_callback) and on the same host protocol as a C++
 * catch (eh_instr.h): gnlj_longjmp returns to its host caller with cpu->eh.pending set, every lifted frame
 * below the owner returns, and the owner's live host activation continues at the setjmp return address,
 * which must be one of its resume points (LIFT_EH_RESUME). No host setjmp/longjmp, no host unwinding and no
 * second activation of the owner is involved.
 *
 * Context = the 256-byte _JUMP_BUFFER of the x64 runtime, in guest memory, in the original layout:
 *   +00 Frame  +08 Rbx  +10 Rsp  +18 Rbp  +20 Rsi  +28 Rdi  +30..+48 R12..R15  +50 Rip
 *   +58 MxCsr (u32)  +5c FpCsr (u16)  +5e Spare (u16, never written)  +60..+f0 Xmm6..Xmm15
 * Rsp is the caller's stack pointer after the call returned, Rip the return address, Frame the caller's
 * second argument (its establisher frame; 0 selects the variant that restores without unwinding).
 *
 * x87 control word: the translator carries no x87 control register and no translated function reads or
 * writes one, so the guest's control word is the invariant initial value of a Windows x64 thread
 * (GNLJ_FPCSR_DEFAULT). That constant is stored; a buffer holding anything else is rejected, not ignored.
 */
#ifndef GUEST_NLJ_H
#define GUEST_NLJ_H

#include "lift_rt.h"

#define GNLJ_BUFFER_BYTES 0x100
#define GNLJ_FPCSR_DEFAULT 0x027f
#define GNLJ_MAX_CONTEXTS 256
#define GNLJ_MAX_FRAMES 1024

enum gnlj_status {
    GNLJ_OK = 0,
    GNLJ_E_BUFFER,       /* buffer span is not valid guest memory of 256 writable bytes, or is not 16-byte aligned */
    GNLJ_E_CALLER,       /* setjmp: the calling frame cannot own a context (no unwind record, or Frame is neither 0 nor its establisher) */
    GNLJ_E_CAPACITY,     /* more live contexts on one thread than GNLJ_MAX_CONTEXTS, or a deeper walk than GNLJ_MAX_FRAMES */
    GNLJ_E_UNKNOWN,      /* longjmp: no live context for this buffer on this thread (never captured here, or its frame has returned) */
    GNLJ_E_MODIFIED,     /* longjmp: the buffer no longer holds what setjmp stored */
    GNLJ_E_STALE,        /* longjmp: the owning activation is not on the guest stack any more */
    GNLJ_E_BOUNDARY,     /* longjmp: a host adapter, catch block or cleanup lies between the jump and its target */
    GNLJ_E_HANDLER,      /* longjmp: a frame on the way has a termination handler (__finally) or an unknown language handler */
    GNLJ_E_COOKIE,       /* longjmp: the stack cookie of a frame on the way is not intact */
    GNLJ_E_METADATA,     /* longjmp: unwind metadata of a frame on the way is not usable (FuncInfo, unwind map) */
    GNLJ_E_CLEANUP,      /* longjmp: an exception left a cleanup of an abandoned frame (guest state is not usable afterwards) */
    GNLJ_E_FPCSR,        /* longjmp: the buffer asks for an x87 control word the translator cannot represent */
    GNLJ_STATUS_COUNT
};

enum gnlj_event_kind {
    GNLJ_EV_CAPTURE,     /* a: buffer, b: owner function RVA, c: continuation address, n: live contexts */
    GNLJ_EV_JUMP,        /* a: buffer, b: owner function RVA, c: continuation address, n: frames abandoned, m: value returned */
    GNLJ_EV_CLEANUP,     /* a: function RVA, b: action RVA, n: state left, m: state entered */
    GNLJ_EV_REJECT       /* a: buffer, b: detail, n: status, m: 0 = setjmp, 1 = longjmp */
};

typedef struct gnlj_event {
    int kind;
    u64 a, b, c;
    int n, m;
} gnlj_event;

typedef struct gnlj_host {
    u64 image_base;                                              /* guest image, headers mapped at image_base */
    int (*handler_kind)(u32 handler_rva);                        /* the classifier given to geh_init (enum geh_handler_kind) */
    int (*span_ok)(cpu_t *s, u64 addr, u64 bytes, int write);    /* is [addr, addr+bytes) guest memory the thread may use; 0 = not checked */
    void (*event)(cpu_t *s, const gnlj_event *e);                /* trace sink, may be 0 */
} gnlj_host;

typedef struct gnlj_stats {
    u64 captures, recaptures, jumps, jumps_unwinding, frames_abandoned, cleanups, states_unwound, gs_checks,
        pruned, rejected[GNLJ_STATUS_COUNT];
    u32 live, max_live, max_frames;
} gnlj_stats;

void gnlj_init(const gnlj_host *host);                           /* once per process, after geh_init */
unsigned long long gnlj_thread_bytes(void);                      /* size of the per-thread context registry */
void gnlj_thread_init(void *thread);                             /* once per guest thread, storage of gnlj_thread_bytes() */
const gnlj_stats *gnlj_get_stats(const void *thread);
const char *gnlj_status_text(int status);

/* __intrinsic_setjmp(buffer, frame). On entry the guest state must be the caller's state after the call
 * returned: RSP above the return address, return_pc = that return address. On GNLJ_OK the buffer is written
 * and RAX is 0 (the first return); the caller of this function returns to guest code normally.
 * Any other status: nothing was written. */
int gnlj_setjmp(cpu_t *s, void *thread, u64 buffer, u64 frame, u64 return_pc);

/* longjmp(buffer, value). Same entry convention, control_pc = return address of the longjmp call.
 * On GNLJ_OK: the cleanups of every abandoned frame ran, the guest registers are the saved ones, RAX is
 * value (1 if value was 0), cpu->eh names the owner frame and its continuation and eh.pending is set; the
 * caller must return at once without touching guest state. Any status except GNLJ_E_CLEANUP: guest state
 * is unchanged and eh.pending is not set (*detail, if given, names the offending function or address). */
int gnlj_longjmp(cpu_t *s, void *thread, u64 buffer, u32 value, u64 control_pc, u64 *detail);

#ifdef GNLJ_MUTATIONS
/* Failure injection for sensitivity runs only; 0 = faithful. */
extern int gnlj_mutation;
enum {
    GNLJ_MUT_NONE = 0,
    GNLJ_MUT_NO_REG_RESTORE,    /* nonvolatile registers are not loaded from the buffer */
    GNLJ_MUT_ZERO_VALUE,        /* value 0 is returned as 0 */
    GNLJ_MUT_SKIP_CLEANUP,      /* unwind-map actions of abandoned frames are not run */
    GNLJ_MUT_TARGET_STATE,      /* the owner frame is emptied instead of unwound to the continuation's state */
    GNLJ_MUT_WRONG_FRAME,       /* the resume names a frame above the owner */
    GNLJ_MUT_NO_LIVENESS,       /* a context whose activation is gone is accepted */
    GNLJ_MUT_NO_COMPARE,        /* a modified buffer is accepted */
    GNLJ_MUT_NO_PRUNE,          /* contexts of returned frames are kept */
    GNLJ_MUT_SKIP_GS,           /* stack cookies are not checked */
    GNLJ_MUT_IGNORE_FINALLY,    /* termination handlers on the way are ignored */
    GNLJ_MUT_CROSS_HOST,        /* a host adapter on the way is ignored */
    GNLJ_MUT_UNWIND_SAFE,       /* the Frame 0 variant unwinds like the other one */
    GNLJ_MUT_COUNT
};
#endif

#endif
