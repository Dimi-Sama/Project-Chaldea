#include "local_profile.h"
#include <stdlib.h>
#include <string.h>

static void put32(uint8_t *p, uint32_t v) { p[0]=(uint8_t)v; p[1]=(uint8_t)(v>>8); p[2]=(uint8_t)(v>>16); p[3]=(uint8_t)(v>>24); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24; }
static uint32_t fnv1a(const uint8_t *p, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 16777619u; }
    return h;
}

/* ---- identity ---- */
void fgo_local_identity_from_id(uint32_t id, fgo_local_identity *out) {
    memset(out, 0, sizeof *out);
    out->profile_id = id;
    /* 20 decimal digits packed two per byte: twelve zeros, then eight digits of the local number. */
    uint32_t tail = id % 100000000u;
    uint8_t digit[8];
    for (int i = 7; i >= 0; --i) { digit[i] = (uint8_t)(tail % 10u); tail /= 10u; }
    for (int i = 0; i < 4; ++i) out->code[6 + i] = (uint8_t)(digit[2*i] << 4 | digit[2*i + 1]);
}
int fgo_local_identity_valid(const fgo_local_identity *id) {
    if (!id || id->profile_id < 0x10000000u || id->profile_id > 0x7ffffffeu) return 0;
    fgo_local_identity expected;
    fgo_local_identity_from_id(id->profile_id, &expected);
    return memcmp(expected.code, id->code, sizeof expected.code) == 0;
}

struct fgo_local_profile { fgo_local_identity identity; };

static void encode_blob(const fgo_local_identity *id, uint8_t blob[FGO_LOCAL_PROFILE_BLOB_BYTES]) {
    memset(blob, 0, FGO_LOCAL_PROFILE_BLOB_BYTES);
    memcpy(blob, "FGLP", 4);
    put32(blob + 4, FGO_LOCAL_PROFILE_VERSION);
    put32(blob + 8, id->profile_id);
    memcpy(blob + 12, id->code, FGO_LOCAL_CODE_BYTES);
    put32(blob + 28, fnv1a(blob, 28));
}
static fgo_status decode_blob(const uint8_t *blob, uint64_t bytes, fgo_local_identity *id) {
    if (bytes != FGO_LOCAL_PROFILE_BLOB_BYTES || memcmp(blob, "FGLP", 4) || get32(blob + 4) != FGO_LOCAL_PROFILE_VERSION ||
        get32(blob + 28) != fnv1a(blob, 28)) return FGO_INVALID;
    id->profile_id = get32(blob + 8);
    memcpy(id->code, blob + 12, FGO_LOCAL_CODE_BYTES);
    for (int i = 22; i < 28; ++i) if (blob[i]) return FGO_INVALID;
    return fgo_local_identity_valid(id) ? FGO_OK : FGO_INVALID;
}

fgo_status fgo_local_profile_open(const fgo_local_profile_desc *d, fgo_local_profile **out) {
    if (out) *out = NULL;
    if (!d || !out || d->interface_version != FGO_LOCAL_PROFILE_VERSION || !d->storage.read || !d->storage.write) return FGO_INVALID;
    struct fgo_local_profile *p = calloc(1, sizeof *p);
    if (!p) return FGO_IO_ERROR;
    uint8_t blob[FGO_LOCAL_PROFILE_BLOB_BYTES + 1];
    uint64_t bytes = 0;
    fgo_status status = d->storage.read(d->storage.user, FGO_LOCAL_PROFILE_KEY, blob, sizeof blob, &bytes);
    if (status == FGO_OK) {
        status = decode_blob(blob, bytes, &p->identity); /* damaged: explicit, never replaced */
    } else if (status == FGO_UNAVAILABLE) {
        if (!d->entropy) status = FGO_UNAVAILABLE;
        else {
            uint64_t x = d->entropy(d->entropy_user);
            fgo_local_identity_from_id((uint32_t)((x >> 16) % 0x6fffffffu) + 0x10000000u, &p->identity);
            encode_blob(&p->identity, blob);
            status = d->storage.write(d->storage.user, FGO_LOCAL_PROFILE_KEY, blob, FGO_LOCAL_PROFILE_BLOB_BYTES);
        }
    }
    if (status) { free(p); return status; }
    *out = p;
    return FGO_OK;
}
fgo_status fgo_local_profile_identity(const fgo_local_profile *p, fgo_local_identity *out) {
    if (!p || !out) return FGO_INVALID;
    *out = p->identity;
    return FGO_OK;
}
fgo_status fgo_local_profile_close(fgo_local_profile *p) { free(p); return FGO_OK; }

/* ---- virtual card reader ---- */
struct fgo_local_reader {
    fgo_local_identity identity;
    fgo_local_reader_policy policy;
    uint32_t state, sub, confirm_kind, error, error_detail;
    uint8_t connected, start_pending, start_flag, cancel_pending, bound;
    uint64_t poll_started, last_now;
    fgo_local_card card;
    fgo_local_reader_stats stats;
};

static void clear_card(fgo_local_card *c) {
    memset(c, 0, sizeof *c);
    c->aime_id = 0xffffffffu; /* none, as the original's empty record */
}

