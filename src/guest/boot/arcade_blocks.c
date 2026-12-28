#include "arcade_blocks.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Section offsets: the arguments of the controller constructors in the
   library's core constructor (guest RVA 0x1041cc0). request_at / response_at
   are offsets inside the section, set only where the request executer of
   that controller was read: request = {u32 task number, u32 task, info},
   response = {u32 task number, u8 succeeded}. verified == 0: observed only. */
typedef struct { uint32_t subsystem,request_section,state_section,verified,request_at,response_at,info_bytes; } section;
static const section SECTIONS[]={
    {FGO_ARCADE_BACKUP,0x0,0x268,1,0,0,0x210},{FGO_ARCADE_USB_IO,0x218,0x370,0,0,0,0},{FGO_ARCADE_JVS,0xb78,0xb48,0,0,0,0},
    {FGO_ARCADE_SEQUENCE,0xbb8,0x58,0,0,0,0},{FGO_ARCADE_AIME,0xbf0,0x1968,0,0,0,0},{FGO_ARCADE_CREDIT,0xc40,0x3120,0,0,0,0},
    {FGO_ARCADE_EMONEY,0xc84,0x3200,0,0,0,0},{FGO_ARCADE_AIME_PAY,0xcc0,0x4a10,0,0,0,0},{FGO_ARCADE_ALLNET_ACCOUNTING,0xd00,0x0,0,0,0,0},
    {FGO_ARCADE_ABAAS_LOG,0xe10,0x52c8,0,0,0,0},{FGO_ARCADE_USB_DEVICE,0x161c,0x5d1c,0,0,0,0},{FGO_ARCADE_CAN,0x1628,0x5468,0,0,0,0},
    {FGO_ARCADE_NETWORK,0x1808,0x4e68,0,0,0,0},{FGO_ARCADE_BOARD_IO,0x1810,0x5d14,0,0,0,0},
    {FGO_ARCADE_PROCESS,0x1818,0x4e50,1,0,0,0x20},{FGO_ARCADE_ERROR,0x1848,0x6ad0,1,0,0,4},{FGO_ARCADE_APM,0x1854,0xa440,0,0,0,0}};
enum { SECTION_COUNT=sizeof SECTIONS/sizeof SECTIONS[0] };
/* State sections without a controller: read through plain accessors. */
enum {
    STATE_PROCESS_READY=0x4e50+0x8,STATE_PROCESS_BOOT_CLOCK=0x4e50+0x10,REQUEST_PROCESS_BOOT_CLOCK=0x1818+0x28,
    STATE_COMMON_PLAYER_COUNT=0xa44c,STATE_COMMON_LANGUAGE=0xa450,STATE_COMMON_LANGUAGE_CHARS=16,
    STATE_SYSTEM=0xa470,STATE_SYSTEM_GAME_ID=STATE_SYSTEM+0x7c,STATE_SYSTEM_GAME_ID_CHARS=5,
    STATE_SYSTEM_RESOLUTIONS=STATE_SYSTEM+0x88,STATE_BACKUP_ALIVE=0x268+0x19a,
    /* LAN installation: plain accessor 0x1041780; serializer 0x105e370 names the four fields;
       the reference service writes exactly these (LanInstallController clear/updateServerData). */
    STATE_LAN_CLIENT=0x6108,STATE_LAN_SERVER=0x6109,STATE_LAN_EXIT_NEEDED=0x610a,STATE_LAN_SERVER_COUNT=0x610c,
    /* Network section 0x4e68, plain accessors only: property 0x1086010 (+0xc; fields read by
       0x103b110 valid, 0x103b140 dhcpEnabled, 0x103b170.. the five addresses, 4 bytes each in
       address order, as serializer 0x1067e40 prints them) and lanAvailable 0x1085f00 (+0x458).
       locationLanAvailable (+0x459) and wanAvailable (+0x45a) are never set: the segment has
       no route out of the process. The controller's request/response part stays unverified. */
    STATE_NETWORK=0x4e68,STATE_NETWORK_VALID=STATE_NETWORK+0xc,STATE_NETWORK_DHCP=STATE_NETWORK+0xd,
    STATE_NETWORK_ADDRESS=STATE_NETWORK+0x10,STATE_NETWORK_MASK=STATE_NETWORK+0x14,STATE_NETWORK_GATEWAY=STATE_NETWORK+0x18,
    STATE_NETWORK_PRIMARY_DNS=STATE_NETWORK+0x1c,STATE_NETWORK_SECONDARY_DNS=STATE_NETWORK+0x20,STATE_NETWORK_LAN_AVAILABLE=STATE_NETWORK+0x458
};

