#include "audio_output.h"
#include "audio_output_sdl3.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint32_t fgo_audio_take_pair(const int16_t *source, uint32_t channels, uint32_t frames, uint32_t pair, uint32_t volume_percent, int16_t *out) {
    const uint32_t first = channels == 4 && pair == FGO_AUDIO_PAIR_REAR ? 2u : 0u;
    uint32_t peak = 0;
    if (!source || !out || (channels != 2 && channels != 4) || volume_percent > 100) return 0;
    for (uint32_t i = 0; i < frames; ++i)
        for (uint32_t c = 0; c < 2; ++c) {
            int32_t v = source[(size_t)i * channels + first + c];
            if (volume_percent != 100) v = v * (int32_t)volume_percent / 100;
            out[(size_t)i * 2 + c] = (int16_t)v;
            if (v < 0) v = -v;
            if ((uint32_t)v > peak) peak = (uint32_t)v;
        }
    return peak;
}

static int desc_valid(const fgo_audio_output_desc *d) {
    return d && d->version == FGO_AUDIO_OUTPUT_VERSION && d->backend <= FGO_AUDIO_BACKEND_DEVICE &&
           (d->source.channels == 2 || d->source.channels == 4) && d->source.bits == 16 &&
           d->source.sample_rate >= 8000 && d->source.sample_rate <= 192000 &&
           d->period_frames >= 64 && d->period_frames <= 8192 && d->stereo_pair <= FGO_AUDIO_PAIR_FRONT &&
           d->volume_percent <= 100 && d->capture_seconds <= 3600 && (!d->capture_seconds || d->capture_path_utf8);
}

#ifdef _WIN32
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>

static const GUID FGO_CLSID_MMDeviceEnumerator = {0xbcde0395, 0xe52f, 0x467c, {0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e}};
static const GUID FGO_IID_IMMDeviceEnumerator = {0xa95664d2, 0x9614, 0x4f35, {0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6}};
static const GUID FGO_IID_IAudioClient = {0x1cb9ad4c, 0xdbfa, 0x4c32, {0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2}};
static const GUID FGO_IID_IAudioRenderClient = {0xf294acfc, 0x3146, 0x4483, {0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2}};
enum { STREAM_EVENTCALLBACK = 0x00040000, STREAM_AUTOCONVERTPCM = (int)0x80000000u, STREAM_SRC_DEFAULT_QUALITY = 0x08000000 };

struct fgo_audio_output {
    uint32_t host;                      /* FGO_AUDIO_HOST_NATIVE (first: the SDL3 implementation has FGO_AUDIO_HOST_SDL3 here) */
    fgo_audio_output_desc desc;
    char capture_path[1024];
    CRITICAL_SECTION lock;
    int16_t *ring, *scratch;            /* stereo frames; scratch = one period */
    uint32_t ring_frames, read, fill, target, requested;
    HANDLE thread, stop_event, opened_event;
    volatile LONG started;
    fgo_status open_status;
    fgo_audio_output_stats stats;
    FILE *capture; uint64_t capture_limit;
    IMMDeviceEnumerator *enumerator; IMMDevice *device; IAudioClient *client; IAudioRenderClient *render;
    HANDLE device_event; UINT32 device_frames; int com_initialized, client_started;
    LARGE_INTEGER null_origin, frequency; uint64_t null_consumed;
};

/* One request at a time: a period is asked for while the queue is below its target. The callback runs without the lock. */
static void request_if_room(fgo_audio_output *o) {
    int call = 0;
    EnterCriticalSection(&o->lock);
    if (o->started && !o->requested && o->fill + o->desc.period_frames <= o->target) { o->requested = 1; ++o->stats.requests; call = 1; }
    LeaveCriticalSection(&o->lock);
    if (call && o->desc.period_ready) o->desc.period_ready(o->desc.user);
}
/* Up to `frames` stereo frames from the queue into out (NULL: discarded). Returns the frames taken. Lock held by the caller. */
static uint32_t take(fgo_audio_output *o, int16_t *out, uint32_t frames) {
    uint32_t n = frames < o->fill ? frames : o->fill, first = n;
    if (first > o->ring_frames - o->read) first = o->ring_frames - o->read;
    if (out) {
        memcpy(out, o->ring + (size_t)o->read * 2, (size_t)first * 4);
        memcpy(out + (size_t)first * 2, o->ring, (size_t)(n - first) * 4);
    }
    o->read = (o->read + n) % o->ring_frames; o->fill -= n; o->stats.frames_played += n;
    return n;
}

