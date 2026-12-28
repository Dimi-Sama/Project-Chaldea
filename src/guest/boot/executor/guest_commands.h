/* The game's graphics commands on their way to the renderer (src/runtime-rs/src/guest/commands.rs): what each is, its
 * arguments out of the registers and the stack, and what is noted the first time. One thread at a time. */
#ifndef FGO_GUEST_COMMANDS_H
#define FGO_GUEST_COMMANDS_H
#include <stdint.h>
#include "../../../core/graphics.h"
#include "../indexed_snapshot.h"
#ifdef __cplusplus
extern "C" {
#endif
/* A cell of the game's table of OpenGL functions; the names stay where they are. */
typedef struct { uint32_t slot; const char *name; } fgo_command_slot;
enum { FGO_COMMAND_LISTS=1,FGO_COMMAND_SOURCE=2,FGO_COMMAND_DRAW=4,FGO_COMMAND_ADDRESS_RANGE=8,FGO_COMMAND_BUFFER_RANGE=16,
       FGO_COMMAND_BUFFER_BASE=32,FGO_COMMAND_SHADER=64 };
/* Which arguments tell what a command binds, for who observes them. */
enum { FGO_BINDS_NONE=0,FGO_BINDS_ACTIVE_TEXTURE,FGO_BINDS_NOTHING,FGO_BINDS_FIRST,FGO_BINDS_BOTH,FGO_BINDS_TEXTURE };
typedef struct {
    const char *name;
    uint32_t buffers;                                          /* 0, or FGO_BUFFERS_* (guest_buffers.h) */
    uint32_t key,flags;
    uint32_t arguments;                                        /* for the short way; 0: not for it */
} fgo_command_info;
typedef struct {
    const char *directory;
    uint64_t image,image_bytes;
    const fgo_command_slot *slots; uint32_t slot_count;
    uint32_t trace,trace_from;                                 /* write gfx_trace.tsv, from this pass on */
    uint32_t (*arguments)(const char *name);                   /* how many the short way takes for the command; 0: it does not */
    int (*direct)(void *queue,const char *name,uint32_t arguments,uint64_t,uint64_t,uint64_t,uint64_t,const uint64_t *others);
    uint32_t (*call)(const char *name,const fgo_stream_args *,uint64_t *result);
    const fgo_indexed_snapshot *(*lists)(void *cpu,const fgo_stream_args *,uint64_t sp,uint64_t ret,uint32_t range_known,uint64_t range_bytes);
    /* With the arguments as the game gave them, before and after the renderer has the command. */
    void (*observe)(void *cpu,const fgo_command_info *,const fgo_stream_args *,uint64_t ret,uint32_t after);
    uint32_t (*function)(uint64_t at);
    uint32_t (*pass)(void);
    uint32_t (*sources)(void);                                 /* whether the shaders' sources are written down now */
    void (*log)(const char *);
} fgo_commands_host;
typedef struct {
    uint32_t direct,address_consumer;
    uint32_t shader,shader_stage,shader_bytes,shader_in_image;
    uint32_t draw,draw_function,draw_mode,draw_count,draw_instances,draw_pass,draw_indexed,draw_index_type,draw_batches;
    char draw_name[48];
} fgo_commands_firsts;
typedef struct fgo_commands fgo_commands;
fgo_commands *fgo_commands_create(const fgo_commands_host *);
void fgo_commands_destroy(fgo_commands *);
/* The command of a cell; "unknown-slot" for any other place. */
const fgo_command_info *fgo_commands_info(const fgo_commands *,uint32_t slot);
/* The way of most commands of a battle: from the registers into the renderer's queue in one step. 0: it did nothing. */
int fgo_commands_direct(fgo_commands *,void *queue,void *cpu,uint32_t slot);
/* DONE: the function has returned to the game. UNKNOWN: the renderer does not know the command. LISTS: those of a multi-draw
 * were refused. REFUSED: by the renderer, with *status. */
enum { FGO_COMMANDS_DONE=0,FGO_COMMANDS_UNKNOWN,FGO_COMMANDS_LISTS,FGO_COMMANDS_REFUSED };
uint32_t fgo_commands_call(fgo_commands *,void *cpu,uint32_t slot,uint32_t *status);
/* A trace is written, or something of the first times is still to be noted: not the time for the short way. */
int fgo_commands_watching(const fgo_commands *);
void fgo_commands_firsts_get(const fgo_commands *,fgo_commands_firsts *);
/* Closes the trace. */
void fgo_commands_end(fgo_commands *);
#ifdef __cplusplus
}
#endif
#endif
