#include "boot_registry.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr,"boot registry line %d: %s\n",__LINE__,#x); return 1; } } while(0)

static fgo_boot_registry *reentry_registry;
static uint32_t reentry_rejected;
static uint64_t zero_clock(void) { return 0; }
static uint64_t owned_test_clock(void) { return 42; }
static uint64_t reentrant_clock(void) {
    fgo_boot_binding_info info;
    fgo_boot_import_key key={"owned-registry-test","reentrant",0};
    if(fgo_boot_registry_destroy(reentry_registry)==FGO_INVALID&&
       fgo_boot_registry_lookup(reentry_registry,&key,FGO_BOOT_CAT_TIME,FGO_BOOT_SIG_OWNED_MONOTONIC_V1,&info)==FGO_INVALID) reentry_rejected++;
    return 43;
}
static fgo_boot_binding_desc clock_desc(const char *symbol) {
    fgo_boot_binding_desc d={0}; d.version=1; d.category=FGO_BOOT_CAT_TIME;
    d.owned_signature=FGO_BOOT_SIG_OWNED_MONOTONIC_V1; d.ownership=FGO_BOOT_OWNERSHIP_BORROWED_CONTEXT;
    d.failure_policy=FGO_BOOT_FAILURE_ZERO_UNAVAILABLE; d.import=(fgo_boot_import_key){"owned-registry-test",symbol,0};
    d.provider.monotonic=owned_test_clock;
    d.source_evidence_id="tests/boot_registry.c:OWNED-MOCK-NO-GUEST-EXECUTION";
    d.owned_test_id="boot_registry_contract"; d.ownership_id="static-owned-test-function";
    d.failure_id="zero-is-unavailable"; return d;
}
static fgo_boot_import_key owned_key(const char *symbol) { return (fgo_boot_import_key){"fgo.owned.runtime",symbol,0}; }

