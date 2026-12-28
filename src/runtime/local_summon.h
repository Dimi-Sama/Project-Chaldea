#ifndef FGO_LOCAL_SUMMON_H
#define FGO_LOCAL_SUMMON_H
#include "local_master.h"
#ifdef __cplusplus
extern "C" {
#endif

/* PC-native first-summon policy (decision D-8) and the card-record result words.

   VERIFIED: a summon answer carries, per card, two 16-bit words that the original adapter
   (0xde44d0) stores into the card's 16-byte trading-card record through 0xddc9d0 / 0xddca70. For the record kinds the game uses
   (low nibble of byte +2, default 6; kinds 5..7) the record keeps
       word0 -> big-endian u16 at record +7, low 14 bits (mask 0x3fff)   = the card identity   (0xddbe50, reader 0xddcc50)
       word1 -> big-endian u16 at record +0xe, low 5 bits (mask 0x1f)    = a small property    (0xddbe40, reader 0xddccc0)
   so a word0 above 0x3fff or a word1 above 0x1f cannot be stored and is refused here.

   NOT RECOVERED: the original server-side rules (which card, how many). This policy is a PC-native design: it draws only base servants
   (trc_type_id 1, limit_count 0, holo_type_id 0) of the arms_mst_trc master in the player's own game, identified by their trading_card_id.
   word0 = trading_card_id (hypothesis: the id space of arms_mst_trc; the 14-bit field fits all 4012 ids), word1 = 0 (the property is
   unrecovered; 0 is the neutral value). The result is never presented as the original gacha. */
enum { FGO_SUMMON_WORD0_MAX = 0x3fff, FGO_SUMMON_WORD1_MAX = 0x1f };
typedef struct { uint16_t trading_card_id; uint16_t unique_id; } fgo_summon_entry;   /* trc_type_unique_id = servant id */
/* The pool, by card id; none (0) until it is set. The game program reads it from the installation when a session begins
   (src/runtime-rs/src/card_master.rs, not in the C version): this project holds no table of the game. */
extern const fgo_summon_entry *fgo_summon_catalog;
extern uint32_t fgo_summon_catalog_count;
/* Once in a program: at least FGO_LOCAL_MASTER_MAX_BATCH entries, ids ascending and 1..0x3fff. The same ones again: FGO_OK; others,
   or a bad list: FGO_INVALID, nothing changed. */
fgo_status fgo_summon_catalog_set(const fgo_summon_entry *, uint32_t count);

/* 1 if the card is one of the pool's records. */
int fgo_summon_catalog_has(uint16_t trading_card_id);
/* 1 if both words fit the stored record fields (not a catalog test). */
int fgo_summon_words_fit(uint16_t word0, uint16_t word1);
/* 1 if the card words name a pool record and fit. */
int fgo_summon_card_valid(const fgo_master_card *);
/* Deterministic PC-native starter draw: `count` (1..FGO_LOCAL_MASTER_MAX_BATCH) distinct pool cards from the local seed (the local
   profile id; never a machine or cabinet identity). FGO_INVALID for a bad count. Same seed and count -> same cards. */
fgo_status fgo_summon_starter(uint32_t seed, uint32_t count, fgo_master_card *out);

/* The original first summon. VERIFIED in the image: the first-summon screen
   (menu::first_summon::SelFirstSummon, update 0x8871f0, state 2) starts the summon presentation with ONE fixed record whose
   card word is an immediate of its own code (mov eax, 0x82 at 0x8872df): trading card 130, the base card of Servant 11 (the
   shield Servant who is also the game's navigator). The summon screens that present a real answer build the same record
   from the answer's word0 (0x8bf490 -> 0x8bcda0(record, element +0xc, element +0x10, flag)), so the presented word and the
   granted word are one id space. The screen then issues whatever the registration summon queued. In the original both are
   therefore the same card for every new player; a first summon that grants another card shows a Servant the player does not
   receive. The policy below grants exactly the card the caller read from that instruction.
   `presented` is the value read from the image; it must fit the record field and name a base Servant of the shipped card
   master, and the request must be for one card (the first summon asks for one). Otherwise FGO_INVALID and nothing is chosen:
   the caller then says so and may fall back to fgo_summon_starter. */
enum { FGO_SUMMON_FIRST_PRESENTED_RVA = 0x8872df, FGO_SUMMON_FIRST_PRESENTED_CARD = 130 };
fgo_status fgo_summon_first(uint32_t presented, uint32_t count, fgo_master_card *out);
/* 1 if the six bytes at FGO_SUMMON_FIRST_PRESENTED_RVA and the five after them are the instruction pair this policy reads
   (mov eax, imm32; mov [rsp+0x30], ax); *presented receives the immediate. `code` = 10 bytes from that address. */
int fgo_summon_first_presented(const uint8_t code[10], uint32_t *presented);

/* Local card-stamp source for the adapter (0xde50c0 asks the machine identity getter 0x24ef20 for 8+4 bytes that only seed the stamp
   hash inside the 12-byte trading-card record, 0xde4300). Builds a 12-byte install-scoped value from the local profile id:
   "FGOPC-LS" + profile id (little endian). Not a keychip, machine, account or card identity. */
void fgo_summon_local_stamp_source(uint32_t local_profile_id, uint8_t out[12]);

/* Registration commit. Only after the original consumer accepted the summon (the adapter reached its done state) the caller hands the
   cards the adapter stored. Requires a stored PROVISIONAL Master (the name and gender the original screens collected) or none yet
   (then name and gender are required). Every card must be valid; 1..10 cards. The Master is stored REGISTERED with the cards.
   An already registered Master is kept unchanged (*kept = 1); a damaged stored blob -> FGO_INVALID, nothing written. */
fgo_status fgo_local_master_register(const fgo_arcade_storage *, const fgo_master_card *cards, uint32_t count, int *kept);

#ifdef __cplusplus
}
#endif
#endif
