#ifndef FGO_BOOT_REGISTRY_H
#define FGO_BOOT_REGISTRY_H
#include "runtime.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Owned runtime contracts only. These identifiers are NOT recovered import ABIs. */
enum { FGO_BOOT_REGISTRY_VERSION=1, FGO_BOOT_BINDING_CAPACITY=64,
       FGO_BOOT_REGISTRY_TRACE_CAPACITY=128, FGO_BOOT_MODULE_BYTES=96,
       FGO_BOOT_SYMBOL_BYTES=160, FGO_BOOT_ID_BYTES=128 };
enum {
    FGO_BOOT_CAT_CRT=1,FGO_BOOT_CAT_FS,FGO_BOOT_CAT_RESOURCE_IO,FGO_BOOT_CAT_TIME,
    FGO_BOOT_CAT_THREAD,FGO_BOOT_CAT_SYNC,FGO_BOOT_CAT_ATOMIC,FGO_BOOT_CAT_PROCESS_ENV,
    FGO_BOOT_CAT_RENDERER,FGO_BOOT_CAT_INPUT,FGO_BOOT_CAT_MEDIA,FGO_BOOT_CAT_SERVICE_IPC,
    FGO_BOOT_CAT_DIAGNOSTICS
};
enum {
    FGO_BOOT_SIG_UNRESOLVED=0,FGO_BOOT_SIG_OWNED_FS_READ_V1,
    FGO_BOOT_SIG_OWNED_FS_WRITE_V1,FGO_BOOT_SIG_OWNED_LOG_V1,
    FGO_BOOT_SIG_OWNED_MONOTONIC_V1,FGO_BOOT_SIG_OWNED_INPUT_POLL_V1,
    FGO_BOOT_SIG_OWNED_RENDERER_BORROW_V1,FGO_BOOT_SIG_OWNED_CONFIG_BORROW_V1
};
enum { FGO_BOOT_GUEST_UNCONFIRMED=0,FGO_BOOT_GUEST_CONFIRMED=1 };
enum { FGO_BOOT_OWNERSHIP_BORROWED_CONTEXT=1 };
enum { FGO_BOOT_FAILURE_STATUS=1,FGO_BOOT_FAILURE_ZERO_UNAVAILABLE=2,
       FGO_BOOT_FAILURE_NULL_UNAVAILABLE=3 };
enum { FGO_BOOT_EVENT_BIND=1,FGO_BOOT_EVENT_LOOKUP,FGO_BOOT_EVENT_OWNED_CALL,
       FGO_BOOT_EVENT_GUEST_REQUIRE,FGO_BOOT_EVENT_REJECT };
enum { FGO_BOOT_REASON_NONE=0,FGO_BOOT_REASON_DESCRIPTOR,FGO_BOOT_REASON_VERSION,
       FGO_BOOT_REASON_UNSUPPORTED,FGO_BOOT_REASON_PROVIDER,FGO_BOOT_REASON_DUPLICATE,
       FGO_BOOT_REASON_CAPACITY,FGO_BOOT_REASON_MISSING,FGO_BOOT_REASON_SIGNATURE,
       FGO_BOOT_REASON_GUEST_UNCONFIRMED,FGO_BOOT_REASON_GUEST_SIGNATURE,
       FGO_BOOT_REASON_REENTRY,FGO_BOOT_REASON_PROVIDER_RESULT };

typedef struct fgo_boot_registry fgo_boot_registry;
typedef struct { const char *module,*symbol; uint64_t declared_import_rva; } fgo_boot_import_key;
typedef fgo_status (*fgo_boot_fs_read_fn)(fgo_runtime *,uint32_t,const char *,void *,uint64_t,uint64_t *);
typedef fgo_status (*fgo_boot_fs_write_fn)(fgo_runtime *,uint32_t,const char *,const void *,uint64_t);
typedef fgo_status (*fgo_boot_log_fn)(fgo_runtime *,uint32_t,const char *,const char *);
typedef uint64_t (*fgo_boot_monotonic_fn)(void);
typedef fgo_status (*fgo_boot_input_poll_fn)(const fgo_input *,fgo_input_snapshot *);
typedef fgo_device *(*fgo_boot_renderer_borrow_fn)(fgo_runtime *);
typedef const fgo_runtime_config *(*fgo_boot_config_borrow_fn)(const fgo_runtime *);
typedef union {
    fgo_boot_fs_read_fn read;
    fgo_boot_fs_write_fn write;
    fgo_boot_log_fn log;
    fgo_boot_monotonic_fn monotonic;
    fgo_boot_input_poll_fn input_poll;
    fgo_boot_renderer_borrow_fn renderer_borrow;
    fgo_boot_config_borrow_fn config_borrow;
} fgo_boot_typed_provider;

/* All descriptor strings are copied into bounded registry-owned storage.
   Runtime/input contexts and returned opaque device/config handles are borrowed.
   Caller keeps them alive, serialized on their existing owners, until registry
   destruction. No native graphics, thread, process or synchronization handle is
   exposed or converted. Failure policy describes the OWNED invocation only. */
