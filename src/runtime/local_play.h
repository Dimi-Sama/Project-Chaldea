#ifndef FGO_LOCAL_PLAY_H
#define FGO_LOCAL_PLAY_H
#include "arcade_service.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Local play data of one Master (portable, host side, no guest address, no pointer).

   WHAT IS VERIFIED (read in the image, measured in replays).
   * The login answer (net_mgr::pre_start, answer at manager +0xb0, writer 0xf6ace0) carries mstr_exp (+0x34); on status 1
     the image's handler 0xb105b0 calls 0xb80cf0, which stores it in the player record 0x1c92b10 +0x80 (clamped to the
     Master level table's maximum) and +0x84.
   * After a battle the CLIENT itself raises the record's Master EXP (+0x80: 0 -> 10 after a won quest 1, before the
     single_battle_result answer; runs portable-s86-d4). No server value is involved in that number.
   * sync_play_data (manager 0x1c8c1c0, started by 0x476250 when the client holds a pending changeset) uploads the
     client's changes (btl_rslt_cntnr_lst, svt_id_list, sync_idx_list, title_equip, ...); the title server's answer
     (sync_play_data_response) returns totals (QP, FP, mana prism, Servants, materials) and no Master EXP.

   WHAT THIS IS. The store keeps the Master EXP the ORIGINAL CLIENT computed, read from its own record after an accepted
   battle result, and gives it back in the login answer's mstr_exp. It computes nothing: no EXP table, no level, no
   reward. A value lower than the stored one is not written (the client never lowers EXP; a lower value means that
   session did not start from the stored EXP), so a stored value only grows by what a session really earned.

   Persistence: one key per Master slot, one versioned and checksummed blob; a missing key is "nothing earned yet"; a
   damaged blob is FGO_INVALID and is never overwritten. */

enum { FGO_LOCAL_PLAY_VERSION = 1, FGO_LOCAL_PLAY_BLOB_BYTES = 4 + 4 + 4 + 4 };
#define FGO_LOCAL_PLAY_KEY "play.local"

typedef struct {
    uint32_t master_exp;
} fgo_local_play;

typedef enum {
    FGO_PLAY_STORED = 0,      /* the new value was written */
    FGO_PLAY_UNCHANGED = 1,   /* the same value is stored already: nothing written */
    FGO_PLAY_KEPT = 2         /* the value is lower than the stored one: nothing written */
} fgo_play_outcome;

fgo_status fgo_local_play_encode(const fgo_local_play *, uint8_t *out, uint64_t capacity, uint64_t *bytes);
fgo_status fgo_local_play_decode(const uint8_t *blob, uint64_t bytes, fgo_local_play *out);
/* FGO_OK with a zero record when the key was never written; FGO_INVALID if damaged. */
fgo_status fgo_local_play_load(const fgo_arcade_storage *, fgo_local_play *out);
/* Records the client's Master EXP (see above). FGO_INVALID for a damaged stored blob (never overwritten). */
fgo_status fgo_local_play_put_master_exp(const fgo_arcade_storage *, uint32_t master_exp, fgo_play_outcome *outcome);

#ifdef __cplusplus
}
#endif
#endif
