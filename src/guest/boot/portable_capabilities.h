#ifndef FGO_PORTABLE_CAPABILITIES_H
#define FGO_PORTABLE_CAPABILITIES_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { FGO_CAPABILITY_RECORD_BYTES = 12 };
enum {
    FGO_FREE_PLAY_FOLLOW = 0,
    FGO_FREE_PLAY_FORCED_OFF = 1,
    FGO_FREE_PLAY_FORCED_ON = 2
};
enum {
    FGO_PORTABLE_CAPABILITIES_VERSION = 1,
    FGO_PORTABLE_CAPABILITIES_PROFILE = 3
};

/* Title record produced by 0x245f20, copied by the original caller to Manager
   +0x50..+0x5b. These are configuration selections, never service results. */
typedef struct {
    uint8_t lan_install_server;        /* +0: bool */
    uint8_t usb_io_enable;             /* +1: bool */
    uint8_t aime_enable;               /* +2: bool */
    uint8_t aime_high_baudrate;         /* +3: bool */
    uint8_t emoney_enable;             /* +4: bool */
    uint8_t aimepay_enable;            /* +5: bool */
    uint8_t allnet_accounting_enable;  /* +6: bool */
    uint8_t lan_install_enable;        /* +7: bool */
    uint8_t net_delivery_enable;       /* +8: bool */
    uint8_t free_play_override;        /* +9: FGO_FREE_PLAY_* */
    uint8_t coin_to_credit_override;   /* +10: 0 follow, 1..3 */
    uint8_t location_router_directly;  /* +11: bool; 1 means deny */
} fgo_capability_record;

typedef struct { uint8_t lan_install_server; } fgo_title_settings;

/* Profile/version identity only. This PC product has no cabinet capability
   enable options; protected capabilities cannot be configured or re-enabled. */
typedef struct { uint32_t version, profile; } fgo_portable_capabilities;

fgo_status fgo_capability_record_validate(const fgo_capability_record *);
/* Original title policy: server is the sole stored input. Pure value output. */
fgo_status fgo_title_capability_record(const fgo_title_settings *, fgo_capability_record *out);
/* Restricts a validated source record, preserving ordinary fields 0,9,10,11
   exactly and clearing all fields 1..8. Source/out aliasing is supported.
   Invalid arguments leave output untouched. No guest ownership or writes. */
fgo_status fgo_portable_capability_record(const fgo_capability_record *title,
                                         const fgo_portable_capabilities *,
                                         fgo_capability_record *out);

#ifdef __cplusplus
}
#endif
#endif
