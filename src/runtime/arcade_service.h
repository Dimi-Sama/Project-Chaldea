#ifndef FGO_ARCADE_SERVICE_H
#define FGO_ARCADE_SERVICE_H
#include "portable.h"
#include "network_state.h"
#ifdef __cplusplus
extern "C" {
#endif

/* C01, standalone route. The cabinet service the game addresses through its
   service library, as an owned in-process interface:

       game guest -> fgo_arcade_service (this interface) -> local backend -> fgo_arcade_storage

   Nothing here names a guest address or a block layout: that belongs to the
   guest binding (src/guest/boot/arcade_blocks.h). No process, socket, named
   kernel object, database or remote endpoint stands behind a service.

   Subsystems carry a class. FGO_ARCADE_CLASS_PROTECTED subsystems (network
   authentication, accounting, electronic payment, machine identity) are never
   answered as successful by an owned backend: a request to one of them stays
   unserved and the snapshot reports it unavailable. */
enum { FGO_ARCADE_SERVICE_VERSION=1,FGO_ARCADE_INFO_BYTES=1024,FGO_ARCADE_KEY_BYTES=64,FGO_ARCADE_BACKUP_RECORDS=64 };
enum {
    FGO_ARCADE_PROCESS=0,FGO_ARCADE_ERROR,FGO_ARCADE_BACKUP,FGO_ARCADE_BOARD_IO,FGO_ARCADE_NETWORK,
    FGO_ARCADE_USB_DEVICE,FGO_ARCADE_USB_IO,FGO_ARCADE_CREDIT,FGO_ARCADE_SEQUENCE,FGO_ARCADE_AIME,
    FGO_ARCADE_ALLNET_ACCOUNTING,FGO_ARCADE_ABAAS_LOG,FGO_ARCADE_EMONEY,FGO_ARCADE_AIME_PAY,
    FGO_ARCADE_JVS,FGO_ARCADE_CAN,FGO_ARCADE_APM,FGO_ARCADE_SUBSYSTEM_COUNT
};
enum {
    FGO_ARCADE_CLASS_LOCAL_DEVICE=1,   /* cabinet board, switches, lamps, readers as devices */
    FGO_ARCADE_CLASS_CONFIGURATION=2,  /* values the cabinet is set up with */
    FGO_ARCADE_CLASS_LOCAL_SESSION=3,  /* process, sequence, error, bookkeeping records */
    FGO_ARCADE_CLASS_NETWORK_SERVICE=4,/* ordinary network state and game service traffic */
    FGO_ARCADE_CLASS_PROTECTED=5       /* authentication, licensing, payment, identity */
};
/* Process tasks the game issues (numbers are the game's own). */
/* EXIT: the game announces its own end and names what should run next. */
enum { FGO_ARCADE_PROCESS_TASK_EXIT=0,FGO_ARCADE_PROCESS_TASK_REGISTER_GAME=3 };
/* Reached ErrorCtrl::set: ordinary diagnostic notification, exactly two
   little-endian u16 values (number1..65535, subNumber0..999). Acceptance never
   changes a network/auth outcome. */
enum { FGO_ARCADE_ERROR_TASK_SET=1 };
/* Backup tasks: the game declares its persistent records (bookkeeping, settings), then asks
   for changed records to be made durable. Record bytes are opaque to the service. */
enum { FGO_ARCADE_BACKUP_TASK_SETUP=0,FGO_ARCADE_BACKUP_TASK_WRITE=1 };

/* LAN installation role of the cabinet service: ordinary set-up, no network identity.
   The game names the role in the start parameters it generates for its service
   (lan_install.enable / lan_install.server); the service then reports the role and the
   number of installation servers it sees. server_count follows the reference service:
   pending (-1) while nothing is known, 1 for a server (itself), and for a client 1 once
   a server is found or 0 once the search has run out. An owned backend has no LAN: as
   a client it never finds a server. exit_needed belongs to an update a client received,
   which an owned backend never has. */
enum { FGO_ARCADE_LAN_NONE=0,FGO_ARCADE_LAN_CLIENT=1,FGO_ARCADE_LAN_SERVER=2 };
enum { FGO_ARCADE_LAN_COUNT_PENDING=-1,FGO_ARCADE_LAN_SEARCH_SECONDS=420,FGO_ARCADE_START_PARAMETER_BYTES=65536 };
typedef struct { uint32_t configured,role,exit_needed; int32_t server_count; } fgo_arcade_lan_install;

typedef struct fgo_arcade_service fgo_arcade_service;

/* Ordinary startup credit settings. Explicit operator/project configuration,
   not money, payment, accounting, free credits or hardware readiness. This
   version covers ONLY fields proven necessary for this title's startup exit;
   multiplier/cost/counter schemas and daemon absent-config defaults are not
   supplied by this API. Version0 means unconfigured (other fields must be0).
   Caller-supplied values are copied into the service before any guest read. */
enum { FGO_CREDIT_CONFIGURATION_VERSION=1 };
typedef struct {
    uint32_t version,coin_to_credit,free_play;
    /* Credits one game unit costs (gameCosts[0], read by CreditCtrl::getGameCost 0x10525e0): 0 = not supplied, else 1..9.
       Published only by the local credit unit (fgo_arcade_machine.credit_unit). The title's GP window offers
       (credits of an option) x 300 GP and its options are 1, 3 and 5 units (tables 0x1984210, 0x13b13c0). */
    uint32_t game_cost;
} fgo_credit_configuration;
fgo_status fgo_credit_configuration_validate(const fgo_credit_configuration *);

/* Portable persistence: named blobs. Keys are owned ASCII names of at most
   FGO_ARCADE_KEY_BYTES-1 characters from [a-z0-9._-]. A missing key reads as
   FGO_UNAVAILABLE. Implementations exist per host; the default is memory. */
typedef struct {
    void *user;
    fgo_status (*read)(void *user,const char *key,void *out,uint64_t capacity,uint64_t *bytes);
    fgo_status (*write)(void *user,const char *key,const void *data,uint64_t bytes);
} fgo_arcade_storage;

typedef struct {
    uint32_t ready;                 /* the service finished its own start-up */
    uint64_t boot_clock;            /* nonzero; constant for the life of the service */
    uint32_t player_count;          /* configuration */
    char language[16];              /* configuration; may be empty */
    char game_id[8];                /* the title's own identifier */
    uint32_t display_count;
    struct { uint32_t width,height; } display[2];
    /* Protected: a local backend reports both as 0 and supplies no identity
       string, authorisation result or service location derived from one. */
    uint32_t machine_identity_available,network_authentication_available;
    uint32_t backup_alive;          /* records were declared and the storage accepts them */
    fgo_network_state network; /* typed honest local config: mode, title route, LAN interface of the virtual segment */
    fgo_arcade_lan_install lan_install;
    fgo_credit_configuration credit_configuration; /* immutable explicit settings; no counters */
    /* Local play session (opt-in, PORTABLE): the service answers the game's own play begin / end for each local player and
       publishes the per-player playing flag. Ordinary session bookkeeping: no accounting handle, no Aime or payment result. */
    uint32_t play_session; uint8_t playing[4];
    /* Local credit unit in operator free play (opt-in, PORTABLE; needs credit_configuration.free_play == 1). The cabinet's
       credit unit is reported available and its "pay game cost" request (credit task 2) is acknowledged: in free play the
       game's own client library never requires a credit (CreditCtrl::isGameCostEnough, 0x1052670), so nothing is owed and
       nothing is taken. There is no coin, credit counter, bookkeeping or accounting behind it; with free play off the
       request stays unserved. */
    uint32_t credit_unit;
} fgo_arcade_machine;

typedef struct {
    uint32_t subsystem,task;
    const uint8_t *info;            /* request parameter bytes, borrowed for the call */
    uint32_t info_bytes;
} fgo_arcade_request;
typedef struct { uint32_t succeeded; } fgo_arcade_reply;
typedef struct {
    uint64_t requests_served,requests_unserved,requests_protected_refused;
    uint32_t game_process_registered,game_process_id,game_exit_announced,game_exit_next;
    uint64_t storage_reads,storage_writes;
    uint32_t backup_records,backup_records_restored;
    uint64_t errors_recorded;
    uint32_t last_error_number,last_error_sub_number; /* each is a decoded u16 */
    uint32_t start_parameters_accepted,start_parameters_rejected;
    uint64_t play_begins,play_ends,play_refused;
    uint64_t free_play_admissions,free_play_refused; /* credit task 2 in free play: acknowledged / malformed */
} fgo_arcade_service_stats;

typedef struct {
    uint32_t interface_version;
    void *user;
    fgo_status (*machine)(void *user,fgo_arcade_machine *out);
    /* FGO_OK: handled, reply filled. FGO_UNAVAILABLE: this backend has no
       implementation; the caller leaves the request unacknowledged. A protected
       subsystem always returns FGO_UNAVAILABLE. */
    fgo_status (*request)(void *user,const fgo_arcade_request *request,fgo_arcade_reply *reply);
    fgo_status (*stats)(void *user,fgo_arcade_service_stats *out);
    /* Persistent records declared by the last successful backup set-up. read returns
       FGO_UNAVAILABLE for a record that was never written (the game then starts it empty). */
    fgo_status (*backup_layout)(void *user,uint32_t *count,uint32_t sizes[FGO_ARCADE_BACKUP_RECORDS]);
    fgo_status (*backup_read)(void *user,uint32_t index,void *out,uint32_t bytes);
    fgo_status (*backup_write)(void *user,uint32_t index,const void *data,uint32_t bytes);
    fgo_status (*destroy)(void *user);
    /* Optional. The start parameters the game generated for its service, as JSON text.
       FGO_UNAVAILABLE: this backend takes none. */
    fgo_status (*start_parameters)(void *user,const char *json,uint64_t bytes);
} fgo_arcade_service_api;

/* Class and owned name of a subsystem; 0 / NULL when out of range. */
uint32_t fgo_arcade_subsystem_class(uint32_t subsystem);
const char *fgo_arcade_subsystem_name(uint32_t subsystem);

/* A service is an api table bound to its state. The table is copied. */
fgo_status fgo_arcade_service_create(const fgo_arcade_service_api *api,fgo_arcade_service **out);
fgo_status fgo_arcade_service_destroy(fgo_arcade_service *);
fgo_status fgo_arcade_service_machine(fgo_arcade_service *,fgo_arcade_machine *out);
fgo_status fgo_arcade_service_request(fgo_arcade_service *,const fgo_arcade_request *,fgo_arcade_reply *);
fgo_status fgo_arcade_service_stats_get(fgo_arcade_service *,fgo_arcade_service_stats *out);
fgo_status fgo_arcade_service_backup_layout(fgo_arcade_service *,uint32_t *count,uint32_t sizes[FGO_ARCADE_BACKUP_RECORDS]);
fgo_status fgo_arcade_service_backup_read(fgo_arcade_service *,uint32_t index,void *out,uint32_t bytes);
fgo_status fgo_arcade_service_backup_write(fgo_arcade_service *,uint32_t index,const void *data,uint32_t bytes);
/* Hands the service the start parameters the game wrote for it. Only ordinary keys are
   read (lan_install.enable, lan_install.server); every other key is ignored, and no key of
   a protected section changes anything. Malformed text is FGO_INVALID and changes nothing. */
fgo_status fgo_arcade_service_start_parameters(fgo_arcade_service *,const char *json,uint64_t bytes);

/* The local standalone backend: deterministic, in-process, no I/O other than
   the storage it is given. boot_clock must be nonzero. game_id and language
   are copied. storage may be all-NULL: memory storage is used. */
typedef struct {
    uint32_t interface_version;
    uint64_t boot_clock;
    uint32_t player_count;
    const char *language,*game_id;
    uint32_t display_width,display_height;
    fgo_arcade_storage storage;
    /* Optional monotonic clock for the client's server search. Without one the search
       never runs out and a client's server count stays pending. */
    uint64_t (*monotonic_ns)(void *user); void *clock_user;
    /* Optional (version 0: offline, no interface). The cabinet's ordinary network set-up;
       see network_state.h. Never an authentication or reachability statement. */
    fgo_network_state_desc network;
    fgo_credit_configuration credit_configuration;
    uint32_t local_play_session; /* 1: serve the sequence tasks play begin (1) and play end (3) locally */
    uint32_t local_free_play;    /* 1: the credit unit of fgo_arcade_machine.credit_unit; FGO_INVALID unless free_play is configured */
} fgo_arcade_local_desc;
fgo_status fgo_arcade_local_create(const fgo_arcade_local_desc *,fgo_arcade_service **out);

#ifdef __cplusplus
}
#endif
#endif