fgo_status fgo_local_reader_create(const fgo_local_identity *id, const fgo_local_reader_policy *pol, fgo_local_reader **out) {
    if (out) *out = NULL;
    if (!id || !pol || !out || pol->interface_version != 1 || !fgo_local_identity_valid(id)) return FGO_INVALID;
    struct fgo_local_reader *r = calloc(1, sizeof *r);
    if (!r) return FGO_IO_ERROR;
    r->identity = *id;
    r->bound = 1;
    r->policy = *pol;
    r->state = FGO_READER_IDLE; /* the original's unit-info step (state 1) is local and immediate */
    r->connected = 1;
    clear_card(&r->card);
    *out = r;
    return FGO_OK;
}
fgo_status fgo_local_reader_create_unbound(const fgo_local_reader_policy *pol, fgo_local_reader **out) {
    fgo_local_identity none; fgo_status st;
    fgo_local_identity_from_id(0x10000000u, &none); /* any valid placeholder: never presented while unbound */
    st = fgo_local_reader_create(&none, pol, out);
    if (st == FGO_OK) { memset(&(*out)->identity, 0, sizeof (*out)->identity); (*out)->bound = 0; }
    return st;
}
fgo_status fgo_local_reader_bind(fgo_local_reader *r, const fgo_local_identity *id, uint64_t now) {
    if (!r || (id && !fgo_local_identity_valid(id))) return FGO_INVALID;
    fgo_local_reader_update(r, now);
    if (id) { r->identity = *id; r->bound = 1; if (r->state == FGO_READER_POLLING) r->poll_started = now; ++r->stats.binds; }
    else { memset(&r->identity, 0, sizeof r->identity); r->bound = 0; }
    return FGO_OK;
}
int fgo_local_reader_bound(const fgo_local_reader *r) { return r && r->bound; }
fgo_status fgo_local_reader_destroy(fgo_local_reader *r) { free(r); return FGO_OK; }

void fgo_local_reader_update(fgo_local_reader *r, uint64_t now) {
    if (!r || now < r->last_now) return;
    r->last_now = now;
    ++r->stats.updates;
    if (r->start_pending) { /* AimeUnit#start: the card record is cleared, the sub-state restarts */
        r->start_pending = 0;
        r->sub = 0; r->error = 0; r->error_detail = 0; r->confirm_kind = 0;
        clear_card(&r->card);
        r->state = FGO_READER_POLLING;
        r->poll_started = now;
    }
    if (r->cancel_pending) { /* AimeUnit#cancel while polling or confirming: ends idle */
        r->cancel_pending = 0;
        if (r->state >= FGO_READER_POLLING && r->state <= FGO_READER_CANCELLING) { r->state = FGO_READER_IDLE; ++r->stats.cancels; }
    }
    if (r->state == FGO_READER_POLLING && r->bound && r->policy.present_delay_ns != UINT64_MAX &&
        now - r->poll_started >= r->policy.present_delay_ns) {
        /* The local profile is presented: not busy any more, record finished, no error. */
        clear_card(&r->card);
        r->card.aime_id = r->identity.profile_id;
        memcpy(r->card.access_code, r->identity.code, FGO_LOCAL_CODE_BYTES);
        r->state = FGO_READER_IDLE;
        if (r->sub == 0) r->sub = 1;
        ++r->stats.presentations;
    }
}

#define Q(r, now) fgo_local_reader_update((r), (now))
uint32_t fgo_local_reader_active(fgo_local_reader *r, uint64_t now) { Q(r, now); return r->state > 1; }
uint32_t fgo_local_reader_ready(fgo_local_reader *r, uint64_t now) { Q(r, now); return r->state > 1 && r->connected; }
uint32_t fgo_local_reader_busy(fgo_local_reader *r, uint64_t now) { Q(r, now); return r->state != FGO_READER_IDLE; }
uint32_t fgo_local_reader_connected(fgo_local_reader *r, uint64_t now) { Q(r, now); return r->connected; }
uint32_t fgo_local_reader_has_error(fgo_local_reader *r, uint64_t now) { Q(r, now); return r->error != 0; }
uint32_t fgo_local_reader_error(fgo_local_reader *r, uint64_t now) { Q(r, now); return r->error; }
uint32_t fgo_local_reader_error_detail(fgo_local_reader *r, uint64_t now) { Q(r, now); return r->error_detail; }
uint32_t fgo_local_reader_start(fgo_local_reader *r, uint32_t flag, uint64_t now) {
    Q(r, now);
    if (r->state != FGO_READER_IDLE) { ++r->stats.starts_refused; return 0; } /* original: refused while busy */
    r->start_pending = 1; r->start_flag = (uint8_t)flag; ++r->stats.starts;
    Q(r, now); /* the original applies the pending start on its next update; no time passes locally */
    return 1;
}
uint32_t fgo_local_reader_confirm_pending(fgo_local_reader *r, uint64_t now) { Q(r, now); return r->state == FGO_READER_CONFIRM && r->sub == 2; }
uint32_t fgo_local_reader_confirm_kind(fgo_local_reader *r, uint64_t now) { Q(r, now); return r->state == FGO_READER_CONFIRM ? r->confirm_kind : 0; }
uint32_t fgo_local_reader_confirm_answer(fgo_local_reader *r, uint32_t accept, uint64_t now) {
    Q(r, now);
    if (r->state != FGO_READER_CONFIRM || r->sub != 2) return 0;
    r->sub = 4 - (accept != 0);
    return 1;
}
void fgo_local_reader_card(fgo_local_reader *r, uint64_t now, fgo_local_card *out) { Q(r, now); *out = r->card; }
uint32_t fgo_local_reader_cancel(fgo_local_reader *r, uint64_t now) {
    Q(r, now);
    if (r->state < FGO_READER_POLLING || r->state > FGO_READER_CANCELLING) return 0;
    r->cancel_pending = 1;
    Q(r, now);
    return 1;
}
void fgo_local_reader_stats_get(const fgo_local_reader *r, fgo_local_reader_stats *out) {
    if (!r || !out) return;
    *out = r->stats; out->state = r->state; out->sub = r->sub;
}
