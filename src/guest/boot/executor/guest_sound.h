/* The output device that the game's sound engine finds: four interfaces of Windows' audio system (whole_boot.cpp says which
 * calls the engine makes), over audio_output.h (src/runtime-rs/src/guest/sound.rs). Every sample is the game's. */
#ifndef FGO_GUEST_SOUND_H
#define FGO_GUEST_SOUND_H
#include "audio_output.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_GUEST_SOUND_UNSUPPORTED=0,FGO_GUEST_SOUND_QUERY_INTERFACE,FGO_GUEST_SOUND_ADD_REF,FGO_GUEST_SOUND_RELEASE,
       FGO_GUEST_SOUND_DEFAULT_ENDPOINT,FGO_GUEST_SOUND_ACTIVATE,FGO_GUEST_SOUND_INITIALIZE,FGO_GUEST_SOUND_BUFFER_SIZE,
       FGO_GUEST_SOUND_PADDING,FGO_GUEST_SOUND_FORMAT_SUPPORTED,FGO_GUEST_SOUND_MIX_FORMAT,FGO_GUEST_SOUND_DEVICE_PERIOD,
       FGO_GUEST_SOUND_START,FGO_GUEST_SOUND_STOP,FGO_GUEST_SOUND_SET_EVENT,FGO_GUEST_SOUND_SERVICE,FGO_GUEST_SOUND_GET_BUFFER,
       FGO_GUEST_SOUND_RELEASE_BUFFER,FGO_GUEST_SOUND_CALLS };
typedef struct {
    /* FGO_AUDIO (device, or anything else: none), FGO_AUDIO_PAIR, FGO_AUDIO_VOLUME, FGO_AUDIO_CAPTURE_SECONDS; NULL: not set */
    const char *mode,*pair,*volume,*capture;
    const char *capture_path;
    uint32_t play,zero;                           /* a play session: the system's output when `mode` does not say */
    void (*log)(const char *text,uint32_t pass);  /* pass: with the game's pass */
    void (*signal)(uint64_t event);               /* from any thread */
    uint64_t address[FGO_GUEST_SOUND_CALLS];      /* what the game calls for each */
} fgo_guest_sound_setup;
typedef struct fgo_guest_sound fgo_guest_sound;
/* Copies the set-up, except that the two functions can be called until fgo_guest_sound_end has returned. It stays until the
 * end of the program, as the game's interfaces do. */
fgo_guest_sound *fgo_guest_sound_create(const fgo_guest_sound_setup *);
uint64_t fgo_guest_sound_enumerator(const fgo_guest_sound *); /* the game's IMMDeviceEnumerator */
uint32_t fgo_guest_sound_backend(const fgo_guest_sound *);    /* FGO_AUDIO_BACKEND_... */
fgo_status fgo_guest_sound_set_volume(fgo_guest_sound *,uint32_t percent); /* UNAVAILABLE: kept for when it is opened */
/* cpu: the calling thread's cpu_t, as an import finds it; from: where the game calls. */
void fgo_guest_sound_call(uint32_t call,void *cpu,fgo_guest_sound *,uint64_t from);
typedef struct { uint32_t initialized,backend,period_frames,unsupported; uint64_t refused; fgo_audio_output_stats output; } fgo_guest_sound_summary;
/* When the game's threads have ended: writes what happened to that file, and closes the output. 0: the file failed. */
uint32_t fgo_guest_sound_end(fgo_guest_sound *,const char *report_path,fgo_guest_sound_summary *out);
#ifdef __cplusplus
}
#endif
#endif
