#include "local_sortie.h"
#include "local_issue.h"
#include "local_summon.h"
#include "card_pool.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"local_sortie check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)

/* Three keys in memory. fail_sortie_writes makes the draw record's write fail (an interrupted save): nothing is stored. */
typedef struct { uint8_t blob[FGO_LOCAL_MASTER_BLOB_MAX + 8]; uint64_t bytes; int present, writes; } slot;
typedef struct { slot master, issue, sortie; int fail_sortie_writes, fail_master_writes; } memstore;
static slot *pick(memstore *m, const char *key) {
    if (!strcmp(key, FGO_LOCAL_MASTER_KEY)) return &m->master;
    if (!strcmp(key, FGO_LOCAL_ISSUE_KEY)) return &m->issue;
    if (!strcmp(key, FGO_LOCAL_SORTIE_KEY)) return &m->sortie;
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
    if (s == &m->sortie && m->fail_sortie_writes) return FGO_IO_ERROR;
    if (s == &m->master && m->fail_master_writes) return FGO_IO_ERROR;
    memcpy(s->blob, data, (size_t)bytes); s->bytes = bytes; s->present = 1; ++s->writes;
    return FGO_OK;
}
static fgo_status put_master(const fgo_arcade_storage *s, memstore *st, const fgo_master_card *cards, unsigned n) {
    static fgo_local_master m;
    memset(&m, 0, sizeof m);
    memcpy(m.name, "\xe3\x82\xb7\xe3\x82\xad", 6); m.registration = FGO_MASTER_REGISTERED; m.card_count = (uint16_t)n;
    memcpy(m.cards, cards, n * sizeof *cards);
    st->master.present = 0;
    return fgo_local_master_save(s, &m);
}

