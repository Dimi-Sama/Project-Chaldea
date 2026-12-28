#ifndef FGO_BOOT_MEMORY_INSTR_H
#define FGO_BOOT_MEMORY_INSTR_H
/* Guest memory access of the translated image.
 *
 * Hosts other than x86-64 (AArch64: Android): the same structure with the x86-TSO mapping of guest_memory_order.h
 * (FGO_GUEST_ORDERED): ordinary accesses are load-acquire / store-release, brackets commit with a sequentially
 * consistent CAS on the operand (or its containing aligned word) and end with a full barrier. The description below is
 * the x86-64 host, where the processor provides the model by itself.
 *
 * Ordinary accesses. The image is x86-64 code and so is the host: a guest load or store is one host load or store of
 * the same width at the same address, inline in the translated function. That is exactly the memory model the image was
 * compiled for (total store order, single-instruction accesses), between any number of guest threads.
 * Every such access is volatile. Guest memory is shared between guest threads without the C compiler's knowledge: a
 * non-volatile access would let it hoist a load out of a spin-wait loop, merge two reads of a word another thread writes
 * in between, drop a store it considers dead, or move a load across an atomic operation, any of which loses updates and
 * wake-ups between guest threads (observed: half of eight parallel replays never finished the start-up load). Volatile
 * makes the translated function perform exactly the loads and stores of the original instructions, in their order.
 * 16-byte accesses are single SSE instructions for the same reason (lift_guest_load128).
 *
 * LOCK-prefixed instructions and XCHG with a memory operand. The thread preparation step (scripts/boot-thread-prepare.py)
 * brackets the p-code of such an instruction:
 *
 *     addr = <operand address, evaluated once>;
 *     fgo_lift_atomic_begin(s, addr, width, rva, kind);
 *     ... LDn(addr) any number of times, register/flag updates, at most one STn(addr, value) ...
 *     fgo_lift_atomic_end(s);
 *
 * The bracket is executed as an optimistic transaction on the host processor:
 *   - the first load reads the operand once; later loads in the bracket return that same value (after the store: the
 *     stored value), so the p-code sees one consistent operand however often it mentions it;
 *   - the store commits with `lock cmpxchg` against the value that was read. It succeeds only if the operand still
 *     holds that value, in which case the whole instruction took effect atomically at that point, against concurrent
 *     ordinary stores of any width and against other threads' LOCK instructions alike;
 *   - if the operand changed in between, the guest registers and flags are put back to their state at the bracket's
 *     start and the instruction is executed again. A LOCK instruction changes only general registers, flags and its
 *     operand, so that is a complete re-execution;
 *   - a bracket that only stores (no load) is a host XCHG; a bracket that ends without storing (CMPXCHG, not equal)
 *     still acts as a full memory barrier, as the instruction does.
 * Inside a bracket every access must be to the bracket's operand at the bracket's width (checked; true of every one of
 * the 2515 brackets of the translated pool). Width is 1, 2, 4 or 8; a 16-byte operand is refused at the bracket's start.
 *
 * The functions below serve host adapters and the runner; translated code uses the inline forms.
 */
#include "executor/lift_rt.h"
#include "guest_memory_order.h"
#ifdef __cplusplus
extern "C" {
#endif
u64 fgo_lift_memory_read(cpu_t *,u64,unsigned);
u128 fgo_lift_memory_read128(cpu_t *,u64);
void fgo_lift_memory_write(cpu_t *,u64,unsigned,u64);
void fgo_lift_memory_write128(cpu_t *,u64,u128);
/* Start of a bracket: refuses unsupported operands (never returns then) and counts the instruction. */
void fgo_lift_atomic_enter(cpu_t *,u64 address,unsigned bytes,unsigned rva,unsigned kind);
/* A bracket's commit failed and it is about to be executed again (telemetry). */
void fgo_lift_atomic_retry(cpu_t *);
/* An access inside a bracket was not the bracket's operand: the lowering contract is broken. Never returns. */
void fgo_lift_atomic_violation(cpu_t *,u64 address,unsigned bytes);
#ifdef __cplusplus
}
#endif

#ifdef FGO_LIFT_GENERATED_CODE
/* Guest memory as the translated code accesses it: one volatile access of the operand's width, any alignment
   (guest_memory_order.h: plain on x86-64, acquire / release elsewhere). */
#define LIFT_GUEST_LOAD8(a) fgo_guest_load8(GADDR(a))
#define LIFT_GUEST_LOAD16(a) fgo_guest_load16(GADDR(a))
#define LIFT_GUEST_LOAD32(a) fgo_guest_load32(GADDR(a))
#define LIFT_GUEST_LOAD64(a) fgo_guest_load64(GADDR(a))
/* A 16-byte guest access is one SSE instruction, as in the image (MOVUPS/MOVDQU/MOVAPS). The processor performs it as a
   unit when it does not cross a cache line, and the image relies on that for 16-byte values other threads read. A volatile
   128-bit integer access would be split into two 8-byte halves (observed: start-up loads that never complete). */
