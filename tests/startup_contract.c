#include "startup_contract.h"
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"startup contract line %d: %s\n",__LINE__,#x); return 1; } } while(0)

typedef struct { fgo_boot_startup *state; int failed; } foreign_probe;
static int reject_foreign_owner(fgo_boot_startup *state) {
    fgo_boot_startup_cells cells; memset(&cells,0x5a,sizeof cells);
    unsigned char unchanged_cells[sizeof cells]; memcpy(unchanged_cells,&cells,sizeof cells);
    fgo_boot_startup_snapshot snapshot; memset(&snapshot,0x5a,sizeof snapshot);
    unsigned char unchanged_snapshot[sizeof snapshot]; memcpy(unchanged_snapshot,&snapshot,sizeof snapshot);
    fgo_boot_wsa_result wsa; memset(&wsa,0x5a,sizeof wsa);
    unsigned char unchanged_wsa[sizeof wsa]; memcpy(unchanged_wsa,&wsa,sizeof wsa);
    int32_t result=123; uint64_t previous=456;
    CHECK(fgo_boot_startup_get_cells(state,&cells)==FGO_INVALID&&!memcmp(&cells,unchanged_cells,sizeof cells));
    CHECK(fgo_boot_startup_get_snapshot(state,&snapshot)==FGO_INVALID&&!memcmp(&snapshot,unchanged_snapshot,sizeof snapshot));
    CHECK(fgo_boot_startup_configure_argv(state,FGO_BOOT_ARGV_NONE,&result)==FGO_INVALID&&result==123);
    CHECK(fgo_boot_startup_initialize_environment(state,&result)==FGO_INVALID&&result==123);
    CHECK(fgo_boot_startup_set_app_type(state,FGO_BOOT_APP_CONSOLE)==FGO_INVALID);
    CHECK(fgo_boot_startup_set_guest_invalid_handler(state,123,&previous)==FGO_INVALID&&previous==456);
    CHECK(fgo_boot_startup_wsa_startup(state,2,&wsa)==FGO_INVALID&&!memcmp(&wsa,unchanged_wsa,sizeof wsa));
    CHECK(fgo_boot_startup_co_initialize(state,0,&result)==FGO_INVALID&&result==123);
    CHECK(fgo_boot_startup_destroy(state)==FGO_INVALID);
    return 0;
}
#ifdef _WIN32
static DWORD WINAPI foreign_entry(LPVOID user) { foreign_probe *p=user; p->failed=reject_foreign_owner(p->state); return 0; }
#else
static void *foreign_entry(void *user) { foreign_probe *p=user; p->failed=reject_foreign_owner(p->state); return NULL; }
#endif
static int check_foreign_owner(fgo_boot_startup *state) {
    foreign_probe probe={state,1};
#ifdef _WIN32
    HANDLE thread=CreateThread(NULL,0,foreign_entry,&probe,0,NULL);
    CHECK(thread&&WaitForSingleObject(thread,5000)==WAIT_OBJECT_0&&CloseHandle(thread));
#else
    pthread_t thread; CHECK(pthread_create(&thread,NULL,foreign_entry,&probe)==0&&pthread_join(thread,NULL)==0);
#endif
    CHECK(!probe.failed);
    return 0;
}

