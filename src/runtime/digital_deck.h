#ifndef FGO_DIGITAL_DECK_H
#define FGO_DIGITAL_DECK_H
#include "local_issue.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Native digital deck (portable, host side, no guest address, no pointer).

   WHAT IS VERIFIED. The original game's party formation starts from the cards
   the player puts on the cabinet's card tray: trc_deck_manager_detail::DeckManager (update 0xdda690) asks its reader
   task for the cards it read, keeps at most 30 of them (0xddb390), and resolves each one through the trading-card
   master (0x67af00) into the Servants and Craft Essences of the player's deck (0xdd9cc0). What the manager takes from
   the reader per card is a plain logical entry: a 12-byte card serial (any non-zero value), a type word and the 16-byte
   trading-card record whose two fields are the card words the local Master stores (local_master.h).

   WHAT THIS IS. The cards a local Master can present: the cards whose digital issue was completed (local_issue.h), which
   by construction are cards the Master owns. Nothing here grants, invents or upgrades a card, and no card of another
   Master can appear: the list is read from the selected Master's own records every time, and a ledger that names a card
   the Master does not own is damage (FGO_INVALID), never a deck. The original validates and resolves every card itself.

   WHAT THIS IS NOT. Not a reader protocol, not the contents of any physical card (no radio serial, no stored block, no
   cipher text): the serial is a PC-native value that is stable per issued card and unique inside one Master. */
enum { FGO_DIGITAL_DECK_MAX_CARDS = 30,      /* the original's own limit for one read, 0xddb390 */
       FGO_DIGITAL_CARD_SERIAL_BYTES = 12 };

typedef struct {
    fgo_master_card card;                            /* the two words the Master stores for the card */
    uint16_t issue_index;                            /* position in the issue ledger: which copy this is */
    uint8_t serial[FGO_DIGITAL_CARD_SERIAL_BYTES];   /* fgo_digital_card_serial */
} fgo_digital_card;

typedef struct {
    uint32_t count;      /* cards presented: min(issued, FGO_DIGITAL_DECK_MAX_CARDS), in issue order */
    uint32_t issued;     /* cards whose issue is recorded */
    uint32_t owned;      /* cards the Master owns (issued or not yet) */
    fgo_digital_card cards[FGO_DIGITAL_DECK_MAX_CARDS];
} fgo_digital_deck;

/* "FGDC", the local profile number, the issue index and the card's first word, little endian: never zero, the same for
   the same issued card in every session, different for two copies of one card. Not derived from any machine, account
   or physical card. */
void fgo_digital_card_serial(uint32_t local_profile_id, uint32_t issue_index, const fgo_master_card *card,
                             uint8_t out[FGO_DIGITAL_CARD_SERIAL_BYTES]);

/* The deck of the stored Master.
     FGO_OK            *out filled; count may be 0 (a registered Master with no issued card);
     FGO_UNAVAILABLE   no registered Master is stored: *out is empty;
     FGO_INVALID       bad arguments, a damaged Master or ledger, or a ledger that holds a card (or more copies of one)
                       than the Master owns: *out is empty.
   Only reads. */
fgo_status fgo_digital_deck_load(const fgo_arcade_storage *, uint32_t local_profile_id, fgo_digital_deck *out);

#ifdef __cplusplus
}
#endif
#endif
