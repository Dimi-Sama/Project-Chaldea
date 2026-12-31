#include "digital_deck.h"
#include "local_summon.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"digital_deck check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)

/* Two keys in memory, per Master. */
typedef struct { uint8_t blob[FGO_LOCAL_MASTER_BLOB_MAX + 8]; uint64_t bytes; int present, writes, reads; } slot;
typedef struct { slot master, issue; } memstore;
static slot *pick(memstore *m, const char *key) {
    if (!strcmp(key, FGO_LOCAL_MASTER_KEY)) return &m->master;
    if (!strcmp(key, FGO_LOCAL_ISSUE_KEY)) return &m->issue;
    return NULL;
}
static fgo_status mread(void *u, const char *key, void *out, uint64_t cap, uint64_t *bytes) {
    slot *s = pick(u, key);
    if (!s) return FGO_INVALID;
    ++s->reads;
    if (!s->present) return FGO_UNAVAILABLE;
    if (s->bytes > cap) return FGO_INVALID;
    memcpy(out, s->blob, (size_t)s->bytes); *bytes = s->bytes;
    return FGO_OK;
}
static fgo_status mwrite(void *u, const char *key, const void *data, uint64_t bytes) {
    slot *s = pick(u, key);
    if (!s || bytes > sizeof s->blob) return FGO_INVALID;
    memcpy(s->blob, data, (size_t)bytes); s->bytes = bytes; s->present = 1; ++s->writes;
    return FGO_OK;
}
static fgo_status put_master(const fgo_arcade_storage *s, memstore *st, const fgo_master_card *cards, unsigned n, int registered) {
    static fgo_local_master m;
    memset(&m, 0, sizeof m);
    memcpy(m.name, "\xe3\x82\xb7\xe3\x82\xad", 6); m.registration = registered ? FGO_MASTER_REGISTERED : FGO_MASTER_UNREGISTERED; m.card_count = (uint16_t)n;
    if (n) memcpy(m.cards, cards, n * sizeof *cards);
    st->master.present = 0;
    return fgo_local_master_save(s, &m);
}
static fgo_status put_ledger(memstore *st, const fgo_master_card *cards, unsigned n) {
    static fgo_local_issue l; uint64_t bytes = 0; fgo_status r;
    memset(&l, 0, sizeof l); l.count = (uint16_t)n;
    if (n) memcpy(l.cards, cards, n * sizeof *cards);
    r = fgo_local_issue_encode(&l, st->issue.blob, sizeof st->issue.blob, &bytes);
    if (r == FGO_OK) { st->issue.bytes = bytes; st->issue.present = 1; }
    return r;
}
static int empty(const fgo_digital_deck *d) {
    static const fgo_digital_deck zero;
    return !memcmp(d, &zero, sizeof zero);
}

