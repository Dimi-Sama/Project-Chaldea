#ifndef FGO_LOCAL_MASTER_H
#define FGO_LOCAL_MASTER_H
#include "arcade_service.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Native, typed local Master record (portable, host side, no guest address, no pointer).

   WHAT IS VERIFIED:
   the registration flow collects a Master NAME (the original name-entry screen, at most 12 characters,
   kana / katakana / alphanumeric) and a GENDER (two options; the confirm popup types 0x35 / 0x34); the
   game keeps them in its player record (the global at image RVA 0x1c92b10: name as a std::string at
   +0x60, gender word at +0x88). A first summon adds at most 10 cards per request and the game refuses
   a request that would exceed 0x78 (120) card slots in total (0xde5250).

   WHAT THIS IS NOT. It does not mirror the game's player record layout (unrecovered), holds no pointer
   or runtime state, and no identity of any machine, account or card. The two 16-bit words per owned
   card are the two result words the title answer carries per summoned card (entry +0xc / +0xe of the
   0x30-byte result, 0xde44d0); what they mean (card kind / id) is NOT recovered, so they are stored
   opaquely and no Servant is ever generated here.

   Persistence: one key, one small versioned and checksummed blob in fgo_arcade_storage. A missing key
   is FGO_UNAVAILABLE (no Master yet); a damaged blob is FGO_INVALID and is never overwritten. */

enum {
    FGO_LOCAL_MASTER_VERSION = 1,
    FGO_LOCAL_MASTER_NAME_CHARS = 12,   /* the name-entry screen's limit */
    FGO_LOCAL_MASTER_NAME_BYTES = 48,   /* UTF-8, 4 bytes per character at most */
    FGO_LOCAL_MASTER_MAX_CARDS = 3000,  /* ours: the 0x78 slots of 0xde5250 are those of one session, not what a Master owns */
    FGO_LOCAL_MASTER_MAX_BATCH = 10,    /* cards per summon request, 0xde5250 */
    FGO_LOCAL_MASTER_BLOB_MAX = 4 + 4 + 1 + FGO_LOCAL_MASTER_NAME_BYTES + 1 + 1 + 2 + 4 * FGO_LOCAL_MASTER_MAX_CARDS + 4
};
#define FGO_LOCAL_MASTER_KEY "master.local"

enum { FGO_MASTER_MALE = 0, FGO_MASTER_FEMALE = 1 };            /* SelGender chosen value, 0x88c290 */
enum { FGO_MASTER_UNREGISTERED = 0, FGO_MASTER_REGISTERED = 1 }; /* name + gender confirmed */

typedef struct { uint16_t word0, word1; } fgo_master_card;
typedef struct {
    char name[FGO_LOCAL_MASTER_NAME_BYTES + 1]; /* UTF-8, NUL terminated, 1..12 characters, no control characters */
    uint8_t gender;                              /* FGO_MASTER_MALE / FGO_MASTER_FEMALE */
    uint8_t registration;                        /* FGO_MASTER_REGISTERED once the original flow confirmed both */
    uint16_t card_count;                         /* <= FGO_LOCAL_MASTER_MAX_CARDS */
    fgo_master_card cards[FGO_LOCAL_MASTER_MAX_CARDS];
} fgo_local_master;

/* 1 if the record satisfies every rule above (UTF-8 well formed, character count, gender, counts). */
int fgo_local_master_valid(const fgo_local_master *);
/* Pure codec. FGO_INVALID for an invalid record or any malformed / truncated / trailing / checksum-failing blob. */
fgo_status fgo_local_master_encode(const fgo_local_master *, uint8_t *out, uint64_t capacity, uint64_t *bytes);
fgo_status fgo_local_master_decode(const uint8_t *blob, uint64_t bytes, fgo_local_master *out);
/* Adds cards of one summon batch (1..FGO_LOCAL_MASTER_MAX_BATCH) if the total stays within the slot limit; changes nothing otherwise. */
fgo_status fgo_local_master_add_cards(fgo_local_master *, const fgo_master_card *cards, uint32_t count);
/* Storage. load: FGO_UNAVAILABLE = no Master yet, FGO_INVALID = damaged. save validates first and never
   replaces a stored blob that does not decode (FGO_INVALID, nothing written). */
fgo_status fgo_local_master_load(const fgo_arcade_storage *, fgo_local_master *out);
fgo_status fgo_local_master_save(const fgo_arcade_storage *, const fgo_local_master *);
/* Provisional registration record: the name and gender the original screens collected, stored with registration = UNREGISTERED because the
   original registration is not complete (no first summon answered). gender_word is the game's gender word (0 male, 1 female). Rules:
   an invalid name or gender -> FGO_INVALID (nothing written); a stored REGISTERED Master is kept (*kept = 1, FGO_OK, nothing written);
   a damaged stored blob -> FGO_INVALID (never overwritten); otherwise the record is written (*kept = 0). */
fgo_status fgo_local_master_save_provisional(const fgo_arcade_storage *, const char *name_utf8, uint32_t gender_word, int *kept);

#ifdef __cplusplus
}
#endif
#endif
