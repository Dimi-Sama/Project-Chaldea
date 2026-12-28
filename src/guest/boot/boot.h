#ifndef FGO_BOOT_PROFILE_H
#define FGO_BOOT_PROFILE_H
#include "runtime.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct fgo_boot_profile fgo_boot_profile;
enum { FGO_BOOT_PROFILE_VERSION=1, FGO_BOOT_TRACE_CAPACITY=64 };
enum {
    FGO_BOOT_EVENT_HOST_BIND=1, FGO_BOOT_EVENT_GATE_REJECTED,
    FGO_BOOT_EVENT_IMPORT_REJECTED, FGO_BOOT_EVENT_HOST_READ,
    FGO_BOOT_EVENT_HOST_WRITE, FGO_BOOT_EVENT_HOST_INPUT,
    FGO_BOOT_EVENT_HOST_GRAPHICS, FGO_BOOT_EVENT_HOST_CLOSE
};
enum { FGO_BOOT_GATE_EVIDENCE_PENDING=1, FGO_BOOT_GATE_EXECUTOR_ABSENT=2 };
/* This is evidence metadata, not a CPU/register/import ABI. Caller claims can
   never enable execution: this build has no reviewed BOOT guest executor. */
typedef struct {
    uint32_t version, source_pinned, blocker_ledger_present;
    uint32_t import_signature_tests_passed, atomic_semantics_proven;
} fgo_boot_evidence;
typedef struct {
    uint32_t interface_version;
    fgo_runtime *runtime; /* Borrowed through profile destruction. */
    const char *work_image_utf8; /* Diagnostic identity only; never opened. */
    const fgo_boot_evidence *evidence; /* Copied metadata only. */
} fgo_boot_profile_desc;
typedef struct {
    uint64_t sequence;
    uint32_t kind, status, slot_rva;
    /* Zero throughout this host scaffold: no real guest PC/milestone occurred. */
    uint32_t actual_guest_execution;
    char module[48],symbol[160],detail[192];
} fgo_boot_event;
typedef struct {
    uint32_t interface_version, gate, execution_status, closed;
    uint32_t image_opened, image_mapped, guest_cpu_created, guest_stack_created;
    uint32_t actual_milestones_mask, original_instructions_executed;
    uint64_t translated_entries, guest_calls, trace_events, trace_dropped;
    uint64_t host_reads,host_writes,host_input_polls,host_graphics_bindings;
    fgo_boot_evidence evidence;
} fgo_boot_profile_stats;
typedef struct {
    uint32_t context_released, image_resources_released, stack_resources_released;
    uint32_t guest_cpu_resources_released, guest_threads_joined;
    uint32_t actual_guest_execution;
} fgo_boot_teardown;
/* Windows owner-thread implementation. Returns UNAVAILABLE with an owned
   diagnostic-only context in *out for an unverified/absent executor. Caller
   must destroy that context. INVALID/IO_ERROR leave *out null. No image,
   generated pool, CRT initializer, guest CPU, import or instruction is used.
   The BOOT profile is distinct from live R2/R3/R4 objects. */
fgo_status fgo_boot_profile_create(const fgo_boot_profile_desc *,fgo_boot_profile **);
fgo_status fgo_boot_profile_execute(fgo_boot_profile *);
fgo_status fgo_boot_profile_snapshot(fgo_boot_profile *,fgo_boot_profile_stats *);
fgo_status fgo_boot_profile_trace(fgo_boot_profile *,uint32_t index,fgo_boot_event *);
/* No original import adapter is registered here. Unknown/unproven identities
   fail explicitly and are recorded as REJECTED, never an executed guest call. */
fgo_status fgo_boot_profile_check_import(fgo_boot_profile *,uint32_t slot,
                                      const char *module,const char *symbol);
/* Host-neutral bindings to already-owned runtime contracts. These do not
   implement the original Win32/CRT/file/graphics/cabinet import signatures. */
fgo_status fgo_boot_host_read(fgo_boot_profile *,uint32_t root,const char *relative,
    void *,uint64_t capacity,uint64_t *bytes);
fgo_status fgo_boot_host_write(fgo_boot_profile *,uint32_t root,const char *relative,
    const void *,uint64_t bytes);
fgo_status fgo_boot_host_input(fgo_boot_profile *,fgo_input_snapshot *);
fgo_status fgo_boot_host_graphics(fgo_boot_profile *,fgo_device **borrowed);
fgo_status fgo_boot_profile_close(fgo_boot_profile *);
/* Bounded JSON written through owned runtime LOG only; relative path uses the
   existing runtime traversal/reparse guard. It is not an original boot trace. */
fgo_status fgo_boot_profile_write_report(fgo_boot_profile *,const char *relative_log_path);
fgo_status fgo_boot_profile_destroy_report(fgo_boot_profile *,fgo_boot_teardown *);
fgo_status fgo_boot_profile_destroy(fgo_boot_profile *);
#ifdef __cplusplus
}
#endif
#endif
