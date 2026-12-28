#include "local_play.h"
#include <string.h>

static uint32_t fnv1a(const uint8_t *p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; }
    return h;
}
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

fgo_status fgo_local_play_encode(const fgo_local_play *p, uint8_t *out, uint64_t capacity, uint64_t *bytes) {
    if (!p || !out || !bytes || capacity < FGO_LOCAL_PLAY_BLOB_BYTES) return FGO_INVALID;
    memcpy(out, "FPLY", 4); put32(out + 4, FGO_LOCAL_PLAY_VERSION); put32(out + 8, p->master_exp);
    put32(out + 12, fnv1a(out, 12));
    *bytes = FGO_LOCAL_PLAY_BLOB_BYTES;
    return FGO_OK;
}

fgo_status fgo_local_play_decode(const uint8_t *b, uint64_t bytes, fgo_local_play *out) {
    if (!b || !out || bytes != FGO_LOCAL_PLAY_BLOB_BYTES) return FGO_INVALID;
    if (memcmp(b, "FPLY", 4) || get32(b + 4) != FGO_LOCAL_PLAY_VERSION || get32(b + 12) != fnv1a(b, 12)) return FGO_INVALID;
    out->master_exp = get32(b + 8);
    return FGO_OK;
}

fgo_status fgo_local_play_load(const fgo_arcade_storage *s, fgo_local_play *out) {
    uint8_t blob[FGO_LOCAL_PLAY_BLOB_BYTES + 1]; uint64_t bytes = 0; fgo_status st;
    if (!s || !s->read || !out) return FGO_INVALID;
    st = s->read(s->user, FGO_LOCAL_PLAY_KEY, blob, sizeof blob, &bytes);
    if (st == FGO_UNAVAILABLE) { memset(out, 0, sizeof *out); return FGO_OK; }   /* nothing earned yet */
    if (st != FGO_OK) return st;
    return fgo_local_play_decode(blob, bytes, out);
}

fgo_status fgo_local_play_put_master_exp(const fgo_arcade_storage *s, uint32_t master_exp, fgo_play_outcome *outcome) {
    fgo_local_play p; uint8_t blob[FGO_LOCAL_PLAY_BLOB_BYTES]; uint64_t bytes = 0; fgo_status st;
    if (!s || !s->read || !s->write || !outcome) return FGO_INVALID;
    if ((st = fgo_local_play_load(s, &p)) != FGO_OK) return st;
    if (master_exp == p.master_exp) { *outcome = FGO_PLAY_UNCHANGED; return FGO_OK; }
    if (master_exp < p.master_exp) { *outcome = FGO_PLAY_KEPT; return FGO_OK; }
    p.master_exp = master_exp;
    if ((st = fgo_local_play_encode(&p, blob, sizeof blob, &bytes)) != FGO_OK) return st;
    if ((st = s->write(s->user, FGO_LOCAL_PLAY_KEY, blob, bytes)) != FGO_OK) return st;
    *outcome = FGO_PLAY_STORED;
    return FGO_OK;
}
