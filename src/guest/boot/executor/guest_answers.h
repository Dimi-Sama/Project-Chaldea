#ifndef FGO_GUEST_ANSWERS_H
#define FGO_GUEST_ANSWERS_H
#include <stdint.h>
#include "startup_contract.h"
#include "graphics.h"
#include "boot_files.h"
#include "network_state.h"
#include "virtual_lan.h"
#ifdef __cplusplus
extern "C" {
#endif
/* The small answers of the system to the game: arithmetic of the C runtime, bytes, the start of the program, services that this
   program does not have, and the message loop. In Rust: src/runtime-rs/src/guest/answers.rs; without the Rust library:
   guest_answers.inc. */
enum {
    FGO_ANSWER_FLOAT_SIGN,FGO_ANSWER_DOUBLE_SIGN,FGO_ANSWER_FLOAT_TEST,FGO_ANSWER_DOUBLE_TEST,FGO_ANSWER_COMPARE,FGO_ANSWER_FREXP,
    FGO_ANSWER_MODF,FGO_ANSWER_MODFF,FGO_ANSWER_LDIV,FGO_ANSWER_SWAP16,FGO_ANSWER_SWAP32,FGO_ANSWER_ADDRESS,
    FGO_ANSWER_APP_TYPE,FGO_ANSWER_ARGV,FGO_ANSWER_ENVIRONMENT,FGO_ANSWER_MATH_HANDLER,FGO_ANSWER_INVALID_HANDLER,FGO_ANSWER_FILTER,
    FGO_ANSWER_SOCKETS,FGO_ANSWER_SOCKETS_END,FGO_ANSWER_SOCKET_ERROR,FGO_ANSWER_SOCKET,FGO_ANSWER_COM,FGO_ANSWER_COM_END,
    FGO_ANSWER_TIMER,FGO_ANSWER_TIMER_END,FGO_ANSWER_MODULE_NAME,FGO_ANSWER_NO_INPUT,FGO_ANSWER_NO_MEDIA,FGO_ANSWER_NO_CLASS,
    FGO_ANSWER_METRIC,FGO_ANSWER_SYMBOL_OPTIONS,FGO_ANSWER_NO_SYMBOLS,FGO_ANSWER_PEEK,FGO_ANSWER_SHOW,FGO_ANSWER_MESSAGE,
    FGO_ANSWERS_COUNT
};
/* what fgo_answers_call returns. Anything but DONE: the run stops there, and the game's registers are as they were */
enum { FGO_ANSWER_DONE,FGO_ANSWER_UNAVAILABLE,FGO_ANSWER_DIVISION,FGO_ANSWER_OTHER_MODULE,FGO_ANSWER_OTHER_MESSAGE };
typedef struct fgo_answers fgo_answers;
typedef struct {
    void (*log)(const char *line);
    uint32_t (*function_at)(uint64_t address);     /* the function of the image around it, or 0 */
    uint32_t (*start_passes)(void);                /* of the start-up task */
    uint64_t (*now)(void);
    void (*last_error)(uint32_t);
    int32_t *(*socket_error)(void);                /* this thread's: shared with the virtual LAN's calls */
    void (*lock_files)(uint32_t take);
    fgo_status (*surface)(uint32_t pump,fgo_surface_info *); /* the window as it is; `pump`: after a look at its messages */
    fgo_status (*window_callbacks)(uint32_t *there);         /* whether the game's window procedure is called */
    fgo_boot_startup *startup;
    fgo_boot_files *files;
    const fgo_network_state *network;
    fgo_virtual_lan *lan;                          /* null: the sockets are offline */
    uint32_t lan_node;
    uint32_t arcade;                               /* the cabinet's service is there */
    uint32_t legacy;                               /* the program's name without its directory */
    /* the message loop */
    uint64_t *peeks;
    const uint32_t *armed_at,*start_state;         /* fgo_whole_boot_stats: startupArmedAtPass, startupTaskState */
    const uint64_t *quit_at;                       /* 0: no limit */
    uint64_t most_peeks,most_start_passes;         /* 0: no limit */
    uint64_t image,image_bytes;                    /* where the game's program is in memory */
} fgo_answers_host;
fgo_answers *fgo_answers_create(const fgo_answers_host *);
void fgo_answers_destroy(fgo_answers *);
/* The game's loop is to end: the player chose so in the menu. From any thread. */
void fgo_answers_quit(fgo_answers *);
/* `ret`: where the game goes on; `name`: of the function it calls. On the thread that `cpu` belongs to. */
uint32_t fgo_answers_call(fgo_answers *,uint32_t call,void *cpu,uint64_t ret,const char *name);
/* memcpy / memmove and memset. 0: there is no such memory, and nothing was done */
uint32_t fgo_answers_copy(void *cpu);
uint32_t fgo_answers_fill(void *cpu);
#ifdef __cplusplus
}
#endif
#endif
