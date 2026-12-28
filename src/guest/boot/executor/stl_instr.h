/* Forced include for lifted code built for more than one guest thread (Track R4).
 *
 * Same call-site protocol as eh_instr.h. The only difference is bookkeeping: nothing is counted in
 * process-wide statics. Each function gets a small index (order of appearance in the translation unit) and
 * reports its entries to a per-thread hook, so entry counts and the unwinder self-test stay exact when
 * several guest threads run the same translated code at once.
 */
#ifndef STL_INSTR_H
#define STL_INSTR_H

struct cpu;
void lift_enter_mt(struct cpu *s, unsigned rva, unsigned index, unsigned long long sp0);
void lift_note_mt(struct cpu *s, int what);

#define LIFT_ENTER(rva) \
    unsigned long long lift_sp0 = R64(0x20); \
    lift_enter_mt(s, rva, __COUNTER__, lift_sp0);
#define LIFT_NOTE_DCALL() lift_note_mt(s, 0)
#define LIFT_NOTE_LANDING() lift_note_mt(s, 1)

#include "eh_instr.h"

#endif
