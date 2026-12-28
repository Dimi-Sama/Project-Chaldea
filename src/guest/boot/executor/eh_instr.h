/* Forced include for lifted code built with the guest exception runtime (Track R3).
 *
 * It turns the lifter's neutral hooks into the "check after call" protocol:
 *   - every call site (direct, indirect, import) tests cpu->eh.pending when the callee returns and, if an
 *     exception is in flight, branches to the function's landing pad (label lift_eh);
 *   - the landing pad compares the frame's entry stack pointer with the frame the guest unwinder selected.
 *     The selected frame continues at the catch continuation address; every other frame returns.
 * No host exception mechanism, setjmp or signal is involved: the host stack is unwound by ordinary returns
 * after the guest runtime has finished all guest-visible work (search, cleanup funclets, catch funclet).
 */
#ifndef EH_INSTR_H
#define EH_INSTR_H

struct lift_eh_cpu {
    int pending;                    /* an exception was caught; host frames are returning to the target frame */
    unsigned target_fn;             /* RVA of the function that owns the target frame */
    unsigned long long target_sp;   /* guest RSP at entry of the target frame (address of its return address) */
    unsigned long long resume_pc;   /* guest address where the target frame continues */
    void *thread;                   /* per-thread state of the guest exception runtime (struct geh_thread) */
    void *user;                     /* per-thread state of the embedding host */
    unsigned long long lean_enters; /* entries taken by the lean entry path of portable_instr.h (whole_boot.cpp counts them) */
};
#define LIFT_CPU_EXTRA struct lift_eh_cpu eh;

struct cpu;
void lift_eh_bad_resume(struct cpu *s, unsigned rva);
void lift_first_entry(unsigned rva, unsigned long long *counter);
void lift_enter_hook(struct cpu *s, unsigned rva, unsigned long long sp0);
extern unsigned long long lift_n_enter, lift_n_dcall, lift_n_landing;

/* A build with more than one guest thread predefines these three (stl_instr.h): the defaults count in
 * process-wide statics, which is only right for a single guest thread. */
#ifndef LIFT_ENTER
#define LIFT_ENTER(rva) \
    unsigned long long lift_sp0 = R64(0x20); \
    { static unsigned long long n_; if (!n_++) lift_first_entry(rva, &n_); lift_n_enter++; lift_enter_hook(s, rva, lift_sp0); }
#define LIFT_NOTE_DCALL() lift_n_dcall++
#define LIFT_NOTE_LANDING() lift_n_landing++
#endif

#define DCALL(f, site) do { LIFT_NOTE_DCALL(); f(s); if (s->eh.pending) goto lift_eh; } while (0)
#define CALL_IND(s, t, site) do { call_indirect((s), (u64)(t), (site)); if ((s)->eh.pending) goto lift_eh; } while (0)
#define TAILCALL_IND(s, t, site) do { call_indirect((s), (u64)(t), (site)); if ((s)->eh.pending) goto lift_eh; } while (0)
#define IMPORT_CALL(s, slot) do { import_call((s), (slot)); if ((s)->eh.pending) goto lift_eh; } while (0)

#define LIFT_EH_BEGIN(rva) \
    LIFT_NOTE_LANDING(); \
    if (s->eh.target_sp != lift_sp0) return; \
    if (s->eh.target_fn != (rva)) { lift_eh_bad_resume(s, rva); return; } \
    s->eh.pending = 0; \
    switch (s->eh.resume_pc) {
#define LIFT_EH_RESUME(va, label) case va: goto label;
#define LIFT_EH_END(rva) default: lift_eh_bad_resume(s, rva); return; }

#endif
