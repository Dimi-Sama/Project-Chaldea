#include "local_issue.h"
#include "local_summon.h"
#include <string.h>

static uint32_t fnv1a(const uint8_t *p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; }
    return h;
}
static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v & 0xffff); put16(p + 2, v >> 16); }
static uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static uint32_t get32(const uint8_t *p) { return get16(p) | (get16(p + 2) << 16); }
static int same(const fgo_master_card *a, const fgo_master_card *b) { return a->word0 == b->word0 && a->word1 == b->word1; }

int fgo_local_issue_valid(const fgo_local_issue *l) {
    if (!l || l->count > FGO_LOCAL_MASTER_MAX_CARDS) return 0;
    for (unsigned i = 0; i < l->count; ++i)
        if (!fgo_summon_words_fit(l->cards[i].word0, l->cards[i].word1)) return 0;
    return 1;
}

fgo_status fgo_local_issue_encode(const fgo_local_issue *l, uint8_t *out, uint64_t capacity, uint64_t *bytes) {
    size_t o = 0;
    if (!out || !bytes || !fgo_local_issue_valid(l)) return FGO_INVALID;
    if (capacity < (uint64_t)(4 + 4 + 2 + 4u * l->count + 4)) return FGO_INVALID;
    memcpy(out, "FISS", 4); o = 4;
    put32(out + o, FGO_LOCAL_ISSUE_VERSION); o += 4;
    put16(out + o, l->count); o += 2;
    for (unsigned i = 0; i < l->count; ++i) {
        put16(out + o, l->cards[i].word0); put16(out + o + 2, l->cards[i].word1); o += 4;
    }
    put32(out + o, fnv1a(out, o)); o += 4;
    *bytes = o;
    return FGO_OK;
}

fgo_status fgo_local_issue_decode(const uint8_t *b, uint64_t bytes, fgo_local_issue *out) {
    fgo_local_issue l; size_t o = 8; unsigned count;
    if (!b || !out || bytes < 4 + 4 + 2 + 4 || bytes > FGO_LOCAL_ISSUE_BLOB_MAX) return FGO_INVALID;
    if (memcmp(b, "FISS", 4) || get32(b + 4) != FGO_LOCAL_ISSUE_VERSION) return FGO_INVALID;
    if (get32(b + bytes - 4) != fnv1a(b, (size_t)bytes - 4)) return FGO_INVALID;
    count = get16(b + o); o += 2;
    if (count > FGO_LOCAL_MASTER_MAX_CARDS || o + 4u * count + 4 != bytes) return FGO_INVALID; /* exact length */
    memset(&l, 0, sizeof l);
    l.count = (uint16_t)count;
    for (unsigned i = 0; i < count; ++i) {
        l.cards[i].word0 = (uint16_t)get16(b + o); l.cards[i].word1 = (uint16_t)get16(b + o + 2); o += 4;
    }
    if (!fgo_local_issue_valid(&l)) return FGO_INVALID;
    *out = l;
    return FGO_OK;
}

fgo_status fgo_local_issue_load(const fgo_arcade_storage *s, fgo_local_issue *out) {
    uint8_t blob[FGO_LOCAL_ISSUE_BLOB_MAX + 1]; uint64_t bytes = 0; fgo_status st;
    if (!s || !s->read || !out) return FGO_INVALID;
    st = s->read(s->user, FGO_LOCAL_ISSUE_KEY, blob, sizeof blob, &bytes);
    if (st == FGO_UNAVAILABLE) { memset(out, 0, sizeof *out); return FGO_OK; }   /* never written: nothing issued yet */
    if (st != FGO_OK) return st;
    return fgo_local_issue_decode(blob, bytes, out);
}

unsigned fgo_local_issue_count(const fgo_local_issue *l, const fgo_master_card *c) {
    unsigned n = 0;
    if (!l || !c) return 0;
    for (unsigned i = 0; i < l->count && i < FGO_LOCAL_MASTER_MAX_CARDS; ++i) n += same(&l->cards[i], c);
    return n;
}

