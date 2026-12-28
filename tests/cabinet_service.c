#include "cabinet_service.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"cabinet boundary line %d: %s\n",__LINE__,#x); return 1; } } while(0)

int main(void) {
    fgo_cabinet_service *service=(fgo_cabinet_service *)(uintptr_t)1;
    fgo_cabinet_service_desc desc={FGO_CABINET_SERVICE_VERSION,FGO_CABINET_UNSUPPORTED_PROVIDER,NULL};
    CHECK(fgo_cabinet_service_create(NULL,&service)==FGO_INVALID&&service==(fgo_cabinet_service *)(uintptr_t)1);
    CHECK(fgo_cabinet_service_create(&desc,NULL)==FGO_INVALID);
    desc.interface_version=2; CHECK(fgo_cabinet_service_create(&desc,&service)==FGO_INVALID); desc.interface_version=1;
    desc.provider_mode=0; CHECK(fgo_cabinet_service_create(&desc,&service)==FGO_INVALID); desc.provider_mode=4;
    CHECK(fgo_cabinet_service_create(&desc,&service)==FGO_INVALID);
    desc.provider_mode=FGO_CABINET_EXTERNAL_EXISTING_PROVIDER;
    CHECK(fgo_cabinet_service_create(&desc,&service)==FGO_INVALID); desc.external_provider_label="";
    CHECK(fgo_cabinet_service_create(&desc,&service)==FGO_INVALID);
    desc.external_provider_label="owned-label\ninvalid"; CHECK(fgo_cabinet_service_create(&desc,&service)==FGO_INVALID);
    char oversized[FGO_CABINET_PROVIDER_LABEL_BYTES+1]; memset(oversized,'x',sizeof oversized); oversized[sizeof oversized-1]=0;
    desc.external_provider_label=oversized; CHECK(fgo_cabinet_service_create(&desc,&service)==FGO_INVALID);
    desc.provider_mode=FGO_CABINET_PORTABLE_AUTHORIZED_PROVIDER; desc.external_provider_label="not-implemented-provider";
    CHECK(fgo_cabinet_service_create(&desc,&service)==FGO_INVALID);
    desc.provider_mode=FGO_CABINET_UNSUPPORTED_PROVIDER; CHECK(fgo_cabinet_service_create(&desc,&service)==FGO_INVALID);
    CHECK(fgo_cabinet_service_destroy(NULL)==FGO_INVALID);

    for(uint32_t mode=FGO_CABINET_EXTERNAL_EXISTING_PROVIDER;mode<=FGO_CABINET_UNSUPPORTED_PROVIDER;mode++) {
        char label[]="owned-test-declaration-only";
        desc=(fgo_cabinet_service_desc){1,mode,mode==FGO_CABINET_EXTERNAL_EXISTING_PROVIDER?label:NULL};
        CHECK(fgo_cabinet_service_create(&desc,&service)==FGO_OK); label[0]='?';
        fgo_cabinet_boundary_report before={0},after={0};
        CHECK(fgo_cabinet_service_query_boundary(service,&before)==FGO_UNAVAILABLE);
        CHECK(before.interface_version==1&&before.provider_mode==mode&&!before.transportImplemented&&!before.realDependencySatisfied);
        CHECK(before.protectedBoundaryStatus==FGO_UNAVAILABLE);
        if(mode==FGO_CABINET_EXTERNAL_EXISTING_PROVIDER) CHECK(!strcmp(before.externalProviderLabel,"owned-test-declaration-only"));
        else CHECK(!before.externalProviderLabel[0]);
        fgo_cabinet_diagnostic_decision decision,saved; memset(&decision,0x55,sizeof decision); saved=decision;
        fgo_cabinet_diagnostic_request request={1,0};
        CHECK(fgo_cabinet_service_request_diagnostic_startup_dependency_skip(service,&request,&decision)==FGO_INVALID&&!memcmp(&decision,&saved,sizeof decision));
        request=(fgo_cabinet_diagnostic_request){2,FGO_CABINET_DIAGNOSTIC_ORDINARY_DEPENDENCIES_ONLY};
        CHECK(fgo_cabinet_service_request_diagnostic_startup_dependency_skip(service,&request,&decision)==FGO_INVALID&&!memcmp(&decision,&saved,sizeof decision));
        request=(fgo_cabinet_diagnostic_request){1,FGO_CABINET_DIAGNOSTIC_ORDINARY_DEPENDENCIES_ONLY};
        CHECK(fgo_cabinet_service_request_diagnostic_startup_dependency_skip(service,NULL,&decision)==FGO_INVALID);
        CHECK(fgo_cabinet_service_request_diagnostic_startup_dependency_skip(NULL,&request,&decision)==FGO_INVALID);
        CHECK(fgo_cabinet_service_request_diagnostic_startup_dependency_skip(service,&request,NULL)==FGO_INVALID);
        CHECK(fgo_cabinet_service_request_diagnostic_startup_dependency_skip(service,&request,&decision)==FGO_OK);
        CHECK(decision.interface_version==1&&decision.provider_mode==mode&&decision.diagnosticMode==FGO_CABINET_DIAGNOSTIC_STARTUP_DEPENDENCY_SKIPPED);
        CHECK(decision.cabinetBoundaryBypassedForDiagnostics==1&&decision.allowOrdinaryDependencyDiscovery==1&&decision.realBoundaryStatus==FGO_UNAVAILABLE);
        CHECK(fgo_cabinet_service_query_boundary(service,&after)==FGO_UNAVAILABLE&&!memcmp(&after,&before,sizeof after));
        CHECK(fgo_cabinet_service_query_boundary(service,NULL)==FGO_INVALID);
        CHECK(fgo_cabinet_service_destroy(service)==FGO_OK);
    }
    fgo_cabinet_boundary_report unchanged,saved_report; memset(&unchanged,0x55,sizeof unchanged); saved_report=unchanged;
    CHECK(fgo_cabinet_service_query_boundary(NULL,&unchanged)==FGO_INVALID&&!memcmp(&unchanged,&saved_report,sizeof unchanged));
    puts("C01 cabinet modes/unavailable real boundary/explicit isolated diagnostic decision checks passed");
    return 0;
}
