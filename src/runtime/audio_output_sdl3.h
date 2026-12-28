#ifndef FGO_AUDIO_OUTPUT_SDL3_H
#define FGO_AUDIO_OUTPUT_SDL3_H
/* Private: the SDL3 implementation of audio_output.h (audio_output_sdl3.c). Both implementations begin their device
   structure with a host tag, which the public functions of audio_output.c dispatch on. */
#include "audio_output.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_AUDIO_HOST_NATIVE = 0x4e415449u, FGO_AUDIO_HOST_SDL3 = 0x53444c33u };
fgo_status fgo_audio_sdl3_open(const fgo_audio_output_desc *, fgo_audio_output **out);
fgo_status fgo_audio_sdl3_start(fgo_audio_output *);
fgo_status fgo_audio_sdl3_stop(fgo_audio_output *);
fgo_status fgo_audio_sdl3_submit(fgo_audio_output *, const void *pcm, uint32_t frames, uint32_t silent);
fgo_status fgo_audio_sdl3_stats_get(fgo_audio_output *, fgo_audio_output_stats *out);
fgo_status fgo_audio_sdl3_set_volume(fgo_audio_output *, uint32_t volume_percent);
fgo_status fgo_audio_sdl3_close(fgo_audio_output *);
#ifdef __cplusplus
}
#endif
#endif