struct fgo_arcade_binding {
    fgo_arcade_service *service;
    fgo_arcade_note_fn note; void *note_user;
    fgo_arcade_binding_stats stats;
    uint8_t seen[FGO_ARCADE_REQUEST_BLOCK_BYTES];
    uint32_t reported[SECTION_COUNT];   /* task number already reported as unserved */
};
static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v,p,4); return v; }
static void wr32(uint8_t *p,uint32_t v) { memcpy(p,&v,4); }
static void wr64(uint8_t *p,uint64_t v) { memcpy(p,&v,8); }
static uint32_t section_end(uint32_t index) { return index+1<SECTION_COUNT?SECTIONS[index+1].request_section:FGO_ARCADE_REQUEST_BLOCK_BYTES; }
static void note(fgo_arcade_binding *b,const char *text) { if(b->note) b->note(b->note_user,text); }
/* Narrow owned ASCII into the block's UTF-16LE field, always terminated. */
static void put_wide(uint8_t *field,uint32_t chars,const char *text) {
    uint32_t i=0;
    for(;i+1<chars&&text[i];i++) { field[2*i]=(uint8_t)text[i]; field[2*i+1]=0; }
    for(;i<chars;i++) { field[2*i]=0; field[2*i+1]=0; }
}

fgo_status fgo_arcade_binding_create(fgo_arcade_service *service,fgo_arcade_note_fn note_fn,void *note_user,fgo_arcade_binding **out) {
    if(!service||!out) return FGO_INVALID;
    fgo_arcade_binding *b=calloc(1,sizeof *b);
    if(!b) return FGO_UNAVAILABLE;
    b->service=service; b->note=note_fn; b->note_user=note_user; *out=b; return FGO_OK;
}
fgo_status fgo_arcade_binding_destroy(fgo_arcade_binding *b) { if(!b) return FGO_INVALID; free(b); return FGO_OK; }
fgo_status fgo_arcade_binding_stats_get(const fgo_arcade_binding *b,fgo_arcade_binding_stats *out) {
    if(!b||!out) return FGO_INVALID;
    *out=b->stats; return FGO_OK;
}

static void unserved(fgo_arcade_binding *b,uint32_t index,uint32_t task_number,uint32_t task,int protected_class,const uint8_t *bytes,uint32_t count) {
    const section *sec=&SECTIONS[index];
    if(b->reported[index]==task_number+1) return;
    b->reported[index]=task_number+1;
    if(protected_class) b->stats.requests_protected++; else b->stats.requests_unserved++;
    if(!b->stats.first_unserved_set&&!protected_class) {
        b->stats.first_unserved_set=1; b->stats.first_unserved_subsystem=sec->subsystem;
        b->stats.first_unserved_task=task; b->stats.first_unserved_exchange=b->stats.exchanges;
    }
    char text[400]; int n=snprintf(text,sizeof text,"%s request left unacknowledged: subsystem %s, task number %u, task %u, exchange %llu, bytes ",
        protected_class?"protected":"unserved",fgo_arcade_subsystem_name(sec->subsystem),task_number,task,(unsigned long long)b->stats.exchanges);
    for(uint32_t i=0;i<count&&i<48&&n+3<(int)sizeof text;i++) n+=snprintf(text+n,sizeof text-(size_t)n,"%02x",bytes[i]);
    note(b,text);
}