typedef struct {
    uint32_t version,category,owned_signature,ownership,failure_policy;
    fgo_boot_import_key import;
    fgo_boot_typed_provider provider;
    fgo_runtime *runtime;
    const fgo_input *input;
    const char *source_evidence_id,*owned_test_id,*ownership_id,*failure_id;
    /* Supplied by a separately reviewed guest ABI ledger. A caller assertion
       is not an ABI proof; this registry cannot review evidence documents.
       No ABI is inferred from module/symbol/RVA or the owned function type. */
    uint32_t guest_confirmation;
    uint64_t guest_signature_id;
    const char *guest_evidence_id;
} fgo_boot_binding_desc;

typedef struct {
    uint32_t version,category,owned_signature,ownership,failure_policy,guest_confirmation;
    uint64_t declared_import_rva,guest_signature_id;
    char module[FGO_BOOT_MODULE_BYTES],symbol[FGO_BOOT_SYMBOL_BYTES];
    char source_evidence_id[FGO_BOOT_ID_BYTES],owned_test_id[FGO_BOOT_ID_BYTES];
    char ownership_id[FGO_BOOT_ID_BYTES],failure_id[FGO_BOOT_ID_BYTES],guest_evidence_id[FGO_BOOT_ID_BYTES];
} fgo_boot_binding_info;
typedef struct {
    uint64_t sequence,declared_import_rva,guest_signature_id;
    uint32_t operation,status,reason,category,owned_signature;
    char module[FGO_BOOT_MODULE_BYTES],symbol[FGO_BOOT_SYMBOL_BYTES];
    /* This is a registry/owned-provider event, never actual guest execution.
       Metadata RVA is not an observed PC; no BOOT stage or executed-RVA flag. */
} fgo_boot_registry_event;

fgo_status fgo_boot_registry_create(fgo_boot_registry **out);
fgo_status fgo_boot_registry_destroy(fgo_boot_registry *);
fgo_status fgo_boot_registry_bind(fgo_boot_registry *,const fgo_boot_binding_desc *);
fgo_status fgo_boot_registry_lookup(fgo_boot_registry *,const fgo_boot_import_key *,
    uint32_t category,uint32_t owned_signature,fgo_boot_binding_info *out);
/* Evidence check only: does NOT execute or translate a guest import. Unknown
   evidence always returns UNAVAILABLE, leaving out unchanged. Conversion of
   guest arguments/results belongs to a separately evidenced profile bridge. */
fgo_status fgo_boot_registry_require_guest(fgo_boot_registry *,const fgo_boot_import_key *,
    uint32_t category,uint32_t owned_signature,uint64_t guest_signature_id,fgo_boot_binding_info *out);
/* Ordered snapshot of the rolling bounded registry ring. Oldest records are
   evicted when full; dropped records are explicit. Too-small output is INVALID
   with all caller outputs unchanged. Registry remains caller-serialized. */
fgo_status fgo_boot_registry_trace(const fgo_boot_registry *,fgo_boot_registry_event *,
    uint32_t capacity,uint32_t *count,uint64_t *dropped);

/* Typed owned calls. Missing provider/signature/guest evidence is never a
   success stub. These functions do not infer or invoke any original guest ABI.
   On rejection before invocation, output arguments remain unchanged. */
fgo_status fgo_boot_registry_read(fgo_boot_registry *,const fgo_boot_import_key *,uint32_t root,
    const char *relative,void *bytes,uint64_t capacity,uint64_t *read_bytes);
fgo_status fgo_boot_registry_write(fgo_boot_registry *,const fgo_boot_import_key *,uint32_t root,
    const char *relative,const void *bytes,uint64_t count);
fgo_status fgo_boot_registry_log(fgo_boot_registry *,const fgo_boot_import_key *,uint32_t severity,
    const char *subsystem,const char *message);
fgo_status fgo_boot_registry_monotonic(fgo_boot_registry *,const fgo_boot_import_key *,uint64_t *ns);
fgo_status fgo_boot_registry_input(fgo_boot_registry *,const fgo_boot_import_key *,fgo_input_snapshot *out);
fgo_status fgo_boot_registry_renderer(fgo_boot_registry *,const fgo_boot_import_key *,fgo_device **out);
fgo_status fgo_boot_registry_config(fgo_boot_registry *,const fgo_boot_import_key *,const fgo_runtime_config **out);
/* Explicit opt-in registration of the seven actual owned runtime providers.
   Module=fgo.owned.runtime, symbol=the corresponding runtime function, RVA=0.
   No guest confirmation is supplied; every guest require remains UNAVAILABLE.
   Empty registry required; failed setup leaves no partial bindings. */
fgo_status fgo_boot_registry_bind_owned_runtime(fgo_boot_registry *,fgo_runtime *);

#ifdef __cplusplus
}
#endif
#endif
