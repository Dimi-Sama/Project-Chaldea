/* Owned failure-path test: map the approved image as NX data, never run it.
 * An empty owned directory makes the trace fopen fail without fault injection. */
#include "whole_boot.h"
#include "host_image.h"
#include <direct.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"BOOT creation check line %d failed: %s errno=%d\n",__LINE__,#x,errno); goto done; } ++checks; } while(0)

int main(int argc,char **argv) {
    if(argc!=4) { fprintf(stderr,"usage: boot_creation_tests work-image owned-data owned-output\n"); return 2; }
    int result=1,directory_created=0;
    unsigned checks=0;
    fgo_runtime *runtime=NULL;
    fgo_boot_files *files=NULL;
    fgo_cabinet_service *cabinet=NULL;
    fgo_whole_boot *guest=NULL;
    fgo_whole_boot_stats stats={0};
    fgo_whole_boot_teardown teardown={0};
    char trace[4096],app[4096],roots[3][4096];
    wchar_t guarded[4096];
    fgo_runtime_desc runtime_desc={0};
    fgo_whole_boot_desc desc={0};
    fgo_cabinet_service_desc cabinet_desc={FGO_CABINET_SERVICE_VERSION,FGO_CABINET_UNSUPPORTED_PROVIDER,NULL};
    fgo_boot_files_desc files_desc={0};
    CHECK(strlen(argv[3])<900 && strlen(argv[1])<sizeof app);
    /* Validate the sole writable namespace before creating anything. */
    CHECK(fgo_guest_host_output_path(argv[3],guarded,"boot-p2",1)==FGO_OK);
    snprintf(trace,sizeof trace,"%s/boot_trace.txt",argv[3]);
    CHECK(fgo_guest_host_output_path(trace,guarded,"boot-p2",0)==FGO_OK);
    /* Existing regular trace files are left intact: mkdir must create a new
       empty directory, and cleanup removes only this exact owned directory. */
    CHECK(!_wmkdir(guarded)); directory_created=1;
    runtime_desc.data_root_utf8=argv[2];runtime_desc.writable_root_utf8=argv[3];
    fgo_runtime_config_default(&runtime_desc.config);runtime_desc.config.backend=0;
    runtime_desc.startup_timeout_ns=UINT64_C(10000000000);
    CHECK(fgo_runtime_create(&runtime_desc,&runtime)==FGO_OK && runtime);
    fgo_status status=fgo_runtime_start(runtime);
    for(unsigned i=0;status==FGO_UNAVAILABLE && i<16;++i)status=fgo_runtime_poll(runtime);
    CHECK(status==FGO_OK && fgo_runtime_state(runtime)==FGO_RUNTIME_RUNNING);
    CHECK(fgo_cabinet_service_create(&cabinet_desc,&cabinet)==FGO_OK && cabinet);
    const char *names[]={"state","cache","log"};
    for(unsigned i=0;i<3;++i)snprintf(roots[i],sizeof roots[i],"%s/%s",argv[3],names[i]);
    memcpy(app,argv[1],strlen(argv[1])+1);
    char *last=strrchr(app,'\\'),*slash=strrchr(app,'/');
    if(slash && (!last || slash>last))last=slash;
    CHECK(last!=NULL);*last=0;
    files_desc=(fgo_boot_files_desc){argv[2],roots[0],roots[1],roots[2],app};
    CHECK(fgo_boot_files_create(&files_desc,&files)==FGO_OK && files);
    desc=(fgo_whole_boot_desc){FGO_WHOLE_BOOT_VERSION,FGO_WHOLE_BOOT_REAL,runtime,argv[1],argv[3],cabinet,files,NULL,UINT64_C(10000000000)};
    CHECK(fgo_whole_boot_create(&desc,&guest)==FGO_IO_ERROR && guest==NULL);
    CHECK(fgo_guest_host_output_path(trace,guarded,"boot-p2",1)==FGO_OK);
    CHECK(!_wrmdir(guarded));directory_created=0;
    /* Success demonstrates that failed creation released both fixed mapping
       and process claim after actual cleanup; no original instructions run. */
    CHECK(fgo_whole_boot_create(&desc,&guest)==FGO_OK && guest);
    CHECK(fgo_whole_boot_snapshot(guest,&stats)==FGO_OK);
    CHECK(stats.imageNonExecutable==1 && stats.version==FGO_WHOLE_BOOT_VERSION);
    CHECK(stats.functionsExecuted==0 && stats.functionEntries==0 && stats.importsCalled==0);
    CHECK(stats.directCalls==0 && stats.indirectCalls==0 && stats.staticInitializers==0 && stats.cInitializers==0);
    CHECK(stats.abiViolations==0 && stats.realMilestones==0 && stats.diagnosticMilestones==0 && !stats.cabinetBoundaryBypassedForDiagnostics);
    CHECK(fgo_whole_boot_destroy(guest,&teardown)==FGO_OK && teardown.contextReleased);guest=NULL;
    CHECK(teardown.imageReleased && teardown.observerRemoved && teardown.threadsReleased==1);
    CHECK(teardown.stacksReleased==1 && teardown.tlsReleased==1 && teardown.ehReleased==1);
    CHECK(teardown.exitRegistered==0 && teardown.exitCompleted==0 && teardown.exitFailed==0 && teardown.nativeCleanupStatus==FGO_OK);
    /* One successful lifetime permanently consumes the process claim. */
    CHECK(fgo_whole_boot_create(&desc,&guest)==FGO_UNAVAILABLE && guest==NULL);
    CHECK(!fgo_boot_files_destroy(files));files=NULL;
    CHECK(fgo_cabinet_service_destroy(cabinet)==FGO_OK);cabinet=NULL;
    CHECK(fgo_runtime_stop(runtime)==FGO_OK);
    CHECK(fgo_runtime_destroy(runtime)==FGO_OK);runtime=NULL;
    result=0;
    printf("PASS: BOOT creation cleanup (%u checks), trace-open IO failure, retry/NX, clean teardown, lifetime claim; zero guest execution\n",checks);
done:
    if(directory_created) {
        if(fgo_guest_host_output_path(trace,guarded,"boot-p2",1)!=FGO_OK || _wrmdir(guarded))result=1;
    }
    if(guest) {
        fgo_whole_boot_teardown final={0};
        if(fgo_whole_boot_destroy(guest,&final)==FGO_OK && final.contextReleased)guest=NULL;
    }
    /* A failed guest teardown retains its borrowed owners until process exit. */
    if(!guest) {
        if(files && fgo_boot_files_destroy(files))result=1;
        if(cabinet && fgo_cabinet_service_destroy(cabinet)!=FGO_OK)result=1;
        if(runtime && (fgo_runtime_stop(runtime)!=FGO_OK || fgo_runtime_destroy(runtime)!=FGO_OK))result=1;
    }
    return result;
}