fgo_status fgo_arcade_binding_exchange(fgo_arcade_binding *b,const uint8_t *request,uint8_t *state) {
    if(!b||!request||!state) return FGO_INVALID;
    fgo_arcade_machine machine; memset(&machine,0,sizeof machine);
    fgo_status status=fgo_arcade_service_machine(b->service,&machine);
    if(status) return status;
    if(fgo_credit_configuration_validate(&machine.credit_configuration))return FGO_INVALID;

    /* Service lifecycle and ordinary machine configuration. Identity fields of
       the system section (board and key identifiers, region, model) are left
       as the zero bytes of an absent value: this binding has no source for them. */
    state[STATE_PROCESS_READY]=machine.ready?1:0;
    wr64(state+STATE_PROCESS_BOOT_CLOCK,machine.boot_clock);
    wr32(state+STATE_COMMON_PLAYER_COUNT,machine.player_count);
    state[STATE_BACKUP_ALIVE]=machine.backup_alive?1:0;
    put_wide(state+STATE_COMMON_LANGUAGE,STATE_COMMON_LANGUAGE_CHARS,machine.language);
    put_wide(state+STATE_SYSTEM_GAME_ID,STATE_SYSTEM_GAME_ID_CHARS,machine.game_id);
    for(uint32_t i=0;i<2;i++) {
        wr32(state+STATE_SYSTEM_RESOLUTIONS+8*i,i<machine.display_count?machine.display[i].width:0);
        wr32(state+STATE_SYSTEM_RESOLUTIONS+8*i+4,i<machine.display_count?machine.display[i].height:0);
    }

    /* CreditCtrl configuration at3120+44:1077a50/1052320/240ee0 prove
       freePlay byte+2 and coinToCredit u32+10. Immutable settings are published
       on the same initial exchange that makes the service ready; the original
       guest constructor subsequently copies them. Other config/counter fields
       and credit request acknowledgements remain untouched/unimplemented. */
    if(machine.credit_configuration.version){
        uint8_t *credit=state+0x3120+0x44;
        credit[2]=(uint8_t)machine.credit_configuration.free_play;
        uint32_t value=machine.credit_configuration.coin_to_credit;
        for(uint32_t n=0;n<4;++n)credit[0x10+n]=(uint8_t)(value>>(8*n));
    }
    /* Local credit unit (opt-in): byte 0 of the section is the unit's "available" flag, which the client's cost and player
       accessors test first (0x1052670, 0x1052420). Player credit {credit, remain} at +0x7c stays the zero of "none": no coin
       is supplied. gameCosts[0] at +0x58 is the configured unit cost, when one is configured; the other seven stay zero. */
    if(machine.credit_unit) { state[0x3120]=1; if(machine.credit_configuration.game_cost) wr32(state+0x3120+0x58,machine.credit_configuration.game_cost); }

    /* Until the service has its start parameters it has no role: both role flags stay clear,
       which the library reads as "not known yet". */
    if(machine.lan_install.configured) {
        state[STATE_LAN_CLIENT]=machine.lan_install.role==FGO_ARCADE_LAN_CLIENT;
        state[STATE_LAN_SERVER]=machine.lan_install.role==FGO_ARCADE_LAN_SERVER;
        state[STATE_LAN_EXIT_NEEDED]=machine.lan_install.exit_needed?1:0;
        wr32(state+STATE_LAN_SERVER_COUNT,(uint32_t)machine.lan_install.server_count);
    }

    /* The cabinet's LAN interface, when the set-up has one: ordinary address configuration.
       Without one every field stays the zero of "no address". */
    {
        const fgo_network_state *net=&machine.network; const int lan=net->lan_available!=0;
        static const uint8_t none[4]={0,0,0,0};
        state[STATE_NETWORK_VALID]=lan?1:0; state[STATE_NETWORK_DHCP]=lan&&net->lan_dhcp?1:0;
        memcpy(state+STATE_NETWORK_ADDRESS,lan?net->lan_address:none,4); memcpy(state+STATE_NETWORK_MASK,lan?net->lan_mask:none,4);
        memcpy(state+STATE_NETWORK_GATEWAY,lan?net->lan_gateway:none,4);
        memcpy(state+STATE_NETWORK_PRIMARY_DNS,lan?net->lan_primary_dns:none,4); memcpy(state+STATE_NETWORK_SECONDARY_DNS,lan?net->lan_secondary_dns:none,4);
        state[STATE_NETWORK_LAN_AVAILABLE]=lan?1:0;
    }

    for(uint32_t index=0;index<SECTION_COUNT;index++) {
        const section *sec=&SECTIONS[index];
        const uint32_t lo=sec->request_section,hi=section_end(index);
        const int changed=memcmp(request+lo,b->seen+lo,hi-lo)!=0;
        const int protected_class=fgo_arcade_subsystem_class(sec->subsystem)==FGO_ARCADE_CLASS_PROTECTED;
        /* sequence: layout read from the client library (SequenceCtrl::beginPlay / endPlay, section 0xbb8 = {number, task, 0x30-byte param}). Verified only with the local play session. */
        const int sequence_local=sec->subsystem==FGO_ARCADE_SEQUENCE&&machine.play_session;
        /* credit: layout read from the client library (CreditCtrl constructor 0x1051be0 -> 0x1053380: request executer over the
           request section and state +4; payGameCost 0x10527d0: {number, task 2, 0x38-byte param}) and from the service's own
           accept (request +4 task, +8 player index, +0xc cost index, +0xe count). Verified only with the local credit unit. */
        const int credit_local=sec->subsystem==FGO_ARCADE_CREDIT&&machine.credit_unit;
        if(!sec->verified&&!sequence_local&&!credit_local) {
            /* Layout not read yet: report the change, acknowledge nothing. */
            if(changed) { b->stats.unverified_changes++; b->reported[index]=0; unserved(b,index,rd32(request+lo),rd32(request+lo+4),protected_class,request+lo,hi-lo); }
            continue;
        }
        const uint8_t *req=request+lo+sec->request_at; uint8_t *rsp=state+sec->state_section+(credit_local?4:sec->response_at);
        const uint32_t asked=rd32(req),answered=rd32(rsp);
        if(asked<=answered) continue;               /* nothing pending: the library compares exactly this way */
        const uint32_t info_bytes=sequence_local?0x30:credit_local?0x38:sec->info_bytes;
        fgo_arcade_request typed={sec->subsystem,rd32(req+4),req+8,info_bytes}; fgo_arcade_reply reply={0};
        status=protected_class?FGO_UNAVAILABLE:fgo_arcade_service_request(b->service,&typed,&reply);
        if(status==FGO_OK) {
            /* ErrorData serializer1077c10 and getter1092fe0 prove only its
               initial number/subNumber u16 fields. Publish the recorded
               notification before ack; do not invent message/time/history. */
            if(reply.succeeded&&sec->subsystem==FGO_ARCADE_ERROR&&typed.task==FGO_ARCADE_ERROR_TASK_SET)
                memcpy(state+sec->state_section+8,typed.info,4);
            rsp[4]=reply.succeeded?1:0; wr32(rsp,asked); b->stats.requests_served++;
            char text[160]; snprintf(text,sizeof text,"request served: subsystem %s, task number %u, task %u, succeeded %u, exchange %llu",
                fgo_arcade_subsystem_name(sec->subsystem),asked,typed.task,reply.succeeded?1u:0u,(unsigned long long)b->stats.exchanges);
            note(b,text);
        } else if(status==FGO_UNAVAILABLE) unserved(b,index,asked,typed.task,protected_class,req,8+info_bytes);
        else return status;
    }
    /* Per-player play records of the sequence state (ClientData, stride 0xc from section +0x1b0: playing byte first). The
       accounting handle and Aime id words stay zero. HYPOTHESIS: the client reads them relative to the section start 0x58. */
    if(machine.play_session) { /* after serving: the flag the ack announced is visible in the same exchange */
        if(fgo_arcade_service_machine(b->service,&machine)) return FGO_INVALID;
        for(uint32_t i=0;i<machine.player_count&&i<4;i++) state[0x58+0x1b0+0xc*i]=machine.playing[i]?1:0; }
    memcpy(b->seen,request,sizeof b->seen);
    b->stats.exchanges++;
    return FGO_OK;
}

