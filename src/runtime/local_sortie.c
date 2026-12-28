#include "local_sortie.h"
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

int fgo_local_sortie_valid(const fgo_local_sortie *r) {
    if (!r || r->pending > 1) return 0;
    if (!r->pending) return r->count == 0 && r->base_count == 0 && r->quest_id == 0 && r->lineup_id == 0;
    if (r->count < 1 || r->count > FGO_LOCAL_SORTIE_MAX_CARDS || r->base_count > FGO_LOCAL_MASTER_MAX_CARDS) return 0;
    for (unsigned i = 0; i < r->count; ++i)
        if (!fgo_summon_card_valid(&r->cards[i])) return 0;
    return 1;
}

fgo_status fgo_local_sortie_encode(const fgo_local_sortie *r, uint8_t *out, uint64_t capacity, uint64_t *bytes) {
    size_t o = 0;
    if (!out || !bytes || !fgo_local_sortie_valid(r)) return FGO_INVALID;
    if (capacity < (uint64_t)(4 + 4 + 4 + 4 + 1 + 4 + 4 + 2 + 1 + 4u * r->count + 4)) return FGO_INVALID;
    memcpy(out, "FSRT", 4); o = 4;
    put32(out + o, FGO_LOCAL_SORTIE_VERSION); o += 4;
    put32(out + o, r->profile_id); o += 4;
    put32(out + o, r->sequence); o += 4;
    out[o++] = r->pending;
    put32(out + o, r->quest_id); o += 4;
    put32(out + o, r->lineup_id); o += 4;
    put16(out + o, r->base_count); o += 2;
    out[o++] = r->count;
    for (unsigned i = 0; i < r->count; ++i) { put16(out + o, r->cards[i].word0); put16(out + o + 2, r->cards[i].word1); o += 4; }
    put32(out + o, fnv1a(out, o)); o += 4;
    *bytes = o;
    return FGO_OK;
}

fgo_status fgo_local_sortie_decode(const uint8_t *b, uint64_t bytes, fgo_local_sortie *out) {
    fgo_local_sortie r; size_t o = 8;
    if (!b || !out || bytes < 4 + 4 + 4 + 4 + 1 + 4 + 4 + 2 + 1 + 4 || bytes > FGO_LOCAL_SORTIE_BLOB_MAX) return FGO_INVALID;
    if (memcmp(b, "FSRT", 4) || get32(b + 4) != FGO_LOCAL_SORTIE_VERSION) return FGO_INVALID;
    if (get32(b + bytes - 4) != fnv1a(b, (size_t)bytes - 4)) return FGO_INVALID;
    memset(&r, 0, sizeof r);
    r.profile_id = get32(b + o); o += 4;
    r.sequence = get32(b + o); o += 4;
    r.pending = b[o++];
    r.quest_id = get32(b + o); o += 4;
    r.lineup_id = get32(b + o); o += 4;
    r.base_count = (uint16_t)get16(b + o); o += 2;
    r.count = b[o++];
    if (r.count > FGO_LOCAL_SORTIE_MAX_CARDS || o + 4u * r.count + 4 != bytes) return FGO_INVALID;   /* exact length */
    for (unsigned i = 0; i < r.count; ++i) { r.cards[i].word0 = (uint16_t)get16(b + o); r.cards[i].word1 = (uint16_t)get16(b + o + 2); o += 4; }
    if (!fgo_local_sortie_valid(&r)) return FGO_INVALID;
    *out = r;
    return FGO_OK;
}

fgo_status fgo_local_sortie_load(const fgo_arcade_storage *s, uint32_t profile_id, fgo_local_sortie *out) {
    uint8_t blob[FGO_LOCAL_SORTIE_BLOB_MAX + 1]; uint64_t bytes = 0; fgo_status st;
    if (!s || !s->read || !out) return FGO_INVALID;
    st = s->read(s->user, FGO_LOCAL_SORTIE_KEY, blob, sizeof blob, &bytes);
    if (st == FGO_UNAVAILABLE) { memset(out, 0, sizeof *out); out->profile_id = profile_id; return FGO_OK; }   /* no draw yet */
    if (st != FGO_OK) return st;
    if ((st = fgo_local_sortie_decode(blob, bytes, out)) != FGO_OK) return st;
    return out->profile_id == profile_id ? FGO_OK : FGO_INVALID;   /* never another profile's draws */
}

