/* The game's Win32 file handles (it reads its resources with them), its global memory blocks and its sort: from its registers
 * to the file backend (src/runtime-rs/src/guest/handles.rs). Only what the game was seen to ask for is served. */
#ifndef FGO_GUEST_HANDLES_H
#define FGO_GUEST_HANDLES_H
#include "../file_bridge.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_GUEST_HANDLE_OPEN=0,FGO_GUEST_HANDLE_READ,FGO_GUEST_HANDLE_RESULT,FGO_GUEST_HANDLE_SIZE_EX,FGO_GUEST_HANDLE_SIZE,
       FGO_GUEST_HANDLE_SEEK,FGO_GUEST_HANDLE_GLOBAL_ALLOC,FGO_GUEST_HANDLE_GLOBAL_FREE,FGO_GUEST_HANDLE_GLOBAL_SIZE,
       FGO_GUEST_HANDLE_SORT,FGO_GUEST_HANDLE_CALLS };
/* What a call ends with; every one but the first: the run cannot go on. */
enum { FGO_GUEST_HANDLE_DONE=0,FGO_GUEST_HANDLE_OTHER_OPEN=1,FGO_GUEST_HANDLE_UNKNOWN=2,FGO_GUEST_HANDLE_NO_EVENT=3,
       FGO_GUEST_HANDLE_NO_MEMORY_THERE=4,FGO_GUEST_HANDLE_MOVEABLE=5,FGO_GUEST_HANDLE_BAD_SORT=6 };
typedef struct fgo_guest_handles fgo_guest_handles; /* the open files, by handle */
fgo_guest_handles *fgo_guest_handles_create(void);
void fgo_guest_handles_destroy(fgo_guest_handles *); /* closes what is open: before the end of the file backend */
/* Whether it is one of the numbers that these handles have, open or not. */
uint32_t fgo_guest_handles_token(uint64_t handle);
/* With the lock of the file backend, as fgo_guest_handles_destroy. 0: not open. */
uint32_t fgo_guest_handles_close(fgo_guest_handles *,uint64_t handle);
typedef struct {
    fgo_guest_handles *handles; fgo_boot_files *files;
    void (*lock)(void *context,uint32_t take); void *context; /* of the file backend */
    void (*log)(void *thread,const char *text);
    void (*last_error)(uint32_t error);      /* SetLastError */
    uint32_t (*signal)(uint64_t event);      /* 0: there is no such event */
    /* Asks the game's function; if that raises an exception, this does not return. */
    int32_t (*compare)(void *cpu,void *thread,uint64_t function,uint64_t a,uint64_t b);
} fgo_guest_handles_host;
/* cpu: the calling thread's cpu_t, as an import finds it (the return address is already taken off the stack). */
uint32_t fgo_guest_handles_call(uint32_t call,void *cpu,void *thread,const fgo_guest_handles_host *);
#ifdef __cplusplus
}
#endif
#endif
