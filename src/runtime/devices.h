#ifndef FGO_RUNTIME_DEVICES_H
#define FGO_RUNTIME_DEVICES_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Owned logical schemas, not recovered game/cabinet ABIs. No authentication,
   payment, keychip, transport, physical device or proprietary card semantics. */
enum { FGO_INPUT_MAX_TOUCHES = 4, FGO_DECK_MAX_CARDS = 30,
       FGO_CHANNEL_CAPACITY = 16, FGO_MESSAGE_MAX_PAYLOAD = 256,
       FGO_MESSAGE_VERSION = 1 };
enum { FGO_BUTTON_START = 1u << 0, FGO_BUTTON_SERVICE = 1u << 1,
       FGO_BUTTON_TEST = 1u << 2, FGO_BUTTON_UP = 1u << 3,
       FGO_BUTTON_DOWN = 1u << 4, FGO_BUTTON_LEFT = 1u << 5,
       FGO_BUTTON_RIGHT = 1u << 6, FGO_BUTTON_CONFIRM = 1u << 7,
       FGO_BUTTON_ORDINARY_MASK = 255u };
typedef struct {
    uint32_t id, active;
    /* Normalized closed interval [0,65535], independent of pixel dimensions. */
    uint16_t x, y;
} fgo_touch;
typedef struct {
    uint64_t sequence, buttons;
    uint32_t touch_count;
    fgo_touch touches[FGO_INPUT_MAX_TOUCHES];
} fgo_input_snapshot;
typedef struct fgo_input fgo_input;
fgo_status fgo_input_create(fgo_input **out);
/* Counted touches must be active, have unique IDs, and all unused entries zero.
   After the first feed, sequence must strictly increase (no wrap/replay). */
fgo_status fgo_input_feed(fgo_input *input, const fgo_input_snapshot *snapshot);
fgo_status fgo_input_poll(const fgo_input *input, fgo_input_snapshot *out);
void fgo_input_destroy(fgo_input *input);

typedef struct {
    uint64_t sequence;
    uint32_t card_count;
    /* Owned identifiers only; zero is reserved, duplicates are permitted.
       Unused entries must be zero. This is not Scooby's 44-byte wire record. */
    uint32_t logical_ids[FGO_DECK_MAX_CARDS];
} fgo_deck_snapshot;
typedef struct fgo_deck fgo_deck;
fgo_status fgo_deck_create(fgo_deck **out);
fgo_status fgo_deck_publish(fgo_deck *deck, const fgo_deck_snapshot *snapshot);
fgo_status fgo_deck_read(const fgo_deck *deck, fgo_deck_snapshot *out);
void fgo_deck_destroy(fgo_deck *deck);

/* Optional callbacks are supplied by the owner. The runtime calls no physical
   printer, spooler, network endpoint or OS cabinet API. */
typedef fgo_status (*fgo_indicator_fn)(void *user, uint64_t indicators);
typedef fgo_status (*fgo_printer_fn)(void *user, const fgo_image *image);
typedef struct {
    uint64_t indicator_mask;
    fgo_indicator_fn set_indicators;
    fgo_printer_fn print_owned_image;
    void *user;
} fgo_cabinet_config;
typedef struct fgo_cabinet fgo_cabinet;
fgo_status fgo_cabinet_create(const fgo_cabinet_config *config, fgo_cabinet **out);
fgo_status fgo_cabinet_set_indicators(fgo_cabinet *cabinet, uint64_t indicators);
fgo_status fgo_cabinet_print(fgo_cabinet *cabinet, const fgo_image *owned_image);
void fgo_cabinet_destroy(fgo_cabinet *cabinet);

enum { FGO_MESSAGE_INPUT = 1, FGO_MESSAGE_DECK = 2,
       FGO_MESSAGE_INDICATORS = 3, FGO_MESSAGE_PING = 4 };
typedef struct {
    uint32_t version, type, payload_size;
    uint64_t sequence;
    uint8_t payload[FGO_MESSAGE_MAX_PAYLOAD];
} fgo_message;
typedef struct fgo_channel fgo_channel;
fgo_status fgo_channel_create(fgo_channel **out);
/* In-process bounded copied messages, not a wire ABI or named shared memory.
   Exactly one producer calls send; exactly one consumer calls receive.
   Send input must remain stable until return. Receive output is consumer-owned.
   Empty/full returns FGO_UNAVAILABLE immediately; receive leaves out unchanged.
   Creation/destruction require no concurrent users. Atomic implementation does
   not promise lock-free execution on every C11 platform. Sequence is caller
   metadata: channel preserves ordering, but imposes no sequence policy.
   All OTHER objects above require caller-serialized access. */
fgo_status fgo_channel_send(fgo_channel *channel, const fgo_message *message);
fgo_status fgo_channel_receive(fgo_channel *channel, fgo_message *out);
void fgo_channel_destroy(fgo_channel *channel);
#ifdef __cplusplus
}
#endif
#endif
