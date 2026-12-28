#include "portable_input.h"
#include <string.h>

static int state_valid(const fgo_portable_input *s) {
    return s && s->initialized == 1 && s->input && s->width >= 1 && s->width <= 4096 &&
           s->height >= 1 && s->height <= 4096 && s->head < FGO_PORTABLE_POINTER_QUEUE &&
           s->count <= FGO_PORTABLE_POINTER_QUEUE;
}

fgo_status fgo_portable_input_init(fgo_portable_input *s, fgo_input *input,
                                  uint32_t width, uint32_t height) {
    if (!s || !input || !width || width > 4096 || !height || height > 4096)
        return FGO_INVALID;
    fgo_input_snapshot current = {0};
    fgo_status status = fgo_input_poll(input, &current);
    if (status != FGO_OK && status != FGO_UNAVAILABLE)
        return status;
    /* Do not silently erase another producer's touches. This bridge starts
       from an idle service and only supplies the single owned mouse contact. */
    if (status == FGO_OK && current.touch_count)
        return FGO_UNAVAILABLE;
    fgo_portable_input next = {0};
    next.input = input;
    next.width = width;
    next.height = height;
    next.sequence = current.sequence;
    next.initialized = 1;
    *s = next;
    return FGO_OK;
}

void fgo_portable_input_pointer_sink(void *user, const fgo_pointer_event *event) {
    fgo_portable_input *s = user;
    if (!s || !s->initialized || s->error != FGO_OK)
        return;
    if (!state_valid(s) || !event || event->kind < FGO_POINTER_DOWN || event->kind > FGO_POINTER_RESET) {
        s->error = FGO_INVALID;
        return;
    }
    if (event->kind == FGO_POINTER_MOVE && s->count) {
        uint32_t tail = (s->head + s->count - 1) % FGO_PORTABLE_POINTER_QUEUE;
        if (s->queue[tail].kind == FGO_POINTER_MOVE) {
            s->queue[tail] = *event;
            ++s->events;
            ++s->coalesced_moves;
            return;
        }
    }
    if (s->count == FGO_PORTABLE_POINTER_QUEUE) {
        ++s->overflows;
        s->error = FGO_UNAVAILABLE;
        return;
    }
    s->queue[(s->head + s->count) % FGO_PORTABLE_POINTER_QUEUE] = *event;
    ++s->count;
    ++s->events;
}

fgo_status fgo_portable_input_frame(fgo_portable_input *s, uint64_t frame) {
    if (!state_valid(s)) return FGO_INVALID;
    if (s->error != FGO_OK) return s->error;
    if (s->frame_ready && frame == s->last_frame) return FGO_OK;
    if (s->frame_ready && frame < s->last_frame) return FGO_INVALID;

    fgo_input_snapshot current = {0};
    fgo_status status = fgo_input_poll(s->input, &current);
    if (status != FGO_OK && status != FGO_UNAVAILABLE) return status;
    if (status == FGO_OK && (current.touch_count > 1 ||
        (current.touch_count == 1 && current.touches[0].id != 1)))
        return FGO_UNAVAILABLE;
    uint64_t sequence = current.sequence > s->sequence ? current.sequence : s->sequence;
    if (sequence == UINT64_MAX) return FGO_UNAVAILABLE;

    fgo_portable_input next = *s;
    next.raw_flags = next.held ? 1 : 0;
    if (next.count) {
        const fgo_pointer_event event = next.queue[next.head];
        next.head = (next.head + 1) % FGO_PORTABLE_POINTER_QUEUE;
        --next.count;
        if (event.kind == FGO_POINTER_DOWN) {
            next.raw_flags = next.held ? 1 : 3;
            if (!next.held) ++next.down_edges;
            next.held = 1;
            next.last_touch = (fgo_touch){1, 1, event.x, event.y};
        } else if (event.kind == FGO_POINTER_MOVE) {
            if (next.held) {
                next.last_touch.x = event.x;
                next.last_touch.y = event.y;
            }
        } else if (event.kind == FGO_POINTER_UP || event.kind == FGO_POINTER_RESET) {
            if (event.kind == FGO_POINTER_RESET) ++next.resets;
            if (next.held) {
                next.raw_flags = 4;
                ++next.up_edges;
            }
            next.held = 0;
        } else {
            return FGO_INVALID;
        }
    }

    fgo_input_snapshot feed = {0};
    feed.sequence = sequence + 1;
    feed.buttons = current.buttons;
    if (next.held) {
        feed.touch_count = 1;
        feed.touches[0] = next.last_touch;
    }
    status = fgo_input_feed(s->input, &feed);
    if (status != FGO_OK) return status;
    /* Keep the actual accepted InputService snapshot as the source of held
       position/identity; the retained old contact is used only for release. */
    fgo_input_snapshot accepted;
    status = fgo_input_poll(s->input, &accepted);
    if (status != FGO_OK) return status;
    if (accepted.touch_count == 1) next.last_touch = accepted.touches[0];
    next.sequence = accepted.sequence;
    next.last_frame = frame;
    next.frame_ready = 1;
    ++next.frames;
    *s = next;
    return FGO_OK;
}

