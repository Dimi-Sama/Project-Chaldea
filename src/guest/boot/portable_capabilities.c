#include "portable_capabilities.h"

_Static_assert(sizeof(fgo_capability_record) == FGO_CAPABILITY_RECORD_BYTES,
               "capability record must have exactly twelve bytes");

fgo_status fgo_capability_record_validate(const fgo_capability_record *r) {
    if (!r || r->lan_install_server > 1 || r->usb_io_enable > 1 ||
        r->aime_enable > 1 || r->aime_high_baudrate > 1 ||
        r->emoney_enable > 1 || r->aimepay_enable > 1 ||
        r->allnet_accounting_enable > 1 || r->lan_install_enable > 1 ||
        r->net_delivery_enable > 1 || r->free_play_override > FGO_FREE_PLAY_FORCED_ON ||
        r->coin_to_credit_override > 3 || r->location_router_directly > 1)
        return FGO_INVALID;
    return FGO_OK;
}

fgo_status fgo_title_capability_record(const fgo_title_settings *settings,
                                      fgo_capability_record *out) {
    if (!settings || !out || settings->lan_install_server > 1)
        return FGO_INVALID;
    const uint8_t server = settings->lan_install_server;
    const fgo_capability_record record = {
        server, 1, 1, 1, 1, 1, 1, 1, server,
        FGO_FREE_PLAY_FORCED_OFF, 0, 1
    };
    *out = record;
    return FGO_OK;
}

fgo_status fgo_portable_capability_record(const fgo_capability_record *title,
                                         const fgo_portable_capabilities *product,
                                         fgo_capability_record *out) {
    if (!product || !out ||
        product->version != FGO_PORTABLE_CAPABILITIES_VERSION ||
        product->profile != FGO_PORTABLE_CAPABILITIES_PROFILE ||
        fgo_capability_record_validate(title) != FGO_OK)
        return FGO_INVALID;

    fgo_capability_record restricted = *title;
    restricted.usb_io_enable = 0;
    restricted.aime_enable = 0;
    restricted.aime_high_baudrate = 0;
    restricted.emoney_enable = 0;
    restricted.aimepay_enable = 0;
    restricted.allnet_accounting_enable = 0;
    restricted.lan_install_enable = 0;
    restricted.net_delivery_enable = 0;
    *out = restricted;
    return FGO_OK;
}
