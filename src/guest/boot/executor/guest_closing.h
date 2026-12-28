#ifndef FGO_GUEST_CLOSING_H
#define FGO_GUEST_CLOSING_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* What the log says of the game's 32 sound cues while the game closes: each has a thread, which the game's main thread stops
   under a lock and waits for. Only read: nothing of the game, of a lock or of a wait is changed. In Rust:
   src/runtime-rs/src/guest/closing.rs; without the Rust library: guest_closing.inc. The game's main thread only. */
typedef struct fgo_closing fgo_closing;
typedef struct { int32_t cpu,closed; uint32_t creator,finished,joined,join_pending; } fgo_closing_thread;
typedef struct {
    void (*log)(const char *line);
    uint32_t (*read)(uint64_t at,void *to,uint32_t bytes);              /* 0: it cannot be read */
    uint32_t (*thread)(uint64_t handle,fgo_closing_thread *);           /* 0: not one of the game's threads */
    uint64_t image;
} fgo_closing_host;
typedef struct { uint64_t address; uint32_t index; } fgo_closing_cue;
enum { FGO_CLOSING_LOCKS,FGO_CLOSING_LOCKED,FGO_CLOSING_JOINS,FGO_CLOSING_WAITS,FGO_CLOSING_JOINED };
fgo_closing *fgo_closing_create(const fgo_closing_host *);
void fgo_closing_destroy(fgo_closing *);
/* the cue whose lock is this object, or whose thread has this handle; 0: none */
uint32_t fgo_closing_of_lock(const fgo_closing *,uint64_t object,fgo_closing_cue *);
uint32_t fgo_closing_of_thread(const fgo_closing *,uint64_t handle,fgo_closing_cue *);
/* one line, the first time for each cue and phase. handle: of the thread that is waited for; 0: the cue's */
void fgo_closing_tell(fgo_closing *,const fgo_closing_cue *,uint32_t phase,int32_t result,uint64_t handle);
#ifdef __cplusplus
}
#endif
#endif
