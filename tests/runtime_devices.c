#include "devices.h"
#include <stdio.h>
#include <stdatomic.h>
#include <string.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif
#define EXPECT(test) do { if (!(test)) { fprintf(stderr, "failed line %d: %s\n", __LINE__, #test); return 1; } } while (0)

static int input_checks(void) {
    fgo_input *input = NULL;
    fgo_input_snapshot received, untouched, snapshot = {0};
    memset(&received, 0xa5, sizeof(received)); untouched = received;
    EXPECT(fgo_input_create(&input) == FGO_OK);
    EXPECT(fgo_input_poll(input, &received) == FGO_UNAVAILABLE);
    EXPECT(memcmp(&received, &untouched, sizeof(received)) == 0);
    snapshot.sequence = 9;
    snapshot.buttons = FGO_BUTTON_START | FGO_BUTTON_CONFIRM;
    snapshot.touch_count = 4;
    for (uint32_t i = 0; i < 4; ++i)
        snapshot.touches[i] = (fgo_touch){i, 1, (uint16_t)(i ? 65535 : 0), (uint16_t)(i * 100)};
    EXPECT(fgo_input_feed(input, &snapshot) == FGO_OK);
    EXPECT(fgo_input_poll(input, &received) == FGO_OK);
    EXPECT(received.sequence == 9 && received.touch_count == 4 && received.touches[3].x == 65535);
    snapshot.sequence = 10; snapshot.touches[3].id = 2;
    EXPECT(fgo_input_feed(input, &snapshot) == FGO_INVALID); /* duplicate */
    snapshot.touches[3].id = 3; snapshot.touches[0].active = 2;
    EXPECT(fgo_input_feed(input, &snapshot) == FGO_INVALID);
    snapshot.touches[0].active = 1; snapshot.touch_count = 5;
    EXPECT(fgo_input_feed(input, &snapshot) == FGO_INVALID);
    snapshot.touch_count = 4; snapshot.buttons = UINT64_C(1) << 63;
    EXPECT(fgo_input_feed(input, &snapshot) == FGO_INVALID); /* excluded/unknown bit */
    snapshot.buttons = 0; snapshot.sequence = 9;
    EXPECT(fgo_input_feed(input, &snapshot) == FGO_INVALID); /* replay */
    EXPECT(fgo_input_poll(input, &received) == FGO_OK && received.sequence == 9 && received.buttons == (FGO_BUTTON_START | FGO_BUTTON_CONFIRM));
    snapshot = (fgo_input_snapshot){0}; snapshot.sequence = 10;
    snapshot.touches[3].x = 1;
    EXPECT(fgo_input_feed(input, &snapshot) == FGO_INVALID); /* uncounted touch */
    snapshot.touches[3].x = 0;
    EXPECT(fgo_input_feed(input, &snapshot) == FGO_OK);
    EXPECT(fgo_input_poll(input, &received) == FGO_OK && received.touch_count == 0 && received.buttons == 0);
    EXPECT(fgo_input_feed(NULL, &snapshot) == FGO_INVALID);
    EXPECT(fgo_input_feed(input, NULL) == FGO_INVALID);
    EXPECT(fgo_input_poll(input, NULL) == FGO_INVALID);
    fgo_input_destroy(input); fgo_input_destroy(NULL);
    return 0;
}
static int deck_checks(void) {
    fgo_deck *deck = NULL;
    fgo_deck_snapshot received, untouched, snapshot = {0};
    memset(&received, 0xa5, sizeof(received)); untouched = received;
    EXPECT(fgo_deck_create(&deck) == FGO_OK);
    EXPECT(fgo_deck_read(deck, &received) == FGO_UNAVAILABLE);
    EXPECT(memcmp(&received, &untouched, sizeof(received)) == 0);
    snapshot.sequence = 1; snapshot.card_count = 30;
    for (uint32_t i = 0; i < 30; ++i) snapshot.logical_ids[i] = 100 + i;
    EXPECT(fgo_deck_publish(deck, &snapshot) == FGO_OK);
    snapshot.logical_ids[0] = 999; /* publish copies caller storage */
    EXPECT(fgo_deck_read(deck, &received) == FGO_OK && received.logical_ids[0] == 100 && received.logical_ids[29] == 129);
    snapshot.sequence = 2; snapshot.card_count = 31;
    EXPECT(fgo_deck_publish(deck, &snapshot) == FGO_INVALID);
    snapshot.card_count = 30; snapshot.logical_ids[29] = 0;
    EXPECT(fgo_deck_publish(deck, &snapshot) == FGO_INVALID);
    snapshot.logical_ids[29] = 129; snapshot.sequence = 1;
    EXPECT(fgo_deck_publish(deck, &snapshot) == FGO_INVALID);
    EXPECT(fgo_deck_read(deck, &received) == FGO_OK && received.sequence == 1 && received.logical_ids[0] == 100);
    snapshot = (fgo_deck_snapshot){0}; snapshot.sequence = 2;
    snapshot.logical_ids[29] = 42;
    EXPECT(fgo_deck_publish(deck, &snapshot) == FGO_INVALID); /* uncounted ID */
    snapshot.logical_ids[29] = 0;
    EXPECT(fgo_deck_publish(deck, &snapshot) == FGO_OK);
    EXPECT(fgo_deck_read(deck, &received) == FGO_OK && received.card_count == 0 && received.logical_ids[29] == 0);
    EXPECT(fgo_deck_publish(NULL, &snapshot) == FGO_INVALID);
    EXPECT(fgo_deck_publish(deck, NULL) == FGO_INVALID);
    EXPECT(fgo_deck_read(deck, NULL) == FGO_INVALID);
    fgo_deck_destroy(deck); fgo_deck_destroy(NULL);
    return 0;
}
typedef struct { uint32_t calls; uint64_t indicators; fgo_status status; } cabinet_fixture;
static fgo_status indicator(void *user, uint64_t bits) {
    cabinet_fixture *fixture = user;
    fixture->calls++; fixture->indicators = bits;
    return fixture->status;
}
static fgo_status printer(void *user, const fgo_image *image) {
    cabinet_fixture *fixture = user;
    fixture->calls++;
    return image->rgba[0] == 42 ? fixture->status : FGO_INVALID;
}
static int cabinet_checks(void) {
    fgo_cabinet *cabinet = NULL;
    fgo_cabinet_config config = {0};
    uint8_t pixel[4] = {42, 0, 0, 255};
    fgo_image image = {1, 1, pixel, 4};
    EXPECT(fgo_cabinet_create(&config, &cabinet) == FGO_OK);
    EXPECT(fgo_cabinet_set_indicators(cabinet, 0) == FGO_UNAVAILABLE);
    EXPECT(fgo_cabinet_print(cabinet, &image) == FGO_UNAVAILABLE);
    fgo_cabinet_destroy(cabinet);
    cabinet_fixture fixture = {0};
    config = (fgo_cabinet_config){3, indicator, printer, &fixture};
    EXPECT(fgo_cabinet_create(&config, &cabinet) == FGO_OK);
    EXPECT(fgo_cabinet_set_indicators(cabinet, 4) == FGO_UNAVAILABLE && fixture.calls == 0);
    EXPECT(fgo_cabinet_set_indicators(cabinet, 3) == FGO_OK && fixture.calls == 1 && fixture.indicators == 3);
    image.byte_count = 3;
    EXPECT(fgo_cabinet_print(cabinet, &image) == FGO_INVALID && fixture.calls == 1);
    image.byte_count = 4;
    EXPECT(fgo_cabinet_print(cabinet, &image) == FGO_OK && fixture.calls == 2);
    fixture.status = FGO_IO_ERROR;
    EXPECT(fgo_cabinet_print(cabinet, &image) == FGO_IO_ERROR);
    EXPECT(fgo_cabinet_set_indicators(cabinet, 1) == FGO_IO_ERROR);
    EXPECT(fgo_cabinet_print(NULL, &image) == FGO_INVALID);
    fgo_cabinet_destroy(cabinet); fgo_cabinet_destroy(NULL);
    return 0;
}
static int channel_checks(void) {
    fgo_channel *channel = NULL;
    fgo_message sent = {0}, received, untouched;
    memset(&received, 0xa5, sizeof(received)); untouched = received;
    EXPECT(fgo_channel_create(&channel) == FGO_OK);
    EXPECT(fgo_channel_receive(channel, &received) == FGO_UNAVAILABLE);
    EXPECT(memcmp(&received, &untouched, sizeof(received)) == 0);
    sent.version = FGO_MESSAGE_VERSION; sent.type = FGO_MESSAGE_PING;
    sent.payload_size = 256;
    for (uint32_t round = 0; round < 100; ++round) {
        for (uint32_t i = 0; i < 16; ++i) {
            sent.sequence = (uint64_t)round * 16 + i;
            memset(sent.payload, (int)(i + 1), sizeof(sent.payload));
            EXPECT(fgo_channel_send(channel, &sent) == FGO_OK);
        }
        EXPECT(fgo_channel_send(channel, &sent) == FGO_UNAVAILABLE);
        sent.payload_size = 257;
        EXPECT(fgo_channel_send(channel, &sent) == FGO_INVALID);
        sent.payload_size = 256;
        memset(sent.payload, 0, sizeof(sent.payload)); /* queue copies its source */
        for (uint32_t i = 0; i < 16; ++i) {
            EXPECT(fgo_channel_receive(channel, &received) == FGO_OK);
            EXPECT(received.sequence == (uint64_t)round * 16 + i && received.payload_size == 256);
            for (uint32_t j = 0; j < 256; ++j) EXPECT(received.payload[j] == i + 1);
        }
        untouched = received;
        EXPECT(fgo_channel_receive(channel, &received) == FGO_UNAVAILABLE);
        EXPECT(memcmp(&received, &untouched, sizeof(received)) == 0);
    }
    sent.version = 99;
    EXPECT(fgo_channel_send(channel, &sent) == FGO_INVALID);
    sent.version = 1; sent.type = 0;
    EXPECT(fgo_channel_send(channel, &sent) == FGO_INVALID);
    sent.type = 5;
    EXPECT(fgo_channel_send(channel, &sent) == FGO_INVALID);
    sent.type = FGO_MESSAGE_INPUT; sent.payload_size = 1; sent.payload[0] = 7;
    EXPECT(fgo_channel_send(channel, &sent) == FGO_OK);
    EXPECT(fgo_channel_receive(channel, &received) == FGO_OK && received.payload[0] == 7 && received.payload[255] == 0);
    EXPECT(fgo_channel_send(channel, NULL) == FGO_INVALID);
    EXPECT(fgo_channel_receive(channel, NULL) == FGO_INVALID);
    fgo_channel_destroy(channel); fgo_channel_destroy(NULL);
    return 0;
}