static inline __attribute__((always_inline)) u128 lift_guest_load128(u64 address) { return fgo_guest_load128(GADDR(address)); }
static inline __attribute__((always_inline)) void lift_guest_store128(u64 address,u128 value) { fgo_guest_store128(GADDR(address),value); }
typedef struct {
    u64 address,old;      /* operand address; operand value this bracket has read or written last */
    unsigned bytes;
    int have,failed,stored;
    void *resume;         /* the bracket's start, for re-execution */
    u8 gpr[0x100];        /* general registers (register space 0x000..0x0ff) */
    u8 flags[0x80];       /* flags (register space 0x200..0x27f) */
    u8 local_flags[12];   /* the function's local arithmetic flags (FGO_LIFT_LOCAL_FLAGS, portable_instr.h) */
} lift_atomic_state;

static inline __attribute__((always_inline)) void lift_atomic_fence(void) { fgo_guest_full_fence(); }
static inline __attribute__((always_inline)) void lift_atomic_open(cpu_t *s,lift_atomic_state *tx,u64 address,unsigned bytes) {
    tx->address=address;tx->bytes=bytes;
    __builtin_memcpy(tx->gpr,s->r,sizeof tx->gpr);__builtin_memcpy(tx->flags,s->r+0x200,sizeof tx->flags);
}
static inline __attribute__((always_inline)) void lift_atomic_rewind(cpu_t *s,const lift_atomic_state *tx) {
    __builtin_memcpy(s->r,tx->gpr,sizeof tx->gpr);__builtin_memcpy(s->r+0x200,tx->flags,sizeof tx->flags);
}
static inline __attribute__((always_inline)) u64 lift_atomic_load(cpu_t *s,lift_atomic_state *tx,u64 address,unsigned bytes) {
    if(address!=tx->address || bytes!=tx->bytes)fgo_lift_atomic_violation(s,address,bytes);
    if(!tx->have) {
#if FGO_GUEST_ORDERED
        tx->old=fgo_guest_atomic_read(GADDR(address),bytes); /* single-copy atomic at the operand's alignment */
#else
        switch(bytes) {
        case 1: tx->old=LIFT_GUEST_LOAD8(address);break;
        case 2: tx->old=LIFT_GUEST_LOAD16(address);break;
        case 4: tx->old=LIFT_GUEST_LOAD32(address);break;
        default: tx->old=LIFT_GUEST_LOAD64(address);break;
        }
#endif
        tx->have=1;
    }
    return tx->old;
}
/* The pointer casts select the operand width; the guest chose the alignment and x86 executes it at any alignment. */
#define LIFT_ATOMIC_COMMIT(T) do { \
        T lift_expected=(T)tx->old,lift_desired=(T)value; \
        if(!tx->have) { __atomic_exchange_n((T *)GADDR(address),lift_desired,__ATOMIC_SEQ_CST);tx->have=1;tx->old=lift_desired; } \
        else if(__atomic_compare_exchange_n((T *)GADDR(address),&lift_expected,lift_desired,0,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST))tx->old=lift_desired; \
        else tx->failed=1; \
    } while(0)
static inline __attribute__((always_inline)) void lift_atomic_store(cpu_t *s,lift_atomic_state *tx,u64 address,unsigned bytes,u64 value) {
    if(address!=tx->address || bytes!=tx->bytes)fgo_lift_atomic_violation(s,address,bytes);
    if(tx->failed)return;     /* this attempt is already void and will be executed again */
#if FGO_GUEST_ORDERED
    if(!tx->have) { fgo_guest_atomic_exchange(GADDR(address),bytes,value);tx->have=1;tx->old=value&fgo_gmo_mask(bytes); }
    else if(fgo_guest_atomic_cas(GADDR(address),bytes,tx->old,value,0))tx->old=value&fgo_gmo_mask(bytes);
    else tx->failed=1;
    tx->stored=1;
    return;
#endif
    switch(bytes) {
    case 1: LIFT_ATOMIC_COMMIT(u8);break;
    case 2: LIFT_ATOMIC_COMMIT(u16);break;
    case 4: LIFT_ATOMIC_COMMIT(u32);break;
    default: LIFT_ATOMIC_COMMIT(u64);break;
    }
    tx->stored=1;
}
#undef LIFT_ATOMIC_COMMIT

/* Locals of every translated function (LIFT_ENTER, portable_instr.h). lift_atomic_in is never address-taken, so outside a
   bracket the compiler knows it is 0 and an ordinary access is just the load or store. */
