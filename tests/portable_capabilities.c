#include "portable_capabilities.h"
#include <stdio.h>
#include <string.h>

static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { \
    fprintf(stderr, "portable capability check %u line %d: %s\n", checks, __LINE__, #x); \
    return 1; } } while (0)

int main(void) {
    const fgo_portable_capabilities product = {
        FGO_PORTABLE_CAPABILITIES_VERSION, FGO_PORTABLE_CAPABILITIES_PROFILE
    };
    const uint8_t title_bytes[2][12] = {
        {0, 1, 1, 1, 1, 1, 1, 1, 0, 1, 0, 1},
        {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1}
    };
    const uint8_t portable_bytes[2][12] = {
        {0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1},
        {1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1}
    };
    CHECK(sizeof(fgo_capability_record) == 12);
    CHECK(offsetof(fgo_capability_record, lan_install_server) == 0);
    CHECK(offsetof(fgo_capability_record, usb_io_enable) == 1);
    CHECK(offsetof(fgo_capability_record, aime_enable) == 2);
    CHECK(offsetof(fgo_capability_record, aime_high_baudrate) == 3);
    CHECK(offsetof(fgo_capability_record, emoney_enable) == 4);
    CHECK(offsetof(fgo_capability_record, aimepay_enable) == 5);
    CHECK(offsetof(fgo_capability_record, allnet_accounting_enable) == 6);
    CHECK(offsetof(fgo_capability_record, lan_install_enable) == 7);
    CHECK(offsetof(fgo_capability_record, net_delivery_enable) == 8);
    CHECK(offsetof(fgo_capability_record, free_play_override) == 9);
    CHECK(offsetof(fgo_capability_record, coin_to_credit_override) == 10);
    CHECK(offsetof(fgo_capability_record, location_router_directly) == 11);
    /* The product descriptor has only version/profile, with no enable knobs. */
    CHECK(sizeof(fgo_portable_capabilities) == 2 * sizeof(uint32_t));

    fgo_capability_record title, out;
    for (uint8_t server = 0; server < 2; ++server) {
        const fgo_title_settings settings = {server};
        CHECK(fgo_title_capability_record(&settings, &title) == FGO_OK);
        CHECK(!memcmp(&title, title_bytes[server], sizeof title));
        CHECK(fgo_capability_record_validate(&title) == FGO_OK);
        CHECK(fgo_portable_capability_record(&title, &product, &out) == FGO_OK);
        CHECK(!memcmp(&out, portable_bytes[server], sizeof out));
        CHECK(!memcmp(&title, title_bytes[server], sizeof title));
    }

    /* Exhaust every valid ordinary selection and cabinet-bit combination.
       Independence from enabled/disabled source bits proves restriction only. */
    for (uint8_t server = 0; server < 2; ++server)
    for (uint8_t free_play = 0; free_play < 3; ++free_play)
    for (uint8_t coin = 0; coin < 4; ++coin)
    for (uint8_t router = 0; router < 2; ++router)
    for (unsigned mask = 0; mask < 256; ++mask) {
        title = (fgo_capability_record){
            server, (uint8_t)(mask & 1), (uint8_t)((mask >> 1) & 1),
            (uint8_t)((mask >> 2) & 1), (uint8_t)((mask >> 3) & 1),
            (uint8_t)((mask >> 4) & 1), (uint8_t)((mask >> 5) & 1),
            (uint8_t)((mask >> 6) & 1), (uint8_t)((mask >> 7) & 1),
            free_play, coin, router
        };
        const fgo_capability_record before = title;
        CHECK(fgo_capability_record_validate(&title) == FGO_OK);
        CHECK(fgo_portable_capability_record(&title, &product, &out) == FGO_OK);
        CHECK(!memcmp(&title, &before, sizeof title));
        CHECK(out.lan_install_server == server);
        CHECK(out.free_play_override == free_play);
        CHECK(out.coin_to_credit_override == coin);
        CHECK(out.location_router_directly == router);
        CHECK(!out.usb_io_enable && !out.aime_enable && !out.aime_high_baudrate);
        CHECK(!out.emoney_enable && !out.aimepay_enable && !out.allnet_accounting_enable);
        CHECK(!out.lan_install_enable && !out.net_delivery_enable);
        CHECK(fgo_capability_record_validate(&out) == FGO_OK);
        CHECK(fgo_portable_capability_record(&title, &product, &title) == FGO_OK);
        CHECK(!memcmp(&title, &out, sizeof title));
        CHECK(fgo_portable_capability_record(&out, &product, &out) == FGO_OK);
        CHECK(!memcmp(&title, &out, sizeof title));
    }

    memset(&out, 0xa5, sizeof out);
    const fgo_capability_record untouched = out;
    const fgo_title_settings settings = {0};
    CHECK(fgo_title_capability_record(NULL, &out) == FGO_INVALID);
    CHECK(!memcmp(&out, &untouched, sizeof out));
    CHECK(fgo_title_capability_record(&settings, NULL) == FGO_INVALID);
    const fgo_title_settings invalid_settings = {2};
    CHECK(fgo_title_capability_record(&invalid_settings, &out) == FGO_INVALID);
    CHECK(!memcmp(&out, &untouched, sizeof out));
    CHECK(fgo_title_capability_record(&settings, &title) == FGO_OK);
    CHECK(fgo_capability_record_validate(NULL) == FGO_INVALID);
    CHECK(fgo_portable_capability_record(NULL, &product, &out) == FGO_INVALID);
    CHECK(!memcmp(&out, &untouched, sizeof out));
    CHECK(fgo_portable_capability_record(&title, NULL, &out) == FGO_INVALID);
    CHECK(!memcmp(&out, &untouched, sizeof out));
    CHECK(fgo_portable_capability_record(&title, &product, NULL) == FGO_INVALID);

    const fgo_portable_capabilities invalid_products[] = {
        {0, 3}, {2, 3}, {UINT32_MAX, 3}, {1, 0}, {1, 1}, {1, 2}, {1, 4}, {1, UINT32_MAX}
    };
    for (unsigned i = 0; i < sizeof invalid_products / sizeof invalid_products[0]; ++i) {
        const fgo_capability_record source_before = title;
        CHECK(fgo_portable_capability_record(&title, &invalid_products[i], &out) == FGO_INVALID);
        CHECK(!memcmp(&out, &untouched, sizeof out));
        CHECK(!memcmp(&title, &source_before, sizeof title));
    }

    /* Exercise malformed ranges in every field, including disabled capabilities.
       Validation precedes clearing, so the provider cannot hide corrupt input. */
    for (unsigned field = 0; field < 12; ++field) {
        const uint8_t first_invalid = (field == 9) ? 3 : (field == 10) ? 4 : 2;
        for (unsigned value = first_invalid; value <= UINT8_MAX; ++value) {
            fgo_capability_record invalid = title;
            ((uint8_t *)&invalid)[field] = (uint8_t)value;
            const fgo_capability_record invalid_before = invalid;
            CHECK(fgo_capability_record_validate(&invalid) == FGO_INVALID);
            CHECK(fgo_portable_capability_record(&invalid, &product, &out) == FGO_INVALID);
            CHECK(!memcmp(&out, &untouched, sizeof out));
            CHECK(fgo_portable_capability_record(&invalid, &product, &invalid) == FGO_INVALID);
            CHECK(!memcmp(&invalid, &invalid_before, sizeof invalid));
        }
    }
    printf("PASS portable capabilities: %u checks; exact title layout, restriction only, ordinary passthrough, profile isolation\n", checks);
    return 0;
}
