#include "local_summon.h"
#include <stdlib.h>
#include <string.h>

const fgo_summon_entry *fgo_summon_catalog;
uint32_t fgo_summon_catalog_count;

fgo_status fgo_summon_catalog_set(const fgo_summon_entry *e, uint32_t count) {
    fgo_summon_entry *copy;
    if (!e || count < FGO_LOCAL_MASTER_MAX_BATCH || count > FGO_SUMMON_WORD0_MAX) return FGO_INVALID;
    for (uint32_t i = 0; i < count; ++i)
        if (!e[i].trading_card_id || e[i].trading_card_id > FGO_SUMMON_WORD0_MAX || (i && e[i].trading_card_id <= e[i - 1].trading_card_id)) return FGO_INVALID;
    if (fgo_summon_catalog) return fgo_summon_catalog_count == count && !memcmp(fgo_summon_catalog, e, count * sizeof *e) ? FGO_OK : FGO_INVALID;
    if (!(copy = malloc(count * sizeof *e))) return FGO_UNAVAILABLE;
    memcpy(copy, e, count * sizeof *e);
    fgo_summon_catalog = copy; fgo_summon_catalog_count = count;
    return FGO_OK;
}

int fgo_summon_catalog_has(uint16_t id) {
    uint32_t lo = 0, hi = fgo_summon_catalog_count;   /* sorted by id */
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (fgo_summon_catalog[mid].trading_card_id == id) return 1;
        if (fgo_summon_catalog[mid].trading_card_id < id) lo = mid + 1; else hi = mid;
    }
    return 0;
}

int fgo_summon_words_fit(uint16_t word0, uint16_t word1) {
    return word0 >= 1 && word0 <= FGO_SUMMON_WORD0_MAX && word1 <= FGO_SUMMON_WORD1_MAX;
}

int fgo_summon_card_valid(const fgo_master_card *c) {
    return c && fgo_summon_words_fit(c->word0, c->word1) && fgo_summon_catalog_has(c->word0);
}

static uint32_t mix(uint32_t x) {
    x ^= x >> 16; x *= 0x7feb352dU; x ^= x >> 15; x *= 0x846ca68bU; x ^= x >> 16;
    return x;
}

fgo_status fgo_summon_starter(uint32_t seed, uint32_t count, fgo_master_card *out) {
    uint32_t i, n = fgo_summon_catalog_count, used[FGO_LOCAL_MASTER_MAX_BATCH];
    if (!out || count < 1 || count > FGO_LOCAL_MASTER_MAX_BATCH || n < FGO_LOCAL_MASTER_MAX_BATCH) return FGO_INVALID;
    for (i = 0; i < count; ++i) {
        uint32_t idx = mix(seed ^ (0x9e3779b9U * (i + 1))) % n, k;
        for (;;) {   /* distinct cards inside one batch: probe forward */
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

int fgo_summon_first_presented(const uint8_t code[10], uint32_t *presented) {
    static const uint8_t store[5] = {0x66, 0x89, 0x44, 0x24, 0x30};   /* mov [rsp+0x30], ax */
    if (!code || !presented || code[0] != 0xb8 || memcmp(code + 5, store, sizeof store)) return 0;
    *presented = (uint32_t)code[1] | (uint32_t)code[2] << 8 | (uint32_t)code[3] << 16 | (uint32_t)code[4] << 24;
    return 1;
}

fgo_status fgo_summon_first(uint32_t presented, uint32_t count, fgo_master_card *out) {
    fgo_master_card c;
    if (!out || count != 1 || presented > FGO_SUMMON_WORD0_MAX) return FGO_INVALID;
    c.word0 = (uint16_t)presented; c.word1 = 0;
    if (!fgo_summon_card_valid(&c)) return FGO_INVALID;
    *out = c;
    return FGO_OK;
}

void fgo_summon_local_stamp_source(uint32_t id, uint8_t out[12]) {
    static const char tag[8] = {'F', 'G', 'O', 'P', 'C', '-', 'L', 'S'};
    memcpy(out, tag, 8);
    out[8] = (uint8_t)id; out[9] = (uint8_t)(id >> 8); out[10] = (uint8_t)(id >> 16); out[11] = (uint8_t)(id >> 24);
}

fgo_status fgo_local_master_register(const fgo_arcade_storage *st, const fgo_master_card *cards, uint32_t count, int *kept) {
    static fgo_local_master m;
    fgo_status s;
    uint32_t i;
    if (kept) *kept = 0;
    if (!st || !cards || count < 1 || count > FGO_LOCAL_MASTER_MAX_BATCH) return FGO_INVALID;
    for (i = 0; i < count; ++i) if (!fgo_summon_card_valid(&cards[i])) return FGO_INVALID;
    memset(&m, 0, sizeof m);
    s = fgo_local_master_load(st, &m);
    if (s != FGO_OK) return s;                     /* UNAVAILABLE: no provisional Master; INVALID: damaged, never overwritten */
    if (m.registration == FGO_MASTER_REGISTERED) { if (kept) *kept = 1; return FGO_OK; }
    m.registration = FGO_MASTER_REGISTERED;
    s = fgo_local_master_add_cards(&m, cards, count);
    if (s != FGO_OK) return s;
    if (!fgo_local_master_valid(&m)) return FGO_INVALID;
    return fgo_local_master_save(st, &m);
}