static void device_release(fgo_audio_output *o) {
    if (o->client && o->client_started) IAudioClient_Stop(o->client);
    o->client_started = 0;
    if (o->render) IAudioRenderClient_Release(o->render);
    if (o->client) IAudioClient_Release(o->client);
    if (o->device) IMMDevice_Release(o->device);
    if (o->enumerator) IMMDeviceEnumerator_Release(o->enumerator);
    o->render = NULL; o->client = NULL; o->device = NULL; o->enumerator = NULL;
    if (o->device_event) CloseHandle(o->device_event);
    o->device_event = NULL;
    if (o->com_initialized) CoUninitialize();
    o->com_initialized = 0;
}
/* The default output as a shared-mode stream of stereo 16-bit PCM at the source rate; the system converts. */
static fgo_status device_open(fgo_audio_output *o) {
    WAVEFORMATEX f; REFERENCE_TIME period = 0, minimum = 0; HRESULT hr;
    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hr)) return FGO_UNAVAILABLE;
    o->com_initialized = 1;
    if (FAILED(CoCreateInstance(&FGO_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &FGO_IID_IMMDeviceEnumerator, (void **)&o->enumerator)) ||
        FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(o->enumerator, eRender, eConsole, &o->device)) ||
        FAILED(IMMDevice_Activate(o->device, &FGO_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&o->client))) return FGO_UNAVAILABLE;
    memset(&f, 0, sizeof f);
    f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 2; f.nSamplesPerSec = o->desc.source.sample_rate; f.wBitsPerSample = 16;
    f.nBlockAlign = 4; f.nAvgBytesPerSec = f.nSamplesPerSec * 4;
    if (FAILED(IAudioClient_GetDevicePeriod(o->client, &period, &minimum)) || period <= 0) period = 100000;
    if (FAILED(IAudioClient_Initialize(o->client, AUDCLNT_SHAREMODE_SHARED, STREAM_EVENTCALLBACK | STREAM_AUTOCONVERTPCM | STREAM_SRC_DEFAULT_QUALITY,
                                       2 * period, 0, &f, NULL)) ||
        FAILED(IAudioClient_GetBufferSize(o->client, &o->device_frames)) || !o->device_frames) return FGO_UNAVAILABLE;
    o->device_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!o->device_event || FAILED(IAudioClient_SetEventHandle(o->client, o->device_event)) ||
        FAILED(IAudioClient_GetService(o->client, &FGO_IID_IAudioRenderClient, (void **)&o->render))) return FGO_UNAVAILABLE;
    { WAVEFORMATEX *mix = NULL;
      if (SUCCEEDED(IAudioClient_GetMixFormat(o->client, &mix)) && mix) { o->stats.device_channels = mix->nChannels; o->stats.device_sample_rate = mix->nSamplesPerSec; CoTaskMemFree(mix); } }
    o->stats.device_buffer_frames = o->device_frames; o->stats.device_open = 1;
    return FGO_OK;
}
/* One wake of the device: what the device can take now comes from the queue; what the queue cannot supply is an underrun. */
static void device_pump(fgo_audio_output *o) {
    UINT32 padding = 0, room, n; BYTE *data = NULL; const UINT32 chunk = o->desc.source.sample_rate / 100;
    if (!o->client_started) {
        if (!o->started) return;
        if (FAILED(IAudioClient_Start(o->client))) { ++o->stats.device_errors; return; }
        o->client_started = 1;
    }
    if (FAILED(IAudioClient_GetCurrentPadding(o->client, &padding))) { ++o->stats.device_errors; return; }
    room = o->device_frames > padding ? o->device_frames - padding : 0;
    EnterCriticalSection(&o->lock);
    n = room < o->fill ? room : o->fill;
    if (n && SUCCEEDED(IAudioRenderClient_GetBuffer(o->render, n, &data)) && data) {
        take(o, (int16_t *)data, n);
        LeaveCriticalSection(&o->lock);
        if (FAILED(IAudioRenderClient_ReleaseBuffer(o->render, n, 0))) ++o->stats.device_errors;
    } else {
        if (n) ++o->stats.device_errors;
        n = 0;
        LeaveCriticalSection(&o->lock);
    }
    if (o->stats.frames_played && n < (room < chunk ? room : chunk)) o->stats.underrun_frames += (room < chunk ? room : chunk) - n;
}
/* No device: the queue is drained at the pace of the source rate. */
static void null_pump(fgo_audio_output *o) {
    LARGE_INTEGER now; uint64_t due, n;
    if (!o->started) return;
    QueryPerformanceCounter(&now);
    if (!o->null_origin.QuadPart) { o->null_origin = now; return; }
    due = (uint64_t)((double)(now.QuadPart - o->null_origin.QuadPart) / (double)o->frequency.QuadPart * (double)o->desc.source.sample_rate);
    if (due <= o->null_consumed) return;
    due -= o->null_consumed;
    EnterCriticalSection(&o->lock);
    n = take(o, NULL, due > 0xffffffffu ? 0xffffffffu : (uint32_t)due);
    LeaveCriticalSection(&o->lock);
    if (o->stats.frames_played && n < due) o->stats.underrun_frames += due - n;
    o->null_consumed += due;
}
static DWORD WINAPI worker(LPVOID user) {
    fgo_audio_output *o = user;
    o->open_status = o->desc.backend == FGO_AUDIO_BACKEND_DEVICE ? device_open(o) : FGO_OK;
    if (o->open_status != FGO_OK) device_release(o);
    SetEvent(o->opened_event);
    if (o->open_status != FGO_OK) return 0;
    for (;;) {
        HANDLE handles[2] = {o->stop_event, o->device_event};
        const DWORD r = o->device_event ? WaitForMultipleObjects(2, handles, FALSE, 50) : WaitForSingleObject(o->stop_event, 4);
        if (r == WAIT_OBJECT_0 || r == WAIT_FAILED) break;
        if (o->device_event) device_pump(o); else null_pump(o);
        request_if_room(o);
    }
    device_release(o);
    return 0;
}

