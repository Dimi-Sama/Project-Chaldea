#ifndef FGO_GUEST_EXTENSION_POINTS_H
#define FGO_GUEST_EXTENSION_POINTS_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Typed extension seam for guest profiles; the implementation is profile-owned.
   These tags are existing R3 owned types from guest_eh.h/lift_rt.h.
   Opaque types avoid inventing an exception object, unwind cursor, personality
   request or register layout. P2 installs no table; P3's distinct profile does. */
typedef struct cpu fgo_guest_eh_cpu;
typedef struct geh_host fgo_guest_eh_host;
typedef struct geh_stats fgo_guest_eh_stats;
typedef struct geh_walk_frame fgo_guest_eh_walk_frame;
enum { FGO_GUEST_EH_EXTENSION_VERSION = 1 };
typedef int32_t (*fgo_guest_eh_walk_fn)(const fgo_guest_eh_walk_frame *, void *);
typedef struct {
    uint32_t interface_version;
    void (*initialize)(const fgo_guest_eh_host *);
    void (*reset_outer_call)(fgo_guest_eh_cpu *);
    const fgo_guest_eh_stats *(*statistics)(void);
    void (*raise_guest)(fgo_guest_eh_cpu *,uint64_t object_va,uint64_t throw_info_va,
                        uint64_t control_pc_va,uint64_t stack_floor_va);
    int32_t (*walk_guest)(fgo_guest_eh_cpu *,uint64_t control_pc_va,
                          fgo_guest_eh_walk_fn,void *walk_user);
} fgo_guest_eh_extensions;
/* Mirrors evidenced geh_init/reset/get_stats/throw/walk operations. Bridge code
   must use compatible R3 types/widths, not cast callback pointers.
   Every *_va is a guest address, not a host pointer or native handle.
   raise_guest requires caller-after-return state (RSP above return address);
   control_pc is the unadjusted guest return address, stack_floor 0 means RSP.
   object_va==throw_info_va==0 requests rethrow, not a new empty object.

   The opaque host profile supplies image base (HEADERS as well as sections),
   root sentinel, translated call resolver, language-handler classifier, event
   sink and non-returning terminate/fatal sinks. See pinned R3 guest_eh.h.
   reset_outer_call is only before an outermost call with no live catches.
   R3 uses global single-thread state; this table adds no concurrency.

   Activation requires EH-extended cpu_t, generated resume labels and post-call
   pending protocol in eh_instr.h. An R2-only cpu_t is insufficient; do not
   reinterpret or append to a live R2 object to enable EH.
   Null table means absent. P2 neither links nor executes R3 EH; P3 activates
   this table only inside its separate EH-capable guest profile.
   Host abort/longjmp on R2 failure is not guest throw/cleanup/resume. */
/* Separate R4 table: e92ff35's per-thread/root-catch/callback protocol.
   These opaque arguments MUST be from the separately compiled R4 profile,
   never a live R2/R3 object or a universal STL ABI. Storage and tables are
   borrowed until profile shutdown after all owned workers join. */
enum { FGO_GUEST_R4_EXTENSION_VERSION=4 };
typedef struct fgo_guest_r4_extensions {
    uint32_t interface_version;
    void (*initialize)(const fgo_guest_eh_host *);
    uint64_t (*thread_bytes)(void);
    void (*thread_initialize)(fgo_guest_eh_cpu *,void *storage);
    void (*reset_outer_call)(fgo_guest_eh_cpu *);
    const fgo_guest_eh_stats *(*statistics)(fgo_guest_eh_cpu *);
    void (*set_root_catch)(fgo_guest_eh_cpu *,int32_t enabled);
    int32_t (*escaped)(fgo_guest_eh_cpu *,uint64_t *object,uint64_t *throw_info);
    void (*escaped_destroy)(fgo_guest_eh_cpu *);
    int32_t (*callback)(fgo_guest_eh_cpu *,uint64_t pc,uint64_t target,
                        uint64_t a1,uint64_t a2,uint64_t a3,uint64_t a4,uint64_t *result);
} fgo_guest_r4_extensions;
struct fgo_runtime;
const fgo_guest_r4_extensions *fgo_runtime_guest_r4_extensions(const struct fgo_runtime *);
/* Owner-serialized binding; no callback/lifecycle reentry. Caller retains the
   versioned table through guest shutdown and unregisters with NULL before free.
   Competing/wrong-version/partial registrations fail explicitly. */
fgo_status fgo_runtime_register_guest_r4_extensions(struct fgo_runtime *,const fgo_guest_r4_extensions *);
/* R5 SAX reservation. Reported missing capabilities require separate ABI and
   execution evidence: no handler object/vftable fields or callbacks invented. */
typedef struct fgo_guest_r5_sax_extensions fgo_guest_r5_sax_extensions;
const fgo_guest_r5_sax_extensions *fgo_runtime_guest_r5_sax_extensions(const struct fgo_runtime *);
#ifdef __cplusplus
}
#endif
#endif