static int owned_state(void) {
    char arg0[]="owned-startup",arg1[]="-w",env0[]="OWNED_FIXTURE=yes";
    const char *args[]={arg0,arg1},*env[]={env0};
    fgo_boot_startup_desc desc={1,FGO_BOOT_STARTUP_BACKEND_UNAVAILABLE,2,args,1,env};
    fgo_boot_startup *state=(fgo_boot_startup *)(uintptr_t)1;
    CHECK(fgo_boot_startup_create(NULL,&state)==FGO_INVALID&&state==(fgo_boot_startup *)(uintptr_t)1);
    CHECK(fgo_boot_startup_create(&desc,NULL)==FGO_INVALID);
    desc.interface_version=2; CHECK(fgo_boot_startup_create(&desc,&state)==FGO_INVALID); desc.interface_version=1;
    desc.backend=2; CHECK(fgo_boot_startup_create(&desc,&state)==FGO_INVALID); desc.backend=0;
    desc.argc=-1; CHECK(fgo_boot_startup_create(&desc,&state)==FGO_INVALID); desc.argc=33;
    CHECK(fgo_boot_startup_create(&desc,&state)==FGO_INVALID); desc.argc=2;
    desc.argv=NULL; CHECK(fgo_boot_startup_create(&desc,&state)==FGO_INVALID); desc.argv=args;
    desc.environment_count=33; CHECK(fgo_boot_startup_create(&desc,&state)==FGO_INVALID); desc.environment_count=1;
    desc.environment=NULL; CHECK(fgo_boot_startup_create(&desc,&state)==FGO_INVALID); desc.environment=env;
    const char *badenv[]={"=bad"}; desc.environment=badenv;
    CHECK(fgo_boot_startup_create(&desc,&state)==FGO_INVALID); badenv[0]="no-equals";
    CHECK(fgo_boot_startup_create(&desc,&state)==FGO_INVALID); desc.environment=env;
    char too_long[FGO_BOOT_STARTUP_STRING_BYTES+1]; memset(too_long,'x',sizeof too_long); too_long[sizeof too_long-1]=0;
    const char *badargs[]={too_long}; desc.argc=1; desc.argv=badargs;
    CHECK(fgo_boot_startup_create(&desc,&state)==FGO_INVALID); badargs[0]=NULL;
    CHECK(fgo_boot_startup_create(&desc,&state)==FGO_INVALID); desc.argc=2; desc.argv=args;
    CHECK(fgo_boot_startup_create(&desc,&state)==FGO_OK);
    CHECK(check_foreign_owner(state)==0);
    arg0[0]='?'; arg1[0]='?'; env0[0]='?';
    fgo_boot_startup_cells cells={0}; fgo_boot_startup_snapshot snapshot={0};
    CHECK(fgo_boot_startup_get_cells(state,&cells)==FGO_OK);
    CHECK(*cells.host_argc_cell==2&&!strcmp((*cells.host_argv_cell)[0],"owned-startup"));
    CHECK(!strcmp((*cells.host_argv_cell)[1],"-w")&&(*cells.host_argv_cell)[2]==NULL);
    CHECK(!strcmp(cells.host_initial_environment[0],"OWNED_FIXTURE=yes")&&cells.host_initial_environment[1]==NULL);
    CHECK(fgo_boot_startup_get_snapshot(state,&snapshot)==FGO_OK);
    CHECK(snapshot.argv_mode==FGO_BOOT_ARGV_NOT_CONFIGURED&&!snapshot.environment_initialized&&!snapshot.app_type);
    int32_t result=123;
    CHECK(fgo_boot_startup_configure_argv(state,FGO_BOOT_ARGV_NONE,&result)==FGO_OK&&result==0);
    CHECK(*cells.host_argc_cell==0&&*cells.host_argv_cell==NULL);
    CHECK(fgo_boot_startup_configure_argv(state,FGO_BOOT_ARGV_EXPANDED,&result)==FGO_UNAVAILABLE&&result==22);
    CHECK(*cells.host_argc_cell==0&&*cells.host_argv_cell==NULL);
    result=123; CHECK(fgo_boot_startup_configure_argv(state,3,&result)==FGO_INVALID&&result==123);
    CHECK(fgo_boot_startup_configure_argv(state,FGO_BOOT_ARGV_UNEXPANDED,&result)==FGO_OK&&result==0);
    CHECK(*cells.host_argc_cell==2&&!strcmp((*cells.host_argv_cell)[0],"owned-startup"));
    CHECK(fgo_boot_startup_initialize_environment(state,&result)==FGO_OK&&result==0);
    CHECK(fgo_boot_startup_initialize_environment(state,&result)==FGO_OK&&result==0);
    CHECK(fgo_boot_startup_set_app_type(state,FGO_BOOT_APP_GUI)==FGO_OK);
    CHECK(fgo_boot_startup_set_app_type(state,3)==FGO_INVALID);
    uint64_t previous=123;
    CHECK(fgo_boot_startup_set_guest_math_handler(state,UINT64_C(0xffffffffffffffff))==FGO_OK);
    CHECK(fgo_boot_startup_set_guest_invalid_handler(state,UINT64_C(0xaabbccdd),&previous)==FGO_OK&&previous==0);
    CHECK(fgo_boot_startup_set_guest_invalid_handler(state,42,&previous)==FGO_OK&&previous==UINT64_C(0xaabbccdd));
    CHECK(fgo_boot_startup_set_guest_unhandled_filter(state,UINT64_C(0xfffffffff0000000),&previous)==FGO_OK&&previous==0);
    CHECK(fgo_boot_startup_set_guest_unhandled_filter(state,88,&previous)==FGO_OK&&previous==UINT64_C(0xfffffffff0000000));
    CHECK(fgo_boot_startup_get_snapshot(state,&snapshot)==FGO_OK);
    CHECK(snapshot.environment_initialized==1&&snapshot.app_type==FGO_BOOT_APP_GUI&&snapshot.argv_mode==FGO_BOOT_ARGV_UNEXPANDED);
    CHECK(snapshot.guest_math_handler==UINT64_MAX&&snapshot.guest_invalid_parameter_handler==42&&snapshot.guest_unhandled_filter==88);
    fgo_boot_wsa_result wsa={0}; uint32_t mm=0;
    CHECK(fgo_boot_startup_wsa_startup(state,2,&wsa)==FGO_UNAVAILABLE&&wsa.native_result==10091&&!wsa.version&&!wsa.description[0]);
    CHECK(fgo_boot_startup_wsa_cleanup(state,&result)==FGO_UNAVAILABLE&&result==-1);
    CHECK(fgo_boot_startup_wsa_last_error(state,&result)==FGO_UNAVAILABLE&&result==10091);
    CHECK(fgo_boot_startup_co_initialize(state,0,&result)==FGO_UNAVAILABLE&&result<0);
    CHECK(fgo_boot_startup_co_uninitialize(state)==FGO_UNAVAILABLE);
    CHECK(fgo_boot_startup_time_begin(state,1,&mm)==FGO_UNAVAILABLE&&mm==97);
    CHECK(fgo_boot_startup_time_end(state,1,&mm)==FGO_UNAVAILABLE&&mm==97);
    CHECK(fgo_boot_startup_get_snapshot(state,&snapshot)==FGO_OK);
    CHECK(!snapshot.winsock_references&&!snapshot.com_references&&!snapshot.timer_requests);
    CHECK(fgo_boot_startup_destroy(state)==FGO_OK);
    desc=(fgo_boot_startup_desc){1,0,0,NULL,0,NULL};
    CHECK(fgo_boot_startup_create(&desc,&state)==FGO_OK);
    CHECK(fgo_boot_startup_get_cells(state,&cells)==FGO_OK);
    CHECK(*cells.host_argc_cell==0&&(*cells.host_argv_cell)[0]==NULL&&cells.host_initial_environment[0]==NULL);
    CHECK(fgo_boot_startup_get_snapshot(state,&snapshot)==FGO_OK&&!snapshot.guest_unhandled_filter&&!snapshot.environment_initialized);
    CHECK(fgo_boot_startup_get_cells(state,NULL)==FGO_INVALID&&fgo_boot_startup_get_snapshot(state,NULL)==FGO_INVALID);
    CHECK(fgo_boot_startup_destroy(state)==FGO_OK&&fgo_boot_startup_destroy(NULL)==FGO_INVALID);
    return 0;
}