unsigned fgo_local_master_owned(const fgo_local_master *m, const fgo_master_card *c) {
    unsigned n = 0;
    if (!m || !c) return 0;
    for (unsigned i = 0; i < m->card_count && i < FGO_LOCAL_MASTER_MAX_CARDS; ++i) n += same(&m->cards[i], c);
    return n;
}

/* Master and ledger as stored. The Master must be registered; a ledger entry the Master does not own is damage. */
static fgo_status stored(const fgo_arcade_storage *s, fgo_local_master *m, fgo_local_issue *l, fgo_issue_outcome *outcome) {
    fgo_status st = fgo_local_master_load(s, m);
    *outcome = FGO_ISSUE_REFUSED;
    if (st == FGO_UNAVAILABLE || (st == FGO_OK && m->registration != FGO_MASTER_REGISTERED)) { *outcome = FGO_ISSUE_NO_MASTER; return FGO_UNAVAILABLE; }
    if (st != FGO_OK) return st;
    if ((st = fgo_local_issue_load(s, l)) != FGO_OK) return st;
    for (unsigned i = 0; i < l->count; ++i)
        if (fgo_local_issue_count(l, &l->cards[i]) > fgo_local_master_owned(m, &l->cards[i])) return FGO_INVALID;
    return FGO_OK;
}

fgo_status fgo_local_issue_confirm(const fgo_arcade_storage *s, const fgo_master_card *card, fgo_issue_outcome *outcome) {
    static fgo_local_master m; static fgo_local_issue l;
    uint8_t blob[FGO_LOCAL_ISSUE_BLOB_MAX]; uint64_t bytes = 0; fgo_issue_outcome local; fgo_status st; unsigned owned;
    if (!outcome) outcome = &local;
    *outcome = FGO_ISSUE_REFUSED;
    if (!s || !s->read || !s->write || !card || !fgo_summon_words_fit(card->word0, card->word1)) return FGO_INVALID;
    if ((st = stored(s, &m, &l, outcome)) != FGO_OK) return st;
    owned = fgo_local_master_owned(&m, card);
    if (!owned) { *outcome = FGO_ISSUE_NOT_OWNED; return FGO_UNAVAILABLE; }
    if (fgo_local_issue_count(&l, card) >= owned) { *outcome = FGO_ISSUE_ALREADY; return FGO_OK; }
    l.cards[l.count] = *card; l.count = (uint16_t)(l.count + 1);       /* count < owned <= card_count <= MAX_CARDS */
    if ((st = fgo_local_issue_encode(&l, blob, sizeof blob, &bytes)) != FGO_OK) return st;
    if ((st = s->write(s->user, FGO_LOCAL_ISSUE_KEY, blob, bytes)) != FGO_OK) return st;
    *outcome = FGO_ISSUE_RECORDED;
    return FGO_OK;
}

fgo_status fgo_local_issue_pending(const fgo_arcade_storage *s, fgo_master_card *out, uint32_t capacity, uint32_t *pending) {
    static fgo_local_master m; static fgo_local_issue l; fgo_issue_outcome outcome; fgo_status st; uint32_t n = 0;
    if (!s || !s->read || !pending || (capacity && !out)) return FGO_INVALID;
    *pending = 0;
    if ((st = stored(s, &m, &l, &outcome)) != FGO_OK) return st;
    for (unsigned i = 0; i < m.card_count; ++i) {
        unsigned before = 0;                                            /* copies of this card earlier in the Master */
        for (unsigned k = 0; k < i; ++k) before += same(&m.cards[k], &m.cards[i]);
        if (before < fgo_local_issue_count(&l, &m.cards[i])) continue;  /* this copy is issued */
        if (n < capacity) out[n] = m.cards[i];
        ++n;
    }
    *pending = n;
    return FGO_OK;
}
