#ifndef FGO_PORTABLE_INPUT_H
#define FGO_PORTABLE_INPUT_H
#include "graphics.h"
#include "devices.h"
#include "game_input.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { FGO_PORTABLE_POINTER_QUEUE = 32, FGO_PORTABLE_INPUT_RAW_BYTES = 0x150 };
/* Owner-thread only. InputService is borrowed; no physical reader, key mapping,
   guest pointer or multi-finger ABI is owned here. Errors latch until re-init. */
typedef struct {
    fgo_pointer_event queue[FGO_PORTABLE_POINTER_QUEUE];
    fgo_input *input;
    uint32_t width, height, head, count, initialized;
    fgo_status error;
    uint32_t held, raw_flags, frame_ready;
    fgo_touch last_touch;
    uint64_t sequence, last_frame;
    uint64_t events, coalesced_moves, frames, raw_calls, down_edges, up_edges, resets, overflows;
} fgo_portable_input;

/* Dimensions are client pixels, 1..4096. Invalid init leaves state untouched. */
fgo_status fgo_portable_input_init(fgo_portable_input *, fgo_input *, uint32_t width, uint32_t height);
/* Sink matches the owned graphics surface callback. Copies events; adjacent
   MOVEs may coalesce. Queue overflow is explicit and never drops a release. */
void fgo_portable_input_pointer_sink(void *, const fgo_pointer_event *);
/* One event per strictly advancing guest frame; duplicate frame calls consume
   nothing. DOWN/UP queued together become separate guest-frame edges. */
fgo_status fgo_portable_input_frame(fgo_portable_input *, uint64_t frame);
/* Writes only count byte +0xa8 and one 16-byte entry +0xac: LE u32 flags/id,
   signed client-pixel x/y. The game retains reset/ownership of all other bytes.
   Invalid spans or state errors leave the entire caller buffer untouched. */
fgo_status fgo_portable_input_raw(fgo_portable_input *, void *caller_owned, uint32_t bytes);

/* Original gameplay input bridge: one logical frame of game_input.h projected onto the
   fields of the game's own 0x150-byte input record (the record the image's input manager
   0x270d30 merges into a player's input slot). Recovered layout:
     +0x00 / +0x18 / +0x30   three 149-bit sets: pressed this frame / released this frame / held
     +0x48 + 4*n             twenty analog words; words 14 and 15 are the lever, x and y, in
                             thousandths of full deflection (-1000..1000). (0,0) means "no lever here".
   Button numbers are the game's logical ones, named by its own input test page; they are not
   switch positions of the cabinet's I/O board, and no board, calibration or voltage is modelled. */
enum { FGO_ORIGINAL_BUTTON_TARGET = 3, FGO_ORIGINAL_BUTTON_SPEED_UP = 4, FGO_ORIGINAL_BUTTON_ATTACK = 7,
       FGO_ORIGINAL_BUTTON_NP = 8, FGO_ORIGINAL_BUTTON_CAMERA = 10, FGO_ORIGINAL_BUTTON_LIMIT = 0x95,
       FGO_ORIGINAL_RECORD_SETS_BYTES = 0x48, FGO_ORIGINAL_RECORD_LEVER_OFFSET = 0x80,
       FGO_ORIGINAL_LEVER_FULL = 1000 };
/* Signs of the lever words for "right" and "forward" (away from the camera, up the screen), measured on
   the running game: the lever's y grows towards the player, as screen coordinates do. Movement is
   relative to the camera, which the game owns. */
enum { FGO_ORIGINAL_LEVER_RIGHT_SIGN = 1, FGO_ORIGINAL_LEVER_FORWARD_SIGN = -1 };
/* Writes only the three sets (+0x00..+0x47) and the two lever words (+0x80..+0x87) of a
   caller-owned record image; every other byte is left as it is. Invalid arguments leave the
   whole buffer untouched. */
fgo_status fgo_portable_input_gameplay(const fgo_game_input_frame *, void *caller_owned, uint32_t bytes);

#ifdef __cplusplus
}
#endif
#endif
