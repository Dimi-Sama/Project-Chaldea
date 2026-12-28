#ifndef FGO_RUNTIME_ADAPTER_CONTRACTS_H
#define FGO_RUNTIME_ADAPTER_CONTRACTS_H
#include "runtime.h"
#include "movie.h"
/* Contract-only optional adapters. No networking, native thread/waitable, media
   or external IPC implementation is installed by P1. Host imports are versioned
   C callbacks, not original executable import signatures or guest register ABI. */
typedef uint64_t fgo_adapter_handle;
typedef uint32_t (*fgo_host_thread_entry)(void *user);
enum { FGO_WAITABLE_MUTEX=1, FGO_WAITABLE_EVENT=2, FGO_NETWORK_TCP=1 };
typedef struct {
    void *user;
    fgo_status (*create)(void *,fgo_host_thread_entry,void *entry_user,fgo_adapter_handle *);
    fgo_status (*join)(void *,fgo_adapter_handle,uint64_t monotonic_deadline_ns,uint32_t *result);
    fgo_status (*waitable_create)(void *,uint32_t kind,fgo_adapter_handle *);
    fgo_status (*wait)(void *,fgo_adapter_handle,uint64_t monotonic_deadline_ns);
    fgo_status (*signal)(void *,fgo_adapter_handle);
    fgo_status (*destroy)(void *,fgo_adapter_handle);
} fgo_thread_adapter;
typedef struct { const char *host_utf8; uint32_t port,transport; } fgo_network_endpoint;
typedef struct {
    void *user;
    fgo_status (*connect)(void *,const fgo_network_endpoint *,uint64_t deadline_ns,fgo_adapter_handle *);
    fgo_status (*send)(void *,fgo_adapter_handle,const uint8_t *,uint32_t bytes,uint32_t *sent);
    fgo_status (*receive)(void *,fgo_adapter_handle,uint8_t *,uint32_t capacity,uint32_t *received);
    fgo_status (*close)(void *,fgo_adapter_handle);
} fgo_network_adapter;
typedef struct {
    void *user;
    fgo_status (*open)(void *,const char *logical_media_path,fgo_adapter_handle *);
    fgo_status (*next)(void *,fgo_adapter_handle,fgo_decoded_frame *);
    fgo_status (*close)(void *,fgo_adapter_handle);
    fgo_movie_copy_boundary copy;
} fgo_media_adapter;
typedef struct {
    void *user;
    fgo_status (*open)(void *,const char *logical_service_name,fgo_adapter_handle *);
    fgo_status (*send)(void *,fgo_adapter_handle,const fgo_message *);
    fgo_status (*receive)(void *,fgo_adapter_handle,fgo_message *);
    fgo_status (*close)(void *,fgo_adapter_handle);
} fgo_external_ipc_adapter;
typedef struct {
    uint32_t interface_version;
    fgo_runtime *runtime;
    const fgo_thread_adapter *threads;
    const fgo_network_adapter *network;
    const fgo_media_adapter *media;
    const fgo_external_ipc_adapter *external_ipc;
} fgo_host_imports;
/* A null optional table means absent capability. No fallback/native API is
   implicit. Callers check capability before invoking. Payload spans are borrowed
   only for call duration; adapter handles belong to that table/user, not guest VA.
   Deadline uses runtime monotonic time; timeout/empty/full -> UNAVAILABLE.
   Mutex owner unlock/event reset policy and external transport wire format must
   be specified by each future adapter before activation. No binary layout cast. */
#endif
