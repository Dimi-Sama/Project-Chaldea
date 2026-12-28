/* Owned audio output device, SDL3 implementation (portable host layer): the same interface and behaviour as the Windows
 * implementation in audio_output.c (queue of stereo frames, one period request at a time, underruns counted, optional
 * WAV capture), on SDL3's threads, mutex, audio stream and file I/O. The device backend is SDL's default playback device
 * (WASAPI on Windows, PipeWire / PulseAudio / ALSA on Linux); SDL converts rate and sample type. The null backend drains
 * the queue at the pace of the source rate on an SDL thread. Selected on Windows with FGO_AUDIO_HOST=sdl3; the only
 * implementation elsewhere. Nothing is decoded, mixed or generated here: every sample is the game's. */
#ifdef FGO_HAVE_SDL3_AUDIO
#include "audio_output.h"
#include "audio_output_sdl3.h"
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t host;                       /* FGO_AUDIO_HOST_SDL3: must stay first (audio_output.c dispatches on it) */
    fgo_audio_output_desc desc;
    SDL_Mutex *lock;
    int16_t *ring, *scratch;
    uint32_t ring_frames, read, fill, target, requested;
    SDL_AtomicInt started, stop;
    SDL_Thread *thread;                  /* null backend only */
    SDL_AudioStream *stream;             /* device backend only */
    int audio_initialized;
    fgo_audio_output_stats stats;
    SDL_IOStream *capture; uint64_t capture_limit;
    uint64_t null_origin, null_consumed;
} sdl_output;

/* SDL reports a device-rate quantum, but the ring and callback use source-rate stereo frames. Reserve two quanta,
   rounded up to whole producer periods, so one device pull still leaves time for the asynchronous producer to refill.
   SDL may overestimate a callback request or change its size; this is headroom, not a promised maximum callback size.
   Unusually larger pulls still count as underruns. The device is paused and the handle unpublished during allocation. */
static int allocate_device_queue(sdl_output *o) {
    const uint64_t period = o->desc.period_frames;
    const uint64_t rate = o->desc.source.sample_rate;
    uint64_t quantum, target, capacity;
    int16_t *ring;
    if (o->stats.device_buffer_frames && o->stats.device_sample_rate) {
        const uint64_t device_rate = o->stats.device_sample_rate;
        quantum = ((uint64_t)o->stats.device_buffer_frames * rate + device_rate - 1) / device_rate;
    } else {
        /* Without a measured quantum, keep at least 100 ms or 4096 source frames per quantum. */
        quantum = (rate + 9) / 10;
        if (quantum < 4096) quantum = 4096;
    }
    target = 2 * quantum;
    if (target < 2 * period) target = 2 * period;
    target = ((target + period - 1) / period) * period;
    capacity = target + 2 * period;
    /* Valid source rates/periods and positive SDL int fields fit the uint64 calculations above. Bound both memory
       (4 MiB of stereo PCM) and the uint32 ring-index sums; refuse an implausible quantum instead of truncating it. */
    if (capacity > (1u << 20)) return 0;
    ring = calloc((size_t)capacity * 2, sizeof *ring);
    if (!ring) return 0;
    o->target = (uint32_t)target; o->ring_frames = (uint32_t)capacity; o->ring = ring;
    return 1;
}

