/* The bridges between the game's code and the runtime (src/guest/boot): the C version and the Rust one get the same random
   calls. Answers, error numbers, every byte written and every text must agree.
   bridges_compare <folder>                       what needs no window
   bridges_compare display gl|vk <data> <folder>  the renderer's bridge on a real window as well */
#include "arcade_blocks.h"
#include "file_bridge.h"
#include "renderer_bridge.h"
#include "startup_contract.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#include <process.h>
#define make(p) _mkdir(p)
#define getpid _getpid
#else
#include <sys/stat.h>
#include <unistd.h>
#define make(p) mkdir(p, 0777)
#endif
#define ALSO_C(f) extern __typeof__(f) c_##f;
ALSO_C(fgo_arcade_binding_create) ALSO_C(fgo_arcade_binding_destroy) ALSO_C(fgo_arcade_binding_exchange) ALSO_C(fgo_arcade_binding_stats_get)
ALSO_C(fgo_arcade_predata_encode) ALSO_C(fgo_arcade_predata_decode)
ALSO_C(fgo_boot_renderer_prepare) ALSO_C(fgo_boot_renderer_reset) ALSO_C(fgo_boot_renderer_reset_bytes)
ALSO_C(fgo_boot_file_stat64_write) ALSO_C(fgo_boot_file_find64_write) ALSO_C(fgo_boot_file_stat64) ALSO_C(fgo_boot_file_bridge_create)
ALSO_C(fgo_boot_file_bridge_destroy) ALSO_C(fgo_boot_file_find_first) ALSO_C(fgo_boot_file_find_next) ALSO_C(fgo_boot_file_find_close)
ALSO_C(fgo_boot_startup_create) ALSO_C(fgo_boot_startup_destroy) ALSO_C(fgo_boot_startup_get_cells) ALSO_C(fgo_boot_startup_get_snapshot)
ALSO_C(fgo_boot_startup_configure_argv) ALSO_C(fgo_boot_startup_initialize_environment) ALSO_C(fgo_boot_startup_set_app_type)
ALSO_C(fgo_boot_startup_set_guest_math_handler) ALSO_C(fgo_boot_startup_set_guest_invalid_handler) ALSO_C(fgo_boot_startup_set_guest_unhandled_filter)
ALSO_C(fgo_boot_startup_wsa_startup) ALSO_C(fgo_boot_startup_wsa_cleanup) ALSO_C(fgo_boot_startup_wsa_last_error)
ALSO_C(fgo_boot_startup_co_initialize) ALSO_C(fgo_boot_startup_co_uninitialize) ALSO_C(fgo_boot_startup_time_begin) ALSO_C(fgo_boot_startup_time_end)

