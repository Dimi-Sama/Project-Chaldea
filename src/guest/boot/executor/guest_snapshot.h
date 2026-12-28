/* The lists of a multi-draw, copied out of the game's memory once (src/runtime-rs/src/guest/snapshot.rs).
 *
 * glMultiDrawElementsBaseVertex takes three arrays by address. They are checked against the image's own contract
 * (indexed_snapshot.h) and copied; the renderer is given the copies only. This is the part around that check: what is known of
 * the memory they lie in, so that the system is not asked at every draw, and the record of what was accepted and refused.
 * One thread at a time. */
#ifndef FGO_GUEST_SNAPSHOT_H
#define FGO_GUEST_SNAPSHOT_H
#include <stdint.h>
#include "../indexed_snapshot.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    const char *directory;                    /* where indexed-snapshot.json goes */
    uint64_t image,stack_bytes;               /* the image's address; the size of a guest thread's stack */
    const uint64_t (*sections)[2];            /* its sections: address and bytes, at most FGO_SNAPSHOT_SECTIONS */
    uint32_t section_count;
    uint32_t page;                            /* the system's; above 4096, a section's edge pages are not looked at */
    void (*log)(const char *);
    /* The region of AT: its end, and whether it is committed and read-only. 0: the system does not know. */
    uint32_t (*region)(uint64_t at,uint64_t *end,uint32_t *read_only);
    fgo_indexed_diagnostic_callbacks memory;  /* the general probe, and one coherent read */
    uint32_t own_stack;                       /* the calling thread's stack is known to be mapped: it is not probed */
} fgo_snapshots_host;
enum { FGO_SNAPSHOT_SECTIONS=32 };
typedef struct {
    uint64_t arguments[6],sp,return_rva,stack;  /* of the call; the calling thread's stack */
    uint64_t range_bytes; uint32_t range_known; /* the element address range that the device last accepted */
} fgo_snapshot_call;
typedef struct fgo_snapshots fgo_snapshots;
fgo_snapshots *fgo_snapshots_create(const fgo_snapshots_host *);
void fgo_snapshots_destroy(fgo_snapshots *);
/* Good until the next one; its status says whether there is anything to draw from. */
const fgo_indexed_snapshot *fgo_snapshots_take(fgo_snapshots *,const fgo_snapshot_call *);
/* Writes indexed-snapshot.json, if there was a call; it is also written when something new was seen. */
void fgo_snapshots_report(const fgo_snapshots *);
/* How often the general probe was asked: of the stack or the image, and of other memory. */
void fgo_snapshots_probes(const fgo_snapshots *,uint64_t out[2]);
#ifdef __cplusplus
}
#endif
#endif