static void request_if_room(sdl_output *o) {
    int call = 0;
    SDL_LockMutex(o->lock);
    if (SDL_GetAtomicInt(&o->started) && !o->requested && o->fill + o->desc.period_frames <= o->target) { o->requested = 1; ++o->stats.requests; call = 1; }
    SDL_UnlockMutex(o->lock);
    if (call && o->desc.period_ready) o->desc.period_ready(o->desc.user);
}
static uint32_t take(sdl_output *o, int16_t *out, uint32_t frames) { /* lock held */
    uint32_t n = frames < o->fill ? frames : o->fill, first = n;
    if (first > o->ring_frames - o->read) first = o->ring_frames - o->read;
    if (out) {
        memcpy(out, o->ring + (size_t)o->read * 2, (size_t)first * 4);
        memcpy(out + (size_t)first * 2, o->ring, (size_t)(n - first) * 4);
    }
    o->read = (o->read + n) % o->ring_frames; o->fill -= n; o->stats.frames_played += n;
    return n;
}
/* SDL's audio thread asks for `additional` bytes: what the queue holds is given, the rest is an underrun (silence) */
static void SDLCALL device_callback(void *user, SDL_AudioStream *stream, int additional, int total) {
    sdl_output *o = user; (void)total;
    if (additional <= 0) return;
    uint32_t want = (uint32_t)additional / 4, n;
    int16_t buffer[2048];
    while (want) {
        const uint32_t chunk = want < 1024 ? want : 1024;
        int started;
        SDL_LockMutex(o->lock);
        started = SDL_GetAtomicInt(&o->started);
        n = started ? take(o, buffer, chunk) : 0;
        if (started && n < chunk && o->stats.frames_played) o->stats.underrun_frames += chunk - n;
        SDL_UnlockMutex(o->lock);
        if (n < chunk) memset(buffer + (size_t)n * 2, 0, (size_t)(chunk - n) * 4);
        if (!SDL_PutAudioStreamData(stream, buffer, (int)chunk * 4)) { SDL_LockMutex(o->lock); ++o->stats.device_errors; SDL_UnlockMutex(o->lock); }
        want -= chunk;
    }
    request_if_room(o);
}
static int SDLCALL null_thread(void *user) {
    sdl_output *o = user;
    while (!SDL_GetAtomicInt(&o->stop)) {
        SDL_DelayNS(4000000);
        if (SDL_GetAtomicInt(&o->started)) {
            const uint64_t now = SDL_GetTicksNS();
            SDL_LockMutex(o->lock);
            if (!SDL_GetAtomicInt(&o->started)) { SDL_UnlockMutex(o->lock); continue; }
            if (!o->null_origin) o->null_origin = now;
            else {
                uint64_t due = (uint64_t)((double)(now - o->null_origin) / 1e9 * (double)o->desc.source.sample_rate);
                if (due > o->null_consumed) {
                    due -= o->null_consumed;
                    const uint32_t n = take(o, NULL, due > 0xffffffffu ? 0xffffffffu : (uint32_t)due);
                    if (o->stats.frames_played && n < due) o->stats.underrun_frames += due - n;
                    o->null_consumed += due;
                }
            }
            SDL_UnlockMutex(o->lock);
        }
        request_if_room(o);
    }
    return 0;
}
static void wav_header(SDL_IOStream *f, uint32_t rate, uint32_t frames) {
    uint8_t h[44]; const uint32_t data = frames * 4, riff = 36 + data, bytes = rate * 4;
    memcpy(h, "RIFF", 4); memcpy(h + 4, &riff, 4); memcpy(h + 8, "WAVEfmt ", 8);
    { const uint32_t n = 16; const uint16_t tag = 1, ch = 2, align = 4, bits = 16;
      memcpy(h + 16, &n, 4); memcpy(h + 20, &tag, 2); memcpy(h + 22, &ch, 2); memcpy(h + 24, &rate, 4); memcpy(h + 28, &bytes, 4);
      memcpy(h + 32, &align, 2); memcpy(h + 34, &bits, 2); }
    memcpy(h + 36, "data", 4); memcpy(h + 40, &data, 4);
    SDL_SeekIO(f, 0, SDL_IO_SEEK_SET); SDL_WriteIO(f, h, sizeof h); SDL_SeekIO(f, 0, SDL_IO_SEEK_END);
}

