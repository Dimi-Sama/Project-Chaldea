#include "cabinet_service.h"
#include <stdlib.h>
#include <string.h>

struct fgo_cabinet_service {
    uint32_t mode;
    char label[FGO_CABINET_PROVIDER_LABEL_BYTES];
};
static int copy_label(char out[FGO_CABINET_PROVIDER_LABEL_BYTES],const char *label) {
    if(!label||!label[0]) return 0;
    for(uint32_t i=0;i<FGO_CABINET_PROVIDER_LABEL_BYTES;i++) {
        unsigned char c=(unsigned char)label[i];
        if(!c) { memcpy(out,label,i+1); return 1; }
        if(c<0x20||c==0x7f) return 0;
    }
    return 0;
}
fgo_status fgo_cabinet_service_create(const fgo_cabinet_service_desc *desc,fgo_cabinet_service **out) {
    if(!desc||!out||desc->interface_version!=FGO_CABINET_SERVICE_VERSION||
       desc->provider_mode<FGO_CABINET_EXTERNAL_EXISTING_PROVIDER||desc->provider_mode>FGO_CABINET_UNSUPPORTED_PROVIDER)
        return FGO_INVALID;
    char label[FGO_CABINET_PROVIDER_LABEL_BYTES]={0};
    if(desc->provider_mode==FGO_CABINET_EXTERNAL_EXISTING_PROVIDER) {
        if(!copy_label(label,desc->external_provider_label)) return FGO_INVALID;
    } else if(desc->external_provider_label&&desc->external_provider_label[0]) return FGO_INVALID;
    fgo_cabinet_service *service=calloc(1,sizeof *service);
    if(!service) return FGO_UNAVAILABLE;
    service->mode=desc->provider_mode; memcpy(service->label,label,sizeof label);
    *out=service; return FGO_OK;
}
fgo_status fgo_cabinet_service_destroy(fgo_cabinet_service *service) {
    if(!service) return FGO_INVALID;
    free(service); return FGO_OK;
}
fgo_status fgo_cabinet_service_query_boundary(const fgo_cabinet_service *service,fgo_cabinet_boundary_report *out) {
    if(!service||!out) return FGO_INVALID;
    fgo_cabinet_boundary_report report={0};
    report.interface_version=FGO_CABINET_SERVICE_VERSION; report.provider_mode=service->mode;
    report.protectedBoundaryStatus=FGO_UNAVAILABLE;
    memcpy(report.externalProviderLabel,service->label,sizeof report.externalProviderLabel);
    /* transportImplemented and realDependencySatisfied remain zero. A label or
       selected provider mode does not establish any running/authorized service. */
    *out=report; return FGO_UNAVAILABLE;
}
fgo_status fgo_cabinet_service_request_diagnostic_startup_dependency_skip(
    const fgo_cabinet_service *service,const fgo_cabinet_diagnostic_request *request,fgo_cabinet_diagnostic_decision *out) {
    if(!service||!request||!out||request->interface_version!=FGO_CABINET_SERVICE_VERSION||
       request->scope!=FGO_CABINET_DIAGNOSTIC_ORDINARY_DEPENDENCIES_ONLY) return FGO_INVALID;
    fgo_cabinet_diagnostic_decision decision={0};
    decision.interface_version=FGO_CABINET_SERVICE_VERSION;
    decision.diagnosticMode=FGO_CABINET_DIAGNOSTIC_STARTUP_DEPENDENCY_SKIPPED;
    decision.provider_mode=service->mode;
    decision.cabinetBoundaryBypassedForDiagnostics=1;
    decision.allowOrdinaryDependencyDiscovery=1;
    decision.realBoundaryStatus=FGO_UNAVAILABLE;
    *out=decision; return FGO_OK;
}
