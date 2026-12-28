#include "device_service.h"
#include <stdlib.h>
#include <string.h>
struct fgo_device_service {
    fgo_device_service_desc config;
    uint32_t state[FGO_VIRTUAL_DEVICE_COUNT],busy;
    fgo_status status[FGO_VIRTUAL_DEVICE_COUNT];
    uint64_t leds;
    fgo_device_service_stats stats;
};
static int present(fgo_device_service *s,uint32_t id) { return (s->config.device_mask&(1u<<id))!=0; }
static fgo_status ready(fgo_device_service *s,uint32_t id) {
    if(!s||s->busy||id>=FGO_VIRTUAL_DEVICE_COUNT)return FGO_INVALID;
    if(s->state[id]==FGO_DEVICE_ERROR)return s->status[id];
    return s->state[id]==FGO_DEVICE_READY?FGO_OK:FGO_UNAVAILABLE;
}
static fgo_status error(fgo_device_service *s,uint32_t id,fgo_status status) {
    if(status!=FGO_OK&&status!=FGO_UNAVAILABLE){s->state[id]=FGO_DEVICE_ERROR;s->status[id]=status;++s->stats.errors;}
    return status;
}
fgo_status fgo_device_service_create(const fgo_device_service_desc *d,fgo_device_service **out) {
    if(!out)return FGO_INVALID;*out=NULL;
    if(!d||d->interface_version!=FGO_DEVICE_SERVICE_VERSION||(d->device_mask&~FGO_DEVICE_ALL_MASK))return FGO_INVALID;
    if((d->device_mask&FGO_DEVICE_TOUCH_MASK)&&(!d->input||!d->touch_width||!d->touch_height||d->touch_width>65535||d->touch_height>65535))return FGO_INVALID;
    if((d->device_mask&FGO_DEVICE_RFID_MASK)&&!d->deck)return FGO_INVALID;
    if((d->device_mask&FGO_DEVICE_LED_MASK)&&!d->led_mask)return FGO_INVALID;
    fgo_device_service *s=calloc(1,sizeof *s);if(!s)return FGO_UNAVAILABLE;s->config=*d;
    for(uint32_t i=0;i<FGO_VIRTUAL_DEVICE_COUNT;++i){s->state[i]=present(s,i)?FGO_DEVICE_STOPPED:FGO_DEVICE_ABSENT;s->status[i]=FGO_UNAVAILABLE;}
    *out=s;return FGO_OK;
}
fgo_status fgo_device_service_begin(fgo_device_service *s,uint32_t id) {
    if(!s||s->busy||id>=FGO_VIRTUAL_DEVICE_COUNT)return FGO_INVALID;
    if(!present(s,id))return FGO_UNAVAILABLE;
    if(s->state[id]==FGO_DEVICE_ERROR)return s->status[id];
    if(s->state[id]!=FGO_DEVICE_READY){s->state[id]=FGO_DEVICE_PENDING;s->status[id]=FGO_UNAVAILABLE;}
    ++s->stats.begins;return FGO_OK;
}
fgo_status fgo_device_service_poll(fgo_device_service *s,uint32_t id) {
    if(!s||s->busy||id>=FGO_VIRTUAL_DEVICE_COUNT)return FGO_INVALID;++s->stats.polls;
    if(!present(s,id)||s->state[id]==FGO_DEVICE_STOPPED)return FGO_UNAVAILABLE;
    if(s->state[id]==FGO_DEVICE_ERROR)return s->status[id];
    fgo_status status=FGO_OK;
    if(id==FGO_VIRTUAL_TOUCH){fgo_input_snapshot input;status=fgo_input_poll(s->config.input,&input);}
    /* Reader readiness describes the allocated virtual device, independently
       of published deck content. A ready RFID reader may have no deck selected;
       NFC ordinary no-card is independent even of a deck provider. */
    /* LED/optional printer are actual allocated virtual objects, initialized
       from the validated configuration. No physical device/firmware claim. */
    if(status==FGO_OK){s->state[id]=FGO_DEVICE_READY;s->status[id]=FGO_OK;}
    else if(status==FGO_UNAVAILABLE){s->state[id]=FGO_DEVICE_PENDING;s->status[id]=status;}
    else error(s,id,status);
    return status;
}
fgo_status fgo_device_service_status(fgo_device_service *s,uint32_t id,fgo_device_status *out) {
    if(!s||s->busy||id>=FGO_VIRTUAL_DEVICE_COUNT||!out)return FGO_INVALID;
    fgo_device_status value={0};value.device=id;value.state=s->state[id];value.status=s->status[id];
    if(id==FGO_VIRTUAL_TOUCH&&present(s,id)){value.width=s->config.touch_width;value.height=s->config.touch_height;}
    if(id==FGO_VIRTUAL_LED&&present(s,id)){value.leds=s->leds;value.led_mask=s->config.led_mask;}
    if((id==FGO_VIRTUAL_NFC||id==FGO_VIRTUAL_RFID)&&present(s,id))value.reader_present=1;
    *out=value;return FGO_OK;
}
fgo_status fgo_device_service_read_touch(fgo_device_service *s,fgo_input_snapshot *out) {
    if(!out)return FGO_INVALID;fgo_status status=ready(s,FGO_VIRTUAL_TOUCH);if(status)return status;
    return error(s,FGO_VIRTUAL_TOUCH,fgo_input_poll(s->config.input,out));
}
fgo_status fgo_device_service_set_leds(fgo_device_service *s,uint64_t leds) {
    fgo_status status=ready(s,FGO_VIRTUAL_LED);if(status)return status;
    if(leds&~s->config.led_mask)return FGO_UNAVAILABLE;
    if(s->config.set_owned_leds){s->busy=1;status=s->config.set_owned_leds(s->config.output_user,leds);s->busy=0;}
    if(status)return error(s,FGO_VIRTUAL_LED,status);
    s->leds=leds;++s->stats.led_updates;return FGO_OK;
}
fgo_status fgo_device_service_read_reader(fgo_device_service *s,uint32_t id,fgo_device_reader_snapshot *out) {
    if(!out||(id!=FGO_VIRTUAL_NFC&&id!=FGO_VIRTUAL_RFID))return FGO_INVALID;
    fgo_status status=ready(s,id);if(status)return status;
    fgo_device_reader_snapshot value={0};value.reader_present=1;
    if(id==FGO_VIRTUAL_RFID){fgo_deck_snapshot deck={0};status=fgo_deck_read(s->config.deck,&deck);if(status)return error(s,id,status);value.deck=deck;value.card_present=deck.card_count!=0;}
    /* NFC ordinary no-card is distinct even when the owned RFID deck contains
       logical cards. It supplies no credentials or profile identity. */
    *out=value;return FGO_OK;
}
fgo_status fgo_device_service_print(fgo_device_service *s,const fgo_image *image) {
    fgo_status status=ready(s,FGO_VIRTUAL_PRINTER);if(status)return status;
    if(fgo_validate_image(image))return FGO_INVALID;
    if(!s->config.print_owned_image)return FGO_UNAVAILABLE;
    s->busy=1;status=s->config.print_owned_image(s->config.output_user,image);s->busy=0;
    if(status)return error(s,FGO_VIRTUAL_PRINTER,status);
    ++s->stats.printed_jobs;return FGO_OK;
}
fgo_status fgo_device_service_stats_get(fgo_device_service *s,fgo_device_service_stats *out) {
    if(!s||s->busy||!out)return FGO_INVALID;*out=s->stats;return FGO_OK;
}
fgo_status fgo_device_service_stop(fgo_device_service *s) {
    if(!s||s->busy)return FGO_INVALID;
    for(uint32_t i=0;i<FGO_VIRTUAL_DEVICE_COUNT;++i){s->state[i]=present(s,i)?FGO_DEVICE_STOPPED:FGO_DEVICE_ABSENT;s->status[i]=FGO_UNAVAILABLE;}
    return FGO_OK;
}
fgo_status fgo_device_service_destroy(fgo_device_service *s) {
    if(!s||s->busy)return FGO_INVALID;free(s);return FGO_OK;
}
