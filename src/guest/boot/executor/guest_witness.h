#ifndef FGO_GUEST_WITNESS_H
#define FGO_GUEST_WITNESS_H
#include <stdint.h>
#include "graphics.h"
#include "gamepad.h"
#ifdef __cplusplus
extern "C" {
#endif
/* What is told about a run without a change to it: the battle tutorial as the game itself judges it, the memory and the device's
   resources, how the game names its uniform ranges, and the small receipts at the end. In Rust:
   src/runtime-rs/src/guest/witness.rs; without the Rust library: guest_witness.inc. The game's main thread only. */
typedef struct fgo_witness fgo_witness;
typedef struct { double private_bytes,peak_commit,working_set,peak_working_set; } fgo_witness_memory; /* in MiB */
typedef struct { uint64_t frames,skipped,over; double latency,latency_max,interval; } fgo_witness_gpu;
typedef struct {
    void (*log)(const char *line);
    uint32_t (*memory)(fgo_witness_memory *);              /* 0: unknown */
    uint32_t (*resources)(fgo_resource_stats *);           /* 0: no device */
    /* the buffers between the game and the device. 0: none yet; else 1 + the length of the list of flags asked for, in `text` */
    uint32_t (*buffers)(uint32_t *entries,char *text,uint32_t room);
    void (*probes)(uint64_t out[2]);
    void (*gpu)(fgo_witness_gpu *);
    double (*sleep_ms)(void);                              /* how long a sleep of 1 ms lasts, measured now */
    fgo_status (*resolve)(uint64_t address,uint64_t bytes,fgo_buffer_view *);
    uint64_t image,image_bytes;
} fgo_witness_host;
/* the tutorial's progress as last seen. phase and step: ~0 before the first */
typedef struct {
    uint64_t control,player;
    uint32_t seen_pass,phase,step,observed;
    float distance,frame_time,seconds_left;                /* distance to the target, or -1 */
    int32_t lever_x,lever_y;                               /* of input slot 0, after the game merged this pass's input */
    uint32_t highest_step,cleared,timed_out;
} fgo_witness_tutorial;
typedef struct {
    uint64_t ranges_bound,ranges_cleared,resolved[3],unresolved[3],most_bytes[3];
    uint64_t pairs_equal,pairs_different,pairs_unpaired;
} fgo_witness_ranges;
fgo_witness *fgo_witness_create(const fgo_witness_host *);
void fgo_witness_destroy(fgo_witness *);
/* the game's object of this player's uid, as the game finds it; 0: none */
uint64_t fgo_witness_object(fgo_witness *,uint64_t uid);
/* 0xde7380(control, uid, .., frame time) is entered */
void fgo_witness_lesson(fgo_witness *,uint64_t control,uint64_t uid,float frame_time,uint32_t pass);
void fgo_witness_tutorial_get(const fgo_witness *,fgo_witness_tutorial *);
void fgo_witness_resources(fgo_witness *,const char *why,uint32_t pass);
void fgo_witness_heartbeat(fgo_witness *,uint64_t presents,uint32_t pass);
/* glBufferAddressRangeNV and its like. 0: a kind that is not known */
uint32_t fgo_witness_address(fgo_witness *,const fgo_stream_args *,uint64_t ret);
/* glBindBufferRange of uniforms; `bytes` 0 and `buffer` 0: glBindBufferBase */
void fgo_witness_uniform(fgo_witness *,uint32_t index,uint32_t set,uint32_t buffer,uint64_t offset,uint64_t bytes);
void fgo_witness_draw(fgo_witness *,uint64_t ret);
/* both names of every point that has one, as JSON; how long the text is, which ends with a NUL within `room` */
uint32_t fgo_witness_uniforms(const fgo_witness *,char *out,uint32_t room);
void fgo_witness_ranges_get(const fgo_witness *,fgo_witness_ranges *);
/* the table jump of 0xc06510, which was translated anew */
void fgo_witness_jump(fgo_witness *,uint64_t target,uint32_t pass);
/* Receipts: files of the run's directory. 0: not written */
uint32_t fgo_witness_jumps_write(const fgo_witness *,const char *path);
typedef struct {
    uint32_t threads,max_live,max_frames,statuses;
    uint64_t captures,recaptures,jumps,jumps_unwinding,frames_abandoned,cleanups,states_unwound,cookie_checks,pruned;
    const uint64_t *rejected;                              /* by status, 0 is not told */
} fgo_witness_nonlocal;
uint32_t fgo_witness_nonlocal_write(const char *path,const fgo_witness_nonlocal *);
typedef struct {
    uint32_t battle_fixture,play,custom_bindings,gamepad;  /* gamepad: `pad` is one's */
    uint64_t frames,key_events,focus_losses,lever_frames,button_frames,keyboard_frames,pad_frames;
    uint64_t attack,dash,target,noble_phantasm,camera;
    fgo_gamepad_info pad;
} fgo_witness_input;
uint32_t fgo_witness_input_write(const fgo_witness *,const char *path,const fgo_witness_input *);
#ifdef __cplusplus
}
#endif
#endif
