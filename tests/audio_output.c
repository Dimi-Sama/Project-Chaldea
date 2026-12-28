#include "audio_output.h"
#include "audio_output_sdl3.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#if defined(FGO_HAVE_SDL3)
#include <SDL3/SDL.h>
#endif
/* The owned audio output device: the period contract, the queue, the stereo pair rule and the private capture.
   Everything here runs on the deviceless backend; "--device" additionally opens the system's default output and
   plays silence through it (nothing audible), which is skipped when the machine has no output. */
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"audio_output check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)

#ifdef _WIN32
typedef struct { HANDLE event; volatile LONG requests; } feeder;
static void ready(void *user) { feeder *f = user; InterlockedIncrement(&f->requests); SetEvent(f->event); }
static int feeder_init(feeder *f) { f->requests = 0; return (f->event = CreateEventW(NULL, FALSE, FALSE, NULL)) != NULL; }
static void feeder_close(feeder *f) { CloseHandle(f->event); }
static uint32_t feeder_requests(feeder *f) { return (uint32_t)InterlockedCompareExchange(&f->requests, 0, 0); }
static int feeder_wait(feeder *f, uint32_t ms) { return WaitForSingleObject(f->event, ms) == WAIT_OBJECT_0; }
static void test_sleep(uint32_t ms) { Sleep(ms); }
static uint64_t test_ticks(void) { return GetTickCount64(); }
#elif defined(FGO_HAVE_SDL3)
typedef struct { SDL_Mutex *lock; SDL_Condition *changed; SDL_AtomicInt requests; int pending; } feeder;
static int feeder_init(feeder *f) {
    memset(f, 0, sizeof *f); f->lock = SDL_CreateMutex(); f->changed = SDL_CreateCondition();
    return f->lock && f->changed;
}
static void feeder_close(feeder *f) { SDL_DestroyCondition(f->changed); SDL_DestroyMutex(f->lock); }
static uint32_t feeder_requests(feeder *f) { return (uint32_t)SDL_GetAtomicInt(&f->requests); }
static void ready(void *user) {
    feeder *f = user; SDL_AddAtomicInt(&f->requests, 1);
    SDL_LockMutex(f->lock); f->pending = 1; SDL_SignalCondition(f->changed); SDL_UnlockMutex(f->lock);
}
static int feeder_wait(feeder *f, uint32_t ms) {
    int pending; SDL_LockMutex(f->lock);
    if (!f->pending) SDL_WaitConditionTimeout(f->changed, f->lock, (Sint32)ms);
    pending = f->pending; f->pending = 0; SDL_UnlockMutex(f->lock); return pending;
}
static void test_sleep(uint32_t ms) { SDL_Delay(ms); }
static uint64_t test_ticks(void) { return SDL_GetTicks(); }
#endif
#if defined(_WIN32) || defined(FGO_HAVE_SDL3)
static fgo_audio_output_desc base(feeder *f, uint32_t backend, uint32_t channels, uint32_t period) {
    fgo_audio_output_desc d; memset(&d, 0, sizeof d);
    d.version = FGO_AUDIO_OUTPUT_VERSION; d.backend = backend; d.source.channels = channels; d.source.sample_rate = 44100; d.source.bits = 16;
    d.period_frames = period; d.stereo_pair = FGO_AUDIO_PAIR_REAR; d.volume_percent = 100; d.period_ready = ready; d.user = f;
    return d;
}
/* Plays the part of the game: one period for every request, for `ms` milliseconds. Returns the periods delivered. */
static unsigned feed(fgo_audio_output *o, feeder *f, const int16_t *pcm, uint32_t frames, unsigned ms, int silent, unsigned *refused) {
    const uint64_t end = test_ticks() + ms; unsigned n = 0;
    while (test_ticks() < end) {
        if (!feeder_wait(f, 20)) continue;
        const fgo_status st = fgo_audio_output_submit(o, pcm, frames, (uint32_t)silent);
        if (st == FGO_OK) ++n; else if (refused) ++*refused;
    }
    return n;
}
#endif

