#include "boot.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"BOOT host contract line %d: %s\n",__LINE__,#x); return 1; } } while (0)
static int no_execution(const fgo_boot_profile_stats *s) {
    return !s->image_opened && !s->image_mapped && !s->guest_cpu_created &&
        !s->guest_stack_created && !s->actual_milestones_mask &&
        !s->original_instructions_executed && !s->translated_entries && !s->guest_calls;
}
int main(int argc,char **argv) {
    CHECK(argc==3);
    fgo_runtime_desc runtime_desc={0}; runtime_desc.data_root_utf8=argv[1]; runtime_desc.writable_root_utf8=argv[2];
    runtime_desc.startup_timeout_ns=UINT64_C(10000000000);
    fgo_runtime_config_default(&runtime_desc.config); runtime_desc.config.backend=0;
    fgo_runtime *runtime=NULL; CHECK(fgo_runtime_create(&runtime_desc,&runtime)==FGO_OK);
    fgo_boot_profile *profile=NULL;
    fgo_boot_profile_desc desc={1,runtime,"not-opened-owned-test-image",NULL};
    CHECK(fgo_boot_profile_create(&desc,&profile)==FGO_INVALID && !profile);
    fgo_status status=fgo_runtime_start(runtime);
    for (unsigned i=0;status==FGO_UNAVAILABLE && i<8;++i) status=fgo_runtime_poll(runtime);
    CHECK(status==FGO_OK);
    desc.interface_version=999;
    CHECK(fgo_boot_profile_create(&desc,&profile)==FGO_INVALID && !profile);
    desc.interface_version=1;
    CHECK(fgo_boot_profile_create(&desc,&profile)==FGO_UNAVAILABLE && profile);
    fgo_boot_profile_stats stats;
    CHECK(fgo_boot_profile_snapshot(profile,&stats)==FGO_OK && no_execution(&stats));
    CHECK(stats.gate==FGO_BOOT_GATE_EVIDENCE_PENDING);
    CHECK(fgo_boot_profile_execute(profile)==FGO_UNAVAILABLE);
    CHECK(fgo_boot_profile_check_import(profile,0x1234,"owned-test-module","unknown_helper")==FGO_UNAVAILABLE);
    char data[128]={0}; uint64_t bytes=0;
    CHECK(fgo_boot_host_read(profile,FGO_ROOT_DATA,"manifest.txt",data,sizeof data,&bytes)==FGO_OK && bytes);
    CHECK(fgo_boot_host_write(profile,FGO_ROOT_DATA,"must-not-write.txt","x",1)==FGO_INVALID);
    CHECK(fgo_boot_host_write(profile,FGO_ROOT_STATE,"boot-contract/marker.txt","owned-host-only",15)==FGO_OK);
    CHECK(fgo_boot_host_read(profile,FGO_ROOT_STATE,"boot-contract/marker.txt",data,sizeof data,&bytes)==FGO_OK && bytes==15 && !memcmp(data,"owned-host-only",15));
    fgo_input_snapshot input={0},seen={0}; input.sequence=1; input.buttons=FGO_BUTTON_START;
    CHECK(fgo_input_feed(fgo_runtime_input(runtime),&input)==FGO_OK);
    CHECK(fgo_boot_host_input(profile,&seen)==FGO_OK && seen.sequence==1 && seen.buttons==FGO_BUTTON_START);
    fgo_device *device=NULL;
    CHECK(fgo_boot_host_graphics(profile,&device)==FGO_UNAVAILABLE && !device);
    for (unsigned i=0;i<100;++i) CHECK(fgo_boot_profile_check_import(profile,i,"owned-test-module","unknown_helper")==FGO_UNAVAILABLE);
    CHECK(fgo_boot_profile_snapshot(profile,&stats)==FGO_OK && no_execution(&stats));
    CHECK(stats.trace_events==FGO_BOOT_TRACE_CAPACITY && stats.trace_dropped>0);
    fgo_boot_event trace;
    for (unsigned i=0;i<FGO_BOOT_TRACE_CAPACITY;++i) CHECK(fgo_boot_profile_trace(profile,i,&trace)==FGO_OK && !trace.actual_guest_execution);
    CHECK(fgo_boot_profile_trace(profile,FGO_BOOT_TRACE_CAPACITY,&trace)==FGO_UNAVAILABLE);
    CHECK(fgo_boot_profile_close(profile)==FGO_OK && fgo_boot_profile_close(profile)==FGO_OK);
    CHECK(fgo_boot_profile_execute(profile)==FGO_UNAVAILABLE && fgo_boot_host_input(profile,&seen)==FGO_UNAVAILABLE);
    CHECK(fgo_boot_profile_write_report(profile,"boot-contract/profile.json")==FGO_OK);
    CHECK(fgo_boot_profile_write_report(profile,"../outside.json")==FGO_INVALID);
    fgo_boot_teardown teardown={0};
    CHECK(fgo_boot_profile_destroy_report(profile,&teardown)==FGO_OK && teardown.context_released &&
        !teardown.image_resources_released && !teardown.stack_resources_released &&
        !teardown.guest_cpu_resources_released && !teardown.guest_threads_joined && !teardown.actual_guest_execution);
    /* Forged/caller-supplied metadata cannot install an absent executor. */
    fgo_boot_evidence asserted={1,1,1,1,1}; desc.evidence=&asserted;
    CHECK(fgo_boot_profile_create(&desc,&profile)==FGO_UNAVAILABLE && profile);
    CHECK(fgo_boot_profile_snapshot(profile,&stats)==FGO_OK && stats.gate==FGO_BOOT_GATE_EXECUTOR_ABSENT && no_execution(&stats));
    CHECK(fgo_boot_profile_execute(profile)==FGO_UNAVAILABLE && fgo_boot_profile_destroy(profile)==FGO_OK);
    CHECK(fgo_runtime_stop(runtime)==FGO_OK && fgo_runtime_destroy(runtime)==FGO_OK);
    puts("BOOT host-scaffold contracts PASS: gate stays closed, bounded trace, owned FS/input, no fake renderer, clean host shutdown; real BOOT-A..J NOT_EXECUTED");
    return 0;
}
