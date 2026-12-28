#include "local_issue.h"
#include "local_summon.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"local_issue check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)

/* Two keys in memory. fail_issue_writes makes the ledger write fail (an interrupted save): nothing is stored. */
typedef struct { uint8_t blob[FGO_LOCAL_MASTER_BLOB_MAX + 8]; uint64_t bytes; int present, writes; } slot;
typedef struct { slot master, issue; int fail_issue_writes; } memstore;
static slot *pick(memstore *m, const char *key) {
    if (!strcmp(key, FGO_LOCAL_MASTER_KEY)) return &m->master;
    if (!strcmp(key, FGO_LOCAL_ISSUE_KEY)) return &m->issue;
    return NULL;
}
static fgo_status mread(void *u, const char *key, void *out, uint64_t cap, uint64_t *bytes) {
    slot *s = pick(u, key);
    if (!s) return FGO_INVALID;
    if (!s->present) return FGO_UNAVAILABLE;
    if (s->bytes > cap) return FGO_INVALID;
    memcpy(out, s->blob, (size_t)s->bytes); *bytes = s->bytes;
    return FGO_OK;
}
static fgo_status mwrite(void *u, const char *key, const void *data, uint64_t bytes) {
    memstore *m = u; slot *s = pick(m, key);
    if (!s || bytes > sizeof s->blob) return FGO_INVALID;
    if (s == &m->issue && m->fail_issue_writes) return FGO_IO_ERROR;
    memcpy(s->blob, data, (size_t)bytes); s->bytes = bytes; s->present = 1; ++s->writes;
    return FGO_OK;
}
static fgo_status put_master(const fgo_arcade_storage *s, memstore *st, const fgo_master_card *cards, unsigned n) {
    static fgo_local_master m;
    memset(&m, 0, sizeof m);
    memcpy(m.name, "\xe3\x82\xb7\xe3\x82\xad", 6); m.registration = FGO_MASTER_REGISTERED; m.card_count = (uint16_t)n;
    memcpy(m.cards, cards, n * sizeof *cards);
    st->master.present = 0;                      /* a fresh Master record for the case */
    return fgo_local_master_save(s, &m);
}

