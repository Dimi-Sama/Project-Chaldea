#include "local_master.h"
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

/* Strict UTF-8: counts characters; rejects overlongs, surrogates, > U+10FFFF and control characters. */
static int utf8_chars(const char *s, size_t n, unsigned *chars) {
    const uint8_t *p = (const uint8_t *)s;
    size_t i = 0; unsigned c = 0;
    while (i < n) {
        uint32_t cp; unsigned len;
        if (p[i] < 0x80) { cp = p[i]; len = 1; }
        else if ((p[i] & 0xe0) == 0xc0) { cp = p[i] & 0x1f; len = 2; }
        else if ((p[i] & 0xf0) == 0xe0) { cp = p[i] & 0x0f; len = 3; }
        else if ((p[i] & 0xf8) == 0xf0) { cp = p[i] & 0x07; len = 4; }
        else return 0;
        if (i + len > n) return 0;
        for (unsigned k = 1; k < len; ++k) {
            if ((p[i + k] & 0xc0) != 0x80) return 0;
            cp = (cp << 6) | (p[i + k] & 0x3f);
        }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000)) return 0;
        if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return 0;
        if (cp < 0x20 || (cp >= 0x7f && cp <= 0x9f)) return 0;
        i += len; ++c;
    }
    *chars = c;
    return 1;
}

int fgo_local_master_valid(const fgo_local_master *m) {
    size_t n; unsigned chars = 0;
    if (!m) return 0;
    n = strnlen(m->name, sizeof m->name);
    if (n == sizeof m->name || n == 0) return 0;               /* must be NUL terminated and non-empty */
    if (!utf8_chars(m->name, n, &chars) || chars == 0 || chars > FGO_LOCAL_MASTER_NAME_CHARS) return 0;
    if (m->gender > FGO_MASTER_FEMALE || m->registration > FGO_MASTER_REGISTERED) return 0;
    if (m->card_count > FGO_LOCAL_MASTER_MAX_CARDS) return 0;
    if (m->card_count && m->registration != FGO_MASTER_REGISTERED) return 0; /* cards only for a registered Master */
    return 1;
}

fgo_status fgo_local_master_encode(const fgo_local_master *m, uint8_t *out, uint64_t capacity, uint64_t *bytes) {
    size_t n, o = 0;
    if (!out || !bytes || !fgo_local_master_valid(m)) return FGO_INVALID;
    n = strlen(m->name);
    if (capacity < (uint64_t)(4 + 4 + 1 + n + 1 + 1 + 2 + 4u * m->card_count + 4)) return FGO_INVALID;
    memcpy(out, "FMST", 4); o = 4;
    put32(out + o, FGO_LOCAL_MASTER_VERSION); o += 4;
    out[o++] = (uint8_t)n; memcpy(out + o, m->name, n); o += n;
    out[o++] = m->gender; out[o++] = m->registration;
    put16(out + o, m->card_count); o += 2;
    for (unsigned i = 0; i < m->card_count; ++i) {
        put16(out + o, m->cards[i].word0); put16(out + o + 2, m->cards[i].word1); o += 4;
    }
    put32(out + o, fnv1a(out, o)); o += 4;
    *bytes = o;
    return FGO_OK;
}