int main(int argc, char **argv) {
    unsigned checks = 0;
    /* the pair rule */
    { const int16_t four[8] = {1, 2, 3000, -4000, 5, 6, -32768, 32767}; const int16_t two[4] = {10, -20, 30, -40}; int16_t out[4];
      CHECK(fgo_audio_take_pair(four, 4, 2, FGO_AUDIO_PAIR_REAR, 100, out) == 32768 && out[0] == 3000 && out[1] == -4000 && out[2] == -32768 && out[3] == 32767);
      CHECK(fgo_audio_take_pair(four, 4, 2, FGO_AUDIO_PAIR_FRONT, 100, out) == 6 && out[0] == 1 && out[1] == 2 && out[2] == 5 && out[3] == 6);
      CHECK(fgo_audio_take_pair(two, 2, 2, FGO_AUDIO_PAIR_REAR, 100, out) == 40 && out[0] == 10 && out[1] == -20 && out[3] == -40);
      CHECK(fgo_audio_take_pair(four, 4, 2, FGO_AUDIO_PAIR_REAR, 50, out) == 16384 && out[0] == 1500 && out[1] == -2000 && out[2] == -16384 && out[3] == 16383);
      CHECK(fgo_audio_take_pair(four, 4, 2, FGO_AUDIO_PAIR_REAR, 0, out) == 0 && out[0] == 0 && out[3] == 0);
      CHECK(fgo_audio_take_pair(four, 3, 2, FGO_AUDIO_PAIR_REAR, 100, out) == 0 && fgo_audio_take_pair(NULL, 4, 2, 0, 100, out) == 0);
      CHECK(fgo_audio_take_pair(four, 4, 2, FGO_AUDIO_PAIR_REAR, 101, out) == 0 && fgo_audio_take_pair(four, 4, 2, 0, 100, NULL) == 0); }
#if defined(_WIN32) || defined(FGO_HAVE_SDL3)
    { feeder f; fgo_audio_output *o = NULL; fgo_audio_output_stats st;
      const uint32_t period = 441; static int16_t tone[441 * 4], quiet[441 * 4];
      for (unsigned i = 0; i < period; ++i) { tone[i * 4] = 111; tone[i * 4 + 1] = 222; tone[i * 4 + 2] = (int16_t)(1000 + (i & 7)); tone[i * 4 + 3] = -2000; }
      CHECK(feeder_init(&f));
      /* descriptions that are refused */
      { fgo_audio_output_desc d = base(&f, FGO_AUDIO_BACKEND_NULL, 4, period);
        CHECK(fgo_audio_output_open(NULL, &o) == FGO_INVALID && fgo_audio_output_open(&d, NULL) == FGO_INVALID);
        d.version = 2; CHECK(fgo_audio_output_open(&d, &o) == FGO_INVALID); d.version = 1;
        d.source.channels = 3; CHECK(fgo_audio_output_open(&d, &o) == FGO_INVALID); d.source.channels = 4;
        d.source.bits = 24; CHECK(fgo_audio_output_open(&d, &o) == FGO_INVALID); d.source.bits = 16;
        d.source.sample_rate = 100; CHECK(fgo_audio_output_open(&d, &o) == FGO_INVALID); d.source.sample_rate = 44100;
        d.period_frames = 10; CHECK(fgo_audio_output_open(&d, &o) == FGO_INVALID); d.period_frames = 9000; CHECK(fgo_audio_output_open(&d, &o) == FGO_INVALID); d.period_frames = period;
        d.backend = 7; CHECK(fgo_audio_output_open(&d, &o) == FGO_INVALID); d.backend = FGO_AUDIO_BACKEND_NULL;
        d.volume_percent = 101; CHECK(fgo_audio_output_open(&d, &o) == FGO_INVALID); d.volume_percent = 100;
        d.capture_seconds = 1; CHECK(fgo_audio_output_open(&d, &o) == FGO_INVALID && o == NULL); }
      CHECK(fgo_audio_output_start(NULL) == FGO_INVALID && fgo_audio_output_submit(NULL, tone, period, 0) == FGO_INVALID && fgo_audio_output_close(NULL) == FGO_INVALID);

      /* the period contract on the deviceless backend, with a private capture */
      { fgo_audio_output_desc d = base(&f, FGO_AUDIO_BACKEND_NULL, 4, period); unsigned refused = 0, delivered;
        if (argc > 1 && strcmp(argv[1], "--device") && strcmp(argv[1], "--device-required") && strcmp(argv[1], "--device-unavailable")) { d.capture_path_utf8 = argv[1]; d.capture_seconds = 1; }
        CHECK(fgo_audio_output_open(&d, &o) == FGO_OK && o);
        /* FGO_AUDIO_HOST=sdl3 runs this whole contract on the portable implementation: the handle says which one it is */
        { const char *host = getenv("FGO_AUDIO_HOST"); uint32_t tag; memcpy(&tag, o, 4);
#ifdef _WIN32
          CHECK(tag == (host && !strcmp(host, "sdl3") ? FGO_AUDIO_HOST_SDL3 : FGO_AUDIO_HOST_NATIVE));
#else
          CHECK(tag == FGO_AUDIO_HOST_SDL3);
#endif
          if (host && !strcmp(host, "sdl3")) printf("audio_output contract on the SDL3 implementation\n"); }
        CHECK(fgo_audio_output_stats_get(o, &st) == FGO_OK && st.started == 0 && st.periods_submitted == 0 && st.requests == 0 && st.device_open == 0);
        /* before the start nothing is asked for; the engine's one silent period is accepted */
        test_sleep(60); CHECK(feeder_requests(&f) == 0);
        CHECK(fgo_audio_output_submit(o, NULL, period, 1) == FGO_OK);
        CHECK(fgo_audio_output_submit(o, tone, period - 1, 0) == FGO_INVALID && fgo_audio_output_submit(o, NULL, period, 0) == FGO_INVALID);
        CHECK(fgo_audio_output_stats_get(o, &st) == FGO_OK && st.periods_submitted == 1 && st.silent_periods == 1 && st.audible_periods == 0 && st.queued_frames == period && st.frames_played == 0);
        CHECK(fgo_audio_output_start(o) == FGO_OK);
        delivered = feed(o, &f, tone, period, 500, 0, &refused);
        CHECK(fgo_audio_output_stats_get(o, &st) == FGO_OK);
        /* about half a second of 10 ms periods, each one asked for exactly once, none refused */
        CHECK(delivered >= 35 && delivered <= 60 && refused == 0);
        CHECK(st.periods_submitted == delivered + 1 && st.audible_periods == delivered && st.frames_submitted == (uint64_t)(delivered + 1) * period);
        CHECK(st.requests >= delivered && st.requests <= delivered + 1);       /* one request, one period */
        CHECK(st.frames_played <= st.frames_submitted && st.frames_played + 6 * period >= st.frames_submitted);
        CHECK(st.peak == 2000 && st.device_errors == 0);
        CHECK(st.underrun_frames < 2 * period);                       /* fed in time: at most a scheduling hiccup */
        /* periods nobody asked for: the queue takes what fits (six periods without a device) and refuses the rest */
        { unsigned ok = 0, full = 0;
          for (int i = 0; i < 12; ++i) { const fgo_status r = fgo_audio_output_submit(o, tone, period, 0); if (r == FGO_OK) ++ok; else if (r == FGO_UNAVAILABLE) ++full; }
          CHECK(ok >= 1 && ok <= 6 && full >= 6 && ok + full == 12); }
        /* starved: what the pace asks for and the queue cannot supply is counted as an underrun */
        { uint64_t before; test_sleep(150); CHECK(fgo_audio_output_stats_get(o, &st) == FGO_OK); before = st.underrun_frames;
          test_sleep(200); CHECK(fgo_audio_output_stats_get(o, &st) == FGO_OK && st.underrun_frames > before + 4000 && st.queued_frames == 0); }
        /* stop: no more requests, the queue is dropped; start again works */
        CHECK(fgo_audio_output_stop(o) == FGO_OK);
        { uint32_t r; test_sleep(40); r = feeder_requests(&f); test_sleep(80); CHECK(feeder_requests(&f) == r); }
        CHECK(fgo_audio_output_start(o) == FGO_OK);
        delivered = feed(o, &f, quiet, period, 120, 0, NULL);
        CHECK(delivered >= 5);
        CHECK(fgo_audio_output_stats_get(o, &st) == FGO_OK && st.peak == 2000);   /* a period of zeros is not "audible" */
        { const uint64_t audible = st.audible_periods; delivered = feed(o, &f, tone, period, 60, 0, NULL);
          CHECK(fgo_audio_output_stats_get(o, &st) == FGO_OK && st.audible_periods == audible + delivered); }
        CHECK(fgo_audio_output_close(o) == FGO_OK); o = NULL;
        if (d.capture_seconds) {            /* the capture: a 44-byte header and at most one second of the rear pair */
            FILE *file = fopen(argv[1], "rb"); static uint8_t wav[44 + 44100 * 4 + 16]; size_t n; uint32_t data, rate; int16_t l, r;
            CHECK(file != NULL); n = fread(wav, 1, sizeof wav, file); fclose(file);
            CHECK(n > 44 + 4 * 441 * 4 && n <= 44 + 44100 * 4 && !memcmp(wav, "RIFF", 4) && !memcmp(wav + 8, "WAVEfmt ", 8) && !memcmp(wav + 36, "data", 4));
            memcpy(&data, wav + 40, 4); memcpy(&rate, wav + 24, 4);
            CHECK(data == n - 44 && rate == 44100 && wav[22] == 2 && wav[34] == 16);
            memcpy(&l, wav + 44 + 4 * 441, 2); memcpy(&r, wav + 44 + 4 * 441 + 2, 2);   /* first frame of the first audible period */
            CHECK(l == 1000 && r == -2000);
            memcpy(&l, wav + 44, 2); CHECK(l == 0);                                       /* the silent period before it */
        } }

      /* a stereo source, the front pair of a 4-channel one, and a volume */
      { fgo_audio_output_desc d = base(&f, FGO_AUDIO_BACKEND_NULL, 4, 256); d.stereo_pair = FGO_AUDIO_PAIR_FRONT; d.volume_percent = 50;
        CHECK(fgo_audio_output_open(&d, &o) == FGO_OK && fgo_audio_output_submit(o, tone, 256, 0) == FGO_OK);
        CHECK(fgo_audio_output_stats_get(o, &st) == FGO_OK && st.peak == 111 && st.audible_periods == 1);
        CHECK(fgo_audio_output_close(o) == FGO_OK); o = NULL;
        d = base(&f, FGO_AUDIO_BACKEND_NULL, 2, 256);
        CHECK(fgo_audio_output_open(&d, &o) == FGO_OK && fgo_audio_output_submit(o, tone, 256, 0) == FGO_OK);
        CHECK(fgo_audio_output_stats_get(o, &st) == FGO_OK && st.peak == 2000);
        CHECK(fgo_audio_output_close(o) == FGO_OK); o = NULL; }

      /* the system's default output, with silence only */
      if (argc > 1 && (!strcmp(argv[1], "--device") || !strcmp(argv[1], "--device-required"))) {
          int dummy_quantum = 0;
          fgo_audio_output_desc d = base(&f, FGO_AUDIO_BACKEND_DEVICE, 4, period); fgo_status opened;
#if defined(FGO_HAVE_SDL3)
          { const char *driver = getenv("SDL_AUDIODRIVER");
#ifdef _WIN32
            const char *host = getenv("FGO_AUDIO_HOST");
            const int portable_host = host && !strcmp(host, "sdl3");
#else
            const int portable_host = 1;
#endif
            dummy_quantum = portable_host && !strcmp(argv[1], "--device-required") && driver && !strcmp(driver, "dummy");
            /* The public SDL3 hint is advisory; the format check below proves this fixture got the requested quantum. */
            if (dummy_quantum) CHECK(SDL_SetHintWithPriority(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "1024", SDL_HINT_OVERRIDE)); }
#endif
          opened = fgo_audio_output_open(&d, &o);
          if (!strcmp(argv[1], "--device-required")) CHECK(opened == FGO_OK);
          if (opened == FGO_UNAVAILABLE) printf("audio_output: no output device on this machine: device part skipped\n");
          else {
              unsigned delivered, refused = 0; fgo_audio_output_stats before;
              CHECK(opened == FGO_OK && fgo_audio_output_stats_get(o, &st) == FGO_OK && st.device_open == 1 && st.device_channels >= 1 && st.device_sample_rate >= 8000 && st.device_buffer_frames >= 64);
#if defined(FGO_HAVE_SDL3)
              { uint32_t host; memcpy(&host, o, sizeof host);
                if (host == FGO_AUDIO_HOST_SDL3 && !strcmp(argv[1], "--device-required")) {
                    int count = -1, repeated_count = -1;
                    SDL_AudioDeviceID *devices = SDL_GetAudioPlaybackDevices(&count);
                    SDL_AudioDeviceID *repeated = SDL_GetAudioPlaybackDevices(&repeated_count);
                    const char *driver = SDL_GetCurrentAudioDriver();
                    if (dummy_quantum) CHECK(driver && !strcmp(driver, "dummy") && st.device_sample_rate == 44100 && st.device_channels == 2 && st.device_buffer_frames == 1024);
                    CHECK(devices && repeated && count > 0 && repeated_count == count && devices[count] == 0 && repeated[count] == 0);
                    /* Pinned SDL3 dummy uses OnlyHasDefaultPlaybackDevice; its default detector adds one device. */
                    if (driver && !strcmp(driver, "dummy")) CHECK(count == 1);
                    for (int i = 0; i < count; ++i) {
                        int matches = 0; const char *name; char *saved_name;
                        CHECK(devices[i] != 0);
                        for (int j = 0; j < i; ++j) CHECK(devices[j] != devices[i]);
                        for (int j = 0; j < repeated_count; ++j) if (repeated[j] == devices[i]) ++matches;
                        CHECK(matches == 1);
                        name = SDL_GetAudioDeviceName(devices[i]); CHECK(name && *name);
                        saved_name = SDL_strdup(name); CHECK(saved_name != NULL);
                        name = SDL_GetAudioDeviceName(devices[i]); CHECK(name && !strcmp(saved_name, name));
                        SDL_free(saved_name);
                    }
                    SDL_free(repeated); SDL_free(devices);
                    printf("audio_output: SDL playback enumeration %d device(s), stable IDs and names\n", count);
                } }
#endif
              printf("audio_output: default output mix format %u channel(s) %u Hz, stream buffer %u frames\n", st.device_channels, st.device_sample_rate, st.device_buffer_frames);
              CHECK(fgo_audio_output_submit(o, NULL, period, 1) == FGO_OK && fgo_audio_output_start(o) == FGO_OK);
              if (dummy_quantum) feed(o, &f, NULL, period, 200, 1, &refused); // Fill/consume asynchronously before the measured interval.
              CHECK(fgo_audio_output_stats_get(o, &before) == FGO_OK);
              delivered = feed(o, &f, NULL, period, 600, 1, &refused);
              CHECK(fgo_audio_output_stats_get(o, &st) == FGO_OK);
              printf("audio_output: device consumed %llu frames in 0.6 s (%u periods, %llu underrun frames, %llu device errors)\n",
                     (unsigned long long)(st.frames_played - before.frames_played), delivered,
                     (unsigned long long)(st.underrun_frames - before.underrun_frames), (unsigned long long)st.device_errors);
              CHECK(delivered >= 30 && delivered <= 80 && refused == 0 && st.device_errors == 0 && st.peak == 0);
              CHECK(st.frames_played - before.frames_played >= 15000 && st.frames_played - before.frames_played <= 35000); /* device clock: about 0.6 s at 44100 Hz */
              if (dummy_quantum) {
                  /* A 1024-frame device must be fed continuously from 441-frame requests. Permit <20 ms of
                     scheduling loss, but reject the old systematic 142 missing frames per 1024-frame callback. */
                  CHECK(st.underrun_frames - before.underrun_frames < 2 * period);
                  CHECK(fgo_audio_output_stop(o) == FGO_OK && fgo_audio_output_stats_get(o, &before) == FGO_OK);
                  test_sleep(60);
                  CHECK(fgo_audio_output_stats_get(o, &st) == FGO_OK && !st.started && st.frames_played == before.frames_played &&
                        st.underrun_frames == before.underrun_frames && st.requests == before.requests && st.device_errors == 0);
              }
              CHECK(fgo_audio_output_close(o) == FGO_OK); o = NULL;
          }
      }
      /* CTest supplies an invalid SDL audio driver here: null already worked, device must fail honestly. */
      if (argc > 1 && !strcmp(argv[1], "--device-unavailable")) {
          fgo_audio_output_desc d = base(&f, FGO_AUDIO_BACKEND_DEVICE, 4, period);
          CHECK(fgo_audio_output_open(&d, &o) == FGO_UNAVAILABLE && o == NULL);
      }
      feeder_close(&f); }
#else
    { fgo_audio_output_desc d; fgo_audio_output *o = NULL; memset(&d, 0, sizeof d);
      d.version = FGO_AUDIO_OUTPUT_VERSION; d.source.channels = 4; d.source.sample_rate = 44100; d.source.bits = 16; d.period_frames = 441; d.volume_percent = 100;
      CHECK(fgo_audio_output_open(&d, &o) == FGO_UNAVAILABLE && o == NULL); (void)argc; (void)argv; }
#endif
    printf("audio_output: %u checks passed\n", checks);
    return 0;
}