int main(void) {
    unsigned checks = 0;
    static memstore st; static fgo_local_issue l, back; static fgo_local_master m;
    fgo_arcade_storage s = {&st, mread, mwrite};
    fgo_master_card a = {2123, 0}, b = {3464, 0}, c = {6, 0}, out[4];
    fgo_issue_outcome o = FGO_ISSUE_REFUSED; uint32_t pending = 99; uint8_t blob[FGO_LOCAL_ISSUE_BLOB_MAX]; uint64_t bytes = 0;

    /* codec: round trip, exact length, checksum, field limits */
    memset(&l, 0, sizeof l);
    CHECK(fgo_local_issue_valid(&l) && fgo_local_issue_encode(&l, blob, sizeof blob, &bytes) == FGO_OK && bytes == 14);
    CHECK(fgo_local_issue_decode(blob, bytes, &back) == FGO_OK && back.count == 0);
    l.count = 2; l.cards[0] = a; l.cards[1] = b;
    CHECK(fgo_local_issue_encode(&l, blob, sizeof blob, &bytes) == FGO_OK && bytes == 22);
    CHECK(fgo_local_issue_decode(blob, bytes, &back) == FGO_OK && back.count == 2 && back.cards[1].word0 == 3464);
    CHECK(fgo_local_issue_decode(blob, bytes - 1, &back) == FGO_INVALID && fgo_local_issue_decode(blob, bytes + 1, &back) == FGO_INVALID);
    blob[9] ^= 1; CHECK(fgo_local_issue_decode(blob, bytes, &back) == FGO_INVALID); blob[9] ^= 1;
    blob[0] = 'X'; CHECK(fgo_local_issue_decode(blob, bytes, &back) == FGO_INVALID); blob[0] = 'F';
    CHECK(fgo_local_issue_encode(&l, blob, 21, &bytes) == FGO_INVALID);
    l.cards[1].word0 = 0x4000; CHECK(!fgo_local_issue_valid(&l) && fgo_local_issue_encode(&l, blob, sizeof blob, &bytes) == FGO_INVALID);
    l.cards[1] = b; l.count = FGO_LOCAL_MASTER_MAX_CARDS + 1; CHECK(!fgo_local_issue_valid(&l));
    CHECK(fgo_local_issue_decode(NULL, 14, &back) == FGO_INVALID && fgo_local_issue_valid(NULL) == 0);

    /* no Master, or a Master that is not registered: nothing is issued and nothing is written */
    CHECK(fgo_local_issue_confirm(&s, &a, &o) == FGO_UNAVAILABLE && o == FGO_ISSUE_NO_MASTER && st.issue.writes == 0);
    { int kept; CHECK(fgo_local_master_save_provisional(&s, "\xe3\x82\xb7\xe3\x82\xad", 0, &kept) == FGO_OK); }
    CHECK(fgo_local_issue_confirm(&s, &a, &o) == FGO_UNAVAILABLE && o == FGO_ISSUE_NO_MASTER && st.issue.writes == 0);
    CHECK(fgo_local_issue_pending(&s, out, 4, &pending) == FGO_UNAVAILABLE && pending == 0);

    /* a registered Master with one card: the valid result */
    CHECK(put_master(&s, &st, &a, 1) == FGO_OK);
    CHECK(fgo_local_issue_pending(&s, out, 4, &pending) == FGO_OK && pending == 1 && out[0].word0 == 2123);
    CHECK(fgo_local_issue_confirm(&s, &a, &o) == FGO_OK && o == FGO_ISSUE_RECORDED && st.issue.writes == 1);
    CHECK(fgo_local_issue_load(&s, &back) == FGO_OK && back.count == 1 && back.cards[0].word0 == 2123 && back.cards[0].word1 == 0);
    CHECK(fgo_local_issue_pending(&s, out, 4, &pending) == FGO_OK && pending == 0);
    /* the Master record was only read: same card count, same card */
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.card_count == 1 && m.cards[0].word0 == 2123 && st.master.writes == 2);

    /* a repeated confirmation: nothing changes, nothing is written, nothing is granted */
    CHECK(fgo_local_issue_confirm(&s, &a, &o) == FGO_OK && o == FGO_ISSUE_ALREADY && st.issue.writes == 1);
    CHECK(fgo_local_issue_confirm(&s, &a, &o) == FGO_OK && o == FGO_ISSUE_ALREADY && st.issue.writes == 1);
    CHECK(fgo_local_issue_load(&s, &back) == FGO_OK && back.count == 1);
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.card_count == 1);

    /* a card the Master does not own is never issued and never added to the Master */
    CHECK(fgo_local_issue_confirm(&s, &b, &o) == FGO_UNAVAILABLE && o == FGO_ISSUE_NOT_OWNED && st.issue.writes == 1);
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.card_count == 1 && fgo_local_master_owned(&m, &b) == 0);
    /* words that cannot be a stored card record, and bad arguments */
    { fgo_master_card bad = {0, 0}; CHECK(fgo_local_issue_confirm(&s, &bad, &o) == FGO_INVALID && o == FGO_ISSUE_REFUSED); }
    { fgo_master_card bad = {6, 0x20}; CHECK(fgo_local_issue_confirm(&s, &bad, &o) == FGO_INVALID && o == FGO_ISSUE_REFUSED); }
    CHECK(fgo_local_issue_confirm(NULL, &a, &o) == FGO_INVALID && fgo_local_issue_confirm(&s, NULL, &o) == FGO_INVALID);
    CHECK(fgo_local_issue_confirm(&s, &a, NULL) == FGO_OK && st.issue.writes == 1);

    /* restart: a second "process" sees the persisted ledger (same storage, cleared statics are irrelevant) and replays safely */
    { static memstore copy; fgo_arcade_storage s2 = {&copy, mread, mwrite};
      copy = st; copy.issue.writes = 0;
      CHECK(fgo_local_issue_confirm(&s2, &a, &o) == FGO_OK && o == FGO_ISSUE_ALREADY && copy.issue.writes == 0);
      CHECK(fgo_local_issue_pending(&s2, out, 4, &pending) == FGO_OK && pending == 0); }

    /* two copies of one card and another card: each copy is issued once, in any order of confirmation */
    { fgo_master_card three[3] = {a, b, a};
      st.issue.present = 0; st.issue.writes = 0;
      CHECK(put_master(&s, &st, three, 3) == FGO_OK);
      CHECK(fgo_local_issue_pending(&s, out, 4, &pending) == FGO_OK && pending == 3);
      CHECK(fgo_local_issue_confirm(&s, &a, &o) == FGO_OK && o == FGO_ISSUE_RECORDED);
      CHECK(fgo_local_issue_pending(&s, out, 4, &pending) == FGO_OK && pending == 2 && out[0].word0 == 3464 && out[1].word0 == 2123);
      CHECK(fgo_local_issue_confirm(&s, &a, &o) == FGO_OK && o == FGO_ISSUE_RECORDED);
      CHECK(fgo_local_issue_confirm(&s, &a, &o) == FGO_OK && o == FGO_ISSUE_ALREADY && st.issue.writes == 2);
      CHECK(fgo_local_issue_confirm(&s, &b, &o) == FGO_OK && o == FGO_ISSUE_RECORDED && st.issue.writes == 3);
      CHECK(fgo_local_issue_pending(&s, out, 0, &pending) == FGO_OK && pending == 0);
      CHECK(fgo_local_issue_load(&s, &back) == FGO_OK && back.count == 3 && fgo_local_issue_count(&back, &a) == 2);
      CHECK(fgo_local_issue_pending(&s, NULL, 1, &pending) == FGO_INVALID); }

    /* an interrupted write: the confirmation reports the failure, the stored ledger is unchanged, and it can be repeated */
    { fgo_master_card two[2] = {a, c};
      st.issue.present = 0; st.issue.writes = 0;
      CHECK(put_master(&s, &st, two, 2) == FGO_OK);
      CHECK(fgo_local_issue_confirm(&s, &a, &o) == FGO_OK && o == FGO_ISSUE_RECORDED && st.issue.writes == 1);
      st.fail_issue_writes = 1;
      CHECK(fgo_local_issue_confirm(&s, &c, &o) == FGO_IO_ERROR && o == FGO_ISSUE_REFUSED && st.issue.writes == 1);
      CHECK(fgo_local_issue_load(&s, &back) == FGO_OK && back.count == 1 && back.cards[0].word0 == 2123);
      CHECK(fgo_local_issue_pending(&s, out, 4, &pending) == FGO_OK && pending == 1 && out[0].word0 == 6);
      st.fail_issue_writes = 0;
      CHECK(fgo_local_issue_confirm(&s, &c, &o) == FGO_OK && o == FGO_ISSUE_RECORDED && st.issue.writes == 2);
      CHECK(fgo_local_issue_load(&s, &back) == FGO_OK && back.count == 2); }

    /* damaged ledger: refused, never overwritten */
    st.issue.blob[st.issue.bytes / 2] ^= 0x5a;
    CHECK(fgo_local_issue_load(&s, &back) == FGO_INVALID);
    { int w = st.issue.writes; CHECK(fgo_local_issue_confirm(&s, &a, &o) == FGO_INVALID && o == FGO_ISSUE_REFUSED && st.issue.writes == w);
      CHECK(fgo_local_issue_pending(&s, out, 4, &pending) == FGO_INVALID && pending == 0); }
    st.issue.blob[st.issue.bytes / 2] ^= 0x5a;
    CHECK(fgo_local_issue_load(&s, &back) == FGO_OK && back.count == 2);

    /* a well-formed ledger that claims a card the Master does not own (a ledger of another Master) is damage, not an issue */
    CHECK(put_master(&s, &st, &b, 1) == FGO_OK);
    { int w = st.issue.writes; CHECK(fgo_local_issue_confirm(&s, &b, &o) == FGO_INVALID && o == FGO_ISSUE_REFUSED && st.issue.writes == w); }
    /* damaged Master: refused */
    st.issue.present = 0;
    st.master.blob[st.master.bytes / 2] ^= 0x5a;
    CHECK(fgo_local_issue_confirm(&s, &b, &o) == FGO_INVALID && o == FGO_ISSUE_REFUSED && st.issue.present == 0);
    printf("local_issue checks passed: %u\n", checks);
    return 0;
}
