/* The game's file calls of the C runtime and of Windows: from its registers and memory to the file backend (boot_files.h,
 * file_bridge.h), or to a stream of guest_stdio.h with the owned runtime (src/runtime-rs/src/guest/files.rs). */
#ifndef FGO_GUEST_FILES_H
#define FGO_GUEST_FILES_H
#include "../file_bridge.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_GUEST_FILE_STAT=0,FGO_GUEST_FILE_MKDIR,FGO_GUEST_FILE_REMOVE,FGO_GUEST_FILE_RMDIR,FGO_GUEST_FILE_RENAME,
       FGO_GUEST_FILE_MOVE,FGO_GUEST_FILE_FOPEN,FGO_GUEST_FILE_FOPEN_S,FGO_GUEST_FILE_FIOPEN,FGO_GUEST_FILE_SOPEN,
       FGO_GUEST_FILE_CLOSE,FGO_GUEST_FILE_FCLOSE,FGO_GUEST_FILE_FREAD,FGO_GUEST_FILE_FWRITE,FGO_GUEST_FILE_FSEEK,
       FGO_GUEST_FILE_FSEEKI64,FGO_GUEST_FILE_FTELL,FGO_GUEST_FILE_DIRECTORY,FGO_GUEST_FILE_FIND_FIRST,
       FGO_GUEST_FILE_FIND_NEXT,FGO_GUEST_FILE_FIND_CLOSE,FGO_GUEST_FILE_CALLS };
typedef struct {
    fgo_boot_files *files; fgo_boot_file_bridge *searches;
    /* The lock of the file backend, taken and given back around each use of it, never while the game's memory is used. */
    void (*lock)(void *context,uint32_t take); void *context;
    void (*log)(void *thread,const char *text);
    /* a file that the game looked for or opened */
    void (*note)(void *thread,const char *operation,const char *path,uint32_t found);
    void (*last_error)(uint32_t error); /* SetLastError */
    uint32_t owned_runtime; /* streams are those of guest_stdio.h, and errors go to its errno too */
    uint32_t trace;         /* log each owned stream that is opened or read */
} fgo_guest_files_host;
/* cpu: the calling thread's cpu_t, as an import finds it (the return address is already taken off the stack).
 * 1: served; 0: nothing was done, the run cannot go on. */
uint32_t fgo_guest_files_call(uint32_t call,void *cpu,void *thread,const fgo_guest_files_host *);
#ifdef __cplusplus
}
#endif
#endif
