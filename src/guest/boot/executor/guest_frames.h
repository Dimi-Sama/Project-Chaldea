/* The pace of the images and the log of their times (src/runtime-rs/src/guest/frames.rs). The host reads the clock and waits. */
#ifndef FGO_GUEST_FRAMES_H
#define FGO_GUEST_FRAMES_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* Frame pacing. The original presents with vertical sync on the cabinet's 60 Hz display, and one pass per 1/60 s is the
   game's time base: its frame-skip controller's nominal frame is 16,666 / 16,667 / 16,667 us (0x27dba0), it runs extra
   logic passes when a frame was late, and it has nothing that slows a pass arriving early. A PC display refreshes at whatever
   it refreshes, so the pace is kept here, independent of the display and of the renderer: a present returns no earlier than
   one nominal frame after the previous one was due. A late present is not delayed further (the engine's own frame skip then
   catches the simulation up, as on the cabinet). */
typedef struct {
    double hz;                                /* 0: no pace */
    int64_t frequency,due;                    /* of the clock; when the next image may return, 0 before the first */
    uint64_t presents,waited,late,resync,wait_ticks;
} fgo_pace;
/* After a present, at NOW: 0, or the time to wait for; then fgo_pace_waited with the time before and after the wait. */
int64_t fgo_pace_ask(fgo_pace *,int64_t now);
void fgo_pace_waited(fgo_pace *,int64_t before,int64_t after);
/* Frame log: one record per present, appended to frame-times.tsv every 600 presents and at the end of the run
   (scripts/recomp/frame_times.py reads it), so a run stopped from outside keeps its frame times. It costs two clock reads and
   one store per present, so it gives the frame times of an ordinary, unprofiled session. The append is counted in the next
   frame's work. work = from the end of the previous present to this one (everything the game did for the frame); the interval
   additionally contains the present and the pace's wait. */
typedef struct {
    uint64_t begin,presented,end;             /* of the present, on the clock; the end is after the pace's wait */
    uint32_t pass;
    float scale,gpu_busy,gpu_span;            /* the 3D scale decided for this frame; the newest completed GPU frame, in ms */
    uint32_t drs_reason,drs_branch;
} fgo_frame;
typedef struct fgo_frames fgo_frames;
fgo_frames *fgo_frames_create(const char *directory,uint64_t frequency);
void fgo_frames_add(fgo_frames *,const fgo_frame *);
/* 0, or 1 when the file cannot be written (once: nothing is written any more). LAST: the file is closed. */
uint32_t fgo_frames_flush(fgo_frames *,uint32_t last);
void fgo_frames_destroy(fgo_frames *);
#ifdef __cplusplus
}
#endif
#endif
