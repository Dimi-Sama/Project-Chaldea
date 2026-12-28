/* The mutexes and conditions of the game's C++ library: the calls that it imports (src/runtime-rs/src/guest/locks.rs). An
 * object is one that the library made (thread_primitives.h), or stands in the game's own memory ("in situ") and is known from
 * its initialisation to its end. Any other is refused. */
#ifndef FGO_GUEST_LOCKS_H
#define FGO_GUEST_LOCKS_H
#include "../thread_primitives.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_GUEST_LOCK_CND_INIT=0,FGO_GUEST_LOCK_CND_DESTROY,FGO_GUEST_LOCK_MTX_INIT,FGO_GUEST_LOCK_MTX_DESTROY,
       FGO_GUEST_LOCK_CND_INIT_IN_SITU,FGO_GUEST_LOCK_CND_DESTROY_IN_SITU,FGO_GUEST_LOCK_MTX_INIT_IN_SITU,
       FGO_GUEST_LOCK_MTX_DESTROY_IN_SITU,FGO_GUEST_LOCK_MTX_LOCK,FGO_GUEST_LOCK_MTX_TRYLOCK,FGO_GUEST_LOCK_MTX_UNLOCK,
       FGO_GUEST_LOCK_MTX_OWNS,FGO_GUEST_LOCK_CND_SIGNAL,FGO_GUEST_LOCK_CND_BROADCAST,FGO_GUEST_LOCK_CND_WAIT };
/* UNAVAILABLE: the run cannot go on. REJECTED: the same, *reason says why an object cannot be made or destroyed there.
 * STOPPING: the run is ending, and the wait was given up with the mutex held. */
enum { FGO_GUEST_LOCK_DONE=0,FGO_GUEST_LOCK_UNAVAILABLE=1,FGO_GUEST_LOCK_REJECTED=2,FGO_GUEST_LOCK_STOPPING=3 };
typedef struct fgo_guest_locks fgo_guest_locks; /* the objects that stand in the game's memory */
fgo_guest_locks *fgo_guest_locks_create(void);
void fgo_guest_locks_destroy(fgo_guest_locks *);
typedef struct {
    fgo_guest_locks *locks; fgo_boot_thread_primitives *primitives;
    const char *(*unwritable)(const void *object,uint32_t bytes); /* why that memory cannot hold an object; NULL: it can */
    uint32_t (*stopping)(void);
    uint64_t *slices;       /* counts the waits that ended by their time (an atomic number) */
    uint32_t owned_runtime; /* objects in the game's memory are those of guest_sync.h, not the system's */
    uint32_t resume;        /* a wait whose time ended returns to the game, which looks again and waits again */
} fgo_guest_locks_host;
/* cpu: the calling thread's cpu_t, as an import finds it. */
uint32_t fgo_guest_locks_call(uint32_t call,void *cpu,const fgo_guest_locks_host *,const char **reason);
/* The end of a stopped run. Releases what the calling thread still holds in the game's memory; 0: something could not be. */
uint32_t fgo_guest_locks_release_mine(uint32_t owned_runtime);
/* Wakes whoever waits on a condition in the game's memory. */
void fgo_guest_locks_wake(const fgo_guest_locks *,uint32_t owned_runtime);
typedef struct { void *object; uint32_t kind,zero; } fgo_guest_lock_entry; /* FGO_BOOT_THREAD_OBJECT_... */
size_t fgo_guest_locks_snapshot(const fgo_guest_locks *,fgo_guest_lock_entry *out,size_t capacity); /* how many there are */
#ifdef __cplusplus
}
#endif
#endif
