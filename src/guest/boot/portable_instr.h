#ifndef FGO_PORTABLE_BOOT_INSTR_H
#define FGO_PORTABLE_BOOT_INSTR_H
/* Forced include of the translated pool. Preserves the pinned CPU/call/EH protocol (executor/boot_instr.h). Only
   explicitly reviewed renderer functions may take the typed owned semantic path at their entry. Guest memory access and
   the execution of LOCK/XCHG brackets are defined in memory_instr.h. */
#define FGO_LIFT_GENERATED_CODE 1
/* Opaque SSE operations of the hottest kinds are computed in place (lift_rt.h, lift_userops.h); defined before
   boot_instr.h, which includes lift_rt.h. */
#define FGO_LIFT_INLINE_USEROPS 1
#define LIFT_CALLOTHER(s, op, out, out_size, nargs, args) lift_callother_inline(s, op, out, out_size, nargs, args)
#include "executor/boot_instr.h"
#include "memory_instr.h"
struct cpu;
/* Entry of a translated function: the runner's entry bookkeeping, then the owned override decision (non-zero: the
   function was served by an owned implementation and must return). One call per function entry. */
int lift_enter_portable(struct cpu *,unsigned rva,unsigned long long sp0);
/* Indirect transfers: same bookkeeping as the pinned call_indirect, memoized per (site, target) (whole_boot.cpp). */
void call_indirect_portable(struct cpu *,unsigned long long guest_target,unsigned site_rva);
#define call_indirect call_indirect_portable
/* Arithmetic flags as locals of each translated function (FGO_LIFT_LOCAL_FLAGS).
   CF 0x200, PF 0x202, AF 0x204, ZF 0x206, SF 0x207 and OF 0x20b live in lift_fl[] instead of the CPU structure, so the
   compiler deletes every flag computation whose value is never read (almost all of them: parity alone is a popcount per
   arithmetic instruction). Exact because no translated function uses an arithmetic flag it did not compute itself since its
   entry or its last call (scripts/recomp/flag_liveness.py over the compiled pool: 131,418 functions, 721,449 flag reads,
   one use, after _invalid_parameter_noinfo_noreturn, on a path that cannot execute) and no host code reads them (the only
   host access is the LOCK bracket's save / restore, which saves lift_fl as well). DF and the system flags stay in the CPU
   structure. lift_fl starts at zero, so nothing reads an indeterminate value. */
#ifdef FGO_LIFT_LOCAL_FLAGS
#undef FR
#undef FW
#define LIFT_FLAG_LOCAL(o) ((o)==0x200||(o)==0x202||(o)==0x204||(o)==0x206||(o)==0x207||(o)==0x20b)
#define FR(o) (*(LIFT_FLAG_LOCAL(o) ? &lift_fl[(o)-0x200] : (u8 *)&R8(o)))
#define FW(o) FR(o)
#define LIFT_FLAG_LOCALS u8 lift_fl[12]={0};
#else
#define LIFT_FLAG_LOCALS
#endif
/* Lean entry and call path. lift_entry_lean is the runner's per-RVA class table
   while the lean path is on, else null. A function the runner has seen once and does not watch (class 1) only counts its
   entry in the thread's CPU structure, inline; every other entry takes the full path (lift_enter_portable) as before. The
   per-call notes (lift_note_mt: direct-call counter, shadow-stack pops) run only while lift_calls_noted is set. The runner
   turns both off for PORTABLE play and benchmark sessions and back on for profiling (FGO_PERF), the unwinder self-test,
   FGO_BOOT_ENTRY=full, a stop, the deadline and the image's own teardown. */
extern const unsigned char *lift_entry_lean;
extern int lift_calls_noted;
/* Two calls of the C runtime that one instruction does, made tens of thousands of times a second: sqrtf and fabs of the
   image's import table (11.51). The return address is taken off the stack, as import_call does. */
#undef IMPORT_CALL
#if defined(__x86_64__)
#define IMPORT_CALL(s, slot) do { \
        if ((slot) == 0x12c0f70u) { R128(0x1200) = (u128)b32(__builtin_elementwise_sqrt(f32(R32(0x1200)))); R64(0x20) += 8; } \
        else if ((slot) == 0x12c0f60u) { R128(0x1200) = (u128)(R64(0x1200) & 0x7fffffffffffffffULL); R64(0x20) += 8; } \
        else { import_call((s), (slot)); if ((s)->eh.pending) goto lift_eh; } \
    } while (0)
#else
#define IMPORT_CALL(s, slot) do { import_call((s), (slot)); if ((s)->eh.pending) goto lift_eh; } while (0)
#endif
#undef LIFT_ENTER
#define LIFT_ENTER(rva) \
    unsigned long long lift_sp0=R64(0x20); \
    LIFT_FLAG_LOCALS \
    LIFT_ATOMIC_LOCALS \
    { const unsigned char *lift_lean=__atomic_load_n(&lift_entry_lean,__ATOMIC_RELAXED); \
      if(__builtin_expect(lift_lean!=0&&lift_lean[rva]==1,1))++s->eh.lean_enters; \
      else if(lift_enter_portable(s,rva,lift_sp0)) return; }
#undef DCALL
#undef CALL_IND
#undef TAILCALL_IND
#define DCALL(f, site) do { if (lift_calls_noted) lift_note_mt(s, 0); f(s); if (lift_calls_noted) lift_note_mt(s, 2); if (s->eh.pending) goto lift_eh; } while (0)
#define CALL_IND(s, t, site) do { call_indirect((s), (u64)(t), (site)); if (lift_calls_noted) lift_note_mt((s), 2); if ((s)->eh.pending) goto lift_eh; } while (0)
#define TAILCALL_IND(s, t, site) do { call_indirect((s), (u64)(t), (site)); if (lift_calls_noted) lift_note_mt((s), 2); if ((s)->eh.pending) goto lift_eh; } while (0)
#endif
