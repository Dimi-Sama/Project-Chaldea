/* The buffers that the game makes on the graphics device, and its commands on them (src/runtime-rs/src/guest/buffers.rs).
 * One thread at a time. */
#ifndef FGO_GUEST_BUFFERS_H
#define FGO_GUEST_BUFFERS_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    /* graphics.h, on the run's device; 0: done, FGO_UNAVAILABLE: this device cannot */
    uint32_t (*create)(uint64_t bytes,uint32_t cpu_visible,uint32_t *id);
    uint32_t (*release)(uint32_t id);
    uint32_t (*map)(uint32_t id,uint64_t offset,uint64_t bytes,void **at);
    uint32_t (*unmap)(uint32_t id);
    uint32_t (*write)(uint32_t id,uint64_t offset,const void *from,uint64_t bytes);
    uint32_t (*flush)(uint32_t id,uint64_t offset,uint64_t bytes);
    uint32_t (*copy)(uint32_t from,uint64_t read,uint32_t to,uint64_t write,uint64_t bytes);
    uint32_t (*address)(uint32_t id,uint64_t out[3]);          /* address, bytes, generation */
    uint32_t (*resident)(uint32_t id,uint32_t access);         /* FGO_RESIDENT_* */
    /* One of the renderer's own commands, in their order and without waiting for them; ~0: there is no such renderer now. */
    uint32_t (*command)(const char *name,const uint64_t args[5]);
    void (*log)(const char *);
    uint32_t (*pass)(void);
    void (*refused)(void);                                     /* the device refused a new buffer: its state is worth logging */
    uint32_t in_order;                                         /* the renderer takes updates and copies as commands, and its mapped memory is coherent */
    uint32_t device_memory;                                    /* which buffers may lie there: 0 none, 1 those never written after, 2 all that are never mapped */
} fgo_buffers_host;
typedef struct { uint32_t created,address_queries,first_address_query,resident,entries; } fgo_buffers_counts;
/* Why the run cannot go on. SYMBOL is empty where the name of the place stays the last one. */
typedef struct { char symbol[40],reason[96]; uint64_t detail; } fgo_buffers_stop;
typedef struct fgo_buffers fgo_buffers;
fgo_buffers *fgo_buffers_create(const fgo_buffers_host *);
void fgo_buffers_destroy(fgo_buffers *);
void fgo_buffers_counts_get(const fgo_buffers *,fgo_buffers_counts *);
/* The commands on buffers, as whole_boot.cpp finds them by name. */
enum { FGO_BUFFERS_BIND=1,FGO_BUFFERS_DELETE,FGO_BUFFERS_UNMAP,FGO_BUFFERS_MAP_NAMED,FGO_BUFFERS_MAP,FGO_BUFFERS_SUBDATA,FGO_BUFFERS_FLUSH,
       FGO_BUFFERS_COPY,FGO_BUFFERS_PARAMETER,FGO_BUFFERS_RESIDENT };
/* PASS: not of a buffer known here, it is the renderer's; TOO: the renderer has to know it too, but it is done without it;
 * DONE; BRIDGED: done, with something for the device; STOP. After DONE and BRIDGED the function has returned to the game. */
enum { FGO_BUFFERS_PASS=0,FGO_BUFFERS_TOO,FGO_BUFFERS_DONE,FGO_BUFFERS_BRIDGED,FGO_BUFFERS_STOP };
uint32_t fgo_buffers_call(fgo_buffers *,void *cpu,uint32_t command,uint32_t slot,fgo_buffers_stop *);
/* The game's own function that makes a buffer (0xc09df0), entered: BRIDGED or STOP. */
uint32_t fgo_buffers_make(fgo_buffers *,void *cpu,fgo_buffers_stop *);
/* What was asked for so far: " flags 0x..: count (MiB);" each. The bytes written, without the 0. */
uint32_t fgo_buffers_asked(const fgo_buffers *,char *text,uint32_t capacity);
/* After the game: what it left. 0, or a device's refusal; then it can be asked again. */
uint32_t fgo_buffers_end(fgo_buffers *);
#ifdef __cplusplus
}
#endif
#endif
