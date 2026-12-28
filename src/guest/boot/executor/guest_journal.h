/* What a session did (src/runtime-rs/src/guest/journal.rs): the functions of the image in the order they were first entered, with
 * the named ones that the log tells about (milestones.txt), the files it asked for, and at the end boot_run.json and
 * boot_executed.tsv. Any thread may call it. */
#ifndef FGO_GUEST_JOURNAL_H
#define FGO_GUEST_JOURNAL_H
#include <stdint.h>
#include "guest_cadence.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const char *directory;                    /* where milestones.txt is, and the two files go */
    uint64_t image,image_bytes;
    double (*now)(void);                      /* milliseconds since the start */
    void (*log)(const char *);
    uint32_t (*function_of)(uint64_t at);     /* the function of the image that an address is in, or 0 */
    const uint32_t *entries;                  /* how often each function was entered, by its place in the image; other threads count */
} fgo_journal_host;
typedef struct fgo_journal fgo_journal;
fgo_journal *fgo_journal_create(const fgo_journal_host *);
void fgo_journal_destroy(fgo_journal *);
/* The functions that milestones.txt names, one after the other. 0: there is no such one. */
uint32_t fgo_journal_milestone(const fgo_journal *,uint32_t index,uint32_t *rva);
/* A function is entered for the first time. */
void fgo_journal_first(fgo_journal *,uint32_t rva,int32_t thread);
uint64_t fgo_journal_functions(const fgo_journal *);
/* The image's main begins: what was entered so far, and how often, is its static initialization. Once. */
void fgo_journal_at_main(fgo_journal *);
/* The game asked for a file. WHERE: 0 refused, 1 the read-only root, 2 the writable one. */
void fgo_journal_file(fgo_journal *,const char *op,const char *path,uint32_t where,const char *result,uint64_t from);
/* The game wanted to start a program. */
void fgo_journal_process(fgo_journal *,const char *command);

enum { FGO_JOURNAL_FRAMES=48,FGO_JOURNAL_PARTS=5 };
typedef struct { uint32_t count,frames[FGO_JOURNAL_FRAMES]; } fgo_journal_stack; /* functions under way, the innermost first */
typedef struct {
    int32_t id; uint32_t unused;
    uint64_t entries,guest_calls,stack_used,throws,catches,cleanups,escaped,violations,walks,frames,chained,leaf,mismatches;
    fgo_journal_stack stack;
} fgo_journal_thread;
typedef struct { const char *module,*name,*policy; uint64_t calls,order,first_return,arguments[4]; uint32_t slot; int32_t thread; } fgo_journal_import;
typedef struct { int32_t slots,done,index; uint32_t finished; uint64_t current; } fgo_journal_initializers;
/* A C++ exception of the host's libraries. PARAMETERS as the system gave them, CAPTURED of them kept. */
typedef struct { uint32_t index,native_thread; int32_t thread; uint32_t in_guest,parameters,captured; uint64_t address,information[4]; } fgo_journal_exception;
typedef struct {
    const char *profile,*const *arguments; uint32_t argument_count;
    uint32_t skipped; uint64_t skipped_calls;
    const char *parts[FGO_JOURNAL_PARTS];     /* JSON objects: timing, camera, tasks, test of the camera, poses */
    const fgo_cadence *cadence;
    const char *kind,*detail,*symbol;         /* why it ended */
    int32_t thread; uint32_t innermost,site,self_test;
    uint64_t returns_to,target,sp,stop_arguments[6],registers[5]; /* rax rcx rdx r8 r9 */
    fgo_journal_stack stack;
    fgo_journal_initializers c,cpp;
    uint32_t functions_in_table; int32_t sync_objects;
    uint64_t entries,direct,indirect,virtual_calls,host_functions,landings,allocations,frees,locks,exits,sections,cpuid;
    uint64_t import_table,to_native,from_native,uncaught;
    int64_t exceptions,exceptions_in_guest;
    uint32_t trace_available,trace_enabled,trace_capacity,trace_observed; /* exceptions of the host's libraries */
    const fgo_journal_exception *trace; uint32_t trace_count;
    /* The module that an address is in: its name's length, up to ROOM, and how far into it. 0: none. */
    uint32_t (*module)(uint64_t at,char *name,uint32_t room,uint64_t *rva);
    uint32_t thread_count,import_count,binding_count;
    const fgo_journal_thread *threads; const fgo_journal_import *imports; /* those that were called */
    const fgo_journal_import *bindings;                                   /* those that the game asked for by name */
} fgo_journal_end;
/* Writes the two files. 0: one could not be written. */
uint32_t fgo_journal_finish(fgo_journal *,const fgo_journal_end *);
#ifdef __cplusplus
}
#endif
#endif