typedef struct { fgo_channel *channel; atomic_uint stop, failed; } thread_fixture;
static void run_producer(thread_fixture *fixture) {
    fgo_message message = {0};
    message.version = FGO_MESSAGE_VERSION; message.type = FGO_MESSAGE_PING;
    message.payload_size = 256;
    for (uint32_t i = 0; i < 20000 && !atomic_load(&fixture->stop); ++i) {
        message.sequence = i;
        for (uint32_t j = 0; j < 256; ++j) message.payload[j] = (uint8_t)(i + j);
        fgo_status status;
        do { status = fgo_channel_send(fixture->channel, &message); }
        while (status == FGO_UNAVAILABLE && !atomic_load(&fixture->stop));
        if (status != FGO_OK && !atomic_load(&fixture->stop)) { atomic_store(&fixture->failed, 1); break; }
    }
}
#if defined(_WIN32)
static DWORD WINAPI producer(void *user) { run_producer(user); return 0; }
#else
static void *producer(void *user) { run_producer(user); return NULL; }
#endif
static int concurrent_channel_checks(void) {
    thread_fixture fixture = {0};
    atomic_init(&fixture.stop, 0); atomic_init(&fixture.failed, 0);
    EXPECT(fgo_channel_create(&fixture.channel) == FGO_OK);
#if defined(_WIN32)
    HANDLE thread = CreateThread(NULL, 0, producer, &fixture, 0, NULL);
    EXPECT(thread != NULL);
#else
    pthread_t thread;
    EXPECT(pthread_create(&thread, NULL, producer, &fixture) == 0);
#endif
    uint32_t failed = 0;
    for (uint32_t i = 0; i < 20000 && !failed; ++i) {
        fgo_message received;
        fgo_status status;
        do { status = fgo_channel_receive(fixture.channel, &received); }
        while (status == FGO_UNAVAILABLE && !atomic_load(&fixture.failed));
        if (status != FGO_OK || received.sequence != i || received.payload_size != 256) { failed = 1; break; }
        for (uint32_t j = 0; j < 256; ++j)
            if (received.payload[j] != (uint8_t)(i + j)) { failed = 1; break; }
    }
    atomic_store(&fixture.stop, 1);
#if defined(_WIN32)
    EXPECT(WaitForSingleObject(thread, 20000) == WAIT_OBJECT_0);
    CloseHandle(thread);
#else
    EXPECT(pthread_join(thread, NULL) == 0);
#endif
    EXPECT(!failed && !atomic_load(&fixture.failed));
    fgo_channel_destroy(fixture.channel);
    return 0;
}
int main(void) {
    EXPECT(input_checks() == 0);
    EXPECT(deck_checks() == 0);
    EXPECT(cabinet_checks() == 0);
    EXPECT(channel_checks() == 0);
    EXPECT(concurrent_channel_checks() == 0);
    puts("owned logical device and SPSC channel checks passed");
    return 0;
}
