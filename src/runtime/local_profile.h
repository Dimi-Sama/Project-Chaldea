#ifndef FGO_LOCAL_PROFILE_H
#define FGO_LOCAL_PROFILE_H
#include "arcade_service.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Local ProfileService (portable, host side, no guest address, no OS API).

       local identity (persisted)  ->  virtual card reader  ->  the game's own card-read flow

   WHAT IT IS. The standalone product has no physical card and no card reader. The game, though,
   addresses a reader through the unit contract of its own `AimeUnit` class (the image's
   `app_am_aime_detail::AimeUnit`): a small state
   machine that is started, polls for a card, and ends with a card record. This module is a
   host-side implementation of that contract for ONE locally owned profile. The guest binding
   (src/guest/boot/executor/whole_boot.cpp) forwards the unit's virtual methods here.

   WHAT IT IS NOT. The profile identity is a LOCAL namespace: a random 31-bit number and a 10-byte
   code that carries the same number in packed decimal behind a fixed zero prefix. It is not, and
   is never derived from, an Aime access code, an Aime ID, a keychip or machine identifier, an
   account token or any value from a network service. Nothing here authenticates, registers or
   bills anything, and a reply is never produced for a request to a protected subsystem. The
   `segaIdRegistered` / `segaIdAuthKey` / related-ID parts of the original card record are always
   empty. The record only lets the original controller observe "a player is present".

   Persistence uses fgo_arcade_storage (already the portable seam of the cabinet service): one
   fixed key, one small versioned and checksummed blob. A missing key creates the profile; a
   present but damaged blob is FGO_INVALID and is never overwritten. */

enum {
    FGO_LOCAL_PROFILE_VERSION = 1,
    FGO_LOCAL_CODE_BYTES = 10,     /* the width of the game's access-code field */
    FGO_LOCAL_OFFLINE_ID_BYTES = 17,
    FGO_LOCAL_PROFILE_BLOB_BYTES = 32
};
#define FGO_LOCAL_PROFILE_KEY "profile.local"

typedef struct { uint32_t profile_id; uint8_t code[FGO_LOCAL_CODE_BYTES]; } fgo_local_identity;

typedef struct fgo_local_profile fgo_local_profile;
typedef struct {
    uint32_t interface_version;       /* FGO_LOCAL_PROFILE_VERSION */
    fgo_arcade_storage storage;       /* borrowed for the call of open only */
    uint64_t (*entropy)(void *user);  /* called once, only when a profile has to be created */
    void *entropy_user;
} fgo_local_profile_desc;

/* Opens the stored profile or creates it. FGO_UNAVAILABLE: no entropy source for a first creation.
   FGO_INVALID: the stored blob is damaged, from another version or not for this namespace. */
fgo_status fgo_local_profile_open(const fgo_local_profile_desc *, fgo_local_profile **);
fgo_status fgo_local_profile_identity(const fgo_local_profile *, fgo_local_identity *out);
fgo_status fgo_local_profile_close(fgo_local_profile *);
/* Pure helpers, exposed for tests and for the binding's checks. */
void fgo_local_identity_from_id(uint32_t profile_id, fgo_local_identity *out);
int fgo_local_identity_valid(const fgo_local_identity *);

/* ---- Virtual card reader: the AimeUnit unit contract ---- */
enum {
    FGO_READER_INIT = 1,        /* unit info not yet read (the original's state 1) */
    FGO_READER_IDLE = 2,        /* connected, not polling; a finished read also ends here */
    FGO_READER_POLLING = 3,     /* waiting for a card */
    FGO_READER_CONFIRM = 4,     /* a confirmation prompt is pending (never entered locally) */
    FGO_READER_CANCELLING = 5
};
/* sub-state of a finished read: 0 none yet, 1 finished, 2 confirm pending, 3 confirmed, 4 declined */
typedef struct {
    uint8_t valid;       /* offline id present: always 0 here (no physical card) */
    uint8_t mobile;      /* always 0 */
    uint8_t offline_id[FGO_LOCAL_OFFLINE_ID_BYTES];
    uint8_t access_code[FGO_LOCAL_CODE_BYTES];
    uint32_t aime_id;    /* the LOCAL profile id; 0xffffffff = none */
    uint8_t sega_id_registered; /* always 0 */
} fgo_local_card;

typedef struct {
    uint32_t interface_version;
    /* Time from the start of a poll to the presentation of the profile. 0 presents at the next
       update. UINT64_MAX never presents (the reader then only ever waits, as a reader without a
       card does). */
    uint64_t present_delay_ns;
} fgo_local_reader_policy;

typedef struct fgo_local_reader fgo_local_reader;
fgo_status fgo_local_reader_create(const fgo_local_identity *, const fgo_local_reader_policy *, fgo_local_reader **);
fgo_status fgo_local_reader_destroy(fgo_local_reader *);
/* Advances the state machine to `now_ns`. Idempotent for equal or older times. Every query and
   command below calls it first; the single owning thread serialises access. */
void fgo_local_reader_update(fgo_local_reader *, uint64_t now_ns);
/* PC front end: a reader created without a profile polls like a reader with no card on it (never presents) until a
   profile is bound - the player chose a Master in the front end's menu. A poll already running when a profile is bound
   presents after the policy's delay counted from the bind. bind(NULL) takes the profile away again (the session ended);
   a read that already finished keeps its record until the next start. */
fgo_status fgo_local_reader_create_unbound(const fgo_local_reader_policy *, fgo_local_reader **);
fgo_status fgo_local_reader_bind(fgo_local_reader *, const fgo_local_identity *id_or_null, uint64_t now_ns);
int fgo_local_reader_bound(const fgo_local_reader *);

/* The unit's virtual methods, by their offset in the original vtable. */
uint32_t fgo_local_reader_active(fgo_local_reader *, uint64_t now);       /* +0x08 state > 1 */
uint32_t fgo_local_reader_ready(fgo_local_reader *, uint64_t now);        /* +0x10 active and connected */
uint32_t fgo_local_reader_busy(fgo_local_reader *, uint64_t now);         /* +0x18 state != IDLE */
uint32_t fgo_local_reader_connected(fgo_local_reader *, uint64_t now);    /* +0x20 */
uint32_t fgo_local_reader_has_error(fgo_local_reader *, uint64_t now);    /* +0x28 */
uint32_t fgo_local_reader_error(fgo_local_reader *, uint64_t now);        /* +0x30 */
uint32_t fgo_local_reader_error_detail(fgo_local_reader *, uint64_t now); /* +0x38 */
uint32_t fgo_local_reader_start(fgo_local_reader *, uint32_t flag, uint64_t now);       /* +0x40 */
uint32_t fgo_local_reader_confirm_pending(fgo_local_reader *, uint64_t now); /* +0x48 */
uint32_t fgo_local_reader_confirm_kind(fgo_local_reader *, uint64_t now);  /* +0x50 */
uint32_t fgo_local_reader_confirm_answer(fgo_local_reader *, uint32_t accept, uint64_t now); /* +0x58 */
void fgo_local_reader_card(fgo_local_reader *, uint64_t now, fgo_local_card *out);      /* +0x60 */
uint32_t fgo_local_reader_cancel(fgo_local_reader *, uint64_t now);       /* +0x68 */

typedef struct { uint32_t state,sub; uint64_t starts,starts_refused,presentations,cancels,updates,binds; } fgo_local_reader_stats;
void fgo_local_reader_stats_get(const fgo_local_reader *, fgo_local_reader_stats *);

#ifdef __cplusplus
}
#endif
#endif
