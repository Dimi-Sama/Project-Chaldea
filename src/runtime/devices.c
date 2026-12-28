#include "devices.h"
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

struct fgo_input { uint32_t present; fgo_input_snapshot snapshot; };
struct fgo_deck { uint32_t present; fgo_deck_snapshot snapshot; };
struct fgo_cabinet { fgo_cabinet_config config; };
struct fgo_channel {
    _Atomic uint32_t head, tail;
    fgo_message slots[FGO_CHANNEL_CAPACITY];
};

fgo_status fgo_input_create(fgo_input **out) {
    if (!out) return FGO_INVALID;
    *out = calloc(1, sizeof(**out));
    return *out ? FGO_OK : FGO_UNAVAILABLE;
}
fgo_status fgo_input_feed(fgo_input *input, const fgo_input_snapshot *snapshot) {
    if (!input || !snapshot || snapshot->touch_count > FGO_INPUT_MAX_TOUCHES ||
        (snapshot->buttons & ~(uint64_t)FGO_BUTTON_ORDINARY_MASK) ||
        (input->present && snapshot->sequence <= input->snapshot.sequence))
        return FGO_INVALID;
    for (uint32_t i = 0; i < FGO_INPUT_MAX_TOUCHES; ++i) {
        const fgo_touch *touch = &snapshot->touches[i];
        if (i < snapshot->touch_count) {
            if (touch->active != 1) return FGO_INVALID;
            for (uint32_t j = 0; j < i; ++j)
                if (snapshot->touches[j].id == touch->id) return FGO_INVALID;
        } else if (touch->id || touch->active || touch->x || touch->y)
            return FGO_INVALID;
    }
    input->snapshot = *snapshot;
    input->present = 1;
    return FGO_OK;
}
fgo_status fgo_input_poll(const fgo_input *input, fgo_input_snapshot *out) {
    if (!input || !out) return FGO_INVALID;
    if (!input->present) return FGO_UNAVAILABLE;
    *out = input->snapshot;
    return FGO_OK;
}
void fgo_input_destroy(fgo_input *input) { free(input); }

fgo_status fgo_deck_create(fgo_deck **out) {
    if (!out) return FGO_INVALID;
    *out = calloc(1, sizeof(**out));
    return *out ? FGO_OK : FGO_UNAVAILABLE;
}
fgo_status fgo_deck_publish(fgo_deck *deck, const fgo_deck_snapshot *snapshot) {
    if (!deck || !snapshot || snapshot->card_count > FGO_DECK_MAX_CARDS ||
        (deck->present && snapshot->sequence <= deck->snapshot.sequence))
        return FGO_INVALID;
    for (uint32_t i = 0; i < FGO_DECK_MAX_CARDS; ++i)
        if ((i < snapshot->card_count && !snapshot->logical_ids[i]) ||
            (i >= snapshot->card_count && snapshot->logical_ids[i]))
            return FGO_INVALID;
    deck->snapshot = *snapshot;
    deck->present = 1;
    return FGO_OK;
}
fgo_status fgo_deck_read(const fgo_deck *deck, fgo_deck_snapshot *out) {
    if (!deck || !out) return FGO_INVALID;
    if (!deck->present) return FGO_UNAVAILABLE;
    *out = deck->snapshot;
    return FGO_OK;
}
void fgo_deck_destroy(fgo_deck *deck) { free(deck); }

fgo_status fgo_cabinet_create(const fgo_cabinet_config *config, fgo_cabinet **out) {
    if (!out) return FGO_INVALID;
    *out = NULL;
    if (!config) return FGO_INVALID;
    fgo_cabinet *cabinet = malloc(sizeof(*cabinet));
    if (!cabinet) return FGO_UNAVAILABLE;
    cabinet->config = *config;
    *out = cabinet;
    return FGO_OK;
}
fgo_status fgo_cabinet_set_indicators(fgo_cabinet *cabinet, uint64_t indicators) {
    if (!cabinet) return FGO_INVALID;
    if (!cabinet->config.set_indicators ||
        (indicators & ~cabinet->config.indicator_mask)) return FGO_UNAVAILABLE;
    return cabinet->config.set_indicators(cabinet->config.user, indicators);
}
fgo_status fgo_cabinet_print(fgo_cabinet *cabinet, const fgo_image *image) {
    if (!cabinet || fgo_validate_image(image) != FGO_OK) return FGO_INVALID;
    if (!cabinet->config.print_owned_image) return FGO_UNAVAILABLE;
    return cabinet->config.print_owned_image(cabinet->config.user, image);
}
void fgo_cabinet_destroy(fgo_cabinet *cabinet) { free(cabinet); }

fgo_status fgo_channel_create(fgo_channel **out) {
    if (!out) return FGO_INVALID;
    *out = calloc(1, sizeof(**out));
    if (!*out) return FGO_UNAVAILABLE;
    atomic_init(&(*out)->head, 0);
    atomic_init(&(*out)->tail, 0);
    return FGO_OK;
}
fgo_status fgo_channel_send(fgo_channel *channel, const fgo_message *message) {
    /* Validate before reserving/writing a slot. */
    if (!channel || !message || message->version != FGO_MESSAGE_VERSION ||
        message->type < FGO_MESSAGE_INPUT || message->type > FGO_MESSAGE_PING ||
        message->payload_size > FGO_MESSAGE_MAX_PAYLOAD) return FGO_INVALID;
    uint32_t head = atomic_load_explicit(&channel->head, memory_order_relaxed);
    uint32_t tail = atomic_load_explicit(&channel->tail, memory_order_acquire);
    if ((uint32_t)(head - tail) >= FGO_CHANNEL_CAPACITY) return FGO_UNAVAILABLE;
    fgo_message *slot = &channel->slots[head % FGO_CHANNEL_CAPACITY];
    memset(slot, 0, sizeof(*slot));
    slot->version = message->version;
    slot->type = message->type;
    slot->payload_size = message->payload_size;
    slot->sequence = message->sequence;
    memcpy(slot->payload, message->payload, message->payload_size);
    /* Release publishes the fully copied slot to the consumer. */
    atomic_store_explicit(&channel->head, head + 1, memory_order_release);
    return FGO_OK;
}
fgo_status fgo_channel_receive(fgo_channel *channel, fgo_message *out) {
    if (!channel || !out) return FGO_INVALID;
    uint32_t tail = atomic_load_explicit(&channel->tail, memory_order_relaxed);
    uint32_t head = atomic_load_explicit(&channel->head, memory_order_acquire);
    if (tail == head) return FGO_UNAVAILABLE;
    *out = channel->slots[tail % FGO_CHANNEL_CAPACITY];
    /* Release only after copying prevents producer overwrite during receive. */
    atomic_store_explicit(&channel->tail, tail + 1, memory_order_release);
    return FGO_OK;
}
void fgo_channel_destroy(fgo_channel *channel) { free(channel); }
