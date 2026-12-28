#include "local_summon.h"
#include "card_pool.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"local_summon check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)

typedef struct { uint8_t blob[FGO_LOCAL_MASTER_BLOB_MAX + 8]; uint64_t bytes; int present, writes; } memstore;
static fgo_status mread(void *u, const char *key, void *out, uint64_t cap, uint64_t *bytes) {
    memstore *m = u;
    if (strcmp(key, FGO_LOCAL_MASTER_KEY)) return FGO_INVALID;
    if (!m->present) return FGO_UNAVAILABLE;
    if (m->bytes > cap) return FGO_INVALID;
    memcpy(out, m->blob, (size_t)m->bytes); *bytes = m->bytes;
    return FGO_OK;
}
static fgo_status mwrite(void *u, const char *key, const void *data, uint64_t bytes) {
    memstore *m = u;
    if (strcmp(key, FGO_LOCAL_MASTER_KEY) || bytes > sizeof m->blob) return FGO_INVALID;
    memcpy(m->blob, data, (size_t)bytes); m->bytes = bytes; m->present = 1; ++m->writes;
    return FGO_OK;
}

int main(void) {
    unsigned checks = 0, i, j;
    static memstore st;
    fgo_arcade_storage s = {&st, mread, mwrite};
    fgo_master_card c[10], d[10];
    fgo_local_master m;
    uint8_t a[12], b[12];
    int kept = 9;

    /* no pool yet: nothing can be drawn, no card is valid. Bad lists are refused; the pool is set once */
    CHECK(fgo_summon_catalog_count == 0 && !fgo_summon_catalog && !fgo_summon_catalog_has(6) && fgo_summon_starter(1, 1, c) == FGO_INVALID);
    CHECK(fgo_summon_first(130, 1, c) == FGO_INVALID);
    {
        fgo_summon_entry e[12];
        for (i = 0; i < 12; ++i) { e[i].trading_card_id = (uint16_t)(i + 1); e[i].unique_id = 1; }
        CHECK(fgo_summon_catalog_set(NULL, 12) == FGO_INVALID && fgo_summon_catalog_set(e, 0) == FGO_INVALID && fgo_summon_catalog_set(e, 9) == FGO_INVALID);
        e[4].trading_card_id = 4; CHECK(fgo_summon_catalog_set(e, 12) == FGO_INVALID);
        e[4].trading_card_id = 5; e[11].trading_card_id = 0x4000; CHECK(fgo_summon_catalog_set(e, 12) == FGO_INVALID);
        e[11].trading_card_id = 12; e[0].trading_card_id = 0; CHECK(fgo_summon_catalog_set(e, 12) == FGO_INVALID && fgo_summon_catalog_count == 0);
        CHECK(test_card_pool(fgo_summon_catalog_set) == FGO_OK && test_card_pool(fgo_summon_catalog_set) == FGO_OK);
        e[0].trading_card_id = 1; CHECK(fgo_summon_catalog_set(e, 12) == FGO_INVALID && fgo_summon_catalog_count == TEST_POOL_CARDS);
    }

    /* catalog: sorted, unique, every id fits the 14-bit field */
    CHECK(fgo_summon_catalog_count == 120);
    for (i = 0; i < fgo_summon_catalog_count; ++i) {
        CHECK(fgo_summon_catalog[i].trading_card_id >= 1 && fgo_summon_catalog[i].trading_card_id <= FGO_SUMMON_WORD0_MAX);
        if (i) CHECK(fgo_summon_catalog[i - 1].trading_card_id < fgo_summon_catalog[i].trading_card_id);
        CHECK(fgo_summon_catalog_has(fgo_summon_catalog[i].trading_card_id));
    }
    CHECK(fgo_summon_catalog[0].trading_card_id == 6 && fgo_summon_catalog[0].unique_id == 1);
    CHECK(!fgo_summon_catalog_has(0) && !fgo_summon_catalog_has(1) /* a craft essence */ && !fgo_summon_catalog_has(4012));

    /* record field limits (0xddbe50 mask 0x3fff, 0xddbe40 mask 0x1f) */
    CHECK(fgo_summon_words_fit(1, 0) && fgo_summon_words_fit(0x3fff, 0x1f));
    CHECK(!fgo_summon_words_fit(0, 0) && !fgo_summon_words_fit(0x4000, 0) && !fgo_summon_words_fit(6, 0x20));

    /* starter draw: deterministic, distinct, valid; bad counts refused */
    for (i = 1; i <= 10; ++i) {
        CHECK(fgo_summon_starter(0x1234abcdU, i, c) == FGO_OK && fgo_summon_starter(0x1234abcdU, i, d) == FGO_OK);
        CHECK(!memcmp(c, d, i * sizeof c[0]));
        for (j = 0; j < i; ++j) { unsigned k; CHECK(fgo_summon_card_valid(&c[j])); for (k = 0; k < j; ++k) CHECK(c[k].word0 != c[j].word0); }
    }
    CHECK(fgo_summon_starter(1, 0, c) == FGO_INVALID && fgo_summon_starter(1, 11, c) == FGO_INVALID && fgo_summon_starter(1, 1, NULL) == FGO_INVALID);
    fgo_summon_starter(1, 1, c); fgo_summon_starter(2, 1, d);
    { unsigned differs = 0, seed; for (seed = 1; seed < 40; ++seed) { fgo_summon_starter(seed, 1, c); fgo_summon_starter(seed + 1, 1, d); differs += c[0].word0 != d[0].word0; } CHECK(differs > 20); }

    /* the original first summon: the card the first-summon screen itself names, and nothing else */
    {
        static const uint8_t code[10] = {0xb8, 0x82, 0, 0, 0, 0x66, 0x89, 0x44, 0x24, 0x30};
        uint8_t other[10]; uint32_t presented = 0; unsigned seed;
        CHECK(fgo_summon_first_presented(code, &presented) && presented == FGO_SUMMON_FIRST_PRESENTED_CARD);
        memcpy(other, code, 10); other[0] = 0xb9; CHECK(!fgo_summon_first_presented(other, &presented));   /* another instruction */
        memcpy(other, code, 10); other[9] = 0x38; CHECK(!fgo_summon_first_presented(other, &presented));   /* another store */
        CHECK(!fgo_summon_first_presented(NULL, &presented) && !fgo_summon_first_presented(code, NULL));
        memset(c, 0, sizeof c);
        CHECK(fgo_summon_first(FGO_SUMMON_FIRST_PRESENTED_CARD, 1, c) == FGO_OK && c[0].word0 == 130 && c[0].word1 == 0 && fgo_summon_card_valid(&c[0]));
        for (i = 0; i < fgo_summon_catalog_count; ++i) if (fgo_summon_catalog[i].trading_card_id == 130) break;
        CHECK(i < fgo_summon_catalog_count && fgo_summon_catalog[i].unique_id == 5);
        /* the same card for every Master: the policy has no seed */
        for (seed = 0; seed < 8; ++seed) { CHECK(fgo_summon_first(130, 1, d) == FGO_OK && d[0].word0 == c[0].word0); }
        /* refused, nothing chosen: more than one card, a value outside the record field, a card that is not a base Servant */
        d[0].word0 = 7; d[0].word1 = 7;
        CHECK(fgo_summon_first(130, 0, d) == FGO_INVALID && fgo_summon_first(130, 2, d) == FGO_INVALID && fgo_summon_first(130, 1, NULL) == FGO_INVALID);
        CHECK(fgo_summon_first(0x4000, 1, d) == FGO_INVALID && fgo_summon_first(0x10082, 1, d) == FGO_INVALID);
        CHECK(fgo_summon_first(1, 1, d) == FGO_INVALID /* a craft essence */ && fgo_summon_first(131, 1, d) == FGO_INVALID /* an ascension print */ && fgo_summon_first(0, 1, d) == FGO_INVALID);
        CHECK(d[0].word0 == 7 && d[0].word1 == 7);
    }

    /* the local stamp source is install-scoped, 12 bytes, and differs per local profile */
    fgo_summon_local_stamp_source(0x01020304U, a); fgo_summon_local_stamp_source(0x01020305U, b);
    CHECK(!memcmp(a, "FGOPC-LS", 8) && a[8] == 4 && a[11] == 1 && memcmp(a, b, 12));

    /* registration: needs a stored provisional Master, validates the cards, and never replaces damage */
    fgo_summon_starter(7, 1, c);
    CHECK(fgo_local_master_register(&s, c, 1, &kept) == FGO_UNAVAILABLE && kept == 0 && st.writes == 0);   /* no Master yet */
    CHECK(fgo_local_master_save_provisional(&s, "\xe3\x82\xb7\xe3\x82\xad", 0, &kept) == FGO_OK && st.writes == 1);
    { fgo_master_card bad = {1, 0}; CHECK(fgo_local_master_register(&s, &bad, 1, &kept) == FGO_INVALID && st.writes == 1); }   /* craft essence is not in the pool */
    { fgo_master_card bad = {6, 0x20}; CHECK(fgo_local_master_register(&s, &bad, 1, &kept) == FGO_INVALID && st.writes == 1); }
    CHECK(fgo_local_master_register(&s, c, 0, &kept) == FGO_INVALID && fgo_local_master_register(&s, c, 11, &kept) == FGO_INVALID);
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.registration == FGO_MASTER_UNREGISTERED && m.card_count == 0);
    CHECK(fgo_local_master_register(&s, c, 1, &kept) == FGO_OK && kept == 0 && st.writes == 2);
    memset(&m, 0, sizeof m);
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.registration == FGO_MASTER_REGISTERED && m.card_count == 1 &&
          m.cards[0].word0 == c[0].word0 && m.cards[0].word1 == 0 && !strcmp(m.name, "\xe3\x82\xb7\xe3\x82\xad") && m.gender == 0);
    /* a second registration keeps the registered Master; a provisional save never downgrades it */
    fgo_summon_starter(9, 1, d);
    CHECK(fgo_local_master_register(&s, d, 1, &kept) == FGO_OK && kept == 1 && st.writes == 2);
    CHECK(fgo_local_master_save_provisional(&s, "\xe3\x82\xb7\xe3\x82\xad", 0, &kept) == FGO_OK && kept == 1 && st.writes == 2);
    /* damaged storage: rejected on load, never overwritten */
    st.blob[st.bytes / 2] ^= 0x5a;
    CHECK(fgo_local_master_load(&s, &m) == FGO_INVALID);
    { unsigned w = (unsigned)st.writes; CHECK(fgo_local_master_register(&s, c, 1, &kept) == FGO_INVALID && (unsigned)st.writes == w); }
    st.blob[st.bytes / 2] ^= 0x5a;
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.registration == FGO_MASTER_REGISTERED);
    st.bytes -= 1;   /* truncated */
    CHECK(fgo_local_master_load(&s, &m) == FGO_INVALID);
    printf("local_summon checks passed: %u\n", checks);
    return 0;
}
