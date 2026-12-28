#include "portable_input.h"
#include <stdio.h>
#include <string.h>

static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { \
    fprintf(stderr, "portable input check %u line %d: %s\n", checks, __LINE__, #x); \
    return 1; } } while (0)

static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void event(fgo_portable_input *s, uint32_t kind, uint16_t x, uint16_t y) {
    const fgo_pointer_event e = {kind, x, y};
    fgo_portable_input_pointer_sink(s, &e);
}

static int raw_frame(fgo_portable_input *s, uint8_t *raw,
                     uint32_t flags, uint32_t x, uint32_t y) {
    memset(raw, 0xa5, FGO_PORTABLE_INPUT_RAW_BYTES + 16);
    CHECK(fgo_portable_input_raw(s, raw, FGO_PORTABLE_INPUT_RAW_BYTES + 16) == FGO_OK);
    CHECK(raw[0xa8] == (flags != 0));
    CHECK(get32(raw + 0xac) == flags);
    CHECK(get32(raw + 0xb0) == (flags ? 1u : 0u));
    CHECK(get32(raw + 0xb4) == x && get32(raw + 0xb8) == y);
    for (unsigned i = 0; i < FGO_PORTABLE_INPUT_RAW_BYTES + 16; ++i)
        if (i != 0xa8 && (i < 0xac || i >= 0xbc)) CHECK(raw[i] == 0xa5);
    return 0;
}