#define LIFT_ATOMIC_LOCALS int lift_atomic_in=0; lift_atomic_state lift_atomic_tx;
#ifdef FGO_LIFT_LOCAL_FLAGS
#define LIFT_ATOMIC_SAVE_LOCAL_FLAGS() __builtin_memcpy(lift_atomic_tx.local_flags,lift_fl,sizeof lift_fl)
#define LIFT_ATOMIC_RESTORE_LOCAL_FLAGS() __builtin_memcpy(lift_fl,lift_atomic_tx.local_flags,sizeof lift_fl)
#else
#define LIFT_ATOMIC_SAVE_LOCAL_FLAGS() ((void)0)
#define LIFT_ATOMIC_RESTORE_LOCAL_FLAGS() ((void)0)
#endif
#define fgo_lift_atomic_begin(s,addr,width,rva,kind) \
    fgo_lift_atomic_enter((s),(u64)(addr),(width),(rva),(kind)); \
    lift_atomic_open((s),&lift_atomic_tx,(u64)(addr),(width)); LIFT_ATOMIC_SAVE_LOCAL_FLAGS(); \
    lift_atomic_tx.resume=&&lift_atomic_again_##rva; \
    lift_atomic_again_##rva: lift_atomic_in=1;lift_atomic_tx.have=0;lift_atomic_tx.failed=0;lift_atomic_tx.stored=0
#define fgo_lift_atomic_end(s) do { \
        lift_atomic_in=0; \
        if(__builtin_expect(lift_atomic_tx.failed,0)) { lift_atomic_rewind((s),&lift_atomic_tx);LIFT_ATOMIC_RESTORE_LOCAL_FLAGS();fgo_lift_atomic_retry((s));goto *lift_atomic_tx.resume; } \
        if(!lift_atomic_tx.stored || FGO_GUEST_ORDERED)lift_atomic_fence(); \
    } while(0)

#undef LD8
#undef LD16
#undef LD32
#undef LD64
#undef LD128
#undef ST8
#undef ST16
#undef ST32
#undef ST64
#undef ST128
#undef GR8
#undef GR16
#undef GR32
#undef GR64
#undef GR128
#define LIFT_LOAD8(a) LIFT_GUEST_LOAD8(a)
#define LIFT_LOAD16(a) LIFT_GUEST_LOAD16(a)
#define LIFT_LOAD32(a) LIFT_GUEST_LOAD32(a)
#define LIFT_LOAD64(a) LIFT_GUEST_LOAD64(a)
#define LIFT_STORE8(a,v) fgo_guest_store8(GADDR(a),(u8)(v))
#define LIFT_STORE16(a,v) fgo_guest_store16(GADDR(a),(u16)(v))
#define LIFT_STORE32(a,v) fgo_guest_store32(GADDR(a),(u32)(v))
#define LIFT_STORE64(a,v) fgo_guest_store64(GADDR(a),(u64)(v))
#define LD8(a) (lift_atomic_in ? (u8)lift_atomic_load(s,&lift_atomic_tx,(u64)(a),1) : LIFT_LOAD8(a))
#define LD16(a) (lift_atomic_in ? (u16)lift_atomic_load(s,&lift_atomic_tx,(u64)(a),2) : LIFT_LOAD16(a))
#define LD32(a) (lift_atomic_in ? (u32)lift_atomic_load(s,&lift_atomic_tx,(u64)(a),4) : LIFT_LOAD32(a))
#define LD64(a) (lift_atomic_in ? (u64)lift_atomic_load(s,&lift_atomic_tx,(u64)(a),8) : LIFT_LOAD64(a))
#define LD128(a) lift_guest_load128((u64)(a))
#define ST8(a,v) (lift_atomic_in ? lift_atomic_store(s,&lift_atomic_tx,(u64)(a),1,(u64)(u8)(v)) : LIFT_STORE8(a,v))
#define ST16(a,v) (lift_atomic_in ? lift_atomic_store(s,&lift_atomic_tx,(u64)(a),2,(u64)(u16)(v)) : LIFT_STORE16(a,v))
#define ST32(a,v) (lift_atomic_in ? lift_atomic_store(s,&lift_atomic_tx,(u64)(a),4,(u64)(u32)(v)) : LIFT_STORE32(a,v))
#define ST64(a,v) (lift_atomic_in ? lift_atomic_store(s,&lift_atomic_tx,(u64)(a),8,(u64)(v)) : LIFT_STORE64(a,v))
#define ST128(a,v) lift_guest_store128((u64)(a),(u128)(v))
#define GR8(a) LD8(a)
#define GR16(a) LD16(a)
#define GR32(a) LD32(a)
#define GR64(a) LD64(a)
#define GR128(a) LD128(a)
#endif
#endif
