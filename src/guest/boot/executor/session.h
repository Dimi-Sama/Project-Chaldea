/* A session of the game: what src/runtime-rs/src/guest/session.rs, which prepares everything and gives it back, needs from the C++
 * side: the run itself, and the report over its counters. One session in a process, on the main thread. */
#ifndef FGO_SESSION_H
#define FGO_SESSION_H
#include "whole_boot.h"
#include "arcade_storage.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    fgo_runtime *runtime;
    const char *work_image,*output;
    fgo_cabinet_service *cabinet;
    fgo_boot_files *files;
    fgo_boot_display *display;
    fgo_arcade_service *arcade;
    fgo_device_service *devices;
    fgo_local_reader *reader;
    struct fgo_master_session *master_session;
    const fgo_game_bindings *bindings; /* or null */
    fgo_gamepad *gamepad;
    const char *language_pack;         /* or null */
    fgo_arcade_storage storage;
    uint64_t timeout_ns;
    uint32_t local_seed,local_summon,play;
    uint32_t click_fixture,terms_fixture,returning_fixture,battle_fixture; /* the scripts of the tests */
} fgo_session_desc;
typedef struct {
    uint32_t guest_released,destroy_status,exit_called;
    int32_t exit_code;
    uint64_t exit_registered,exit_completed,exit_failed,abi_violations;
} fgo_session_result;
typedef struct {
    const char *backend; /* the renderer that was used at the end */
    uint32_t status,stopped,owners_released,free_play,device_ready_mask;
    int32_t lan_server_count;
    const fgo_arcade_service_stats *arcade;
    const fgo_device_service_stats *devices;
    const fgo_local_reader_stats *reader;
    const fgo_arcade_durable_stats *saves;
} fgo_session_end;
/* What session.c does: `run`, the game until it ends (the status of fgo_runtime_execute); `report`, state/whole-boot.json, before the
   runtime is destroyed; `summary`, the line on stdout that the scripts read. */
/* The program: portable gl|vulkan <game> <data> <output>. Its exit code: 0, the game ended by itself and everything was given back;
   3, stopped before that; 1, something failed; 2, a wrong setting; 4, the Master's slot is in use;
   5, Windows had put something else at the game's fixed address (by chance, seldom): it is to be started again. */
typedef struct {
    fgo_status (*run)(const fgo_session_desc *,fgo_session_result *);
    fgo_status (*report)(fgo_runtime *,const fgo_session_end *);
    void (*summary)(uint32_t status,uint32_t runtime_destroyed);
} fgo_session_host;
int fgo_session_main(int argc,char **argv,const fgo_session_host *);
#ifdef __cplusplus
}
#endif
#endif