static fgo_status store(const fgo_arcade_storage *s, const fgo_local_sortie *r) {
    uint8_t blob[FGO_LOCAL_SORTIE_BLOB_MAX]; uint64_t bytes = 0; fgo_status st;
    if ((st = fgo_local_sortie_encode(r, blob, sizeof blob, &bytes)) != FGO_OK) return st;
    return s->write(s->user, FGO_LOCAL_SORTIE_KEY, blob, bytes);
}

static uint32_t mix(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return x;
}

fgo_status fgo_sortie_draw(uint32_t profile_id, uint32_t sequence, uint32_t count, fgo_master_card *out) {
    uint32_t n = fgo_summon_catalog_count, used[FGO_LOCAL_SORTIE_MAX_CARDS];
    if (!out || count < 1 || count > FGO_LOCAL_SORTIE_MAX_CARDS || n < FGO_LOCAL_SORTIE_MAX_CARDS) return FGO_INVALID;
    for (uint32_t i = 0; i < count; ++i) {
        /* uniform over the pool; a stream distinct from the starter draw (other constant) */
        uint32_t idx = mix(mix(profile_id ^ 0x5d1e5eedU) ^ (sequence * 0x9e3779b9U) ^ ((i + 1) * 0x85ebca6bU)) % n, k;
        for (;;) {   /* distinct cards inside one draw: probe forward */
            for (k = 0; k < i && used[k] != idx; ++k) {}
            if (k == i) break;
            idx = (idx + 1) % n;
        }
        used[i] = idx;
        out[i].word0 = fgo_summon_catalog[idx].trading_card_id;
        out[i].word1 = 0;
    }
    return FGO_OK;
}

static fgo_status registered(const fgo_arcade_storage *s, fgo_local_master *m) {
    fgo_status st = fgo_local_master_load(s, m);
    if (st == FGO_UNAVAILABLE || (st == FGO_OK && m->registration != FGO_MASTER_REGISTERED)) return FGO_UNAVAILABLE;
    return st;
}

fgo_status fgo_sortie_begin(const fgo_arcade_storage *s, uint32_t profile_id, uint32_t quest_id, uint32_t lineup_id, uint32_t count,
                            fgo_master_card *out, fgo_sortie_outcome *outcome) {
    static fgo_local_master m; fgo_local_sortie r; fgo_sortie_outcome local; fgo_status st;
    if (!outcome) outcome = &local;
    *outcome = FGO_SORTIE_REFUSED;
    if (!s || !s->read || !s->write || !out || count < 1 || count > FGO_LOCAL_SORTIE_MAX_CARDS) return FGO_INVALID;
    if ((st = registered(s, &m)) != FGO_OK) return st;
    if ((st = fgo_local_sortie_load(s, profile_id, &r)) != FGO_OK) return st;
    if (r.pending && m.card_count == r.base_count + r.count) {
        unsigned i;
        for (i = 0; i < r.count && same(&m.cards[r.base_count + i], &r.cards[i]); ++i) {}
        if (i == r.count) {                                  /* an interrupted commit: the Master holds the cards; finish it */
            fgo_local_sortie done; memset(&done, 0, sizeof done);
            done.profile_id = r.profile_id; done.sequence = r.sequence + 1;
            if ((st = store(s, &done)) != FGO_OK) return st;
            r = done;
        }
    }
    if (r.pending) {
        if (r.count != count) return FGO_INVALID;
        if (m.card_count != r.base_count) {
            /* The Master record changed under the pending draw in another way (a restored backup): the same cards stay pending,
               rebased on the Master as it is now, so they are granted once by the next commit. Never a new draw (no reroll). */
            if ((uint32_t)m.card_count + count > FGO_LOCAL_MASTER_MAX_CARDS) return FGO_INVALID;
            r.base_count = m.card_count;
            if ((st = store(s, &r)) != FGO_OK) return st;
        }
        memcpy(out, r.cards, sizeof *out * count);
        *outcome = FGO_SORTIE_RESUMED;
        return FGO_OK;
    }
    if ((uint32_t)m.card_count + count > FGO_LOCAL_MASTER_MAX_CARDS) return FGO_INVALID;
    if ((st = fgo_sortie_draw(profile_id, r.sequence, count, r.cards)) != FGO_OK) return st;
    r.pending = 1; r.count = (uint8_t)count; r.base_count = m.card_count; r.quest_id = quest_id; r.lineup_id = lineup_id;
    if ((st = store(s, &r)) != FGO_OK) return st;
    memcpy(out, r.cards, sizeof *out * count);
    *outcome = FGO_SORTIE_DRAWN;
    return FGO_OK;
}

