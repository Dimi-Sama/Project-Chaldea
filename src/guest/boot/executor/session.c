/* See session.h. */
#include "session.h"
#include "session_text.h"
#include <inttypes.h>
#include <string.h>

typedef struct {
    fgo_whole_boot_desc desc;
    fgo_whole_boot *guest;
    fgo_whole_boot_stats stats;
    fgo_whole_boot_teardown teardown;
    fgo_status run_status,destroy_status;
} boot;
static boot b;

static void stage(const char *name,fgo_status status) { fprintf(stderr,"portable.startup stage=%s status=%u before_guest=1\n",name,status); }
static fgo_status start_guest(void *user,fgo_runtime *runtime) {
    (void)user;b.desc.runtime=runtime;
    const fgo_status created=fgo_whole_boot_create(&b.desc,&b.guest);
    stage("guest-create",created);
    if(created){fprintf(stderr,"whole boot creation refused (status %u)\n",created);return created;}
    stage("guest-enter",FGO_OK);
    b.run_status=fgo_whole_boot_run(b.guest);
    const fgo_status snapshot=fgo_whole_boot_snapshot(b.guest,&b.stats);
    return snapshot?snapshot:b.run_status;
}
static fgo_status step_guest(void *user,fgo_runtime *runtime,uint32_t *next) { (void)user;(void)runtime;*next=0;return FGO_OK; }
static void stop_guest(void *user,fgo_runtime *runtime) {
    (void)user;(void)runtime;
    if(b.guest){b.destroy_status=fgo_whole_boot_destroy(b.guest,&b.teardown);if(b.teardown.contextReleased)b.guest=NULL;}
}
static fgo_status session_run(const fgo_session_desc *d,fgo_session_result *out) {
    b.desc.version=2;b.desc.mode=FGO_WHOLE_BOOT_PORTABLE;
    b.desc.portable_capabilities=(fgo_portable_capabilities){FGO_PORTABLE_CAPABILITIES_VERSION,FGO_PORTABLE_CAPABILITIES_PROFILE};
    b.desc.cabinet_startup_mode=FGO_WHOLE_BOOT_STARTUP_SAVED;
    b.desc.work_image_utf8=d->work_image;b.desc.owned_output_utf8=d->output;b.desc.timeout_ns=d->timeout_ns;
    b.desc.cabinet=d->cabinet;b.desc.files=d->files;b.desc.display=d->display;b.desc.arcade=d->arcade;b.desc.devices=d->devices;
    b.desc.portable_reader=d->reader;b.desc.portable_master_session=d->master_session;b.desc.portable_master_storage=d->storage;
    b.desc.portable_bindings=d->bindings;b.desc.portable_gamepad=d->gamepad;b.desc.portable_language_pack=d->language_pack;
    b.desc.portable_local_seed=d->local_seed;b.desc.portable_local_summon=d->local_summon;b.desc.portable_play=d->play;
    b.desc.portable_owned_click_fixture=d->click_fixture;b.desc.portable_owned_terms_fixture=d->terms_fixture;
    b.desc.portable_owned_returning_fixture=d->returning_fixture;b.desc.portable_owned_battle_fixture=d->battle_fixture;
    uint32_t steps=0;const fgo_core_api api={1,&b,start_guest,step_guest,stop_guest};
    const fgo_status status=fgo_runtime_execute(d->runtime,&api,1,&steps);
    *out=(fgo_session_result){!b.guest,b.destroy_status,b.stats.guestExitCalled,b.stats.guestExitCode,
        b.teardown.exitRegistered,b.teardown.exitCompleted,b.teardown.exitFailed,b.stats.abiViolations};
    return status;
}
static fgo_status session_report(fgo_runtime *runtime,const fgo_session_end *e) {
    /* the names that the report uses */
    static const char *const argv[]={"","portable"},lan_text[]="offline";
    static const fgo_arcade_service_stats no_arcade;static const fgo_device_service_stats no_devices;
    static const fgo_local_reader_stats no_reader;static const fgo_arcade_durable_stats no_saves;
    const char *used_backend=e->backend;const int portable_profile=1;
    const uint32_t owners_released=e->owners_released,stopped=e->stopped,portable_free_play=e->free_play,device_ready_mask=e->device_ready_mask;
    const struct { int32_t server_count; } lan_final={e->lan_server_count};
    const fgo_arcade_service_stats arcade_stats=e->arcade?*e->arcade:no_arcade;
    const fgo_device_service_stats device_stats=e->devices?*e->devices:no_devices;
    const fgo_local_reader_stats reader_stats=e->reader?*e->reader:no_reader;
    const fgo_arcade_durable_stats save_stats=e->saves?*e->saves:no_saves;
#include "session_report.inc"
    return n<0||n>=(int)sizeof report?FGO_IO_ERROR:fgo_runtime_write(runtime,FGO_ROOT_STATE,"whole-boot.json",report,(uint64_t)n);
}
static void session_summary(uint32_t status,uint32_t destroyed) {
    printf("whole BOOT mode=portable status=%u masks=%u/%u entries=%" PRIu64 " stop=%s; guest shutdown=%u runtime destroy=%u\n",
        status,b.stats.realMilestones,b.stats.diagnosticMilestones,b.stats.functionEntries,b.stats.failureSymbol,b.destroy_status,destroyed);
    fflush(stdout);
}
int main(int argc,char **argv) {
    static const fgo_session_host host={session_run,session_report,session_summary};
    return fgo_session_main(argc,argv,&host);
}
