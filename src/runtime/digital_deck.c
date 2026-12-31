#include "digital_deck.h"
#include "local_summon.h"
#include <string.h>

void fgo_digital_card_serial(uint32_t id, uint32_t issue_index, const fgo_master_card *card, uint8_t out[FGO_DIGITAL_CARD_SERIAL_BYTES]) {
    static const char tag[4] = {'F', 'G', 'D', 'C'};
    const uint32_t word0 = card ? card->word0 : 0;
    memcpy(out, tag, 4);
    out[4] = (uint8_t)id; out[5] = (uint8_t)(id >> 8); out[6] = (uint8_t)(id >> 16); out[7] = (uint8_t)(id >> 24);
    out[8] = (uint8_t)issue_index; out[9] = (uint8_t)(issue_index >> 8);
    out[10] = (uint8_t)word0; out[11] = (uint8_t)(word0 >> 8);
}

fgo_status fgo_digital_deck_load(const fgo_arcade_storage *s, uint32_t id, fgo_digital_deck *out) {
    static fgo_local_master m; static fgo_local_issue l; fgo_status st;
    if (!out) return FGO_INVALID;
    memset(out, 0, sizeof *out);
    if (!s || !s->read) return FGO_INVALID;
    st = fgo_local_master_load(s, &m);
    if (st == FGO_UNAVAILABLE || (st == FGO_OK && m.registration != FGO_MASTER_REGISTERED)) return FGO_UNAVAILABLE;
    if (st != FGO_OK) return FGO_INVALID;
    if (fgo_local_issue_load(s, &l) != FGO_OK) return FGO_INVALID;
    /* The ledger never holds a card, or more copies of one, than the Master owns: anything else is another Master's
       ledger or a damaged one. */
    for (unsigned i = 0; i < l.count; ++i)
        if (!fgo_summon_words_fit(l.cards[i].word0, l.cards[i].word1) ||
            fgo_local_issue_count(&l, &l.cards[i]) > fgo_local_master_owned(&m, &l.cards[i])) return FGO_INVALID;
    out->owned = m.card_count;
    out->issued = l.count;
    /* what does not fit stays out: Mash and the newest cards are read, one of each before the copies, in issue order
       (the choice of the player is the Rust version's alone: src/runtime-rs/src/card_box.rs) */
    uint8_t in[FGO_LOCAL_MASTER_MAX_CARDS] = {0};
    unsigned room = FGO_DIGITAL_DECK_MAX_CARDS, first = l.count;
    if (l.count <= room) memset(in, 1, l.count);
    else {
        for (unsigned i = l.count; i-- > 0;) if (l.cards[i].word0 == 130) first = i;
        if (first < l.count) in[first] = 1, --room;
        for (int copies = 0; copies < 2; ++copies)
            for (unsigned i = l.count; i-- > 0 && room;) {
                int again = 0;
                if (first < l.count) again = l.cards[first].word0 == l.cards[i].word0 && l.cards[first].word1 == l.cards[i].word1;
                for (unsigned j = i + 1; j < l.count && !again; ++j) again = l.cards[j].word0 == l.cards[i].word0 && l.cards[j].word1 == l.cards[i].word1;
                if (!in[i] && (copies || !again)) in[i] = 1, --room;
            }
    }
    for (unsigned i = 0; i < l.count; ++i) {
        if (!in[i]) continue;
        fgo_digital_card *c = &out->cards[out->count++];
        c->card = l.cards[i];
        c->issue_index = (uint16_t)i;
        fgo_digital_card_serial(id, i, &l.cards[i], c->serial);
    }
    return FGO_OK;
}