fgo_status fgo_audio_sdl3_close(fgo_audio_output *handle) {
    sdl_output *o = (sdl_output *)handle;
    if (!o) return FGO_INVALID;
    SDL_SetAtomicInt(&o->started, 0); SDL_SetAtomicInt(&o->stop, 1);
    if (o->stream) SDL_DestroyAudioStream(o->stream);   /* stops the callback before returning */
    if (o->thread) SDL_WaitThread(o->thread, NULL);
    if (o->capture) { wav_header(o->capture, o->desc.source.sample_rate, (uint32_t)o->stats.capture_frames); SDL_CloseIO(o->capture); }
    if (o->lock) SDL_DestroyMutex(o->lock);
    if (o->audio_initialized) SDL_QuitSubSystem(SDL_INIT_AUDIO);
    free(o->ring); free(o->scratch); free(o);
    return FGO_OK;
}
fgo_status fgo_audio_sdl3_open(const fgo_audio_output_desc *desc, fgo_audio_output **out) {
    sdl_output *o;
    if (!(o = calloc(1, sizeof *o))) return FGO_UNAVAILABLE;
    o->host = FGO_AUDIO_HOST_SDL3; o->desc = *desc; o->desc.capture_path_utf8 = NULL;
    /* The deviceless backend needs threads/timers only and must work even when no audio driver is available. */
    if (desc->backend == FGO_AUDIO_BACKEND_DEVICE) {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) { free(o); return FGO_UNAVAILABLE; }
        o->audio_initialized = 1;
    }
    o->target = (desc->backend == FGO_AUDIO_BACKEND_DEVICE ? 2u : 4u) * desc->period_frames; o->ring_frames = o->target + 2 * desc->period_frames;
    /* Device capacity is allocated after querying the opened, still-paused device. The null queue stays unchanged. */
    if (desc->backend == FGO_AUDIO_BACKEND_NULL) o->ring = calloc((size_t)o->ring_frames * 2, sizeof *o->ring);
    o->scratch = calloc((size_t)desc->period_frames * 2, sizeof *o->scratch);
    o->lock = SDL_CreateMutex();
    o->stats.backend = desc->backend;
    fgo_status status = o->scratch && o->lock && (desc->backend == FGO_AUDIO_BACKEND_DEVICE || o->ring) ? FGO_OK : FGO_UNAVAILABLE;
    if (status == FGO_OK && desc->backend == FGO_AUDIO_BACKEND_DEVICE) {
        const SDL_AudioSpec spec = { SDL_AUDIO_S16, 2, (int)desc->source.sample_rate };
        o->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, device_callback, o);
        if (!o->stream) status = FGO_UNAVAILABLE;
        else {
            SDL_AudioSpec dev; int frames = 0;
            if (SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(o->stream), &dev, &frames)) {
                if (dev.channels > 0) o->stats.device_channels = (uint32_t)dev.channels;
                if (dev.freq > 0) o->stats.device_sample_rate = (uint32_t)dev.freq;
                if (frames > 0) o->stats.device_buffer_frames = (uint32_t)frames; }
            o->stats.device_open = 1;
            if (!allocate_device_queue(o)) status = FGO_UNAVAILABLE;
        }
    } else if (status == FGO_OK) {
        if (!(o->thread = SDL_CreateThread(null_thread, "fgo-audio-null", o))) status = FGO_UNAVAILABLE;
    }
    if (status == FGO_OK && desc->capture_seconds) {
        if ((o->capture = SDL_IOFromFile(desc->capture_path_utf8, "wb"))) {
            o->capture_limit = (uint64_t)desc->capture_seconds * desc->source.sample_rate; wav_header(o->capture, desc->source.sample_rate, 0);
        } else status = FGO_IO_ERROR;
    }
    if (status != FGO_OK) { fgo_audio_sdl3_close((fgo_audio_output *)o); return status; }
    *out = (fgo_audio_output *)o;
    return FGO_OK;
}
fgo_status fgo_audio_sdl3_start(fgo_audio_output *handle) {
    sdl_output *o = (sdl_output *)handle;
    SDL_LockMutex(o->lock); SDL_SetAtomicInt(&o->started, 1); o->stats.started = 1; SDL_UnlockMutex(o->lock);
    if (o->stream && !SDL_ResumeAudioStreamDevice(o->stream)) {
        SDL_LockMutex(o->lock); ++o->stats.device_errors; SDL_SetAtomicInt(&o->started, 0); o->stats.started = 0; SDL_UnlockMutex(o->lock);
        return FGO_DRIVER_ERROR;
    }
    request_if_room(o);
    return FGO_OK;
}
fgo_status fgo_audio_sdl3_stop(fgo_audio_output *handle) {
    sdl_output *o = (sdl_output *)handle;
    int failed = 0;
    SDL_LockMutex(o->lock); SDL_SetAtomicInt(&o->started, 0); o->stats.started = 0; SDL_UnlockMutex(o->lock);
    if (o->stream) {
        if (!SDL_PauseAudioStreamDevice(o->stream)) failed = 1;
        if (!SDL_ClearAudioStream(o->stream)) failed = 1;
    }
    SDL_LockMutex(o->lock);
    if (failed) ++o->stats.device_errors;
    o->fill = 0; o->read = 0; o->requested = 0; o->null_origin = 0; o->null_consumed = 0;
    SDL_UnlockMutex(o->lock);
    return failed ? FGO_DRIVER_ERROR : FGO_OK;
}
fgo_status fgo_audio_sdl3_set_volume(fgo_audio_output *handle, uint32_t volume_percent) {
    sdl_output *o = (sdl_output *)handle;
    if (!o || volume_percent > 100) return FGO_INVALID;
    SDL_LockMutex(o->lock); o->desc.volume_percent = volume_percent; SDL_UnlockMutex(o->lock);
    return FGO_OK;
}
fgo_status fgo_audio_sdl3_submit(fgo_audio_output *handle, const void *pcm, uint32_t frames, uint32_t silent) {
    sdl_output *o = (sdl_output *)handle; uint32_t peak = 0, write, first;
    if (frames != o->desc.period_frames || (!silent && !pcm)) return FGO_INVALID;
    SDL_LockMutex(o->lock);
    if (o->fill + frames > o->ring_frames) { SDL_UnlockMutex(o->lock); return FGO_UNAVAILABLE; }
    if (silent) memset(o->scratch, 0, (size_t)frames * 4);
    else peak = fgo_audio_take_pair(pcm, o->desc.source.channels, frames, o->desc.stereo_pair, o->desc.volume_percent, o->scratch);
    write = (o->read + o->fill) % o->ring_frames; first = frames < o->ring_frames - write ? frames : o->ring_frames - write;
    memcpy(o->ring + (size_t)write * 2, o->scratch, (size_t)first * 4);
    memcpy(o->ring, o->scratch + (size_t)first * 2, (size_t)(frames - first) * 4);
    o->fill += frames; o->requested = 0;
    ++o->stats.periods_submitted; o->stats.frames_submitted += frames;
    if (silent) ++o->stats.silent_periods;
    if (peak) ++o->stats.audible_periods;
    if (peak > o->stats.peak) o->stats.peak = peak;
    if (o->capture && o->stats.capture_frames < o->capture_limit) {
        uint64_t n = o->capture_limit - o->stats.capture_frames;
        if (n > frames) n = frames;
        if (SDL_WriteIO(o->capture, o->scratch, (size_t)n * 4) == (size_t)n * 4) o->stats.capture_frames += n;
    }
    SDL_UnlockMutex(o->lock);
    request_if_room(o);
    return FGO_OK;
}
fgo_status fgo_audio_sdl3_stats_get(fgo_audio_output *handle, fgo_audio_output_stats *out) {
    sdl_output *o = (sdl_output *)handle;
    SDL_LockMutex(o->lock);
    *out = o->stats; out->queued_frames = o->fill;
    SDL_UnlockMutex(o->lock);
    return FGO_OK;
}
#endif
