#ifndef FGO_RUNTIME_H
#define FGO_RUNTIME_H
#include "portable.h"
#include "graphics.h"
#include "devices.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Owned host-neutral API version. This is not ago.exe's guest ABI. */
enum { FGO_RUNTIME_API_VERSION=1, FGO_ROOT_DATA=0, FGO_ROOT_STATE=1, FGO_ROOT_CACHE=2, FGO_ROOT_LOG=3 };
enum { FGO_RUNTIME_CREATED=0, FGO_RUNTIME_STARTING=1, FGO_RUNTIME_RUNNING=2,
       FGO_RUNTIME_STOPPING=3, FGO_RUNTIME_STOPPED=4, FGO_RUNTIME_FAILED=5 };
typedef struct fgo_runtime fgo_runtime;
typedef struct { uint32_t version,width,height,backend,target_fps; } fgo_runtime_config;
typedef struct {
    const char *data_root_utf8;       /* Existing read-only data directory. */
    const char *writable_root_utf8;   /* Explicit owned root; creates state/cache/log. */
    fgo_runtime_config config;
    fgo_diagnostics diagnostics;
    fgo_capture_fn capture; void *capture_user;
    uint64_t startup_timeout_ns;
} fgo_runtime_desc;
typedef struct {
    const char *name; void *user;
    fgo_status (*start)(void *user);
    fgo_status (*ready)(void *user); /* OK ready; UNAVAILABLE pending; other error. */
    void (*stop)(void *user);        /* Exactly once per successful start, reverse order. */
} fgo_service;
typedef struct {
    uint32_t interface_version; void *user;
    fgo_status (*boot)(void *user, fgo_runtime *runtime);
    fgo_status (*step)(void *user, fgo_runtime *runtime, uint32_t *continue_running);
    void (*shutdown)(void *user, fgo_runtime *runtime);
} fgo_core_api;
/* Lifecycle functions reject reentry from service/core/diagnostic callbacks.
   All runtime calls remain caller serialized; this is not a cross-thread lock. */
void fgo_runtime_config_default(fgo_runtime_config *);
/* Strict owned key=value model; transactional parse, no Scooby JSON/segatools ABI. */
fgo_status fgo_runtime_config_parse(const char *utf8, uint32_t bytes, fgo_runtime_config *);
fgo_status fgo_runtime_config_load(const char *data_root_utf8, const char *relative, fgo_runtime_config *);
fgo_status fgo_runtime_create(const fgo_runtime_desc *, fgo_runtime **);
fgo_status fgo_runtime_add_service(fgo_runtime *, const fgo_service *);
fgo_status fgo_runtime_start(fgo_runtime *);
fgo_status fgo_runtime_poll(fgo_runtime *);
fgo_status fgo_runtime_stop(fgo_runtime *);
fgo_status fgo_runtime_destroy(fgo_runtime *);
uint32_t fgo_runtime_state(const fgo_runtime *);
const fgo_runtime_config *fgo_runtime_configuration(const fgo_runtime *);
/* Relative paths use '/' and reject traversal/reparse paths. DATA writes fail.
   Caller supplies trusted canonical roots without short-name/hard-link aliases
   between data and writable storage; this is not a hostile filesystem sandbox. */
fgo_status fgo_runtime_read(fgo_runtime *, uint32_t root, const char *relative, void *, uint64_t capacity, uint64_t *bytes);
fgo_status fgo_runtime_write(fgo_runtime *, uint32_t root, const char *relative, const void *, uint64_t bytes);
/* Owned save-store host seam, STATE only, same path/alias guards as ordinary IO.
   Missing save is UNAVAILABLE, failures remain explicit. Caller serialized. */
fgo_status fgo_runtime_save_read(fgo_runtime *, const char *relative, void *, uint64_t capacity, uint64_t *bytes);
fgo_status fgo_runtime_save_replace(fgo_runtime *, const char *relative, const void *, uint64_t bytes);
fgo_status fgo_runtime_log(fgo_runtime *, uint32_t severity, const char *subsystem, const char *message);
uint64_t fgo_runtime_monotonic_ns(void);
/* Borrowed runtime-owned handles; serialized on runtime/device owner thread. */
fgo_input *fgo_runtime_input(fgo_runtime *);
fgo_deck *fgo_runtime_deck(fgo_runtime *);
fgo_channel *fgo_runtime_messages(fgo_runtime *);
fgo_device *fgo_runtime_graphics(fgo_runtime *);
/* Calls shutdown once even after a failed boot; caller then stops runtime services. */
fgo_status fgo_runtime_execute(fgo_runtime *, const fgo_core_api *, uint32_t max_steps, uint32_t *completed_steps);
#ifdef __cplusplus
}
#endif
#endif
