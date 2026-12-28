#ifndef FGO_AUDIO_OUTPUT_H
#define FGO_AUDIO_OUTPUT_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Owned audio output device (host side; no guest address, no game data format).

   WHAT IS VERIFIED. The original game has its own sound engine inside the
   image: it decodes its Ogg Vorbis assets with the libVorbis it is linked with, mixes every voice itself and hands the
   finished mix to one output device, in periods: it waits for the device's "period" event, takes a buffer of exactly
   the device's buffer size, fills all of it and gives it back (render loop 0xd3ad90, mixer 0xd3a470). The only format
   it offers is 4 channels, 44100 Hz, signed 16 bit (table 0x14d7dc0); the four channels are two stereo programmes of
   the same mix with separate volumes: channels 0, 1 for the cabinet's speakers (voice gain 0.8, 0xd31020) and channels
   2, 3 for its headphone socket (master gain 0.02 until the player raises it in the game's own volume window, 0xd30f80).

   WHAT THIS IS. That device, as a portable interface: a format, a period size, "a period can be accepted now", "here is
   one period". Behind it a backend plays one stereo pair of the mix:
     FGO_AUDIO_BACKEND_DEVICE   the system's default output (Windows: a shared-mode stream; the system's own audio
                                engine converts the rate and sample type);
     FGO_AUDIO_BACKEND_NULL     no device: periods are consumed at the pace a device would consume them. For machines
                                without an output, for tests and for silent validation runs.
   Nothing is decoded, mixed, timed or generated here: every sample is the game's. A period that is not delivered in
   time is silence and is counted (underrun).

   The interface has no Windows type in it. Windows uses WASAPI by default; SDL3 supplies the portable device and
   deviceless backends (audio_output_sdl3.c), selected explicitly with FGO_AUDIO_HOST=sdl3 on Windows. */
enum { FGO_AUDIO_OUTPUT_VERSION = 1 };
enum { FGO_AUDIO_BACKEND_NULL = 0, FGO_AUDIO_BACKEND_DEVICE = 1 };
/* Which stereo programme of a 4-channel mix is played: FRONT (channels 0, 1) is the speaker programme, REAR (channels
   2, 3) the headphone programme with the game's own headphone volume. A 2-channel source is played as it is. */
enum { FGO_AUDIO_PAIR_REAR = 0, FGO_AUDIO_PAIR_FRONT = 1 };

typedef struct { uint32_t channels, sample_rate, bits; } fgo_audio_format; /* interleaved signed PCM */

typedef struct {
    uint32_t version;
    uint32_t backend;
    fgo_audio_format source;            /* 2 or 4 channels, 16 bit, 8000..192000 Hz */
    uint32_t period_frames;             /* frames per delivered period, 64..8192 */
    uint32_t stereo_pair;               /* FGO_AUDIO_PAIR_* */
    uint32_t volume_percent;            /* 0..100, applied to what is played (and captured); 100 = the game's own level */
    /* Called when one more period can be accepted, from any thread, never while a lock of this module is held by
       the caller's thread. At most one request is outstanding: the next one follows the next submit. */
    void (*period_ready)(void *user);
    void *user;
    /* Optional private capture of what is played: a WAV file (stereo, 16 bit) of at most capture_seconds. */
    const char *capture_path_utf8;
    uint32_t capture_seconds;
} fgo_audio_output_desc;

typedef struct {
    uint32_t backend, started, device_open;
    uint32_t device_channels, device_sample_rate, device_buffer_frames;
    uint64_t periods_submitted, frames_submitted, silent_periods, audible_periods;
    uint64_t frames_played, underrun_frames, requests, device_errors, capture_frames;
    uint32_t peak;                      /* largest absolute sample played so far, 0..32768 */
    uint32_t queued_frames;
} fgo_audio_output_stats;

typedef struct fgo_audio_output fgo_audio_output;

/* FGO_INVALID: bad description. FGO_UNAVAILABLE: the device backend could not open an output (nothing was created;
   the caller may open the null backend instead). */
fgo_status fgo_audio_output_open(const fgo_audio_output_desc *, fgo_audio_output **out);
/* Start consuming: the first period request follows at once. Stop ends the requests; queued periods are dropped. */
fgo_status fgo_audio_output_start(fgo_audio_output *);
fgo_status fgo_audio_output_stop(fgo_audio_output *);
/* One period of period_frames frames in the source format (silent != 0: the period is silence and pcm is not read).
   FGO_INVALID for another frame count; FGO_UNAVAILABLE when the queue cannot take it (it was not requested). */
fgo_status fgo_audio_output_submit(fgo_audio_output *, const void *pcm, uint32_t frames, uint32_t silent);
fgo_status fgo_audio_output_stats_get(fgo_audio_output *, fgo_audio_output_stats *out);
/* The volume of what is submitted from now on, 0..100 (the in-game settings menu). Any thread. */
fgo_status fgo_audio_output_set_volume(fgo_audio_output *, uint32_t volume_percent);
fgo_status fgo_audio_output_close(fgo_audio_output *);

/* Pure helper (also what the queue stores): one stereo pair of an interleaved 16-bit source, with a volume.
   channels 2: copied; channels 4: the chosen pair. Returns the largest absolute sample written. */
uint32_t fgo_audio_take_pair(const int16_t *source, uint32_t channels, uint32_t frames, uint32_t pair, uint32_t volume_percent, int16_t *stereo_out);

#ifdef __cplusplus
}
#endif
#endif