int main(void) {
    fgo_input *input = NULL;
    CHECK(fgo_input_create(&input) == FGO_OK);
    fgo_input_snapshot initial = {0};
    initial.sequence = 19;
    initial.buttons = FGO_BUTTON_START | FGO_BUTTON_RIGHT;
    CHECK(fgo_input_feed(input, &initial) == FGO_OK);
    fgo_portable_input s;
    memset(&s, 0xa5, sizeof s);
    const fgo_portable_input untouched = s;
    CHECK(fgo_portable_input_init(NULL, input, 1920, 1080) == FGO_INVALID);
    CHECK(fgo_portable_input_init(&s, NULL, 1920, 1080) == FGO_INVALID);
    CHECK(!memcmp(&s, &untouched, sizeof s));
    CHECK(fgo_portable_input_init(&s, input, 0, 1080) == FGO_INVALID);
    CHECK(fgo_portable_input_init(&s, input, 1920, 4097) == FGO_INVALID);
    CHECK(!memcmp(&s, &untouched, sizeof s));
    CHECK(fgo_portable_input_init(&s, input, 1920, 1080) == FGO_OK);
    CHECK(s.sequence == 19);

    uint8_t raw[FGO_PORTABLE_INPUT_RAW_BYTES + 16], saved[sizeof raw];
    memset(raw, 0x5a, sizeof raw);
    memcpy(saved, raw, sizeof raw);
    CHECK(fgo_portable_input_raw(&s, raw, sizeof raw) == FGO_UNAVAILABLE);
    CHECK(!memcmp(raw, saved, sizeof raw));
    CHECK(fgo_portable_input_raw(NULL, raw, sizeof raw) == FGO_INVALID);
    CHECK(fgo_portable_input_raw(&s, NULL, sizeof raw) == FGO_INVALID);
    CHECK(fgo_portable_input_raw(&s, raw, FGO_PORTABLE_INPUT_RAW_BYTES - 1) == FGO_INVALID);
    CHECK(!memcmp(raw, saved, sizeof raw));
    CHECK(fgo_portable_input_frame(NULL, 0) == FGO_INVALID);

    /* A complete quick click received between frames must not disappear. */
    event(&s, FGO_POINTER_DOWN, 0, UINT16_MAX);
    event(&s, FGO_POINTER_UP, UINT16_MAX, 0);
    CHECK(s.count == 2);
    CHECK(fgo_portable_input_frame(&s, 0) == FGO_OK);
    CHECK(s.count == 1 && s.down_edges == 1 && s.sequence == 20);
    CHECK(raw_frame(&s, raw, 3, 0, 1079) == 0);
    fgo_input_snapshot current;
    CHECK(fgo_input_poll(input, &current) == FGO_OK);
    CHECK(current.sequence == 20 && current.buttons == initial.buttons && current.touch_count == 1);
    CHECK(current.touches[0].id == 1 && current.touches[0].active == 1);
    CHECK(fgo_portable_input_frame(&s, 0) == FGO_OK);
    CHECK(s.count == 1 && s.sequence == 20 && s.frames == 1);
    CHECK(raw_frame(&s, raw, 3, 0, 1079) == 0);
    CHECK(fgo_portable_input_frame(&s, 1) == FGO_OK);
    CHECK(s.count == 0 && s.up_edges == 1 && s.sequence == 21);
    CHECK(raw_frame(&s, raw, 4, 0, 1079) == 0);
    CHECK(fgo_input_poll(input, &current) == FGO_OK && current.touch_count == 0 && current.buttons == initial.buttons);
    CHECK(fgo_portable_input_frame(&s, 2) == FGO_OK);
    CHECK(raw_frame(&s, raw, 0, 0, 0) == 0);
    CHECK(fgo_portable_input_frame(&s, 1) == FGO_INVALID);

    event(&s, FGO_POINTER_DOWN, UINT16_MAX, 0);
    CHECK(fgo_portable_input_frame(&s, 3) == FGO_OK);
    CHECK(raw_frame(&s, raw, 3, 1919, 0) == 0);
    CHECK(fgo_portable_input_frame(&s, 4) == FGO_OK);
    CHECK(raw_frame(&s, raw, 1, 1919, 0) == 0);
    event(&s, FGO_POINTER_MOVE, 1234, 5678);
    event(&s, FGO_POINTER_MOVE, 32768, 32768);
    CHECK(s.count == 1 && s.coalesced_moves == 1);
    CHECK(fgo_portable_input_frame(&s, 5) == FGO_OK);
    CHECK(raw_frame(&s, raw, 1, 960, 540) == 0);
    CHECK(fgo_input_poll(input, &current) == FGO_OK);
    CHECK(current.touches[0].x == 32768 && current.touches[0].y == 32768);

    /* Other ordinary buttons may be updated by the same owner between frames. */
    ++current.sequence;
    current.buttons = FGO_BUTTON_CONFIRM | FGO_BUTTON_LEFT;
    CHECK(fgo_input_feed(input, &current) == FGO_OK);
    memset(raw, 0x5a, sizeof raw);
    memcpy(saved, raw, sizeof raw);
    CHECK(fgo_portable_input_raw(&s, raw, sizeof raw) == FGO_UNAVAILABLE);
    CHECK(!memcmp(raw, saved, sizeof raw));
    CHECK(fgo_portable_input_frame(&s, 6) == FGO_OK);
    CHECK(fgo_input_poll(input, &current) == FGO_OK && current.buttons == (FGO_BUTTON_CONFIRM | FGO_BUTTON_LEFT));
    event(&s, FGO_POINTER_RESET, 0, 0);
    CHECK(fgo_portable_input_frame(&s, 7) == FGO_OK);
    CHECK(s.resets == 1 && s.up_edges == 2 && !s.held);
    CHECK(raw_frame(&s, raw, 4, 960, 540) == 0);
    CHECK(fgo_portable_input_frame(&s, 8) == FGO_OK);
    CHECK(raw_frame(&s, raw, 0, 0, 0) == 0);
    event(&s, FGO_POINTER_MOVE, UINT16_MAX, UINT16_MAX);
    CHECK(fgo_portable_input_frame(&s, 9) == FGO_OK);
    CHECK(raw_frame(&s, raw, 0, 0, 0) == 0); /* Hover does not become a touch. */

    /* Dimension endpoints and rounding: closed normalized interval, no Y flip. */
    CHECK(fgo_portable_input_init(&s, input, 1, 4096) == FGO_OK);
    event(&s, FGO_POINTER_DOWN, UINT16_MAX, UINT16_MAX);
    CHECK(fgo_portable_input_frame(&s, 20) == FGO_OK);
    CHECK(raw_frame(&s, raw, 3, 0, 4095) == 0);
    event(&s, FGO_POINTER_RESET, 0, 0);
    CHECK(fgo_portable_input_frame(&s, 21) == FGO_OK);
    CHECK(fgo_portable_input_frame(&s, 22) == FGO_OK);
    CHECK(fgo_portable_input_init(&s, input, 1920, 1080) == FGO_OK);

    /* Queue wrap and exact capacity. No release is silently dropped on full. */
    for (unsigned i = 0; i < FGO_PORTABLE_POINTER_QUEUE; ++i)
        event(&s, (i & 1) ? FGO_POINTER_UP : FGO_POINTER_DOWN, (uint16_t)i, (uint16_t)i);
    CHECK(s.count == FGO_PORTABLE_POINTER_QUEUE && s.error == FGO_OK);
    for (unsigned i = 0; i < FGO_PORTABLE_POINTER_QUEUE; ++i)
        CHECK(fgo_portable_input_frame(&s, 30 + i) == FGO_OK);
    CHECK(!s.count && !s.held && s.down_edges == 16 && s.up_edges == 16);
    CHECK(fgo_portable_input_frame(&s, 62) == FGO_OK);
    for (unsigned i = 0; i < FGO_PORTABLE_POINTER_QUEUE; ++i)
        event(&s, (i & 1) ? FGO_POINTER_UP : FGO_POINTER_DOWN, 0, 0);
    CHECK(s.count == FGO_PORTABLE_POINTER_QUEUE);
    event(&s, FGO_POINTER_UP, 0, 0);
    CHECK(s.error == FGO_UNAVAILABLE && s.overflows == 1 && s.count == FGO_PORTABLE_POINTER_QUEUE);
    CHECK(fgo_portable_input_frame(&s, 63) == FGO_UNAVAILABLE);
    memset(raw, 0x5a, sizeof raw);
    memcpy(saved, raw, sizeof raw);
    CHECK(fgo_portable_input_raw(&s, raw, sizeof raw) == FGO_UNAVAILABLE);
    CHECK(!memcmp(raw, saved, sizeof raw));

    CHECK(fgo_portable_input_init(&s, input, 1920, 1080) == FGO_OK);
    fgo_portable_input_pointer_sink(&s, NULL);
    CHECK(s.error == FGO_INVALID);
    CHECK(fgo_portable_input_raw(&s, raw, sizeof raw) == FGO_INVALID && !memcmp(raw, saved, sizeof raw));
    CHECK(fgo_portable_input_init(&s, input, 1920, 1080) == FGO_OK);
    event(&s, 99, 0, 0);
    CHECK(s.error == FGO_INVALID && fgo_portable_input_frame(&s, 0) == FGO_INVALID);
    fgo_portable_input_pointer_sink(NULL, NULL); /* Null sink has no state to poison. */

    /* Explicitly decline an unproved multi-finger ABI and sequence overflow. */
    CHECK(fgo_input_poll(input, &current) == FGO_OK);
    ++current.sequence;
    current.touch_count = 2;
    current.touches[0] = (fgo_touch){1, 1, 0, 0};
    current.touches[1] = (fgo_touch){2, 1, 0, 0};
    CHECK(fgo_input_feed(input, &current) == FGO_OK);
    const fgo_portable_input previous = s;
    CHECK(fgo_portable_input_init(&s, input, 1920, 1080) == FGO_UNAVAILABLE);
    CHECK(!memcmp(&s, &previous, sizeof s));
    memset(&current, 0, sizeof current);
    current.sequence = UINT64_MAX;
    CHECK(fgo_input_feed(input, &current) == FGO_OK);
    CHECK(fgo_portable_input_init(&s, input, 1920, 1080) == FGO_OK);
    CHECK(fgo_portable_input_frame(&s, 0) == FGO_UNAVAILABLE);
    CHECK(fgo_portable_input_raw(&s, raw, sizeof raw) == FGO_UNAVAILABLE && !memcmp(raw, saved, sizeof raw));
    fgo_input_destroy(input);
    printf("PASS portable input: %u checks; frame edges, owned InputService, bounded raw ABI and queue failures\n", checks);
    return 0;
}