int main(int argc,char **argv) {
    CHECK(argc==3);
    fgo_boot_registry *registry=NULL; CHECK(fgo_boot_registry_create(&registry)==FGO_OK);
    fgo_boot_import_key missing={"owned-registry-test","missing",0x1234};
    fgo_boot_binding_info info,saved; memset(&info,0x55,sizeof info); saved=info;
    CHECK(fgo_boot_registry_lookup(registry,&missing,FGO_BOOT_CAT_FS,FGO_BOOT_SIG_OWNED_FS_READ_V1,&info)==FGO_UNAVAILABLE);
    CHECK(!memcmp(&info,&saved,sizeof info));
    uint64_t ns=999; CHECK(fgo_boot_registry_monotonic(registry,&missing,&ns)==FGO_UNAVAILABLE&&ns==999);
    for(uint32_t category=FGO_BOOT_CAT_CRT;category<=FGO_BOOT_CAT_DIAGNOSTICS;category++)
        CHECK(fgo_boot_registry_lookup(registry,&missing,category,FGO_BOOT_SIG_UNRESOLVED,&info)==FGO_UNAVAILABLE);

    fgo_boot_binding_desc d=clock_desc("clock");
    d.version=2; CHECK(fgo_boot_registry_bind(registry,&d)==FGO_INVALID); d.version=1;
    d.category=FGO_BOOT_CAT_FS; CHECK(fgo_boot_registry_bind(registry,&d)==FGO_INVALID); d.category=FGO_BOOT_CAT_TIME;
    d.provider.monotonic=NULL; CHECK(fgo_boot_registry_bind(registry,&d)==FGO_UNAVAILABLE); d.provider.monotonic=owned_test_clock;
    d.source_evidence_id=""; CHECK(fgo_boot_registry_bind(registry,&d)==FGO_INVALID); d.source_evidence_id="owned-test-source";
    d.owned_test_id=NULL; CHECK(fgo_boot_registry_bind(registry,&d)==FGO_INVALID); d.owned_test_id="owned-test";
    d.ownership=0; CHECK(fgo_boot_registry_bind(registry,&d)==FGO_INVALID); d.ownership=FGO_BOOT_OWNERSHIP_BORROWED_CONTEXT;
    d.failure_policy=FGO_BOOT_FAILURE_STATUS; CHECK(fgo_boot_registry_bind(registry,&d)==FGO_INVALID); d.failure_policy=FGO_BOOT_FAILURE_ZERO_UNAVAILABLE;
    char long_name[FGO_BOOT_SYMBOL_BYTES+1]; memset(long_name,'x',sizeof long_name); long_name[sizeof long_name-1]=0;
    d.import.symbol=long_name; CHECK(fgo_boot_registry_bind(registry,&d)==FGO_INVALID); d.import.symbol="clock";
    d.guest_confirmation=FGO_BOOT_GUEST_CONFIRMED; CHECK(fgo_boot_registry_bind(registry,&d)==FGO_INVALID); d.guest_confirmation=0;
    d.guest_signature_id=123; CHECK(fgo_boot_registry_bind(registry,&d)==FGO_INVALID); d.guest_signature_id=0;

    char copied_symbol[]="copied",copied_evidence[]="owned-copy-source";
    d.import.symbol=copied_symbol; d.source_evidence_id=copied_evidence;
    CHECK(fgo_boot_registry_bind(registry,&d)==FGO_OK); copied_symbol[0]='?'; copied_evidence[0]='?';
    fgo_boot_import_key copied={"owned-registry-test","copied",0};
    CHECK(fgo_boot_registry_lookup(registry,&copied,FGO_BOOT_CAT_TIME,FGO_BOOT_SIG_OWNED_MONOTONIC_V1,&info)==FGO_OK);
    CHECK(!strcmp(info.source_evidence_id,"owned-copy-source")&&info.guest_confirmation==FGO_BOOT_GUEST_UNCONFIRMED);
    CHECK(fgo_boot_registry_monotonic(registry,&copied,&ns)==FGO_OK&&ns==42);
    memset(&info,0x33,sizeof info); saved=info;
    CHECK(fgo_boot_registry_require_guest(registry,&copied,FGO_BOOT_CAT_TIME,FGO_BOOT_SIG_OWNED_MONOTONIC_V1,1,&info)==FGO_UNAVAILABLE);
    CHECK(!memcmp(&info,&saved,sizeof info));
    d=clock_desc("copied"); CHECK(fgo_boot_registry_bind(registry,&d)==FGO_INVALID);
    copied.declared_import_rva=1; CHECK(fgo_boot_registry_monotonic(registry,&copied,&ns)==FGO_UNAVAILABLE); copied.declared_import_rva=0;
    CHECK(fgo_boot_registry_lookup(registry,&copied,FGO_BOOT_CAT_FS,FGO_BOOT_SIG_OWNED_FS_READ_V1,&info)==FGO_INVALID);
    d=clock_desc("zero"); d.provider.monotonic=zero_clock; CHECK(fgo_boot_registry_bind(registry,&d)==FGO_OK);
    fgo_boot_import_key zero={"owned-registry-test","zero",0}; ns=777;
    CHECK(fgo_boot_registry_monotonic(registry,&zero,&ns)==FGO_UNAVAILABLE&&ns==777);
    d=clock_desc("reentrant"); d.provider.monotonic=reentrant_clock; CHECK(fgo_boot_registry_bind(registry,&d)==FGO_OK);
    reentry_registry=registry; fgo_boot_import_key reentry={"owned-registry-test","reentrant",0};
    CHECK(fgo_boot_registry_monotonic(registry,&reentry,&ns)==FGO_OK&&ns==43&&reentry_rejected==1);
    /* Positive confirmation is a SYNTHETIC metadata-branch test only. The
       registry does not execute any guest ABI, import, code or address here. */
    d=clock_desc("synthetic-proof"); d.guest_confirmation=FGO_BOOT_GUEST_CONFIRMED;
    d.guest_signature_id=456; d.guest_evidence_id="tests/boot_registry.c:SYNTHETIC-METADATA-NO-GAME-ABI";
    CHECK(fgo_boot_registry_bind(registry,&d)==FGO_OK);
    fgo_boot_import_key proof={"owned-registry-test","synthetic-proof",0};
    CHECK(fgo_boot_registry_require_guest(registry,&proof,FGO_BOOT_CAT_TIME,FGO_BOOT_SIG_OWNED_MONOTONIC_V1,456,&info)==FGO_OK);
    CHECK(fgo_boot_registry_require_guest(registry,&proof,FGO_BOOT_CAT_TIME,FGO_BOOT_SIG_OWNED_MONOTONIC_V1,457,&info)==FGO_INVALID);
    CHECK(fgo_boot_registry_destroy(registry)==FGO_OK);

    CHECK(fgo_boot_registry_create(&registry)==FGO_OK);
    for(uint32_t i=0;i<FGO_BOOT_BINDING_CAPACITY;i++) {
        char name[32]; snprintf(name,sizeof name,"slot-%u",i); d=clock_desc(name);
        CHECK(fgo_boot_registry_bind(registry,&d)==FGO_OK);
    }
    d=clock_desc("overflow"); CHECK(fgo_boot_registry_bind(registry,&d)==FGO_UNAVAILABLE);
    fgo_boot_registry_event events[FGO_BOOT_REGISTRY_TRACE_CAPACITY]; uint32_t count=999; uint64_t dropped=999;
    for(uint32_t i=0;i<200;i++) CHECK(fgo_boot_registry_lookup(registry,&missing,FGO_BOOT_CAT_TIME,FGO_BOOT_SIG_OWNED_MONOTONIC_V1,&info)==FGO_UNAVAILABLE);
    CHECK(fgo_boot_registry_trace(registry,events,0,&count,&dropped)==FGO_INVALID&&count==999&&dropped==999);
    CHECK(fgo_boot_registry_trace(registry,events,FGO_BOOT_REGISTRY_TRACE_CAPACITY,&count,&dropped)==FGO_OK);
    CHECK(count==FGO_BOOT_REGISTRY_TRACE_CAPACITY&&dropped==137);
    for(uint32_t i=0;i<count;i++) {
        CHECK(events[i].status==FGO_UNAVAILABLE&&events[i].reason==FGO_BOOT_REASON_MISSING);
        CHECK(events[i].declared_import_rva==0x1234&&!strcmp(events[i].symbol,"missing"));
        if(i) CHECK(events[i].sequence==events[i-1].sequence+1);
    }
    CHECK(fgo_boot_registry_destroy(registry)==FGO_OK);

    fgo_runtime_desc desc={0}; desc.data_root_utf8=argv[1]; desc.writable_root_utf8=argv[2];
    desc.startup_timeout_ns=UINT64_C(10000000000);
    fgo_runtime_config_default(&desc.config); desc.config.backend=0;
    fgo_runtime *runtime=NULL; CHECK(fgo_runtime_create(&desc,&runtime)==FGO_OK);
    CHECK(fgo_boot_registry_create(&registry)==FGO_OK&&fgo_boot_registry_bind_owned_runtime(registry,runtime)==FGO_OK);
    CHECK(fgo_boot_registry_bind_owned_runtime(registry,runtime)==FGO_INVALID);
    fgo_boot_import_key read=owned_key("fgo_runtime_read"),write=owned_key("fgo_runtime_write"),log=owned_key("fgo_runtime_log");
    char bytes[128]; uint64_t got=99; memset(bytes,0x55,sizeof bytes);
    CHECK(fgo_boot_registry_read(registry,&read,FGO_ROOT_DATA,"manifest.txt",bytes,3,&got)==FGO_UNAVAILABLE&&got==99&&(unsigned char)bytes[0]==0x55);
    CHECK(fgo_boot_registry_read(registry,&read,FGO_ROOT_DATA,"manifest.txt",bytes,sizeof bytes,&got)==FGO_OK&&got>0);
    CHECK(fgo_boot_registry_write(registry,&write,FGO_ROOT_DATA,"denied.txt","x",1)==FGO_INVALID);
    CHECK(fgo_boot_registry_write(registry,&write,FGO_ROOT_STATE,"../outside","x",1)==FGO_INVALID);
    CHECK(fgo_boot_registry_write(registry,&write,FGO_ROOT_STATE,"registry/owned.txt","owned",5)==FGO_OK);
    CHECK(fgo_boot_registry_read(registry,&read,FGO_ROOT_STATE,"registry/owned.txt",bytes,sizeof bytes,&got)==FGO_OK&&got==5&&!memcmp(bytes,"owned",5));
    CHECK(fgo_boot_registry_log(registry,&log,1,"registry-test","owned diagnostic")==FGO_OK);
    fgo_boot_import_key timer=owned_key("fgo_runtime_monotonic_ns"); uint64_t after=0;
    CHECK(fgo_boot_registry_monotonic(registry,&timer,&ns)==FGO_OK&&fgo_boot_registry_monotonic(registry,&timer,&after)==FGO_OK&&after>=ns);
    fgo_boot_import_key config=owned_key("fgo_runtime_configuration"); const fgo_runtime_config *configuration=NULL;
    CHECK(fgo_boot_registry_config(registry,&config,&configuration)==FGO_OK&&configuration==fgo_runtime_configuration(runtime)&&configuration->version==1);
    fgo_boot_import_key input=owned_key("fgo_input_poll"); fgo_input_snapshot snapshot={0},received;
    memset(&received,0x55,sizeof received); fgo_input_snapshot prior=received;
    CHECK(fgo_boot_registry_input(registry,&input,&received)==FGO_UNAVAILABLE&&!memcmp(&received,&prior,sizeof prior));
    snapshot.sequence=1; snapshot.buttons=FGO_BUTTON_CONFIRM;
    CHECK(fgo_input_feed(fgo_runtime_input(runtime),&snapshot)==FGO_OK&&fgo_boot_registry_input(registry,&input,&received)==FGO_OK&&received.sequence==1&&received.buttons==FGO_BUTTON_CONFIRM);
    fgo_boot_import_key renderer=owned_key("fgo_runtime_graphics"); fgo_device *device=(fgo_device *)(uintptr_t)1;
    CHECK(fgo_boot_registry_renderer(registry,&renderer,&device)==FGO_UNAVAILABLE&&device==(fgo_device *)(uintptr_t)1);
    CHECK(fgo_runtime_start(runtime)==FGO_OK);
    CHECK(fgo_boot_registry_renderer(registry,&renderer,&device)==FGO_UNAVAILABLE&&device==(fgo_device *)(uintptr_t)1);
    CHECK(fgo_boot_registry_require_guest(registry,&read,FGO_BOOT_CAT_FS,FGO_BOOT_SIG_OWNED_FS_READ_V1,123,&info)==FGO_UNAVAILABLE);
    CHECK(fgo_boot_registry_trace(registry,events,FGO_BOOT_REGISTRY_TRACE_CAPACITY,&count,&dropped)==FGO_OK&&!dropped);
    uint32_t calls=0,unconfirmed=0;
    for(uint32_t i=0;i<count;i++) { calls+=events[i].operation==FGO_BOOT_EVENT_OWNED_CALL; unconfirmed+=events[i].reason==FGO_BOOT_REASON_GUEST_UNCONFIRMED; }
    CHECK(calls>=10&&unconfirmed==1);
    CHECK(fgo_boot_registry_destroy(registry)==FGO_OK&&fgo_runtime_stop(runtime)==FGO_OK&&fgo_runtime_destroy(runtime)==FGO_OK);
    puts("boot registry typed-provider/evidence/missing-ABI/capacity/reentry/trace/owned-runtime checks passed"); return 0;
}