static const char *part = "start"; static int step;
#define SAME(x) do { if (!(x)) { fprintf(stderr, "C and Rust differ, line %d (%s, step %d): %s\n", __LINE__, part, step, #x); exit(1); } } while (0)
#define BYTES(a, b, n) do { const unsigned char *p_ = (const void *)(a), *q_ = (const void *)(b); \
    for (size_t i_ = 0; i_ < (n); ++i_) if (p_[i_] != q_[i_]) { fprintf(stderr, "byte 0x%zx: C %02x, Rust %02x\n", i_, p_[i_], q_[i_]); SAME(!#a " and " #b); } } while (0)
/* the same call on each side, with the error number each leaves */
static int ec, er;
#define BOTH(T, a, b, C, R) errno = 0; T a = C; ec = errno; errno = 0; T b = R; er = errno
static uint64_t seed = 0x2545f4914f6cdd1dull;
static uint32_t next(uint64_t *s, uint32_t n) { *s ^= *s << 13; *s ^= *s >> 7; *s ^= *s << 17; return (uint32_t)((*s >> 20) % n); }
static uint32_t rnd(uint32_t n) { return next(&seed, n); }
static void noise(void *out, size_t n) { unsigned char *p = out; while (n--) *p++ = (unsigned char)rnd(256); }

/* ---- the cabinet service's blocks: one scripted service, seen by each side from the same state */
typedef struct { uint64_t dice; fgo_arcade_machine machine; uint32_t fails; char log[60000]; size_t used; } side;
static unsigned long asked[17], served, failed, unanswered, notes;
static void tell(side *s, const char *text) { const size_t n = strlen(text); if (s->used + n + 2 > sizeof s->log) exit(3); memcpy(s->log + s->used, text, n); s->used += n; s->log[s->used++] = '\n'; s->log[s->used] = 0; }
static void on_note(void *user, const char *text) { tell(user, text); ++notes; }
static fgo_status on_machine(void *user, fgo_arcade_machine *out) {
    side *s = user; tell(s, "machine"); *out = s->machine;
    if (next(&s->dice, 60) == 0) return 1 + next(&s->dice, 4);
    for (int i = 0; i < 4; ++i) s->machine.playing[i] = (uint8_t)(next(&s->dice, 3) * 7);
    return FGO_OK;
}
static fgo_status on_request(void *user, const fgo_arcade_request *q, fgo_arcade_reply *r) {
    side *s = user; char text[1400]; int n = snprintf(text, sizeof text, "request %u %u %u ", q->subsystem, q->task, q->info_bytes);
    for (uint32_t i = 0; i < q->info_bytes; ++i) n += snprintf(text + n, sizeof text - (size_t)n, "%02x", q->info[i]);
    tell(s, text); ++asked[q->subsystem];
    const uint32_t what = next(&s->dice, 12); r->succeeded = next(&s->dice, 3) * 5;
    if (what < 8) { ++served; return FGO_OK; }
    if (what < 11) { ++unanswered; return FGO_UNAVAILABLE; }
    ++failed; return 1 + 2 * next(&s->dice, 2);
}
static fgo_status no_stats(void *user, fgo_arcade_service_stats *out) { (void)user; (void)out; return FGO_UNAVAILABLE; }
static fgo_status no_layout(void *user, uint32_t *count, uint32_t *sizes) { (void)user; (void)count; (void)sizes; return FGO_UNAVAILABLE; }
static fgo_status no_read(void *user, uint32_t index, void *out, uint32_t bytes) { (void)user; (void)index; (void)out; (void)bytes; return FGO_UNAVAILABLE; }
static fgo_status no_write(void *user, uint32_t index, const void *data, uint32_t bytes) { (void)user; (void)index; (void)data; (void)bytes; return FGO_UNAVAILABLE; }
static fgo_status no_destroy(void *user) { (void)user; return FGO_OK; }
static void machine(fgo_arcade_machine *m) {
    noise(m, sizeof *m);
    m->ready = rnd(3); m->player_count = rnd(7); m->display_count = rnd(4); m->backup_alive = rnd(3);
    if (rnd(4)) { snprintf(m->language, sizeof m->language, "%s", rnd(2) ? "en-US" : ""); snprintf(m->game_id, sizeof m->game_id, "%s", rnd(2) ? "SDEJ" : "SDE"); }
    m->network.lan_available = rnd(3); m->network.lan_dhcp = rnd(3);
    m->lan_install.configured = rnd(3); m->lan_install.role = rnd(4); m->lan_install.exit_needed = rnd(3);
    m->credit_configuration.version = 1; m->credit_configuration.coin_to_credit = 1 + rnd(2); m->credit_configuration.free_play = rnd(2); m->credit_configuration.game_cost = rnd(3) ? rnd(10) : 0;
    if (!rnd(6)) memset(&m->credit_configuration, 0, sizeof m->credit_configuration);
    if (!rnd(25)) ((uint32_t *)&m->credit_configuration)[rnd(4)] = rnd(12);
    m->play_session = rnd(3); m->credit_unit = rnd(3);
}
static void stats(const fgo_arcade_binding *c, const fgo_arcade_binding *r) {
    fgo_arcade_binding_stats a = {0}, b = {0}; SAME(!c_fgo_arcade_binding_stats_get(c, &a) && !fgo_arcade_binding_stats_get(r, &b));
#define FIELD(f) SAME(a.f == b.f)
    FIELD(exchanges); FIELD(requests_served); FIELD(requests_unserved); FIELD(requests_protected); FIELD(unverified_changes);
    FIELD(first_unserved_set); FIELD(first_unserved_subsystem); FIELD(first_unserved_task); FIELD(first_unserved_exchange);
}
static void blocks(void) {
    static const uint32_t starts[] = {0, 0x218, 0xb78, 0xbb8, 0xbf0, 0xc40, 0xc84, 0xcc0, 0xd00, 0xe10, 0x161c, 0x1628, 0x1808, 0x1810, 0x1818, 0x1848, 0x1854, 0x1870};
    static uint8_t request[FGO_ARCADE_REQUEST_BLOCK_BYTES], state[2][FGO_ARCADE_STATE_BLOCK_BYTES + 16]; static side s[2]; unsigned long good = 0, refused = 0, errors = 0;
    part = "blocks";
    for (int round = 0; round < 60; ++round) {
        fgo_arcade_service *service[2]; fgo_arcade_binding *c = NULL, *r = NULL;
        for (int i = 0; i < 2; ++i) { fgo_arcade_service_api api = {0}; api.interface_version = 1; api.user = &s[i]; api.machine = on_machine; api.request = on_request; api.stats = no_stats; api.backup_layout = no_layout; api.backup_read = no_read; api.backup_write = no_write; api.destroy = no_destroy; SAME(!fgo_arcade_service_create(&api, &service[i])); }
        const int silent = !rnd(8);
        SAME(!c_fgo_arcade_binding_create(service[0], silent ? NULL : on_note, &s[0], &c) && !fgo_arcade_binding_create(service[1], silent ? NULL : on_note, &s[1], &r));
        memset(request, 0, sizeof request); if (rnd(4)) memset(state[0], 0, sizeof state[0]); else noise(state[0], sizeof state[0]);
        memcpy(state[1], state[0], sizeof state[0]); machine(&s[0].machine);
        for (int turn = 0; turn < 150; ++turn, ++step) {
            for (uint32_t n = rnd(4); n; --n) {
                const uint32_t i = rnd(17), at = starts[i], size = starts[i + 1] - at; uint32_t number, task = rnd(4) ? rnd(4) : rnd(~0u); memcpy(&number, request + at, 4);
                number = rnd(30) ? number + rnd(3) : rnd(2) ? ~0u - rnd(2) : 0;
                if (rnd(5)) noise(request + at + 8 * (size > 8), size - 8 * (size > 8)); else request[at + rnd(size)] ^= 1;
                if (rnd(6)) { memcpy(request + at, &number, 4); if (size > 4) memcpy(request + at + 4, &task, 4); }
            }
            if (!rnd(9)) machine(&s[0].machine);
            s[1].machine = s[0].machine; s[0].dice = s[1].dice = seed | 1; s[0].used = s[1].used = 0; s[0].log[0] = s[1].log[0] = 0;
            const fgo_status a = c_fgo_arcade_binding_exchange(c, request, state[0]), b = fgo_arcade_binding_exchange(r, request, state[1]);
            if (strcmp(s[0].log, s[1].log)) fprintf(stderr, "C:\n%s\nRust:\n%s\n", s[0].log, s[1].log);
            SAME(!strcmp(s[0].log, s[1].log)); SAME(a == b); BYTES(state[0], state[1], sizeof state[0]); stats(c, r); ++*(a ? &refused : &good);
        }
        SAME(c_fgo_arcade_binding_exchange(c, NULL, state[0]) == fgo_arcade_binding_exchange(r, NULL, state[1])); SAME(c_fgo_arcade_binding_exchange(c, request, NULL) == fgo_arcade_binding_exchange(r, request, NULL));
        SAME(c_fgo_arcade_binding_stats_get(c, NULL) == fgo_arcade_binding_stats_get(r, NULL));
        SAME(!c_fgo_arcade_binding_destroy(c) && !fgo_arcade_binding_destroy(r)); for (int i = 0; i < 2; ++i) SAME(!fgo_arcade_service_destroy(service[i]));
    }
    fgo_arcade_binding *none = NULL; SAME(c_fgo_arcade_binding_exchange(NULL, request, state[0]) == fgo_arcade_binding_exchange(NULL, request, state[1])); SAME(fgo_arcade_binding_create(NULL, NULL, NULL, &none) == FGO_INVALID && !none);
    SAME(fgo_arcade_binding_destroy(NULL) == FGO_INVALID); fgo_arcade_binding_stats out; SAME(fgo_arcade_binding_stats_get(NULL, &out) == FGO_INVALID);
    printf("  blocks: %lu exchanges, %lu refused; %lu requests served, %lu unanswered, %lu failed; %lu notes\n", good, refused, served / 2, unanswered / 2, failed / 2, notes / 2);
    static const int known[] = {FGO_ARCADE_PROCESS, FGO_ARCADE_ERROR, FGO_ARCADE_BACKUP, FGO_ARCADE_CREDIT, FGO_ARCADE_SEQUENCE}; for (int i = 0; i < 5; ++i) SAME(asked[known[i]] > 60);
    SAME(good > 5000 && refused > 300 && served > 600 && unanswered > 200 && failed > 50 && notes > 4000);

    part = "predata"; unsigned long taken = 0;
    for (step = 0; step < 20000; ++step) {
        uint8_t a[160], b[160]; memset(a, 0x5a, sizeof a); memset(b, 0x5a, sizeof b); const fgo_arcade_predata p = {rnd(9) ? rnd(2) : rnd(4)};
        const fgo_status x = c_fgo_arcade_predata_encode(&p, a), y = fgo_arcade_predata_encode(&p, b); SAME(x == y); BYTES(a, b, sizeof a);
        if (x) continue;
        for (uint32_t n = rnd(3); n; --n) a[rnd(144)] ^= (uint8_t)(1 << rnd(8));
        if (!rnd(3)) for (int part_ = 0; part_ < 2; ++part_) { /* right sums, whatever is inside */
            const uint8_t *from = part_ ? a : a + 16; uint8_t *to = part_ ? a + 14 : a + 4; const int size = part_ ? 14 : 128;
            uint16_t c = 0xffff; for (int i = 0; i < size; ++i) { c ^= (uint16_t)(from[i] << 8); for (int k = 0; k < 8; ++k) c = (uint16_t)(c & 0x8000 ? c << 1 ^ 0x1021 : c << 1); }
            to[0] = (uint8_t)c; to[1] = (uint8_t)(c >> 8); }
        fgo_arcade_predata u = {77}, v = {77}; const uint64_t n = rnd(30) ? 144 : 100 + rnd(60);
        SAME(c_fgo_arcade_predata_decode(a, n, &u) == fgo_arcade_predata_decode(a, n, &v)); SAME(u.startup_mode == v.startup_mode); taken += v.startup_mode != 77;
    }
    fgo_arcade_predata p = {0}; uint8_t a[144] = {0};
    SAME(fgo_arcade_predata_encode(NULL, a) && fgo_arcade_predata_encode(&p, NULL) && fgo_arcade_predata_decode(NULL, 144, &p) && fgo_arcade_predata_decode(a, 144, NULL));
    printf("  settings file: %lu of 20000 accepted\n", taken); SAME(taken > 4000 && taken < 16000);
}

/* ---- the renderer's state */
static void states(void) {
    part = "renderer state"; uint8_t a[0x820], b[0x820];
    for (step = 0; step < 2000; ++step) {
        noise(a, sizeof a); memcpy(b, a, sizeof a); const uint64_t n = rnd(4) ? 0x7ac + rnd(64) : 0x7a0 + rnd(12);
        SAME(c_fgo_boot_renderer_reset_bytes(a + 16, n) == fgo_boot_renderer_reset_bytes(b + 16, n)); BYTES(a, b, sizeof a);
    }
    fgo_boot_renderer_surface s; fgo_boot_renderer_reset_result t;
    SAME(c_fgo_boot_renderer_reset_bytes(NULL, 4096) == fgo_boot_renderer_reset_bytes(NULL, 4096)); SAME(c_fgo_boot_renderer_prepare(NULL, 1, 1, &s) == fgo_boot_renderer_prepare(NULL, 1, 1, &s));
    SAME(c_fgo_boot_renderer_reset(NULL, a, 4096, &t) == fgo_boot_renderer_reset(NULL, a, 4096, &t));
}
static void window(const char *kind, const char *data, const char *writable) {
    part = "renderer on a window"; make(writable);
    fgo_runtime_desc desc = {0}; desc.data_root_utf8 = data; desc.writable_root_utf8 = writable; desc.startup_timeout_ns = 10000000000ull;
    fgo_runtime_config_default(&desc.config); desc.config.width = 1280; desc.config.height = 720; desc.config.backend = strcmp(kind, "gl") ? 2 : 1;
    fgo_runtime *runtime = NULL; fgo_boot_display *display = NULL; if (fgo_runtime_create(&desc, &runtime) || fgo_runtime_start(runtime)) { fputs("no runtime\n", stderr); exit(2); }
    fgo_boot_display_desc dd = {1, runtime, 1280, 720, FGO_BOOT_DISPLAY_WINDOWED}; if (fgo_boot_display_create(&dd, &display)) { fputs("no display\n", stderr); exit(2); }
    static const uint32_t sizes[][2] = {{1280, 720}, {1279, 720}, {1280, 721}, {0, 720}, {1280, 0}, {1280, 720}}; unsigned good = 0;
    for (step = 0; step < 6; ++step) {
        fgo_boot_renderer_surface a, b; memset(&a, 0x5a, sizeof a); memset(&b, 0x5a, sizeof b);
        const fgo_status x = c_fgo_boot_renderer_prepare(display, sizes[step][0], sizes[step][1], &a), y = fgo_boot_renderer_prepare(display, sizes[step][0], sizes[step][1], &b);
        SAME(x == y); BYTES(&a, &b, sizeof a); good += !x;
    }
    SAME(good == 2); SAME(c_fgo_boot_renderer_prepare(display, 1280, 720, NULL) == fgo_boot_renderer_prepare(display, 1280, 720, NULL));
    for (step = 0; step < 40; ++step) {
        uint8_t s[2][0x800]; fgo_boot_renderer_reset_result t[2]; fgo_status x[2], y[2]; noise(s[0], sizeof s[0]); memcpy(s[1], s[0], sizeof s[0]); memset(t, 0x5a, sizeof t);
        const uint64_t n = rnd(5) ? 0x800 : 0x7ab; const int open = !rnd(4), no_out = !rnd(8);
        for (int i = 0; i < 2; ++i) { __typeof__(&fgo_boot_renderer_reset) f = i ? fgo_boot_renderer_reset : c_fgo_boot_renderer_reset; const float clear[4] = {0};
            if (open) SAME(!fgo_boot_display_begin(display, clear, 1)); /* a frame is open already */
            x[i] = f(display, s[i], n, no_out ? NULL : &t[i]); y[i] = fgo_boot_display_cancel(display); }
        SAME(x[0] == x[1] && y[0] == y[1]); BYTES(s[0], s[1], sizeof s[0]); BYTES(&t[0], &t[1], sizeof t[0]); good += !x[0];
    }
    SAME(good > 12); SAME(!fgo_boot_display_drain(display) && !fgo_boot_display_destroy(display) && !fgo_runtime_stop(runtime) && !fgo_runtime_destroy(runtime));
    printf("  window (%s): %u calls that went well\n", kind, good);
}

/* ---- the game's files */
static void put(const char *path) { FILE *f = fopen(path, "wb"); if (!f || fputs(path, f) < 0 || fclose(f)) { perror(path); exit(2); } }
static void files(const char *top) {
    part = "file records"; unsigned long good = 0, bad[4] = {0}; uint8_t a[400], b[400];
#define ANSWER(x, y) do { if (x != y || (x && ec != er)) fprintf(stderr, "C: %d errno %d, Rust: %d errno %d\n", x, ec, y, er); SAME(x == y && (!x || ec == er)); BYTES(a, b, sizeof a); \
    if (!x) ++good; else ++bad[er == EINVAL ? 0 : er == EOVERFLOW ? 1 : er == ENAMETOOLONG ? 2 : 3]; } while (0)
    for (step = 0; step < 40000; ++step) {
        noise(a, sizeof a); memcpy(b, a, sizeof a);
        if (rnd(2)) {
            fgo_boot_file_info s; noise(&s, sizeof s); if (rnd(9)) s.bytes >>= 1; if (rnd(9)) s.inode &= 0xffff; if (rnd(9)) s.mode &= 0xffff;
            int32_t *small[] = {&s.links, &s.user, &s.group}; for (int i = 0; i < 3; ++i) *small[i] = rnd(12) ? (int32_t)rnd(65536) - 32768 : rnd(2) ? 32768 : -32769;
            const uint64_t n = rnd(9) ? 400 : 50 + rnd(12); const int none = !rnd(60), nowhere = !rnd(60);
            BOTH(int, x, y, c_fgo_boot_file_stat64_write(none ? NULL : &s, nowhere ? NULL : a, n), fgo_boot_file_stat64_write(none ? NULL : &s, nowhere ? NULL : b, n)); ANSWER(x, y);
        } else {
            fgo_boot_file_entry e; noise(&e, sizeof e); if (rnd(9)) e.bytes >>= 1; const uint32_t length = rnd(3) ? rnd(260) : rnd(6) ? 255 + rnd(8) : 1024;
            for (uint32_t i = 0; i < 1024; ++i) e.name[i] = (char)(1 + rnd(127)); if (length < 1024) e.name[length] = 0; if (!rnd(9)) e.name[rnd(270)] = (char)(128 + rnd(128));
            const uint64_t n = rnd(9) ? 400 : 298 + rnd(12); const int none = !rnd(60), nowhere = !rnd(60);
            BOTH(int, x, y, c_fgo_boot_file_find64_write(none ? NULL : &e, nowhere ? NULL : a, n), fgo_boot_file_find64_write(none ? NULL : &e, nowhere ? NULL : b, n)); ANSWER(x, y);
        }
    }
    printf("  file records: %lu written, %lu invalid, %lu too large, %lu long names, %lu not ASCII\n", good, bad[0], bad[1], bad[2], bad[3]);
    SAME(good > 9000 && bad[0] > 2000 && bad[1] > 2000 && bad[2] > 1000 && bad[3] > 500);

    part = "searches"; char base[1500], roots[4][1600], p[1900]; make(top); snprintf(base, sizeof base, "%s/%d", top, (int)getpid()); if (make(base)) { perror(base); exit(2); }
    static const char *const names[] = {"data", "state", "cache", "log"}, *const made[] = {"one.dat", "two.dat", "three.txt", "four.bin", "five.dat"};
    for (int i = 0; i < 4; ++i) { snprintf(roots[i], sizeof roots[i], "%s/%s", base, names[i]); if (make(roots[i])) exit(2); }
    static const char *const folders[] = {"data/sub", "data/empty", "data/odd", "state/sub"}; for (int i = 0; i < 4; ++i) { snprintf(p, sizeof p, "%s/%s", base, folders[i]); if (make(p)) exit(2); }
    for (int i = 0; i < 5; ++i) { snprintf(p, sizeof p, "%s/data/sub/%s", base, made[i]); put(p); } snprintf(p, sizeof p, "%s/state/sub/six.dat", base); put(p);
    snprintf(p, sizeof p, "%s/data/odd/\xc3\xa9t\xc3\xa9.dat", base); put(p); snprintf(p, sizeof p, "%s/data/odd/zz.dat", base); put(p);
    const fgo_boot_files_desc d = {roots[0], roots[1], roots[2], roots[3], "C:/Game/App/", NULL, 0}; fgo_boot_files *f = NULL; if (fgo_boot_files_create(&d, &f)) { fputs("no files\n", stderr); exit(2); }
    fgo_boot_file_bridge *c = NULL, *r = NULL; unsigned long found = 0, ends = 0, strange = 0, unknown = 0, stats_ = 0; uint64_t open[12] = {0}; memset(bad, 0, sizeof bad); good = 0;
    { BOTH(int, x, y, c_fgo_boot_file_bridge_create(NULL, &c), fgo_boot_file_bridge_create(NULL, &r)); SAME(x == y && ec == er); } { BOTH(int, x, y, c_fgo_boot_file_bridge_create(f, NULL), fgo_boot_file_bridge_create(f, NULL)); SAME(x == y && ec == er); }
    for (step = 0; step < 12000; ++step) {
        if (!c) SAME(!c_fgo_boot_file_bridge_create(f, &c) && !fgo_boot_file_bridge_create(f, &r));
        noise(a, sizeof a); memcpy(b, a, sizeof a); const uint64_t n = rnd(25) ? 400 : 40 + rnd(280); uint8_t *const none = NULL; const int nowhere = !rnd(60); const uint32_t k = rnd(12);
        const uint64_t id = rnd(15) ? open[k] : (uint64_t[]){0, 1, ~0ull, 9999999, 5}[rnd(5)];
        static const char *const patterns[] = {"sub/*", "sub/*.*", "sub/*.dat", "sub/t*", "empty/*", "nothing/*", "odd/*", "odd/z*", "*", "sub/one.dat", "../*", "C:/Game/App/sub/*", "", "sub/*.zip"};
        static const char *const guests[] = {"sub/one.dat", "sub", "sub/none", "../x", "", "C:/Game/App/sub/two.dat", "odd/zz.dat", "sub/six.dat"};
        switch (rnd(12)) {
        case 0: case 1: case 2: if (rnd(80) && open[k]) break; {
            const char *q = rnd(90) ? patterns[rnd(14)] : NULL; const int lost = !rnd(90);
            BOTH(uint64_t, x, y, c_fgo_boot_file_find_first(lost ? NULL : c, q, nowhere ? none : a, n), fgo_boot_file_find_first(lost ? NULL : r, q, nowhere ? none : b, n));
            if (x != y || (x == ~0ull && ec != er)) fprintf(stderr, "%s: C %lld errno %d, Rust %lld errno %d\n", q ? q : "(none)", (long long)x, ec, (long long)y, er);
            SAME(x == y && (x != ~0ull || ec == er)); BYTES(a, b, sizeof a); if (x != ~0ull) { open[k] = x; ++found; } else strange += er == EILSEQ; break; }
        case 3: case 4: case 5: case 6: case 7: { BOTH(int, x, y, c_fgo_boot_file_find_next(c, id, nowhere ? none : a, n), fgo_boot_file_find_next(r, id, nowhere ? none : b, n)); ends += x && er == ENOENT; unknown += x && er == EBADF; strange += x && er == EILSEQ; ANSWER(x, y); break; }
        case 8: { BOTH(int, x, y, c_fgo_boot_file_find_close(c, id), fgo_boot_file_find_close(r, id)); if (id == open[k]) open[k] = 0; unknown += x != 0; ANSWER(x, y); break; }
        case 9: case 10: { const char *q = rnd(90) ? guests[rnd(8)] : NULL; const int lost = !rnd(90);
            BOTH(int, x, y, c_fgo_boot_file_stat64(lost ? NULL : f, q, nowhere ? none : a, n), fgo_boot_file_stat64(lost ? NULL : f, q, nowhere ? none : b, n)); stats_ += !x; ANSWER(x, y); break; }
        default: if (rnd(40)) break; { BOTH(int, x, y, c_fgo_boot_file_bridge_destroy(c), fgo_boot_file_bridge_destroy(r)); ANSWER(x, y); SAME(!x); c = r = NULL; memset(open, 0, sizeof open); }
        }
    }
    if (c) SAME(!c_fgo_boot_file_bridge_destroy(c) && !fgo_boot_file_bridge_destroy(r));
    { BOTH(int, x, y, c_fgo_boot_file_bridge_destroy(NULL), fgo_boot_file_bridge_destroy(NULL)); SAME(x == y && ec == er); } { BOTH(int, x, y, c_fgo_boot_file_find_close(NULL, 1), fgo_boot_file_find_close(NULL, 1)); SAME(x == y && ec == er); }
    { BOTH(int, x, y, c_fgo_boot_file_find_next(NULL, 1, a, 400), fgo_boot_file_find_next(NULL, 1, b, 400)); SAME(x == y && ec == er); }
    printf("  searches: %lu begun, %lu ended, %lu odd names, %lu unknown numbers, %lu file records\n", found, ends, strange, unknown, stats_);
    SAME(found > 500 && ends > 200 && strange > 50 && unknown > 300 && stats_ > 700); SAME(!fgo_boot_files_destroy(f));
}

/* ---- the start's state */
static void cells(fgo_boot_startup *c, fgo_boot_startup *r) {
    fgo_boot_startup_cells x, y; SAME(!c_fgo_boot_startup_get_cells(c, &x) && !fgo_boot_startup_get_cells(r, &y)); if (*x.host_argc_cell != *y.host_argc_cell || !*x.host_argv_cell != !*y.host_argv_cell) fprintf(stderr, "argc: C %d, Rust %d; argv: C %p, Rust %p\n", *x.host_argc_cell, *y.host_argc_cell, (void *)*x.host_argv_cell, (void *)*y.host_argv_cell); SAME(*x.host_argc_cell == *y.host_argc_cell && !*x.host_argv_cell == !*y.host_argv_cell);
    for (int table = 0; table < 2; ++table) { char **a = table ? x.host_initial_environment : *x.host_argv_cell, **b = table ? y.host_initial_environment : *y.host_argv_cell;
        if (a) for (int i = 0;; ++i) { SAME(!a[i] == !b[i]); if (!a[i]) break; BYTES(a[i], b[i], FGO_BOOT_STARTUP_STRING_BYTES); } }
    if (!rnd(40)) { char **a = rnd(2) ? x.host_initial_environment : *x.host_argv_cell, **b = a == x.host_initial_environment ? y.host_initial_environment : *y.host_argv_cell; /* the game may write there */
        if (a && a[0]) { a[0][0] ^= 1; b[0][0] ^= 1; } if (!rnd(4)) { ++*x.host_argc_cell; ++*y.host_argc_cell; } }
    fgo_boot_startup_snapshot s, t; memset(&s, 0, sizeof s); memset(&t, 0, sizeof t); SAME(!c_fgo_boot_startup_get_snapshot(c, &s) && !fgo_boot_startup_get_snapshot(r, &t)); BYTES(&s, &t, sizeof s);
}
static void start(void) {
    part = "start"; static char texts[34][1100]; const char *args[34], *env[34]; unsigned long made = 0, refused = 0, good = 0, bad[4] = {0};
    for (int round = 0; round < 1500; ++round) {
        for (int i = 0; i < 34; ++i) { const uint32_t n = rnd(40) ? 1 + rnd(30) : 1018 + rnd(10); for (uint32_t k = 0; k < n; ++k) texts[i][k] = (char)(33 + rnd(90)); texts[i][n] = 0; if (rnd(300)) texts[i][1 + rnd(n > 9 ? 9 : n)] = '='; if (rnd(200)) { if (texts[i][0] == '=') texts[i][0] = 'A'; } else texts[i][0] = '=';
            args[i] = rnd(900) ? texts[i] : NULL; env[i] = rnd(900) ? texts[33 - i] : NULL; }
        fgo_boot_startup_desc d = {rnd(60) ? 1 : rnd(3), rnd(60) ? (uint32_t)round & 1 : rnd(4), rnd(12) ? (int32_t)rnd(12) : (int32_t)rnd(36) - 1, rnd(50) ? args : NULL, rnd(12) ? rnd(10) : rnd(34), rnd(50) ? env : NULL};
        fgo_boot_startup *c = NULL, *r = NULL; const int none = !rnd(200); const fgo_status x = c_fgo_boot_startup_create(none ? NULL : &d, &c), y = fgo_boot_startup_create(none ? NULL : &d, &r); step = round;
        if (x != y) fprintf(stderr, "C %u, Rust %u: version %u backend %u argc %d env %u\n", x, y, d.interface_version, d.backend, d.argc, d.environment_count); SAME(x == y && !c == !r); if (x) { ++refused; continue; } ++made; cells(c, r);
#define CALL(T, f, ...) { T p, q; memset(&p, 0x5a, sizeof p); q = p; const int n_ = !rnd(100); const fgo_status i = c_##f(c, ##__VA_ARGS__, n_ ? NULL : &p), j = f(r, ##__VA_ARGS__, n_ ? NULL : &q); SAME(i == j); BYTES(&p, &q, sizeof p); ++*(i ? &bad[i & 3] : &good); break; }
        for (uint32_t n = rnd(90); n; --n) { const uint32_t v = rnd(6) ? 1 + rnd(20) : rnd(~0u); const uint64_t callback = (uint64_t)rnd(~0u) << 20;
            switch (rnd(14)) {
            case 0: { const uint32_t mode = rnd(4); CALL(int32_t, fgo_boot_startup_configure_argv, mode) }
            case 1: CALL(int32_t, fgo_boot_startup_initialize_environment)
            case 2: { const uint32_t k = rnd(4); SAME(c_fgo_boot_startup_set_app_type(c, k) == fgo_boot_startup_set_app_type(r, k)); break; }
            case 3: SAME(c_fgo_boot_startup_set_guest_math_handler(c, callback) == fgo_boot_startup_set_guest_math_handler(r, callback)); break;
            case 4: CALL(uint64_t, fgo_boot_startup_set_guest_invalid_handler, callback)
            case 5: CALL(uint64_t, fgo_boot_startup_set_guest_unhandled_filter, callback)
            case 6: { const uint16_t version = (uint16_t[]){0x0202, 0x0101, 0, 0x0909}[rnd(4)]; fgo_boot_wsa_result p, q; memset(&p, 0, sizeof p); memset(&q, 0, sizeof q); const fgo_status i = c_fgo_boot_startup_wsa_startup(c, version, &p), j = fgo_boot_startup_wsa_startup(r, version, &q);
                SAME(i == j && p.native_result == q.native_result && p.version == q.version && p.highest_version == q.highest_version && p.max_sockets == q.max_sockets && p.max_udp_datagram == q.max_udp_datagram && !strcmp(p.description, q.description) && !strcmp(p.system_status, q.system_status)); ++*(i ? &bad[i & 3] : &good); break; }
            case 7: CALL(int32_t, fgo_boot_startup_wsa_cleanup)
            case 8: CALL(int32_t, fgo_boot_startup_wsa_last_error)
            case 9: { /* the first of a thread answers 0 and the next ones 1: begin with one of ours */
                const uint32_t flags = (uint32_t[]){0, 2, 0, 99}[rnd(4)]; CALL(int32_t, fgo_boot_startup_co_initialize, flags) }
            case 10: SAME(c_fgo_boot_startup_co_uninitialize(c) == fgo_boot_startup_co_uninitialize(r)); break;
            case 11: case 12: CALL(uint32_t, fgo_boot_startup_time_begin, v)
            default: CALL(uint32_t, fgo_boot_startup_time_end, v)
            }
            if (!rnd(4)) cells(c, r);
        }
        cells(c, r); SAME(c_fgo_boot_startup_destroy(c) == fgo_boot_startup_destroy(r));
    }
    fgo_boot_startup_cells x; fgo_boot_startup_snapshot s; SAME(fgo_boot_startup_get_cells(NULL, &x) == FGO_INVALID && fgo_boot_startup_get_snapshot(NULL, &s) == FGO_INVALID && fgo_boot_startup_destroy(NULL) == FGO_INVALID && fgo_boot_startup_co_uninitialize(NULL) == FGO_INVALID);
    printf("  start: %lu made, %lu refused; calls: %lu well, %lu invalid, %lu unavailable, %lu failed\n", made, refused, good, bad[1], bad[2], bad[3]); SAME(made > 700 && refused > 150 && good > 10000 && bad[1] > 500 && bad[2] > 5000);
#ifdef _WIN32
    SAME(bad[3] > 300);
#endif
}

#ifdef _WIN32
__declspec(dllimport) long __stdcall CoInitializeEx(void *, unsigned long);
#endif
int main(int argc, char **argv) {
#ifdef _WIN32
    CoInitializeEx(NULL, 0); /* so that both sides are the second one */
#endif
    if (argc == 5 && !strcmp(argv[1], "display")) { window(argv[2], argv[3], argv[4]); puts("PASS: the renderer's bridge on a window: C and Rust agree"); return 0; }
    if (argc != 2) { fputs("bridges_compare <folder> | display gl|vk <data> <folder>\n", stderr); return 2; }
    blocks(); states(); files(argv[1]); start();
    puts("PASS: the bridges to the game's code: C and Rust agree"); return 0;
}
