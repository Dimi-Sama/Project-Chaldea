#ifndef FGO_LOCAL_SORTIE_H
#define FGO_LOCAL_SORTIE_H
#include "local_master.h"
#ifdef __cplusplus
extern "C" {
#endif

/* PC-native offline sortie card draw (a project decision).

   WHAT IS VERIFIED (read in the image). A Grand Order sortie (menu sortie screen 0x8a2f50) draws trading cards as part of
   starting the battle: state 5 lists the open card lotteries of type 3 (calendar 0x1c7afd0 +0x1a8, 0x9cd320; filled from the
   databank TloSetting, 0x9cdff0), asks the summon adapter to prepare ONE card stamp per open lottery (slot 2, 0xde50c0 ->
   0xde5250: 1..10 cards, queue <= 11, history + queue + count <= 120), sends single_battle_start with the stamps and the
   lottery ids, and the answer's lot_res_list (0x30-byte elements, writer 0xf5f480: sid = the 12-byte stamp +0, tc_id = word0
   (u16, the trading card id) +0xc, dcrt_id = word1 (u16) +0xe, then ints r_efct_type +0x10, is_new +0x14, is_new_unq_id
   +0x18, pd_cur_lmt_cnt, from_pd_max_np_lv, is_np_lv_up, is_allow_mana_prism_change, mana_prism_num) goes to the adapter's consumer (slot 4, 0xde44d0),
   which stores the card words and queues the cards for the printer. The answer is accepted (result status 2) before the
   battle starts; the queued card is printed when the printer manager reaches it (digital issue: local_issue.h).

   NOT IN THE CLIENT. Which card a lottery gives and with what probability is the title server's rule: no lineup, catalogue or
   rate ships with the game. This module is the PC-native replacement. It is NOT the arcade's lottery:
   it draws uniformly from the base Servant cards of the shipped card master (the pool of local_summon.h: trc_type_id 1,
   limit_count 0, holo_type_id 0, real trading_card_id), word1 = 0. Nothing here claims official rates.

   TRANSACTION. One key per Master slot (the slot's own storage), one small versioned and checksummed blob:
     begin   draws the cards of the next sortie from (local profile id, draw sequence) and stores them PENDING before the
             answer is produced; a pending draw is returned unchanged by every later begin (restart, retry, another quest):
             relaunching never rerolls;
     commit  after the original consumer accepted the answer: the cards are added to the Master record (ownership) and the
             pending draw is cleared (sequence + 1). The Master's card count at begin is kept with the draw, so a commit that
             finds the cards already added (a crash between the two writes) only clears the draw: never a second grant.
   A damaged blob is FGO_INVALID and is never overwritten; a draw stored for another profile id is refused. */

enum { FGO_LOCAL_SORTIE_VERSION = 1, FGO_LOCAL_SORTIE_MAX_CARDS = 10,
       FGO_LOCAL_SORTIE_BLOB_MAX = 4 + 4 + 4 + 4 + 1 + 4 + 4 + 2 + 1 + 4 * FGO_LOCAL_SORTIE_MAX_CARDS + 4 };
#define FGO_LOCAL_SORTIE_KEY "sortie.local"

typedef struct {
    uint32_t profile_id;      /* the local profile id the draws belong to */
    uint32_t sequence;        /* committed draws so far; the next draw uses this value */
    uint8_t pending;          /* 1: a draw is stored and not committed yet */
    uint32_t quest_id;        /* the quest of the sortie that made the pending draw (record only) */
    uint32_t lineup_id;       /* the lottery the sortie named (record only) */
    uint16_t base_count;      /* the Master's card count when the pending draw was made */
    uint8_t count;            /* cards of the pending draw, 1..FGO_LOCAL_SORTIE_MAX_CARDS */
    fgo_master_card cards[FGO_LOCAL_SORTIE_MAX_CARDS];
} fgo_local_sortie;

typedef enum {
    FGO_SORTIE_DRAWN = 0,         /* begin: a new draw was made and stored */
    FGO_SORTIE_RESUMED = 1,       /* begin: the stored pending draw was returned unchanged */
    FGO_SORTIE_GRANTED = 2,       /* commit: the cards were added to the Master and the draw cleared */
    FGO_SORTIE_ALREADY = 3,       /* commit: the cards were already in the Master (interrupted commit); only the draw cleared */
    FGO_SORTIE_REFUSED = 4        /* nothing written */
} fgo_sortie_outcome;

int fgo_local_sortie_valid(const fgo_local_sortie *);
fgo_status fgo_local_sortie_encode(const fgo_local_sortie *, uint8_t *out, uint64_t capacity, uint64_t *bytes);
fgo_status fgo_local_sortie_decode(const uint8_t *blob, uint64_t bytes, fgo_local_sortie *out);
/* FGO_OK with a fresh record (sequence 0, nothing pending) when the key was never written; FGO_INVALID if damaged. */
fgo_status fgo_local_sortie_load(const fgo_arcade_storage *, uint32_t profile_id, fgo_local_sortie *out);

/* Pure draw: `count` (1..FGO_LOCAL_SORTIE_MAX_CARDS) distinct pool cards for (profile id, sequence). Same input, same cards. */
fgo_status fgo_sortie_draw(uint32_t profile_id, uint32_t sequence, uint32_t count, fgo_master_card *out);

/* The Master's registered record must exist and have room for `count` more cards (FGO_LOCAL_MASTER_MAX_CARDS).
   FGO_OK + DRAWN / RESUMED: `out` holds the cards (a resumed draw must be for the same count, else FGO_INVALID).
   FGO_UNAVAILABLE: no registered Master; FGO_INVALID: bad arguments, a damaged record, another profile's record, or no room. */
fgo_status fgo_sortie_begin(const fgo_arcade_storage *, uint32_t profile_id, uint32_t quest_id, uint32_t lineup_id, uint32_t count,
                            fgo_master_card *out, fgo_sortie_outcome *outcome);
/* `cards` must be exactly the pending draw (what the original consumer stored). FGO_OK + GRANTED / ALREADY; FGO_INVALID +
   REFUSED: nothing pending, other cards, or a Master whose cards changed since begin in another way (the draw stays pending). */
fgo_status fgo_sortie_commit(const fgo_arcade_storage *, uint32_t profile_id, const fgo_master_card *cards, uint32_t count,
                             fgo_sortie_outcome *outcome);
/* Presentation flags of one drawn card for the answer element: is_new = the Master owns no copy of this card id,
   is_new_unique = the Master owns no card of the same Servant (trc_type_unique_id of the pool). Read-only. */
void fgo_sortie_novelty(const fgo_local_master *, const fgo_master_card *, int *is_new, int *is_new_unique);

#ifdef __cplusplus
}
#endif
#endif
