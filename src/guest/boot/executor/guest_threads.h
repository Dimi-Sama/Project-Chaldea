/* The game's threads: the calls that start, join, wait for, order and close them, and its waits for events
 * (src/runtime-rs/src/guest/threads.rs). A thread's handle is the worker's address (worker_host.h), never one of the system. */
#ifndef FGO_GUEST_THREADS_H
#define FGO_GUEST_THREADS_H
#include "../worker_host.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_GUEST_THREAD_START=0,FGO_GUEST_THREAD_BEGIN,FGO_GUEST_THREAD_JOIN,FGO_GUEST_THREAD_WAIT,FGO_GUEST_THREAD_WAIT_EX,
       FGO_GUEST_THREAD_WAIT_MANY,FGO_GUEST_THREAD_PRIORITY,FGO_GUEST_THREAD_PROCESSOR,FGO_GUEST_THREAD_CLOSE,FGO_GUEST_THREAD_CALLS };
enum { FGO_GUEST_THREAD_JOIN_BEGINS=0,FGO_GUEST_THREAD_JOIN_WAITS=1,FGO_GUEST_THREAD_JOIN_ENDS=2 };
enum { FGO_GUEST_THREAD_SYSTEM_PRIORITY=0,FGO_GUEST_THREAD_SYSTEM_PROCESSOR=1,FGO_GUEST_THREAD_SYSTEM_CLOSE=2 };
typedef struct {
    fgo_boot_worker_host *workers;
    /* Makes and starts one; does not return when that cannot be done. */
    fgo_boot_worker *(*create)(void *cpu,void *thread,uint64_t entry,uint64_t argument);
    /* The worker with that handle; *closed: the byte that says whether the game has closed or joined it. */
    fgo_boot_worker *(*find)(uint64_t handle,uint8_t **closed);
    uint32_t (*stopping)(uint32_t in_game); /* the run is ending; in_game: only asked of threads that run the game's code */
    void (*joining)(void *thread,fgo_boot_worker *,uint32_t phase,uint32_t status);
    uint32_t (*close_file)(uint64_t handle,uint32_t *closed);              /* 0: not one of guest_handles.h */
    uint64_t (*system)(uint32_t what,uint64_t handle,uint32_t value);      /* for a handle of the system */
    void (*last_error)(uint32_t error);                                    /* SetLastError */
    uint32_t owned_runtime,zero;                                           /* events are those of guest_sync.h */
} fgo_guest_threads_host;
/* Why the run cannot go on. kind 0: the reason alone; 1: `symbol` is the call that has no meaning for a thread of ours;
 * 2: `symbol` names what is missing. */
typedef struct { uint32_t kind,zero; const char *symbol,*reason; uint64_t detail; } fgo_guest_threads_stop;
/* cpu: the calling thread's cpu_t, as an import finds it (the return address is already taken off the stack). 1: served. */
uint32_t fgo_guest_threads_call(uint32_t call,void *cpu,void *thread,const fgo_guest_threads_host *,fgo_guest_threads_stop *);
#ifdef __cplusplus
}
#endif
#endif
