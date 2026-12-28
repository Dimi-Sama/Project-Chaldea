#include "boot.h"
#include "boot_registry.h"
#include <stdio.h>
#include <string.h>
/* Owned lifecycle runner. A blocked guest boot is exit 3, never a success.
   No private pool or original binary is linked, loaded or opened in this build. */
typedef struct {
    fgo_boot_profile *profile;
    fgo_boot_registry *registry;
    fgo_boot_profile_stats stats;
    fgo_boot_teardown teardown;
    uint32_t shutdowns;
    fgo_status report_status,teardown_status,registry_status;
} boot_context;
static void diagnostic(void *user,uint32_t severity,const char *text) {
    (void)user; fprintf(stderr,"[%u] %s\n",severity,text);
}
static fgo_status boot(void *user,fgo_runtime *runtime) {
    boot_context *c=user;
    fgo_status status=fgo_boot_registry_create(&c->registry);
    if (status) return status;
    if ((status=fgo_boot_registry_bind_owned_runtime(c->registry,runtime))) return status;
    fgo_boot_profile_desc desc={FGO_BOOT_PROFILE_VERSION,runtime,NULL,NULL};
    status=fgo_boot_profile_create(&desc,&c->profile);
    if (status!=FGO_OK && status!=FGO_UNAVAILABLE) return status;
    if (!c->profile) return FGO_UNAVAILABLE;
    return fgo_boot_profile_execute(c->profile);
}
static fgo_status step(void *user,fgo_runtime *runtime,uint32_t *next) {
    (void)user;(void)runtime; *next=0;
    return FGO_UNAVAILABLE; /* A gated startup cannot enter an owned fake scene. */
}
static void shutdown(void *user,fgo_runtime *runtime) {
    (void)runtime; boot_context *c=user; ++c->shutdowns;
    if (c->profile) {
        c->report_status=fgo_boot_profile_close(c->profile);
        if (!c->report_status) c->report_status=fgo_boot_profile_snapshot(c->profile,&c->stats);
        if (!c->report_status) c->report_status=fgo_boot_profile_write_report(c->profile,"real-boot/profile.json");
        c->teardown_status=fgo_boot_profile_destroy_report(c->profile,&c->teardown);
        if (!c->teardown_status) c->profile=NULL;
    }
    if (c->registry) {
        c->registry_status=fgo_boot_registry_destroy(c->registry);
        if (!c->registry_status) c->registry=NULL;
    }
}
int main(int argc,char **argv) {
    if (argc!=4 || (strcmp(argv[1],"headless") && strcmp(argv[1],"gl") && strcmp(argv[1],"vk"))) {
        fprintf(stderr,"usage: runtime-real-boot headless|gl|vk owned-data-root owned-writable-root\n"); return 2;
    }
    boot_context c={0}; fgo_runtime_desc desc={0};
    desc.data_root_utf8=argv[2]; desc.writable_root_utf8=argv[3];
    desc.startup_timeout_ns=UINT64_C(10000000000);
    fgo_status status=fgo_runtime_config_load(argv[2],"runtime.cfg",&desc.config);
    if (status) return 1;
    desc.config.backend=!strcmp(argv[1],"gl") ? 1 : !strcmp(argv[1],"vk") ? 2 : 0;
    desc.diagnostics=(fgo_diagnostics){diagnostic,NULL};
    fgo_runtime *runtime=NULL;
    if ((status=fgo_runtime_create(&desc,&runtime))) return 1;
    status=fgo_runtime_start(runtime);
    for (unsigned i=0;status==FGO_UNAVAILABLE && fgo_runtime_state(runtime)==FGO_RUNTIME_STARTING && i<16;++i)
        status=fgo_runtime_poll(runtime);
    uint32_t steps=0;
    fgo_core_api api={1,&c,boot,step,shutdown};
    if (!status) status=fgo_runtime_execute(runtime,&api,1,&steps);
    fgo_status stop=fgo_runtime_stop(runtime);
    uint32_t clean=!stop && !c.report_status && !c.teardown_status && !c.registry_status &&
        !c.profile && !c.registry && c.shutdowns==1 && c.teardown.context_released && steps==0;
    char report[1024];
    int length=snprintf(report,sizeof report,"{\"schemaVersion\":1,\"reportStage\":\"after-stop-before-report-write-and-runtime-destroy\",\"scope\":\"owned host lifecycle; translated startup unavailable\",\"backend\":\"%s\",\"executionStatus\":%u,\"steps\":%u,\"shutdowns\":%u,\"runtimeStopped\":%s,\"profileReleased\":%s,\"registryReleased\":%s,\"ownedLifecycleClean\":%s,\"actualMilestonesMask\":%u,\"guestThreadsCreated\":0,\"originalInstructionsExecuted\":false,\"imageOpened\":false,\"rendererHandoffReached\":false}\n",argv[1],status,steps,c.shutdowns,stop ? "false":"true",c.teardown.context_released ? "true":"false",c.registry ? "false":"true",clean ? "true":"false",c.stats.actual_milestones_mask);
    fgo_status write=(length<0 || length>=(int)sizeof report) ? FGO_IO_ERROR :
        fgo_runtime_write(runtime,FGO_ROOT_STATE,"real-boot/lifecycle.json",report,(uint64_t)length);
    /* Preserve borrowed storage on a terminal teardown failure. Never resume. */
    fgo_status destroy=(c.profile || c.registry) ? FGO_UNAVAILABLE : fgo_runtime_destroy(runtime);
    printf("BOOT profile execution=%u; owned lifecycle clean=%u; runtime destroy=%u; all real milestones NOT_EXECUTED\n",status,clean,destroy);
    return clean && !write && !destroy && status==FGO_UNAVAILABLE ? 3 : 1;
}