/* ---- the game's pre-boot settings file ---- */
enum { PREDATA_HEADER=0x10,PREDATA_DATA=0x80,PREDATA_MAGIC=0x17111116,PREDATA_SETTINGS=0x40,PREDATA_STARTUP_MODE=3 };
static uint16_t crc16(const uint8_t *p,uint32_t n) {
    uint16_t c=0xffff;
    for(uint32_t i=0;i<n;i++) { c^=(uint16_t)(p[i]<<8); for(int k=0;k<8;k++) c=(uint16_t)(c&0x8000?(c<<1)^0x1021:c<<1); }
    return c;
}
fgo_status fgo_arcade_predata_encode(const fgo_arcade_predata *settings,uint8_t out[FGO_ARCADE_PREDATA_FILE_BYTES]) {
    if(!settings||!out||settings->startup_mode>FGO_ARCADE_STARTUP_MAIN_UNIT) return FGO_INVALID;
    memset(out,0,FGO_ARCADE_PREDATA_FILE_BYTES);
    uint8_t *data=out+PREDATA_HEADER,*s=data+PREDATA_SETTINGS;
    wr32(data,PREDATA_MAGIC); wr32(data+4,PREDATA_DATA);
    s[5]=1; s[6]=1; s[7]=1;                  /* the game's defaults, 0x2524c0 */
    s[PREDATA_STARTUP_MODE]=settings->startup_mode==FGO_ARCADE_STARTUP_MAIN_UNIT;
    wr32(out,PREDATA_DATA);
    uint16_t c=crc16(data,PREDATA_DATA); out[4]=(uint8_t)c; out[5]=(uint8_t)(c>>8);
    c=crc16(out,14); out[14]=(uint8_t)c; out[15]=(uint8_t)(c>>8);
    return FGO_OK;
}
fgo_status fgo_arcade_predata_decode(const uint8_t *file,uint64_t bytes,fgo_arcade_predata *out) {
    if(!file||!out||bytes!=FGO_ARCADE_PREDATA_FILE_BYTES) return FGO_INVALID;
    const uint8_t *data=file+PREDATA_HEADER;
    if(rd32(file)!=PREDATA_DATA||crc16(file,14)!=(uint16_t)(file[14]|file[15]<<8)||
       crc16(data,PREDATA_DATA)!=(uint16_t)(file[4]|file[5]<<8)||rd32(data)!=PREDATA_MAGIC||rd32(data+4)!=PREDATA_DATA) return FGO_INVALID;
    out->startup_mode=data[PREDATA_SETTINGS+PREDATA_STARTUP_MODE]?FGO_ARCADE_STARTUP_MAIN_UNIT:FGO_ARCADE_STARTUP_SATELLITE;
    return FGO_OK;
}