int main(void) {
    unsigned checks = 0;
    static memstore st, other; static fgo_digital_deck d, e;
    fgo_arcade_storage s = {&st, mread, mwrite}, s2 = {&other, mread, mwrite};
    const fgo_master_card a = {2123, 0}, b = {3464, 0}, c = {6, 0};
    fgo_issue_outcome o;

    /* serial: fixed tag, stable, never zero, distinct per issued copy and per Master */
    { uint8_t x[12], y[12], zero[12] = {0};
      fgo_digital_card_serial(0x11223344, 5, &a, x);
      CHECK(!memcmp(x, "FGDC", 4) && x[4] == 0x44 && x[7] == 0x11 && x[8] == 5 && x[9] == 0 && x[10] == (2123 & 0xff) && x[11] == (2123 >> 8));
      fgo_digital_card_serial(0x11223344, 5, &a, y); CHECK(!memcmp(x, y, 12));
      fgo_digital_card_serial(0x11223344, 6, &a, y); CHECK(memcmp(x, y, 12));
      fgo_digital_card_serial(0x11223345, 5, &a, y); CHECK(memcmp(x, y, 12));
      fgo_digital_card_serial(0, 0, NULL, y); CHECK(memcmp(y, zero, 12)); }

    /* bad arguments */
    CHECK(fgo_digital_deck_load(&s, 1, NULL) == FGO_INVALID);
    memset(&d, 0xa5, sizeof d); CHECK(fgo_digital_deck_load(NULL, 1, &d) == FGO_INVALID && empty(&d));

    /* no Master: no deck */
    memset(&d, 0xa5, sizeof d); CHECK(fgo_digital_deck_load(&s, 1, &d) == FGO_UNAVAILABLE && empty(&d));
    /* a Master that is not registered presents nothing, whatever a ledger says */
    CHECK(put_master(&s, &st, NULL, 0, 0) == FGO_OK && put_ledger(&st, &a, 1) == FGO_OK);
    memset(&d, 0xa5, sizeof d); CHECK(fgo_digital_deck_load(&s, 1, &d) == FGO_UNAVAILABLE && empty(&d));

    /* registered, nothing issued: an empty deck, not an error; owning a card is not presenting it */
    st.issue.present = 0;
    CHECK(put_master(&s, &st, &a, 1, 1) == FGO_OK);
    CHECK(fgo_digital_deck_load(&s, 7, &d) == FGO_OK && d.count == 0 && d.issued == 0 && d.owned == 1);

    /* the issued card is presented with the Master's own words; loading only reads */
    CHECK(fgo_local_issue_confirm(&s, &a, &o) == FGO_OK && o == FGO_ISSUE_RECORDED);
    { const int mw = st.master.writes, iw = st.issue.writes;
      CHECK(fgo_digital_deck_load(&s, 7, &d) == FGO_OK && d.count == 1 && d.issued == 1 && d.owned == 1);
      CHECK(d.cards[0].card.word0 == 2123 && d.cards[0].card.word1 == 0 && d.cards[0].issue_index == 0 && !memcmp(d.cards[0].serial, "FGDC", 4));
      CHECK(st.master.writes == mw && st.issue.writes == iw);
      /* the same deck again: same serials (a relaunch presents the same cards) */
      CHECK(fgo_digital_deck_load(&s, 7, &e) == FGO_OK && !memcmp(&d, &e, sizeof d)); }
    /* a repeated issue confirmation does not add a card to the deck */
    CHECK(fgo_local_issue_confirm(&s, &a, &o) == FGO_OK && o == FGO_ISSUE_ALREADY);
    CHECK(fgo_digital_deck_load(&s, 7, &d) == FGO_OK && d.count == 1);

    /* three cards with two copies of one: three entries, issue order, distinct serials */
    { const fgo_master_card three[3] = {a, b, a};
      st.issue.present = 0;
      CHECK(put_master(&s, &st, three, 3, 1) == FGO_OK);
      CHECK(fgo_local_issue_confirm(&s, &b, &o) == FGO_OK && fgo_local_issue_confirm(&s, &a, &o) == FGO_OK);
      CHECK(fgo_digital_deck_load(&s, 7, &d) == FGO_OK && d.count == 2 && d.issued == 2 && d.owned == 3);   /* the third is owned, not issued yet */
      CHECK(d.cards[0].card.word0 == 3464 && d.cards[1].card.word0 == 2123);
      CHECK(fgo_local_issue_confirm(&s, &a, &o) == FGO_OK && o == FGO_ISSUE_RECORDED);
      CHECK(fgo_digital_deck_load(&s, 7, &d) == FGO_OK && d.count == 3 && d.cards[2].card.word0 == 2123 && d.cards[2].issue_index == 2);
      CHECK(memcmp(d.cards[1].serial, d.cards[2].serial, 12) && memcmp(d.cards[0].serial, d.cards[1].serial, 12)); }

    /* another Master's storage: its own deck only */
    CHECK(put_master(&s2, &other, &c, 1, 1) == FGO_OK && fgo_local_issue_confirm(&s2, &c, &o) == FGO_OK);
    CHECK(fgo_digital_deck_load(&s2, 9, &e) == FGO_OK && e.count == 1 && e.cards[0].card.word0 == 6);
    CHECK(fgo_digital_deck_load(&s, 7, &d) == FGO_OK && d.count == 3);
    for (unsigned i = 0; i < d.count; ++i) CHECK(d.cards[i].card.word0 != 6 && memcmp(d.cards[i].serial, e.cards[0].serial, 12));
    /* a ledger of one Master beside another Master: damage, no deck, nothing granted */
    other.issue = st.issue;
    memset(&e, 0xa5, sizeof e); CHECK(fgo_digital_deck_load(&s2, 9, &e) == FGO_INVALID && empty(&e));
    { static fgo_local_master m; CHECK(fgo_local_master_load(&s2, &m) == FGO_OK && m.card_count == 1 && m.cards[0].word0 == 6); }
    /* a ledger with more copies than the Master owns */
    { const fgo_master_card twice[2] = {c, c};
      CHECK(put_ledger(&other, twice, 2) == FGO_OK);
      memset(&e, 0xa5, sizeof e); CHECK(fgo_digital_deck_load(&s2, 9, &e) == FGO_INVALID && empty(&e)); }

    /* damaged ledger, damaged Master: no deck, and neither record is rewritten */
    { const int mw = st.master.writes, iw = st.issue.writes;
      st.issue.blob[st.issue.bytes / 2] ^= 0x5a;
      memset(&d, 0xa5, sizeof d); CHECK(fgo_digital_deck_load(&s, 7, &d) == FGO_INVALID && empty(&d));
      st.issue.blob[st.issue.bytes / 2] ^= 0x5a;
      CHECK(fgo_digital_deck_load(&s, 7, &d) == FGO_OK && d.count == 3);
      st.master.blob[st.master.bytes / 2] ^= 0x5a;
      memset(&d, 0xa5, sizeof d); CHECK(fgo_digital_deck_load(&s, 7, &d) == FGO_INVALID && empty(&d));
      st.master.blob[st.master.bytes / 2] ^= 0x5a;
      CHECK(st.master.writes == mw && st.issue.writes == iw); }

    /* more issued cards than one read takes: the newest thirty in issue order, the totals reported */
    { static fgo_master_card many[40]; unsigned n = 0;
      for (uint16_t id = 1; n < 40 && id < 4000; ++id) { fgo_master_card k = {id, 0}; if (fgo_summon_words_fit(k.word0, k.word1)) many[n++] = k; }
      CHECK(n == 40);
      st.issue.present = 0;
      /* a Master record takes at most ten cards per summon: add them in batches as the game does */
      { static fgo_local_master m; memset(&m, 0, sizeof m); memcpy(m.name, "\xe3\x82\xb7\xe3\x82\xad", 6); m.registration = FGO_MASTER_REGISTERED;
        for (unsigned i = 0; i < 40; i += 10) CHECK(fgo_local_master_add_cards(&m, many + i, 10) == FGO_OK);
        st.master.present = 0; CHECK(fgo_local_master_save(&s, &m) == FGO_OK); }
      CHECK(put_ledger(&st, many, 40) == FGO_OK);
      CHECK(fgo_digital_deck_load(&s, 7, &d) == FGO_OK && d.count == FGO_DIGITAL_DECK_MAX_CARDS && d.issued == 40 && d.owned == 40);
      for (unsigned i = 0; i < d.count; ++i) CHECK(d.cards[i].card.word0 == many[i + 10].word0 && d.cards[i].issue_index == i + 10);
      for (unsigned i = 1; i < d.count; ++i) CHECK(memcmp(d.cards[i].serial, d.cards[i - 1].serial, 12)); }

    printf("digital_deck: %u checks passed\n", checks);
    return 0;
}
