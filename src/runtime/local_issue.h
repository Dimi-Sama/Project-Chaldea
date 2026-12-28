#ifndef FGO_LOCAL_ISSUE_H
#define FGO_LOCAL_ISSUE_H
#include "local_master.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Native digital card issue (portable, host side, no guest address, no pointer).

   WHAT IS VERIFIED. The original game hands every card a summon answered to its
   card printer: the accepted cards wait in a queue (trc_summon data block, count at +0xd84, 0xa0-byte records at +0xd88),
   the printer manager (trc_printer_manager_detail::MultiPrinterManager, update 0xde0a10) takes the first one, waits for the
   screen that presents it, prints, and the print job's success call (unit interface slot 8, 0xde4b40) is the only thing that
   removes the record from the queue. Screens that present a card wait until that manager is no longer busy.

   A PC game has no printer and issues the card digitally: at the point where the original would start the physical print,
   the PORTABLE runtime confirms the issue here and then runs the original's own completion bookkeeping.

   WHAT THIS IS. A ledger of the cards whose issue was completed, kept next to the local Master. It never grants a card:
   ownership is decided when the original consumer accepts a summon (local_summon.h, fgo_local_master_register) and lives
   in the Master record only. Confirming an issue requires that the registered Master already owns the card, and the ledger
   never holds more copies of a card than the Master owns, so confirming twice changes nothing.

   Persistence: one key, one small versioned and checksummed blob in fgo_arcade_storage. A missing key is an empty ledger;
   a damaged blob is FGO_INVALID and is never overwritten. */

enum { FGO_LOCAL_ISSUE_VERSION = 1,
       FGO_LOCAL_ISSUE_BLOB_MAX = 4 + 4 + 2 + 4 * FGO_LOCAL_MASTER_MAX_CARDS + 4 };
#define FGO_LOCAL_ISSUE_KEY "issue.local"

typedef struct {
    uint16_t count;                                  /* <= FGO_LOCAL_MASTER_MAX_CARDS */
    fgo_master_card cards[FGO_LOCAL_MASTER_MAX_CARDS]; /* in the order the issues were completed */
} fgo_local_issue;

typedef enum {
    FGO_ISSUE_RECORDED = 0,      /* the issue was completed now and the ledger was written */
    FGO_ISSUE_ALREADY = 1,       /* every copy the Master owns was issued before: nothing written */
    FGO_ISSUE_NOT_OWNED = 2,     /* the Master does not own this card: nothing written, nothing granted */
    FGO_ISSUE_NO_MASTER = 3,     /* no registered Master is stored: nothing written */
    FGO_ISSUE_REFUSED = 4        /* bad arguments, words that cannot be a stored card, or damaged storage */
} fgo_issue_outcome;

/* 1 if the ledger is well formed (count, card words that fit the stored record fields). */
int fgo_local_issue_valid(const fgo_local_issue *);
/* Pure codec. FGO_INVALID for an invalid ledger or any malformed / truncated / trailing / checksum-failing blob. */
fgo_status fgo_local_issue_encode(const fgo_local_issue *, uint8_t *out, uint64_t capacity, uint64_t *bytes);
fgo_status fgo_local_issue_decode(const uint8_t *blob, uint64_t bytes, fgo_local_issue *out);
/* FGO_OK with an empty ledger when the key was never written; FGO_INVALID for a damaged blob. */
fgo_status fgo_local_issue_load(const fgo_arcade_storage *, fgo_local_issue *out);
/* How many copies of the card the ledger / the Master holds. */
unsigned fgo_local_issue_count(const fgo_local_issue *, const fgo_master_card *);
unsigned fgo_local_master_owned(const fgo_local_master *, const fgo_master_card *);

/* Completes the digital issue of one card for the stored Master.
     FGO_OK + RECORDED     the Master owns more copies than were issued; one more is recorded and written;
     FGO_OK + ALREADY      nothing left to issue (a repeated confirmation); nothing written;
     FGO_UNAVAILABLE + NOT_OWNED / NO_MASTER   nothing written;
     FGO_INVALID + REFUSED bad arguments, words outside the record fields, a damaged Master or a damaged ledger;
     any other status      the storage write failed (outcome REFUSED); the stored ledger is whatever the storage kept.
   The Master record is only read. */
fgo_status fgo_local_issue_confirm(const fgo_arcade_storage *, const fgo_master_card *card, fgo_issue_outcome *outcome);
/* Cards the Master owns whose issue is not recorded (a session that ended before the presentation): up to `capacity`
   are written to out; the total is returned in *pending. FGO_UNAVAILABLE without a registered Master. */
fgo_status fgo_local_issue_pending(const fgo_arcade_storage *, fgo_master_card *out, uint32_t capacity, uint32_t *pending);

#ifdef __cplusplus
}
#endif
#endif
