#ifndef FGO_DEVICE_SERVICE_H
#define FGO_DEVICE_SERVICE_H
#include "devices.h"
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_DEVICE_SERVICE_VERSION=1, FGO_VIRTUAL_TOUCH=0, FGO_VIRTUAL_LED,
       FGO_VIRTUAL_NFC, FGO_VIRTUAL_RFID, FGO_VIRTUAL_PRINTER, FGO_VIRTUAL_DEVICE_COUNT };
enum { FGO_DEVICE_TOUCH_MASK=1u<<FGO_VIRTUAL_TOUCH, FGO_DEVICE_LED_MASK=1u<<FGO_VIRTUAL_LED,
       FGO_DEVICE_NFC_MASK=1u<<FGO_VIRTUAL_NFC, FGO_DEVICE_RFID_MASK=1u<<FGO_VIRTUAL_RFID,
       FGO_DEVICE_PRINTER_MASK=1u<<FGO_VIRTUAL_PRINTER, FGO_DEVICE_ALL_MASK=31 };
enum { FGO_DEVICE_STOPPED=0, FGO_DEVICE_PENDING=1, FGO_DEVICE_READY=2,
       FGO_DEVICE_ERROR=3, FGO_DEVICE_ABSENT=4 };
typedef struct fgo_device_service fgo_device_service;
/* Owned virtual devices, not recovered firmware/guest request ABIs. Runtime
   input/deck handles are borrowed and must outlive this caller-serialized
   service. Reader presence and logical deck contents are distinct; there is
   no card credential, authentication, identity/profile or network API here.
   Callbacks are synchronous OWNED outputs: unavailable consumes nothing;
   do not retain a borrowed image/pointer or start unjoined asynchronous work. */
typedef struct {
    uint32_t interface_version,device_mask,touch_width,touch_height;
    uint64_t led_mask;
    fgo_input *input; fgo_deck *deck;
    fgo_indicator_fn set_owned_leds;
    fgo_printer_fn print_owned_image;
    void *output_user;
} fgo_device_service_desc;
typedef struct {
    uint32_t device,state,width,height;
    fgo_status status;
    uint64_t leds,led_mask;
    uint32_t reader_present;
} fgo_device_status;
typedef struct {
    uint32_t reader_present,card_present;
    fgo_deck_snapshot deck; /* RFID owned logical deck only; NFC stays zero. */
} fgo_device_reader_snapshot;
typedef struct { uint64_t begins,polls,led_updates,printed_jobs,errors; } fgo_device_service_stats;
fgo_status fgo_device_service_create(const fgo_device_service_desc *,fgo_device_service **);
/* Begin performs no forced success: state becomes PENDING; poll checks the
   actual configured virtual object/P1 snapshot before making it READY. */
fgo_status fgo_device_service_begin(fgo_device_service *,uint32_t device);
fgo_status fgo_device_service_poll(fgo_device_service *,uint32_t device);
fgo_status fgo_device_service_status(fgo_device_service *,uint32_t device,fgo_device_status *);
fgo_status fgo_device_service_read_touch(fgo_device_service *,fgo_input_snapshot *);
fgo_status fgo_device_service_set_leds(fgo_device_service *,uint64_t);
fgo_status fgo_device_service_read_reader(fgo_device_service *,uint32_t device,fgo_device_reader_snapshot *);
/* Configured virtual printer presence can be ready without an output callback;
   print itself is unavailable then. This opens no physical printer/spooler. */
fgo_status fgo_device_service_print(fgo_device_service *,const fgo_image *);
fgo_status fgo_device_service_stats_get(fgo_device_service *,fgo_device_service_stats *);
fgo_status fgo_device_service_stop(fgo_device_service *);
fgo_status fgo_device_service_destroy(fgo_device_service *);
#ifdef __cplusplus
}
#endif
#endif