static void wav_header(FILE *f, uint32_t rate, uint32_t frames) {
    uint8_t h[44]; const uint32_t data = frames * 4, riff = 36 + data, bytes = rate * 4;
    memcpy(h, "RIFF", 4); memcpy(h + 4, &riff, 4); memcpy(h + 8, "WAVEfmt ", 8);
    { const uint32_t n = 16; const uint16_t tag = 1, ch = 2, align = 4, bits = 16;
      memcpy(h + 16, &n, 4); memcpy(h + 20, &tag, 2); memcpy(h + 22, &ch, 2); memcpy(h + 24, &rate, 4); memcpy(h + 28, &bytes, 4);
      memcpy(h + 32, &align, 2); memcpy(h + 34, &bits, 2); }
    memcpy(h + 36, "data", 4); memcpy(h + 40, &data, 4);
    fseek(f, 0, SEEK_SET); fwrite(h, 1, sizeof h, f);
}

/* FGO_AUDIO_HOST=sdl3: the portable implementation (audio_output_sdl3.c), the one other systems use */
#ifdef FGO_HAVE_SDL3_AUDIO
#define FGO_SDL3_FORWARD(call) if (o && o->host == FGO_AUDIO_HOST_SDL3) return call
#else
#define FGO_SDL3_FORWARD(call) (void)0
#endif
fgo_status fgo_audio_output_open(const fgo_audio_output_desc *desc, fgo_audio_output **out) {
    fgo_audio_output *o; fgo_status status;
    if (!out || !desc_valid(desc)) return FGO_INVALID;
#ifdef FGO_HAVE_SDL3_AUDIO
    { const char *host = getenv("FGO_AUDIO_HOST"); if (host && !strcmp(host, "sdl3")) return fgo_audio_sdl3_open(desc, out); }
#endif
    if (!(o = calloc(1, sizeof *o))) return FGO_UNAVAILABLE;
    o->host = FGO_AUDIO_HOST_NATIVE; o->desc = *desc; o->desc.capture_path_utf8 = NULL;
    if (desc->capture_seconds) {
        if (strlen(desc->capture_path_utf8) >= sizeof o->capture_path) { free(o); return FGO_INVALID; }
        strcpy(o->capture_path, desc->capture_path_utf8);
    }
    /* Queue target: two periods in front of a device that wakes once per 10 ms; four without a device, whose pace is the
       host timer's (up to 16 ms between wakes). The queue itself holds two periods more. */
    o->target = (desc->backend == FGO_AUDIO_BACKEND_DEVICE ? 2u : 4u) * desc->period_frames; o->ring_frames = o->target + 2 * desc->period_frames;
    o->ring = calloc((size_t)o->ring_frames * 2, sizeof *o->ring); o->scratch = calloc((size_t)desc->period_frames * 2, sizeof *o->scratch);
    o->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL); o->opened_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    InitializeCriticalSection(&o->lock);
    QueryPerformanceFrequency(&o->frequency);
    o->stats.backend = desc->backend;
    status = o->ring && o->scratch && o->stop_event && o->opened_event ? FGO_OK : FGO_UNAVAILABLE;
    if (status == FGO_OK && !(o->thread = CreateThread(NULL, 0, worker, o, 0, NULL))) status = FGO_UNAVAILABLE;
    if (status == FGO_OK) { WaitForSingleObject(o->opened_event, INFINITE); status = o->open_status; }
    if (status == FGO_OK && desc->capture_seconds) {
        wchar_t wide[1024];
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, o->capture_path, -1, wide, 1024) && (o->capture = _wfopen(wide, L"wb"))) {
            o->capture_limit = (uint64_t)desc->capture_seconds * desc->source.sample_rate; wav_header(o->capture, desc->source.sample_rate, 0);
        } else status = FGO_IO_ERROR;
    }
    if (status != FGO_OK) { fgo_audio_output_close(o); return status; }
    *out = o;
    return FGO_OK;
}
fgo_status fgo_audio_output_start(fgo_audio_output *o) {
    if (!o) return FGO_INVALID;
    FGO_SDL3_FORWARD(fgo_audio_sdl3_start(o));
    InterlockedExchange(&o->started, 1); o->stats.started = 1;
    request_if_room(o);
    return FGO_OK;
}
fgo_status fgo_audio_output_stop(fgo_audio_output *o) {
    if (!o) return FGO_INVALID;
    FGO_SDL3_FORWARD(fgo_audio_sdl3_stop(o));
    InterlockedExchange(&o->started, 0); o->stats.started = 0;
    EnterCriticalSection(&o->lock);
    o->fill = 0; o->read = 0; o->requested = 0;
    o->null_origin.QuadPart = 0; o->null_consumed = 0;   /* the deviceless pace starts again with the next start */
    LeaveCriticalSection(&o->lock);
    return FGO_OK;
}
fgo_status fgo_audio_output_submit(fgo_audio_output *o, const void *pcm, uint32_t frames, uint32_t silent) {
    uint32_t peak = 0, write, first;
    if (!o) return FGO_INVALID;
    FGO_SDL3_FORWARD(fgo_audio_sdl3_submit(o, pcm, frames, silent));
    if (frames != o->desc.period_frames || (!silent && !pcm)) return FGO_INVALID;
    EnterCriticalSection(&o->lock);
    if (o->fill + frames > o->ring_frames) { LeaveCriticalSection(&o->lock); return FGO_UNAVAILABLE; }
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
        if (fwrite(o->scratch, 4, (size_t)n, o->capture) == n) o->stats.capture_frames += n;
    }
    LeaveCriticalSection(&o->lock);
    request_if_room(o);
    return FGO_OK;
}
fgo_status fgo_audio_output_set_volume(fgo_audio_output *o, uint32_t volume_percent) {
    if (!o || volume_percent > 100) return FGO_INVALID;
    FGO_SDL3_FORWARD(fgo_audio_sdl3_set_volume(o, volume_percent));
    EnterCriticalSection(&o->lock); o->desc.volume_percent = volume_percent; LeaveCriticalSection(&o->lock);
    return FGO_OK;
}
fgo_status fgo_audio_output_stats_get(fgo_audio_output *o, fgo_audio_output_stats *out) {
    if (!o || !out) return FGO_INVALID;
    FGO_SDL3_FORWARD(fgo_audio_sdl3_stats_get(o, out));
    EnterCriticalSection(&o->lock);
    *out = o->stats; out->queued_frames = o->fill;
    LeaveCriticalSection(&o->lock);
    return FGO_OK;
}
fgo_status fgo_audio_output_close(fgo_audio_output *o) {
    if (!o) return FGO_INVALID;
    FGO_SDL3_FORWARD(fgo_audio_sdl3_close(o));
    InterlockedExchange(&o->started, 0);
    if (o->thread) { SetEvent(o->stop_event); WaitForSingleObject(o->thread, INFINITE); CloseHandle(o->thread); }
    if (o->capture) { wav_header(o->capture, o->desc.source.sample_rate, (uint32_t)o->stats.capture_frames); fclose(o->capture); }
    if (o->stop_event) CloseHandle(o->stop_event);
    if (o->opened_event) CloseHandle(o->opened_event);
    DeleteCriticalSection(&o->lock);
    free(o->ring); free(o->scratch); free(o);
    return FGO_OK;
}
#elif defined(FGO_HAVE_PS4_AUDIO)
/* PlayStation 4: libSceAudioOut (src/platform/ps4/audio_output_ps4.c). */
#include "audio_output_ps4.h"
fgo_status fgo_audio_output_open(const fgo_audio_output_desc *desc, fgo_audio_output **out) { return !out || !desc_valid(desc) ? FGO_INVALID : fgo_audio_ps4_open(desc, out); }
fgo_status fgo_audio_output_start(fgo_audio_output *o) { return o ? fgo_audio_ps4_start(o) : FGO_INVALID; }
fgo_status fgo_audio_output_stop(fgo_audio_output *o) { return o ? fgo_audio_ps4_stop(o) : FGO_INVALID; }
fgo_status fgo_audio_output_submit(fgo_audio_output *o, const void *pcm, uint32_t frames, uint32_t silent) { return o ? fgo_audio_ps4_submit(o, pcm, frames, silent) : FGO_INVALID; }
fgo_status fgo_audio_output_stats_get(fgo_audio_output *o, fgo_audio_output_stats *out) { return o && out ? fgo_audio_ps4_stats_get(o, out) : FGO_INVALID; }
fgo_status fgo_audio_output_set_volume(fgo_audio_output *o, uint32_t v) { return o ? fgo_audio_ps4_set_volume(o, v) : FGO_INVALID; }
fgo_status fgo_audio_output_close(fgo_audio_output *o) { return o ? fgo_audio_ps4_close(o) : FGO_INVALID; }
#elif defined(FGO_HAVE_SDL3_AUDIO)
/* Other systems: the SDL3 implementation is the device (audio_output_sdl3.c). */
fgo_status fgo_audio_output_open(const fgo_audio_output_desc *desc, fgo_audio_output **out) { return !out || !desc_valid(desc) ? FGO_INVALID : fgo_audio_sdl3_open(desc, out); }
fgo_status fgo_audio_output_start(fgo_audio_output *o) { return o ? fgo_audio_sdl3_start(o) : FGO_INVALID; }
fgo_status fgo_audio_output_stop(fgo_audio_output *o) { return o ? fgo_audio_sdl3_stop(o) : FGO_INVALID; }
fgo_status fgo_audio_output_submit(fgo_audio_output *o, const void *pcm, uint32_t frames, uint32_t silent) { return o ? fgo_audio_sdl3_submit(o, pcm, frames, silent) : FGO_INVALID; }
fgo_status fgo_audio_output_stats_get(fgo_audio_output *o, fgo_audio_output_stats *out) { return o && out ? fgo_audio_sdl3_stats_get(o, out) : FGO_INVALID; }
fgo_status fgo_audio_output_set_volume(fgo_audio_output *o, uint32_t v) { return o ? fgo_audio_sdl3_set_volume(o, v) : FGO_INVALID; }
fgo_status fgo_audio_output_close(fgo_audio_output *o) { return o ? fgo_audio_sdl3_close(o) : FGO_INVALID; }
#else
/* No backend on this platform yet: the interface is portable, the two backends above are Windows code. */
fgo_status fgo_audio_output_open(const fgo_audio_output_desc *desc, fgo_audio_output **out) { return !out || !desc_valid(desc) ? FGO_INVALID : FGO_UNAVAILABLE; }
fgo_status fgo_audio_output_start(fgo_audio_output *o) { (void)o; return FGO_INVALID; }
fgo_status fgo_audio_output_stop(fgo_audio_output *o) { (void)o; return FGO_INVALID; }
fgo_status fgo_audio_output_submit(fgo_audio_output *o, const void *pcm, uint32_t frames, uint32_t silent) { (void)o; (void)pcm; (void)frames; (void)silent; return FGO_INVALID; }
fgo_status fgo_audio_output_stats_get(fgo_audio_output *o, fgo_audio_output_stats *out) { (void)o; (void)out; return FGO_INVALID; }
fgo_status fgo_audio_output_set_volume(fgo_audio_output *o, uint32_t v) { (void)o; (void)v; return FGO_INVALID; }
fgo_status fgo_audio_output_close(fgo_audio_output *o) { (void)o; return FGO_INVALID; }
#endif