static void put32(uint8_t *out, uint32_t value) {
    for (unsigned i = 0; i < 4; ++i) out[i] = (uint8_t)(value >> (i * 8));
}

static uint32_t client_pixel(uint16_t normalized, uint32_t dimension) {
    return ((uint32_t)normalized * (dimension - 1) + 32767) / 65535;
}

fgo_status fgo_portable_input_raw(fgo_portable_input *s, void *caller_owned, uint32_t bytes) {
    if (!state_valid(s) || !caller_owned || bytes < FGO_PORTABLE_INPUT_RAW_BYTES)
        return FGO_INVALID;
    if (s->error != FGO_OK) return s->error;
    if (!s->frame_ready) return FGO_UNAVAILABLE;
    fgo_input_snapshot actual;
    fgo_status status = fgo_input_poll(s->input, &actual);
    if (status != FGO_OK) return status;
    if (actual.sequence != s->sequence || actual.touch_count > 1 ||
        (actual.touch_count == 1 && actual.touches[0].id != 1) ||
        (s->held != (actual.touch_count == 1)))
        return FGO_UNAVAILABLE;

    uint8_t entry[16] = {0};
    uint8_t count = s->raw_flags ? 1 : 0;
    if (count) {
        const fgo_touch *touch = s->held ? &actual.touches[0] : &s->last_touch;
        put32(entry, s->raw_flags);
        put32(entry + 4, touch->id);
        put32(entry + 8, client_pixel(touch->x, s->width));
        put32(entry + 12, client_pixel(touch->y, s->height));
    }
    uint8_t *out = caller_owned;
    out[0xa8] = count;
    memcpy(out + 0xac, entry, sizeof entry);
    ++s->raw_calls;
    return FGO_OK;
}

static void set_put(uint8_t *record, uint32_t set_offset, uint32_t button) {
    record[set_offset + (button >> 3)] |= (uint8_t)(1u << (button & 7));
}

fgo_status fgo_portable_input_gameplay(const fgo_game_input_frame *frame, void *caller_owned, uint32_t bytes) {
    static const uint8_t button_of[FGO_ACTION_COUNT] = {
        [FGO_ACTION_ATTACK] = FGO_ORIGINAL_BUTTON_ATTACK, [FGO_ACTION_DASH] = FGO_ORIGINAL_BUTTON_SPEED_UP,
        [FGO_ACTION_TARGET] = FGO_ORIGINAL_BUTTON_TARGET, [FGO_ACTION_NOBLE_PHANTASM] = FGO_ORIGINAL_BUTTON_NP,
        [FGO_ACTION_CAMERA] = FGO_ORIGINAL_BUTTON_CAMERA };
    const uint32_t known = (1u << FGO_ACTION_COUNT) - 1;
    if (!frame || !caller_owned || bytes < FGO_PORTABLE_INPUT_RAW_BYTES ||
        ((frame->held | frame->pressed | frame->released) & ~known) ||
        (frame->pressed & ~frame->held) || (frame->released & frame->held) ||
        !(frame->move_x >= -1.0f && frame->move_x <= 1.0f) || !(frame->move_y >= -1.0f && frame->move_y <= 1.0f))
        return FGO_INVALID;
    uint8_t sets[FGO_ORIGINAL_RECORD_SETS_BYTES] = {0};
    for (uint32_t action = 0; action < FGO_ACTION_COUNT; ++action) {
        const uint32_t bit = 1u << action;
        if (frame->pressed & bit) set_put(sets, 0x00, button_of[action]);
        if (frame->released & bit) set_put(sets, 0x18, button_of[action]);
        if (frame->held & bit) set_put(sets, 0x30, button_of[action]);
    }
    /* Round to nearest; a deflection too small for one thousandth is no deflection. */
    const float scaled_x = frame->move_x * (float)(FGO_ORIGINAL_LEVER_FULL * FGO_ORIGINAL_LEVER_RIGHT_SIGN);
    const float scaled_y = frame->move_y * (float)(FGO_ORIGINAL_LEVER_FULL * FGO_ORIGINAL_LEVER_FORWARD_SIGN);
    const int32_t lever_x = (int32_t)(scaled_x < 0.0f ? scaled_x - 0.5f : scaled_x + 0.5f);
    const int32_t lever_y = (int32_t)(scaled_y < 0.0f ? scaled_y - 0.5f : scaled_y + 0.5f);
    uint8_t *out = caller_owned;
    memcpy(out, sets, sizeof sets);
    put32(out + FGO_ORIGINAL_RECORD_LEVER_OFFSET, (uint32_t)lever_x);
    put32(out + FGO_ORIGINAL_RECORD_LEVER_OFFSET + 4, (uint32_t)lever_y);
    return FGO_OK;
}