static int native_local(void) {
    const char *arguments[]={"ago.exe","-hdtv1080","-w","--wasapi-shared"};
    fgo_boot_startup_desc desc={1,FGO_BOOT_STARTUP_BACKEND_NATIVE_LOCAL,4,arguments,0,NULL};
    fgo_boot_startup *state=NULL;
    CHECK(fgo_boot_startup_create(&desc,&state)==FGO_OK);
    CHECK(check_foreign_owner(state)==0);
    fgo_boot_startup_cells cells={0};
    CHECK(fgo_boot_startup_get_cells(state,&cells)==FGO_OK&&*cells.host_argc_cell==4);
    CHECK(!strcmp((*cells.host_argv_cell)[0],"ago.exe")&&!strcmp((*cells.host_argv_cell)[3],"--wasapi-shared")&&(*cells.host_argv_cell)[4]==NULL);
    CHECK(cells.host_initial_environment[0]==NULL);
#ifdef _WIN32
    fgo_boot_wsa_result wsa={0}; fgo_boot_startup_snapshot snapshot={0}; int32_t result=123; uint32_t mm=123;
    CHECK(fgo_boot_startup_wsa_startup(state,2,&wsa)==FGO_OK&&wsa.native_result==0&&wsa.version==2);
    CHECK(fgo_boot_startup_wsa_startup(state,2,&wsa)==FGO_OK&&wsa.native_result==0);
    CHECK(fgo_boot_startup_wsa_last_error(state,&result)==FGO_OK);
    CHECK(fgo_boot_startup_get_snapshot(state,&snapshot)==FGO_OK&&snapshot.winsock_references==2);
    CHECK(fgo_boot_startup_wsa_cleanup(state,&result)==FGO_OK&&result==0);
    CHECK(fgo_boot_startup_co_initialize(state,0,&result)==FGO_OK&&result==0);
    CHECK(fgo_boot_startup_co_initialize(state,0,&result)==FGO_OK&&result==1);
    /* Actual apartment mismatch must produce the native failure, not a zero stub. */
    CHECK(fgo_boot_startup_co_initialize(state,2,&result)==FGO_DRIVER_ERROR&&result<0);
    CHECK(fgo_boot_startup_get_snapshot(state,&snapshot)==FGO_OK&&snapshot.com_references==2);
    CHECK(fgo_boot_startup_co_uninitialize(state)==FGO_OK);
    CHECK(fgo_boot_startup_time_begin(state,1,&mm)==FGO_OK&&mm==0);
    CHECK(fgo_boot_startup_time_begin(state,1,&mm)==FGO_OK&&mm==0);
    CHECK(fgo_boot_startup_get_snapshot(state,&snapshot)==FGO_OK&&snapshot.timer_requests==2);
    CHECK(fgo_boot_startup_time_end(state,2,&mm)==FGO_UNAVAILABLE&&mm!=0);
    CHECK(fgo_boot_startup_time_end(state,1,&mm)==FGO_OK&&mm==0);
    CHECK(fgo_boot_startup_get_snapshot(state,&snapshot)==FGO_OK&&snapshot.winsock_references==1&&snapshot.com_references==1&&snapshot.timer_requests==1);
    CHECK(fgo_boot_startup_destroy(state)==FGO_OK); /* Balances the remaining actual acquisitions. */
    CHECK(fgo_boot_startup_create(&desc,&state)==FGO_OK);
    CHECK(fgo_boot_startup_co_initialize(state,2,&result)==FGO_OK&&result==0); /* Prior apartment really released. */
    CHECK(fgo_boot_startup_co_uninitialize(state)==FGO_OK);
    CHECK(fgo_boot_startup_co_uninitialize(state)==FGO_UNAVAILABLE);
    CHECK(fgo_boot_startup_wsa_cleanup(state,&result)==FGO_UNAVAILABLE&&result==-1);
    CHECK(fgo_boot_startup_time_end(state,1,&mm)==FGO_UNAVAILABLE);
    CHECK(fgo_boot_startup_destroy(state)==FGO_OK);
#else
    /* Portable argument ownership does not manufacture unsupported native service acquisitions. */
    fgo_boot_wsa_result wsa={0}; fgo_boot_startup_snapshot snapshot={0}; int32_t result=123; uint32_t mm=123;
    CHECK(fgo_boot_startup_configure_argv(state,FGO_BOOT_ARGV_UNEXPANDED,&result)==FGO_OK&&result==0);
    CHECK(fgo_boot_startup_initialize_environment(state,&result)==FGO_OK&&result==0);
    CHECK(fgo_boot_startup_wsa_startup(state,2,&wsa)==FGO_UNAVAILABLE&&wsa.native_result==10091&&!wsa.version);
    CHECK(fgo_boot_startup_wsa_cleanup(state,&result)==FGO_UNAVAILABLE&&result==-1);
    CHECK(fgo_boot_startup_wsa_last_error(state,&result)==FGO_UNAVAILABLE&&result==10091);
    CHECK(fgo_boot_startup_co_initialize(state,0,&result)==FGO_UNAVAILABLE&&result<0);
    CHECK(fgo_boot_startup_co_uninitialize(state)==FGO_UNAVAILABLE);
    CHECK(fgo_boot_startup_time_begin(state,1,&mm)==FGO_UNAVAILABLE&&mm==97);
    CHECK(fgo_boot_startup_time_end(state,1,&mm)==FGO_UNAVAILABLE&&mm==97);
    CHECK(fgo_boot_startup_get_snapshot(state,&snapshot)==FGO_OK&&snapshot.backend==FGO_BOOT_STARTUP_BACKEND_NATIVE_LOCAL&&snapshot.environment_initialized);
    CHECK(!snapshot.winsock_references&&!snapshot.com_references&&!snapshot.timer_requests);
    CHECK(fgo_boot_startup_destroy(state)==FGO_OK);
#endif
    return 0;
}
int main(void) {
    if(owned_state()||native_local()) return 1;
    puts("owned startup argument cells/owner rejection and platform service lifecycle/failure checks passed");
    return 0;
}