int main(void) {
    unsigned checks = 0;
    static memstore st, other; static fgo_local_master m; static fgo_local_sortie r, back;
    fgo_arcade_storage s = {&st, mread, mwrite}, s2 = {&other, mread, mwrite};
    const uint32_t P = 0x1234abcdu, Q = 0x0badf00du;
    fgo_master_card mash = {130, 0}, iskandar = {3323, 0}, drawn[FGO_LOCAL_SORTIE_MAX_CARDS], again[FGO_LOCAL_SORTIE_MAX_CARDS], first;
    fgo_sortie_outcome o = FGO_SORTIE_DRAWN; uint8_t blob[FGO_LOCAL_SORTIE_BLOB_MAX]; uint64_t bytes = 0; fgo_issue_outcome io;
    int n1 = 0, n2 = 0;

    /* the pool; without one nothing is drawn */
    CHECK(fgo_sortie_draw(P, 0, 1, drawn) == FGO_INVALID && test_card_pool(fgo_summon_catalog_set) == FGO_OK);
    CHECK(fgo_summon_catalog_count >= FGO_LOCAL_SORTIE_MAX_CARDS && fgo_summon_card_valid(&mash) && fgo_summon_card_valid(&iskandar));

    /* pure draw: deterministic, valid pool cards, distinct inside one draw, count limits */
    CHECK(fgo_sortie_draw(P, 0, 1, drawn) == FGO_OK && fgo_sortie_draw(P, 0, 1, again) == FGO_OK);
    CHECK(drawn[0].word0 == again[0].word0 && drawn[0].word1 == 0 && fgo_summon_card_valid(&drawn[0]));
    CHECK(fgo_sortie_draw(P, 0, 0, drawn) == FGO_INVALID && fgo_sortie_draw(P, 0, 11, drawn) == FGO_INVALID && fgo_sortie_draw(P, 0, 1, NULL) == FGO_INVALID);
    CHECK(fgo_sortie_draw(P, 7, 10, drawn) == FGO_OK);
    for (unsigned i = 0; i < 10; ++i) { CHECK(fgo_summon_card_valid(&drawn[i])); for (unsigned k = 0; k < i; ++k) CHECK(drawn[i].word0 != drawn[k].word0); }
    {   /* across sequences the draw moves through the whole pool (uniform policy, not a fixed card) */
        static unsigned hits[0x4000]; unsigned distinct = 0;
        for (uint32_t q = 0; q < 6000; ++q) { CHECK(fgo_sortie_draw(P, q, 1, drawn) == FGO_OK && fgo_summon_card_valid(&drawn[0])); if (!hits[drawn[0].word0]++) ++distinct; }
        CHECK(distinct == fgo_summon_catalog_count);
        for (uint32_t i = 0; i < fgo_summon_catalog_count; ++i) CHECK(hits[fgo_summon_catalog[i].trading_card_id] >= 20 && hits[fgo_summon_catalog[i].trading_card_id] <= 90);
    }
    /* the starter draw and the sortie draw are different streams */
    {   fgo_master_card st0[1]; unsigned diff = 0;
        for (uint32_t p = 1; p < 200; ++p) { CHECK(fgo_summon_starter(p, 1, st0) == FGO_OK && fgo_sortie_draw(p, 0, 1, drawn) == FGO_OK); diff += st0[0].word0 != drawn[0].word0; }
        CHECK(diff > 150); }

    /* codec: round trip, exact length, checksum, version, field limits */
    memset(&r, 0, sizeof r); r.profile_id = P; r.sequence = 4;
    CHECK(fgo_local_sortie_valid(&r) && fgo_local_sortie_encode(&r, blob, sizeof blob, &bytes) == FGO_OK && bytes == 32);
    CHECK(fgo_local_sortie_decode(blob, bytes, &back) == FGO_OK && back.sequence == 4 && !back.pending && back.profile_id == P);
    r.pending = 1; r.count = 2; r.cards[0] = mash; r.cards[1] = iskandar; r.base_count = 3; r.quest_id = 1; r.lineup_id = 1;
    CHECK(fgo_local_sortie_encode(&r, blob, sizeof blob, &bytes) == FGO_OK && bytes == 40);
    CHECK(fgo_local_sortie_decode(blob, bytes, &back) == FGO_OK && back.count == 2 && back.cards[1].word0 == 3323 && back.base_count == 3);
    CHECK(fgo_local_sortie_decode(blob, bytes - 1, &back) == FGO_INVALID && fgo_local_sortie_decode(blob, bytes + 1, &back) == FGO_INVALID);
    blob[13] ^= 1; CHECK(fgo_local_sortie_decode(blob, bytes, &back) == FGO_INVALID); blob[13] ^= 1;
    blob[4] = 2; CHECK(fgo_local_sortie_decode(blob, bytes, &back) == FGO_INVALID); blob[4] = 1;
    CHECK(fgo_local_sortie_encode(&r, blob, 39, &bytes) == FGO_INVALID);
    r.cards[1].word0 = 6000; CHECK(!fgo_local_sortie_valid(&r));                  /* not a pool card */
    r.cards[1] = iskandar; r.count = 0; CHECK(!fgo_local_sortie_valid(&r));        /* pending with no card */
    r.count = 11; CHECK(!fgo_local_sortie_valid(&r));
    r.pending = 0; r.count = 0; r.base_count = 0; r.quest_id = 0; r.lineup_id = 0; CHECK(fgo_local_sortie_valid(&r));
    r.quest_id = 5; CHECK(!fgo_local_sortie_valid(&r));                             /* nothing pending: no leftovers */
    CHECK(fgo_local_sortie_decode(NULL, 32, &back) == FGO_INVALID && !fgo_local_sortie_valid(NULL));

    /* no Master / unregistered Master: nothing drawn, nothing written */
    CHECK(fgo_sortie_begin(&s, P, 1, 1, 1, drawn, &o) == FGO_UNAVAILABLE && o == FGO_SORTIE_REFUSED && st.sortie.writes == 0);
    { int kept; CHECK(fgo_local_master_save_provisional(&s, "\xe3\x82\xb7\xe3\x82\xad", 0, &kept) == FGO_OK); }
    CHECK(fgo_sortie_begin(&s, P, 1, 1, 1, drawn, &o) == FGO_UNAVAILABLE && st.sortie.writes == 0);
    CHECK(fgo_sortie_commit(&s, P, &mash, 1, &o) == FGO_UNAVAILABLE && o == FGO_SORTIE_REFUSED);

    /* a registered Master (Mash). Bad arguments first */
    CHECK(put_master(&s, &st, &mash, 1) == FGO_OK);
    CHECK(fgo_sortie_begin(&s, P, 1, 1, 0, drawn, &o) == FGO_INVALID && fgo_sortie_begin(&s, P, 1, 1, 11, drawn, &o) == FGO_INVALID && st.sortie.writes == 0);
    CHECK(fgo_sortie_begin(NULL, P, 1, 1, 1, drawn, &o) == FGO_INVALID && fgo_sortie_begin(&s, P, 1, 1, 1, NULL, &o) == FGO_INVALID);

    /* begin: one card drawn and stored pending before any answer exists */
    CHECK(fgo_sortie_begin(&s, P, 1, 1, 1, drawn, &o) == FGO_OK && o == FGO_SORTIE_DRAWN && st.sortie.writes == 1);
    CHECK(fgo_sortie_draw(P, 0, 1, &first) == FGO_OK && first.word0 == drawn[0].word0 && fgo_summon_card_valid(&drawn[0]));
    CHECK(fgo_local_sortie_load(&s, P, &back) == FGO_OK && back.pending == 1 && back.count == 1 && back.base_count == 1 && back.quest_id == 1 && back.sequence == 0);
    /* the Master is not changed by a draw: ownership waits for the original consumer */
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.card_count == 1);
    /* restart / retry / another quest: the same pending card, nothing rewritten (no reroll) */
    CHECK(fgo_sortie_begin(&s, P, 1, 1, 1, again, &o) == FGO_OK && o == FGO_SORTIE_RESUMED && again[0].word0 == drawn[0].word0 && st.sortie.writes == 1);
    CHECK(fgo_sortie_begin(&s, P, 4, 1, 1, again, &o) == FGO_OK && o == FGO_SORTIE_RESUMED && again[0].word0 == drawn[0].word0 && st.sortie.writes == 1);
    CHECK(fgo_sortie_begin(&s, P, 1, 1, 2, again, &o) == FGO_INVALID && st.sortie.writes == 1);   /* a pending draw of another size */
    /* another profile id never reads this slot's draws */
    CHECK(fgo_sortie_begin(&s, Q, 1, 1, 1, again, &o) == FGO_INVALID && fgo_local_sortie_load(&s, Q, &back) == FGO_INVALID && st.sortie.writes == 1);

    /* commit: only exactly the pending cards */
    { fgo_master_card wrong = {drawn[0].word0 == 130 ? 3323 : 130, 0};
      CHECK(fgo_sortie_commit(&s, P, &wrong, 1, &o) == FGO_INVALID && o == FGO_SORTIE_REFUSED); }
    CHECK(fgo_sortie_commit(&s, P, drawn, 2, &o) == FGO_INVALID);
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.card_count == 1);
    /* novelty flags against the Master before the grant */
    { int a, b; fgo_sortie_novelty(&m, &mash, &a, &b); CHECK(a == 0 && b == 0);
      fgo_sortie_novelty(&m, &iskandar, &a, &b); CHECK(a == 1 && b == 1);
      fgo_sortie_novelty(NULL, NULL, &a, &b); CHECK(a == 0 && b == 0); }
    /* a failed Master write grants nothing and keeps the draw pending */
    st.fail_master_writes = 1;
    CHECK(fgo_sortie_commit(&s, P, drawn, 1, &o) == FGO_IO_ERROR && o == FGO_SORTIE_REFUSED);
    st.fail_master_writes = 0;
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.card_count == 1 && fgo_local_sortie_load(&s, P, &back) == FGO_OK && back.pending == 1);
    CHECK(fgo_sortie_commit(&s, P, drawn, 1, &o) == FGO_OK && o == FGO_SORTIE_GRANTED);
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.card_count == 2 && m.cards[1].word0 == drawn[0].word0 && m.cards[0].word0 == 130);
    CHECK(fgo_local_sortie_load(&s, P, &back) == FGO_OK && !back.pending && back.sequence == 1 && back.count == 0);
    /* a duplicate completion: nothing pending any more, nothing granted again */
    CHECK(fgo_sortie_commit(&s, P, drawn, 1, &o) == FGO_INVALID && o == FGO_SORTIE_REFUSED);
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.card_count == 2);
    /* the issue ledger now confirms the drawn card exactly once (digital issue after the battle) */
    CHECK(fgo_local_issue_confirm(&s, &drawn[0], &io) == FGO_OK && io == FGO_ISSUE_RECORDED);
    CHECK(fgo_local_issue_confirm(&s, &drawn[0], &io) == FGO_OK && (io == FGO_ISSUE_ALREADY || drawn[0].word0 == 130));

    /* the next sortie draws from the next sequence */
    CHECK(fgo_sortie_begin(&s, P, 1, 1, 1, again, &o) == FGO_OK && o == FGO_SORTIE_DRAWN);
    CHECK(fgo_sortie_draw(P, 1, 1, &first) == FGO_OK && first.word0 == again[0].word0);
    /* interrupted commit: the Master write succeeded, the draw record write failed */
    st.fail_sortie_writes = 1;
    CHECK(fgo_sortie_commit(&s, P, again, 1, &o) == FGO_IO_ERROR);
    st.fail_sortie_writes = 0;
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.card_count == 3 && fgo_local_sortie_load(&s, P, &back) == FGO_OK && back.pending == 1);
    /* the repeated completion only clears the draw: no second copy */
    CHECK(fgo_sortie_commit(&s, P, again, 1, &o) == FGO_OK && o == FGO_SORTIE_ALREADY);
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.card_count == 3);
    CHECK(fgo_local_sortie_load(&s, P, &back) == FGO_OK && !back.pending && back.sequence == 2);

    /* interrupted again, then the game restarts and the next sortie begins: begin finishes the commit first (no second
       copy) and makes the next draw from the next sequence */
    CHECK(fgo_sortie_begin(&s, P, 1, 1, 1, again, &o) == FGO_OK && o == FGO_SORTIE_DRAWN);
    st.fail_sortie_writes = 1;
    CHECK(fgo_sortie_commit(&s, P, again, 1, &o) == FGO_IO_ERROR);
    st.fail_sortie_writes = 0;
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.card_count == 4);
    CHECK(fgo_sortie_begin(&s, P, 1, 1, 1, drawn, &o) == FGO_OK && o == FGO_SORTIE_DRAWN);
    CHECK(fgo_sortie_draw(P, 3, 1, &first) == FGO_OK && first.word0 == drawn[0].word0);
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.card_count == 4);
    CHECK(fgo_local_sortie_load(&s, P, &back) == FGO_OK && back.pending == 1 && back.sequence == 3 && back.base_count == 4);

    /* the Master changed under a pending draw in another way (a restored backup): commit refuses, begin keeps the SAME
       card pending, rebased on the Master as it is now; the next commit grants it once */
    CHECK(put_master(&s, &st, &mash, 1) == FGO_OK);                                /* fewer cards than at begin */
    CHECK(fgo_sortie_commit(&s, P, drawn, 1, &o) == FGO_INVALID && o == FGO_SORTIE_REFUSED);
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.card_count == 1 && fgo_local_sortie_load(&s, P, &back) == FGO_OK && back.pending == 1);
    CHECK(fgo_sortie_begin(&s, P, 1, 1, 1, again, &o) == FGO_OK && o == FGO_SORTIE_RESUMED && again[0].word0 == drawn[0].word0);
    CHECK(fgo_local_sortie_load(&s, P, &back) == FGO_OK && back.pending == 1 && back.base_count == 1 && back.sequence == 3);
    CHECK(fgo_sortie_commit(&s, P, drawn, 1, &o) == FGO_OK && o == FGO_SORTIE_GRANTED);
    CHECK(fgo_local_master_load(&s, &m) == FGO_OK && m.card_count == 2 && m.cards[1].word0 == drawn[0].word0);
    CHECK(fgo_sortie_begin(&s, P, 1, 1, 1, drawn, &o) == FGO_OK && o == FGO_SORTIE_DRAWN);   /* pending again for the next block */

    /* a damaged draw record is refused and never overwritten */
    st.sortie.blob[10] ^= 0x40;
    { int w = st.sortie.writes;
      CHECK(fgo_sortie_begin(&s, P, 1, 1, 1, drawn, &o) == FGO_INVALID && fgo_sortie_commit(&s, P, drawn, 1, &o) == FGO_INVALID && st.sortie.writes == w); }
    st.sortie.blob[10] ^= 0x40;

    /* a full Master (120 cards) cannot take a sortie card: nothing drawn */
    {   static fgo_master_card full[FGO_LOCAL_MASTER_MAX_CARDS];
        for (unsigned i = 0; i < FGO_LOCAL_MASTER_MAX_CARDS; ++i) { full[i].word0 = fgo_summon_catalog[i % fgo_summon_catalog_count].trading_card_id; full[i].word1 = 0; }
        CHECK(put_master(&s2, &other, full, FGO_LOCAL_MASTER_MAX_CARDS) == FGO_OK);
        CHECK(fgo_sortie_begin(&s2, Q, 1, 1, 1, drawn, &o) == FGO_INVALID && o == FGO_SORTIE_REFUSED && other.sortie.writes == 0); }
    /* an older Master with another starter (Iskandar) in its own slot: independent draws, its card kept */
    CHECK(put_master(&s2, &other, &iskandar, 1) == FGO_OK);
    CHECK(fgo_sortie_begin(&s2, Q, 1, 1, 1, again, &o) == FGO_OK && o == FGO_SORTIE_DRAWN);
    CHECK(fgo_sortie_draw(Q, 0, 1, &first) == FGO_OK && first.word0 == again[0].word0);
    CHECK(fgo_sortie_commit(&s2, Q, again, 1, &o) == FGO_OK && o == FGO_SORTIE_GRANTED);
    CHECK(fgo_local_master_load(&s2, &m) == FGO_OK && m.card_count == 2 && m.cards[0].word0 == 3323);
    CHECK(fgo_local_sortie_load(&s, P, &back) == FGO_OK && back.pending == 1);     /* the first slot is untouched */
    (void)n1; (void)n2;

    printf("local_sortie_contract: %u checks passed\n", checks);
    return 0;
}
