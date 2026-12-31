#include "local_master.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"local_master check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)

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

enum { FULL = FGO_LOCAL_MASTER_MAX_CARDS };
int main(void) {
    unsigned checks = 0;
    static fgo_local_master a, b;
    static memstore st;
    fgo_arcade_storage s = {&st, mread, mwrite};
    uint8_t blob[FGO_LOCAL_MASTER_BLOB_MAX]; uint64_t n = 0;
    fgo_master_card c[11];
    memset(&a, 0, sizeof a);

    /* the name typed through the original keyboard in the registration runs: katakana SHI KI */
    strcpy(a.name, "\xe3\x82\xb7\xe3\x82\xad"); a.gender = FGO_MASTER_MALE; a.registration = FGO_MASTER_REGISTERED;
    CHECK(fgo_local_master_valid(&a));
    CHECK(fgo_local_master_encode(&a, blob, sizeof blob, &n) == FGO_OK && n == 4 + 4 + 1 + 6 + 1 + 1 + 2 + 4);
    CHECK(fgo_local_master_decode(blob, n, &b) == FGO_OK && !strcmp(b.name, a.name) && b.gender == 0 && b.card_count == 0);

    /* name rules: 12 characters allowed, 13 refused, empty refused, malformed UTF-8 refused, control characters refused */
    memset(&b, 0, sizeof b); b.registration = FGO_MASTER_REGISTERED;
    strcpy(b.name, "abcdefghijkl"); CHECK(fgo_local_master_valid(&b));
    strcpy(b.name, "abcdefghijklm"); CHECK(!fgo_local_master_valid(&b));
    b.name[0] = 0; CHECK(!fgo_local_master_valid(&b));
    strcpy(b.name, "\xe3\x82"); CHECK(!fgo_local_master_valid(&b));            /* truncated sequence */
    strcpy(b.name, "\xc0\xaf"); CHECK(!fgo_local_master_valid(&b));            /* overlong */
    strcpy(b.name, "\xed\xa0\x80"); CHECK(!fgo_local_master_valid(&b));        /* surrogate */
    strcpy(b.name, "a\nb"); CHECK(!fgo_local_master_valid(&b));
    strcpy(b.name, "\xe3\x82\xb7\xe3\x82\xad\xe3\x82\xb7\xe3\x82\xad\xe3\x82\xb7\xe3\x82\xad\xe3\x82\xb7\xe3\x82\xad\xe3\x82\xb7\xe3\x82\xad\xe3\x82\xb7\xe3\x82\xad");
    CHECK(fgo_local_master_valid(&b));                                         /* 12 wide characters = 36 bytes */
    memset(b.name, 'x', sizeof b.name); CHECK(!fgo_local_master_valid(&b));    /* not NUL terminated */
    strcpy(b.name, "ok"); b.gender = 2; CHECK(!fgo_local_master_valid(&b));
    b.gender = 1; b.registration = FGO_MASTER_UNREGISTERED; b.card_count = 1; CHECK(!fgo_local_master_valid(&b)); /* cards need a registration */

    /* no Master yet -> UNAVAILABLE; save creates; load round trips */
    CHECK(fgo_local_master_load(&s, &b) == FGO_UNAVAILABLE);
    CHECK(fgo_local_master_save(&s, &a) == FGO_OK && st.writes == 1);
    memset(&b, 0, sizeof b);
    CHECK(fgo_local_master_load(&s, &b) == FGO_OK && !strcmp(b.name, a.name));

    /* cards: batches of 1..10, total <= the limit, nothing changes on refusal */
    memset(c, 0, sizeof c); c[0].word0 = 1; c[0].word1 = 2; c[1].word0 = 0xffff; c[1].word1 = 0;
    CHECK(fgo_local_master_add_cards(&a, c, 0) == FGO_INVALID);
    CHECK(fgo_local_master_add_cards(&a, c, 11) == FGO_INVALID && a.card_count == 0);
    CHECK(fgo_local_master_add_cards(&a, c, 2) == FGO_OK && a.card_count == 2 && a.cards[1].word0 == 0xffff);
    for (int i = 0; i < FULL / 10 - 1; ++i) CHECK(fgo_local_master_add_cards(&a, c, 10) == FGO_OK);   /* 8 are left */
    CHECK(fgo_local_master_add_cards(&a, c, 10) == FGO_INVALID && a.card_count == FULL - 8);
    CHECK(fgo_local_master_add_cards(&a, c, 8) == FGO_OK && a.card_count == FULL);
    CHECK(fgo_local_master_add_cards(&a, c, 1) == FGO_INVALID);
    CHECK(fgo_local_master_save(&s, &a) == FGO_OK && st.writes == 2);
    memset(&b, 0, sizeof b);
    CHECK(fgo_local_master_load(&s, &b) == FGO_OK && b.card_count == FULL && b.cards[1].word0 == 0xffff);

    /* corruption: every single-byte change and every truncation is rejected */
    CHECK(fgo_local_master_encode(&a, blob, sizeof blob, &n) == FGO_OK && n == FGO_LOCAL_MASTER_BLOB_MAX - 48 + 6);
    for (uint64_t i = 0; i < n; ++i) {
        uint8_t keep = blob[i]; blob[i] ^= 0x40;
        CHECK(fgo_local_master_decode(blob, n, &b) == FGO_INVALID);
        blob[i] = keep;
    }
    for (uint64_t k = 0; k < n; ++k) CHECK(fgo_local_master_decode(blob, k, &b) == FGO_INVALID);
    { uint8_t big[FGO_LOCAL_MASTER_BLOB_MAX + 4]; memcpy(big, blob, (size_t)n); big[n] = 0;
      CHECK(fgo_local_master_decode(big, n + 1, &b) == FGO_INVALID); }                    /* trailing byte */

    /* a damaged stored blob is never overwritten */
    { memstore bad = st; fgo_arcade_storage sb = {&bad, mread, mwrite}; bad.blob[12] ^= 1; bad.writes = 0;
      CHECK(fgo_local_master_load(&sb, &b) == FGO_INVALID);
      CHECK(fgo_local_master_save(&sb, &a) == FGO_INVALID && bad.writes == 0); }
    /* an invalid record is never written */
    memset(&b, 0, sizeof b); { int w = st.writes; CHECK(fgo_local_master_save(&s, &b) == FGO_INVALID && st.writes == w); }

    /* provisional registration record (what the runtime stores at the first-summon stop) */
    { static memstore p; fgo_arcade_storage ps = {&p, mread, mwrite}; int kept = 9; static fgo_local_master r;
      CHECK(fgo_local_master_save_provisional(&ps, "\xe3\x82\xb7\xe3\x82\xad", 0, &kept) == FGO_OK && kept == 0 && p.writes == 1);
      CHECK(fgo_local_master_load(&ps, &r) == FGO_OK && !strcmp(r.name, "\xe3\x82\xb7\xe3\x82\xad") && r.gender == 0 &&
            r.registration == FGO_MASTER_UNREGISTERED && r.card_count == 0);                 /* restored, and NOT a registered Master */
      CHECK(fgo_local_master_save_provisional(&ps, "x", 1, &kept) == FGO_OK && kept == 0 && p.writes == 2);   /* a provisional one is replaceable */
      CHECK(fgo_local_master_save_provisional(&ps, "", 0, &kept) == FGO_INVALID);
      CHECK(fgo_local_master_save_provisional(&ps, "x", 2, &kept) == FGO_INVALID);
      CHECK(fgo_local_master_save_provisional(&ps, "abcdefghijklm", 0, &kept) == FGO_INVALID && p.writes == 2);
      CHECK(fgo_local_master_save_provisional(&ps, NULL, 0, &kept) == FGO_INVALID);
      r.registration = FGO_MASTER_REGISTERED; CHECK(fgo_local_master_save(&ps, &r) == FGO_OK && p.writes == 3);
      CHECK(fgo_local_master_save_provisional(&ps, "other", 1, &kept) == FGO_OK && kept == 1 && p.writes == 3);  /* never downgraded */
      CHECK(fgo_local_master_load(&ps, &r) == FGO_OK && !strcmp(r.name, "シキ") && r.registration == FGO_MASTER_REGISTERED);
      p.blob[10] ^= 1; CHECK(fgo_local_master_save_provisional(&ps, "y", 0, &kept) == FGO_INVALID && p.writes == 3); /* damaged: kept as is */ }

    printf("local_master: %u checks passed\n", checks);
    return 0;
}