fgo_status fgo_local_master_decode(const uint8_t *b, uint64_t bytes, fgo_local_master *out) {
    fgo_local_master m; size_t o, n; unsigned count;
    if (!b || !out || bytes < 4 + 4 + 1 + 1 + 1 + 2 + 4 || bytes > FGO_LOCAL_MASTER_BLOB_MAX) return FGO_INVALID;
    if (memcmp(b, "FMST", 4) || get32(b + 4) != FGO_LOCAL_MASTER_VERSION) return FGO_INVALID;
    if (get32(b + bytes - 4) != fnv1a(b, (size_t)bytes - 4)) return FGO_INVALID;
    memset(&m, 0, sizeof m); o = 8;
    n = b[o++];
    if (n == 0 || n > FGO_LOCAL_MASTER_NAME_BYTES || o + n + 1 + 1 + 2 + 4 > bytes) return FGO_INVALID;
    memcpy(m.name, b + o, n); o += n;
    m.gender = b[o++]; m.registration = b[o++];
    count = get16(b + o); o += 2;
    if (count > FGO_LOCAL_MASTER_MAX_CARDS || o + 4u * count + 4 != bytes) return FGO_INVALID; /* exact length */
    m.card_count = (uint16_t)count;
    for (unsigned i = 0; i < count; ++i) {
        m.cards[i].word0 = (uint16_t)get16(b + o); m.cards[i].word1 = (uint16_t)get16(b + o + 2); o += 4;
    }
    if (!fgo_local_master_valid(&m)) return FGO_INVALID;
    *out = m;
    return FGO_OK;
}

fgo_status fgo_local_master_add_cards(fgo_local_master *m, const fgo_master_card *cards, uint32_t count) {
    if (!m || !cards || !fgo_local_master_valid(m) || m->registration != FGO_MASTER_REGISTERED) return FGO_INVALID;
    if (count == 0 || count > FGO_LOCAL_MASTER_MAX_BATCH || (uint32_t)m->card_count + count > FGO_LOCAL_MASTER_MAX_CARDS)
        return FGO_INVALID;
    memcpy(&m->cards[m->card_count], cards, count * sizeof *cards);
    m->card_count = (uint16_t)(m->card_count + count);
    return FGO_OK;
}

fgo_status fgo_local_master_load(const fgo_arcade_storage *s, fgo_local_master *out) {
    uint8_t blob[FGO_LOCAL_MASTER_BLOB_MAX + 1]; uint64_t bytes = 0; fgo_status st;
    if (!s || !s->read || !out) return FGO_INVALID;
    st = s->read(s->user, FGO_LOCAL_MASTER_KEY, blob, sizeof blob, &bytes);
    if (st != FGO_OK) return st;                               /* FGO_UNAVAILABLE: no Master yet */
    return fgo_local_master_decode(blob, bytes, out);
}

fgo_status fgo_local_master_save(const fgo_arcade_storage *s, const fgo_local_master *m) {
    uint8_t blob[FGO_LOCAL_MASTER_BLOB_MAX]; uint64_t bytes = 0; fgo_local_master existing; fgo_status st;
    if (!s || !s->read || !s->write) return FGO_INVALID;
    if ((st = fgo_local_master_encode(m, blob, sizeof blob, &bytes)) != FGO_OK) return st;
    st = fgo_local_master_load(s, &existing);
    if (st != FGO_OK && st != FGO_UNAVAILABLE) return st;      /* damaged or unreadable data is never overwritten */
    return s->write(s->user, FGO_LOCAL_MASTER_KEY, blob, bytes);
}

fgo_status fgo_local_master_save_provisional(const fgo_arcade_storage *s, const char *name, uint32_t gender, int *kept) {
    static fgo_local_master m, existing; fgo_status st;
    if (kept) *kept = 0;
    if (!s || !s->read || !s->write || !name || gender > FGO_MASTER_FEMALE || strlen(name) > FGO_LOCAL_MASTER_NAME_BYTES) return FGO_INVALID;
    memset(&m, 0, sizeof m);
    memcpy(m.name, name, strlen(name)); m.gender = (uint8_t)gender; m.registration = FGO_MASTER_UNREGISTERED;
    if (!fgo_local_master_valid(&m)) return FGO_INVALID;
    st = fgo_local_master_load(s, &existing);
    if (st == FGO_OK && existing.registration == FGO_MASTER_REGISTERED) { if (kept) *kept = 1; return FGO_OK; }
    if (st != FGO_OK && st != FGO_UNAVAILABLE) return st;
    return fgo_local_master_save(s, &m);
}
