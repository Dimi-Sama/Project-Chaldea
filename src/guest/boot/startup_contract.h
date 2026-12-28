#ifndef FGO_BOOT_STARTUP_CONTRACT_H
#define FGO_BOOT_STARTUP_CONTRACT_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Narrow owned state for C03/C07/C12, reviewed BOOT-R1 09f2e8c.
   These host views are not register/guest-address casts or a universal CRT ABI. */
enum { FGO_BOOT_STARTUP_VERSION=1,FGO_BOOT_STARTUP_MAX_ARGS=32,
       FGO_BOOT_STARTUP_MAX_ENV=32,FGO_BOOT_STARTUP_STRING_BYTES=1024 };
enum { FGO_BOOT_STARTUP_BACKEND_UNAVAILABLE=0,FGO_BOOT_STARTUP_BACKEND_NATIVE_LOCAL=1 };
enum { FGO_BOOT_ARGV_NONE=0,FGO_BOOT_ARGV_UNEXPANDED=1,FGO_BOOT_ARGV_EXPANDED=2,
       FGO_BOOT_ARGV_NOT_CONFIGURED=3 };
enum { FGO_BOOT_APP_UNKNOWN=0,FGO_BOOT_APP_CONSOLE=1,FGO_BOOT_APP_GUI=2 };
typedef struct fgo_boot_startup fgo_boot_startup;
typedef struct {
    uint32_t interface_version,backend;
    int32_t argc;
    const char *const *argv; /* Copied owned arguments, including argv[0]. */
    uint32_t environment_count;
    const char *const *environment; /* Copied owned NAME=value; zero means empty.
                                      Never inherits or discovers host environment. */
} fgo_boot_startup_desc;
typedef struct {
    int32_t *host_argc_cell;
    char ***host_argv_cell;
    char **host_initial_environment;
    /* Borrowed until destroy. Profile must explicitly convert/register these
       host memory spans in its established guest-address model. */
} fgo_boot_startup_cells;
typedef struct {
    uint32_t interface_version,backend,argv_mode,environment_initialized,app_type;
    uint32_t winsock_references,com_references,timer_requests;
    uint64_t guest_math_handler,guest_invalid_parameter_handler,guest_unhandled_filter;
} fgo_boot_startup_snapshot;
typedef struct {
    int32_t native_result;
    uint16_t version,highest_version,max_sockets,max_udp_datagram;
    const void *borrowed_vendor_information; /* Opaque host data, never dereferenced
                                               or interpreted as a guest address. */
    char description[257],system_status[129];
} fgo_boot_wsa_result;

/* Owner serialized. Copied argument/environment cells and opaque guest callback
   records are portable; NATIVE_LOCAL permits only services implemented by the
   host. Unsupported platform operations remain UNAVAILABLE even when context
   creation succeeds. Each actual native startup/timer acquisition is balanced
   on destruction on the creating thread.
   Backend UNAVAILABLE supplies explicit failure, never fake WSA/COM/timer success.
   No sockets, connection, discovery, service/process launch or crypto operation. */
fgo_status fgo_boot_startup_create(const fgo_boot_startup_desc *,fgo_boot_startup **out);
fgo_status fgo_boot_startup_destroy(fgo_boot_startup *);
fgo_status fgo_boot_startup_get_cells(fgo_boot_startup *,fgo_boot_startup_cells *out);
fgo_status fgo_boot_startup_get_snapshot(const fgo_boot_startup *,fgo_boot_startup_snapshot *out);
/* Configure NONE or explicit UNEXPANDED argument table. Wildcard expansion is
   unsupported: expanded request returns UNAVAILABLE/native EINVAL, no mutation. */
fgo_status fgo_boot_startup_configure_argv(fgo_boot_startup *,uint32_t mode,int32_t *native_result);
fgo_status fgo_boot_startup_initialize_environment(fgo_boot_startup *,int32_t *native_result);
fgo_status fgo_boot_startup_set_app_type(fgo_boot_startup *,uint32_t app_type);
/* Opaque GUEST callback addresses only. Stored/returned, never installed in the
   host CRT/OS, cast to a native function, or called. SetUnhandledExceptionFilter
   bridge must use the last method instead of forwarding arbitrary guest code. */
fgo_status fgo_boot_startup_set_guest_math_handler(fgo_boot_startup *,uint64_t guest_callback);
fgo_status fgo_boot_startup_set_guest_invalid_handler(fgo_boot_startup *,uint64_t guest_callback,uint64_t *previous);
fgo_status fgo_boot_startup_set_guest_unhandled_filter(fgo_boot_startup *,uint64_t guest_callback,uint64_t *previous);

/* Actual platform calls are privately typed. Valid calls fill native-result
   outputs even on backend failure: OK native success; DRIVER_ERROR native
   failure; UNAVAILABLE no backend. No success means merely 'adapter exists'. */
fgo_status fgo_boot_startup_wsa_startup(fgo_boot_startup *,uint16_t requested_version,fgo_boot_wsa_result *out);
fgo_status fgo_boot_startup_wsa_cleanup(fgo_boot_startup *,int32_t *native_result);
fgo_status fgo_boot_startup_wsa_last_error(fgo_boot_startup *,int32_t *native_result);
fgo_status fgo_boot_startup_co_initialize(fgo_boot_startup *,uint32_t flags,int32_t *native_result);
fgo_status fgo_boot_startup_co_uninitialize(fgo_boot_startup *);
fgo_status fgo_boot_startup_time_begin(fgo_boot_startup *,uint32_t milliseconds,uint32_t *native_result);
fgo_status fgo_boot_startup_time_end(fgo_boot_startup *,uint32_t milliseconds,uint32_t *native_result);

/* _initterm_e/_initterm stay in the proved runner's geh_callback dispatcher:
   visit non-null addresses in order; _initterm_e stops at first nonzero.
   _initialize_onexit_table/_register_onexit_function/_crt_atexit and TLS-exit
   callbacks stay in that SAME existing guest exit mechanism, newest first.
   This module neither creates a second exit table nor invokes exit callbacks.
   Unsupported quick-exit semantics must not be answered by a constant zero. */
#ifdef __cplusplus
}
#endif
#endif