fgo_status fgo_sortie_commit(const fgo_arcade_storage *s, uint32_t profile_id, const fgo_master_card *cards, uint32_t count,
                             fgo_sortie_outcome *outcome) {
    static fgo_local_master m; fgo_local_sortie r, cleared; fgo_sortie_outcome local, result; fgo_status st; unsigned i;
    if (!outcome) outcome = &local;
    *outcome = FGO_SORTIE_REFUSED;
    if (!s || !s->read || !s->write || !cards || count < 1 || count > FGO_LOCAL_SORTIE_MAX_CARDS) return FGO_INVALID;
    if ((st = registered(s, &m)) != FGO_OK) return st;
    if ((st = fgo_local_sortie_load(s, profile_id, &r)) != FGO_OK) return st;
    if (!r.pending || r.count != count) return FGO_INVALID;
    for (i = 0; i < count; ++i) if (!same(&r.cards[i], &cards[i])) return FGO_INVALID;
    if (m.card_count == r.base_count) {
        if ((st = fgo_local_master_add_cards(&m, r.cards, count)) != FGO_OK) return st;
        if ((st = fgo_local_master_save(s, &m)) != FGO_OK) return st;        /* nothing granted; the draw stays pending */
        result = FGO_SORTIE_GRANTED;
    } else if (m.card_count == r.base_count + count) {
        for (i = 0; i < count; ++i) if (!same(&m.cards[r.base_count + i], &r.cards[i])) return FGO_INVALID;
        result = FGO_SORTIE_ALREADY;                                          /* the Master write of an interrupted commit */
    } else return FGO_INVALID;
    memset(&cleared, 0, sizeof cleared);
    cleared.profile_id = r.profile_id; cleared.sequence = r.sequence + 1;
    *outcome = result;
    /* A failed write here leaves the draw pending: the next commit finds the cards in the Master and only clears it. */
    return store(s, &cleared);
}

static uint16_t unique_of(uint16_t id) {
    uint32_t lo = 0, hi = fgo_summon_catalog_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (fgo_summon_catalog[mid].trading_card_id == id) return fgo_summon_catalog[mid].unique_id;
        if (fgo_summon_catalog[mid].trading_card_id < id) lo = mid + 1; else hi = mid;
    }
    return 0;
}

void fgo_sortie_novelty(const fgo_local_master *m, const fgo_master_card *c, int *is_new, int *is_new_unique) {
    int any_id = 0, any_unique = 0; uint16_t u = c ? unique_of(c->word0) : 0;
    for (unsigned i = 0; m && c && i < m->card_count && i < FGO_LOCAL_MASTER_MAX_CARDS; ++i) {
        any_id |= m->cards[i].word0 == c->word0;
        any_unique |= u && unique_of(m->cards[i].word0) == u;
    }
    if (is_new) *is_new = c && !any_id;
    if (is_new_unique) *is_new_unique = c && u && !any_unique;
}
