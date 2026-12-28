#ifndef FGO_CABINET_SERVICE_H
#define FGO_CABINET_SERVICE_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif

/* C01, BOOT-R1 commit 09f2e8c: an owned boundary decision, not a recovered
   Manager, daemon, encrypted-channel or authentication ABI. */
enum { FGO_CABINET_SERVICE_VERSION=1,FGO_CABINET_PROVIDER_LABEL_BYTES=96 };
enum {
    FGO_CABINET_EXTERNAL_EXISTING_PROVIDER=1,
    FGO_CABINET_PORTABLE_AUTHORIZED_PROVIDER=2, /* Reserved; unimplemented. */
    FGO_CABINET_UNSUPPORTED_PROVIDER=3
};
enum { FGO_CABINET_DIAGNOSTIC_ORDINARY_DEPENDENCIES_ONLY=1 };
enum { FGO_CABINET_DIAGNOSTIC_STARTUP_DEPENDENCY_SKIPPED=1 };
typedef struct fgo_cabinet_service fgo_cabinet_service;

typedef struct {
    uint32_t interface_version,provider_mode;
    /* EXTERNAL mode only: bounded owned descriptive label supplied by caller.
       This is a declaration, not discovery/validation of a running provider.
       Do not put endpoints, credentials, cabinet/keychip identities or tokens
       here. No transport/ready/auth/licensing callback is bound by this API. */
    const char *external_provider_label;
} fgo_cabinet_service_desc;
typedef struct {
    uint32_t interface_version,provider_mode;
    uint32_t transportImplemented,realDependencySatisfied;
    fgo_status protectedBoundaryStatus;
    char externalProviderLabel[FGO_CABINET_PROVIDER_LABEL_BYTES];
} fgo_cabinet_boundary_report;
typedef struct {
    uint32_t interface_version;
    uint32_t scope; /* Must explicitly name ORDINARY_DEPENDENCIES_ONLY. */
} fgo_cabinet_diagnostic_request;
typedef struct {
    uint32_t interface_version,diagnosticMode,provider_mode;
    uint32_t cabinetBoundaryBypassedForDiagnostics;
    uint32_t allowOrdinaryDependencyDiscovery;
    fgo_status realBoundaryStatus;
} fgo_cabinet_diagnostic_decision;

/* All labels copied. State immutable after creation; destruction requires no
   outstanding users. No external process/service is started, stopped, opened,
   patched, impersonated or queried. No socket, IPC, environment discovery or
   cabinet crypto/access-control operation is performed. */
fgo_status fgo_cabinet_service_create(const fgo_cabinet_service_desc *,fgo_cabinet_service **out);
fgo_status fgo_cabinet_service_destroy(fgo_cabinet_service *);
/* Fills the report and returns UNAVAILABLE for every currently defined mode:
   external transport has no evidenced adapter, authorized mode is reserved,
   unsupported mode unavailable. Never synthesizes a real boot dependency. */
fgo_status fgo_cabinet_service_query_boundary(const fgo_cabinet_service *,fgo_cabinet_boundary_report *out);
/* Separately named, explicitly requested diagnostic decision. OK means this
   OWNED decision is accepted, never that protected functionality succeeded.
   It does not mutate provider state or execute a bypass. The executor may skip
   only the startup dependency to inspect later ordinary code under diagnostic
   labeling, and must keep real boot stopped. No excluded security primitive is
   called, answered, replaced or emulated. Invalid requests leave out unchanged. */
fgo_status fgo_cabinet_service_request_diagnostic_startup_dependency_skip(
    const fgo_cabinet_service *,const fgo_cabinet_diagnostic_request *,fgo_cabinet_diagnostic_decision *out);

#ifdef __cplusplus
}
#endif
#endif
