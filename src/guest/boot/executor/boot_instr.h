/* Forced include for the whole-image translation pool of Track BOOT-R1.
 *
 * Same call-site protocol as eh_instr.h / stl_instr.h, with two differences:
 *   - functions are identified to the entry hook by their RVA alone (the pool is hundreds of translation units,
 *     so a per-unit index means nothing): the runner records which functions the real startup path enters, in
 *     which order and how often;
 *   - every guest call reports its return (lift_note_mt(s, 2)). The runner's shadow stack of live frames, the
 *     ground truth of the unwinder self-test, drops the callee at that moment. Dropping it lazily, by comparing
 *     stack pointers at the next import call, is wrong for a callee like _alloca_probe, after which the caller
 *     moves its own stack pointer far below the callee's frame.
 */
#ifndef BOOT_INSTR_H
#define BOOT_INSTR_H

struct cpu;
void lift_enter_boot(struct cpu *s, unsigned rva, unsigned long long sp0);
void lift_note_mt(struct cpu *s, int what);

#define LIFT_ENTER(rva) \
    unsigned long long lift_sp0 = R64(0x20); \
    lift_enter_boot(s, rva, lift_sp0);
#define LIFT_NOTE_DCALL() lift_note_mt(s, 0)
#define LIFT_NOTE_LANDING() lift_note_mt(s, 1)

#include "eh_instr.h"

#undef DCALL
#undef CALL_IND
#undef TAILCALL_IND
#define DCALL(f, site) do { LIFT_NOTE_DCALL(); f(s); lift_note_mt(s, 2); if (s->eh.pending) goto lift_eh; } while (0)
#define CALL_IND(s, t, site) do { call_indirect((s), (u64)(t), (site)); lift_note_mt((s), 2); if ((s)->eh.pending) goto lift_eh; } while (0)
#define TAILCALL_IND(s, t, site) do { call_indirect((s), (u64)(t), (site)); lift_note_mt((s), 2); if ((s)->eh.pending) goto lift_eh; } while (0)

#endif
