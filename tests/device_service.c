/* Owned virtual device/P1 snapshots only. No guest firmware or credentials. */
#include "device_service.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if(!(x)){fprintf(stderr,"device service line%d: %s\n",__LINE__,#x);goto failed;}++checks; } while(0)
typedef struct { fgo_device_service *service; fgo_status result; uint64_t leds; uint32_t printed,reentry_blocked; } output;
static fgo_status led(void *user,uint64_t value) {
    output *o=user;
    fgo_device_status status;
    if(fgo_device_service_stop(o->service)==FGO_INVALID&&fgo_device_service_destroy(o->service)==FGO_INVALID&&
       fgo_device_service_status(o->service,FGO_VIRTUAL_LED,&status)==FGO_INVALID)++o->reentry_blocked;
    if(o->result)return o->result;o->leds=value;return FGO_OK;
}
static fgo_status print(void *user,const fgo_image *image) {
    output *o=user;if(o->result)return o->result;
    if(image->width!=1||image->height!=1||image->byte_count!=4||image->rgba[0]!=0x21)return FGO_INVALID;
    ++o->printed;return FGO_OK;
}
int main(void) {
    unsigned checks=0;int result=1;fgo_input *input=NULL;fgo_deck *deck=NULL;fgo_device_service *service=NULL;
    CHECK(fgo_input_create(&input)==FGO_OK);CHECK(fgo_deck_create(&deck)==FGO_OK);
    fgo_device_service_desc desc={1,FGO_DEVICE_ALL_MASK,1920,1080,0xff,input,deck,NULL,NULL,NULL};
    fgo_device_service_desc wrong=desc;wrong.device_mask=32;
    CHECK(fgo_device_service_create(&wrong,&service)==FGO_INVALID&&!service);
    wrong=desc;wrong.touch_width=0;CHECK(fgo_device_service_create(&wrong,&service)==FGO_INVALID);
    wrong=desc;wrong.input=NULL;CHECK(fgo_device_service_create(&wrong,&service)==FGO_INVALID);
    wrong=desc;wrong.deck=NULL;CHECK(fgo_device_service_create(&wrong,&service)==FGO_INVALID);
    wrong=desc;wrong.led_mask=0;CHECK(fgo_device_service_create(&wrong,&service)==FGO_INVALID);
    CHECK(fgo_device_service_create(&desc,&service)==FGO_OK);
    fgo_device_status state={0};
    CHECK(fgo_device_service_status(service,FGO_VIRTUAL_TOUCH,&state)==FGO_OK&&state.state==FGO_DEVICE_STOPPED&&state.width==1920&&state.height==1080);
    CHECK(fgo_device_service_poll(service,FGO_VIRTUAL_TOUCH)==FGO_UNAVAILABLE);
    CHECK(fgo_device_service_begin(service,FGO_VIRTUAL_TOUCH)==FGO_OK);
    CHECK(fgo_device_service_status(service,FGO_VIRTUAL_TOUCH,&state)==FGO_OK&&state.state==FGO_DEVICE_PENDING);
    CHECK(fgo_device_service_poll(service,FGO_VIRTUAL_TOUCH)==FGO_UNAVAILABLE);
    CHECK(fgo_device_service_begin(service,FGO_VIRTUAL_RFID)==FGO_OK);
    CHECK(fgo_device_service_poll(service,FGO_VIRTUAL_RFID)==FGO_OK);
    CHECK(fgo_device_service_status(service,FGO_VIRTUAL_RFID,&state)==FGO_OK&&state.state==FGO_DEVICE_READY);
    fgo_device_reader_snapshot not_selected={0};
    CHECK(fgo_device_service_read_reader(service,FGO_VIRTUAL_RFID,&not_selected)==FGO_UNAVAILABLE);
    CHECK(fgo_device_service_begin(service,FGO_VIRTUAL_NFC)==FGO_OK&&fgo_device_service_poll(service,FGO_VIRTUAL_NFC)==FGO_OK);
    CHECK(fgo_device_service_read_reader(service,FGO_VIRTUAL_NFC,&not_selected)==FGO_OK&&not_selected.reader_present&&!not_selected.card_present);
    fgo_input_snapshot initial={0};fgo_deck_snapshot empty={0};
    CHECK(fgo_input_feed(input,&initial)==FGO_OK);CHECK(fgo_deck_publish(deck,&empty)==FGO_OK);
    for(uint32_t i=0;i<FGO_VIRTUAL_DEVICE_COUNT;++i){
        CHECK(fgo_device_service_begin(service,i)==FGO_OK);
        CHECK(fgo_device_service_poll(service,i)==FGO_OK);
        CHECK(fgo_device_service_status(service,i,&state)==FGO_OK&&state.state==FGO_DEVICE_READY&&state.status==FGO_OK);
    }
    fgo_device_reader_snapshot reader;
    CHECK(fgo_device_service_read_reader(service,FGO_VIRTUAL_RFID,&reader)==FGO_OK&&reader.reader_present&&!reader.card_present&&!reader.deck.card_count);
    CHECK(fgo_device_service_read_reader(service,FGO_VIRTUAL_NFC,&reader)==FGO_OK&&reader.reader_present&&!reader.card_present&&!reader.deck.card_count);
    fgo_deck_snapshot cards={0};cards.sequence=1;cards.card_count=2;cards.logical_ids[0]=41;cards.logical_ids[1]=43;
    CHECK(fgo_deck_publish(deck,&cards)==FGO_OK);
    CHECK(fgo_device_service_read_reader(service,FGO_VIRTUAL_RFID,&reader)==FGO_OK&&reader.reader_present&&reader.card_present&&reader.deck.card_count==2&&reader.deck.logical_ids[1]==43);
    CHECK(fgo_device_service_read_reader(service,FGO_VIRTUAL_NFC,&reader)==FGO_OK&&reader.reader_present&&!reader.card_present&&!reader.deck.card_count&&!reader.deck.sequence);
    fgo_input_snapshot touched={0};touched.sequence=1;touched.touch_count=1;touched.touches[0]=(fgo_touch){7,1,100,60000};
    CHECK(fgo_input_feed(input,&touched)==FGO_OK);fgo_input_snapshot observed={0};
    CHECK(fgo_device_service_read_touch(service,&observed)==FGO_OK&&observed.sequence==1&&observed.touch_count==1&&observed.touches[0].x==100&&observed.touches[0].y==60000);
    CHECK(fgo_device_service_set_leds(service,0x81)==FGO_OK);
    CHECK(fgo_device_service_status(service,FGO_VIRTUAL_LED,&state)==FGO_OK&&state.leds==0x81&&state.led_mask==0xff);
    CHECK(fgo_device_service_set_leds(service,0x100)==FGO_UNAVAILABLE);
    CHECK(fgo_device_service_status(service,FGO_VIRTUAL_LED,&state)==FGO_OK&&state.leds==0x81);
    const uint8_t rgba[4]={0x21,0x22,0x23,0xff};fgo_image image={1,1,rgba,4};
    CHECK(fgo_device_service_print(service,&image)==FGO_UNAVAILABLE); /* presence is not a print claim */
    CHECK(fgo_device_service_begin(service,99)==FGO_INVALID);
    CHECK(fgo_device_service_poll(service,99)==FGO_INVALID);
    CHECK(fgo_device_service_read_reader(service,FGO_VIRTUAL_TOUCH,&reader)==FGO_INVALID);
    CHECK(fgo_device_service_stop(service)==FGO_OK);
    CHECK(fgo_device_service_read_touch(service,&observed)==FGO_UNAVAILABLE);
    CHECK(fgo_device_service_set_leds(service,0)==FGO_UNAVAILABLE);
    CHECK(fgo_device_service_destroy(service)==FGO_OK);service=NULL;
    desc=(fgo_device_service_desc){1,FGO_DEVICE_NFC_MASK,0,0,0,NULL,NULL,NULL,NULL,NULL};
    CHECK(fgo_device_service_create(&desc,&service)==FGO_OK&&fgo_device_service_begin(service,FGO_VIRTUAL_NFC)==FGO_OK&&fgo_device_service_poll(service,FGO_VIRTUAL_NFC)==FGO_OK);
    CHECK(fgo_device_service_read_reader(service,FGO_VIRTUAL_NFC,&reader)==FGO_OK&&reader.reader_present&&!reader.card_present);
    CHECK(fgo_device_service_destroy(service)==FGO_OK);service=NULL;
    /* Absent device never borrows a missing handle or reports readiness. */
    desc=(fgo_device_service_desc){1,FGO_DEVICE_LED_MASK,0,0,3,NULL,NULL,NULL,NULL,NULL};
    CHECK(fgo_device_service_create(&desc,&service)==FGO_OK);
    CHECK(fgo_device_service_begin(service,FGO_VIRTUAL_TOUCH)==FGO_UNAVAILABLE);
    CHECK(fgo_device_service_status(service,FGO_VIRTUAL_TOUCH,&state)==FGO_OK&&state.state==FGO_DEVICE_ABSENT&&!state.width&&!state.height);
    CHECK(fgo_device_service_status(service,FGO_VIRTUAL_RFID,&state)==FGO_OK&&state.state==FGO_DEVICE_ABSENT&&!state.reader_present);
    CHECK(fgo_device_service_destroy(service)==FGO_OK);service=NULL;
    output out={0};desc=(fgo_device_service_desc){1,FGO_DEVICE_LED_MASK|FGO_DEVICE_PRINTER_MASK,0,0,3,NULL,NULL,led,print,&out};
    CHECK(fgo_device_service_create(&desc,&service)==FGO_OK);out.service=service;
    CHECK(fgo_device_service_begin(service,FGO_VIRTUAL_LED)==FGO_OK&&fgo_device_service_poll(service,FGO_VIRTUAL_LED)==FGO_OK);
    CHECK(fgo_device_service_begin(service,FGO_VIRTUAL_PRINTER)==FGO_OK&&fgo_device_service_poll(service,FGO_VIRTUAL_PRINTER)==FGO_OK);
    out.result=FGO_UNAVAILABLE;CHECK(fgo_device_service_set_leds(service,3)==FGO_UNAVAILABLE&&!out.leds);
    CHECK(fgo_device_service_status(service,FGO_VIRTUAL_LED,&state)==FGO_OK&&state.state==FGO_DEVICE_READY&&!state.leds);
    out.result=FGO_OK;CHECK(fgo_device_service_set_leds(service,3)==FGO_OK&&out.leds==3&&out.reentry_blocked==2);
    CHECK(fgo_device_service_print(service,&image)==FGO_OK&&out.printed==1);
    fgo_image invalid=image;invalid.byte_count=3;CHECK(fgo_device_service_print(service,&invalid)==FGO_INVALID&&out.printed==1);
    out.result=FGO_IO_ERROR;CHECK(fgo_device_service_set_leds(service,1)==FGO_IO_ERROR&&out.leds==3);
    CHECK(fgo_device_service_status(service,FGO_VIRTUAL_LED,&state)==FGO_OK&&state.state==FGO_DEVICE_ERROR&&state.status==FGO_IO_ERROR&&state.leds==3);
    CHECK(fgo_device_service_begin(service,FGO_VIRTUAL_LED)==FGO_IO_ERROR);
    CHECK(fgo_device_service_poll(service,FGO_VIRTUAL_LED)==FGO_IO_ERROR);
    CHECK(fgo_device_service_print(service,&image)==FGO_IO_ERROR&&out.printed==1);
    fgo_device_service_stats stats={0};CHECK(fgo_device_service_stats_get(service,&stats)==FGO_OK&&stats.led_updates==1&&stats.printed_jobs==1&&stats.errors==2);
    CHECK(fgo_device_service_stop(service)==FGO_OK);out.result=FGO_OK;
    CHECK(fgo_device_service_begin(service,FGO_VIRTUAL_LED)==FGO_OK&&fgo_device_service_poll(service,FGO_VIRTUAL_LED)==FGO_OK);
    CHECK(fgo_device_service_destroy(service)==FGO_OK);service=NULL;
    fgo_input_destroy(input);input=NULL;fgo_deck_destroy(deck);deck=NULL;result=0;
    printf("PASS: %u checks; owned virtual device pending/readiness, P1 touch/deck snapshots, NFC no-card separation, LED state, optional print/error and absent device lifecycle\n",checks);
failed:
    if(service)fgo_device_service_destroy(service);if(input)fgo_input_destroy(input);if(deck)fgo_deck_destroy(deck);return result;
}
