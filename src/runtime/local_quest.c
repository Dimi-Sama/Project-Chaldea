#include "local_quest.h"
#include <stdio.h>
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

static int record_valid(const fgo_quest_record *r) {
    return r->quest_id >= 1 && r->is_opened <= 1 && r->is_mission_all_clear <= 1 && r->is_qp_appear <= 1 &&
           r->is_get_first_clear_reward <= 1 && r->best_result >= -1;
}

int fgo_local_quest_valid(const fgo_local_quest *q) {
    if (!q || q->count > FGO_LOCAL_QUEST_MAX) return 0;
    for (unsigned i = 0; i < q->count; ++i) {
        if (!record_valid(&q->records[i])) return 0;
        if (i && q->records[i].quest_id <= q->records[i - 1].quest_id) return 0;   /* sorted, distinct */
    }
    return 1;
}

fgo_status fgo_local_quest_encode(const fgo_local_quest *q, uint8_t *out, uint64_t capacity, uint64_t *bytes) {
    size_t o = 0;
    if (!out || !bytes || !fgo_local_quest_valid(q)) return FGO_INVALID;
    if (capacity < (uint64_t)(4 + 4 + 2 + FGO_LOCAL_QUEST_RECORD_BYTES * q->count + 4)) return FGO_INVALID;
    memcpy(out, "FQST", 4); o = 4;
    put32(out + o, FGO_LOCAL_QUEST_VERSION); o += 4;
    put16(out + o, q->count); o += 2;
    for (unsigned i = 0; i < q->count; ++i) {
        const fgo_quest_record *r = &q->records[i];
        put32(out + o, (uint32_t)r->singularity_id); put32(out + o + 4, r->quest_id);
        out[o + 8] = (uint8_t)(r->is_opened | r->is_mission_all_clear << 1 | r->is_qp_appear << 2 | r->is_get_first_clear_reward << 3);
        put16(out + o + 9, (uint16_t)r->best_result); put16(out + o + 11, (uint16_t)r->now_mission_no);
        put32(out + o + 13, (uint32_t)r->quest_clear_for_mission); put32(out + o + 17, (uint32_t)r->clear_time);
        put32(out + o + 21, (uint32_t)r->result_rank); put32(out + o + 25, (uint32_t)r->best_clear_time);
        put32(out + o + 29, (uint32_t)r->best_result_rank);
        o += FGO_LOCAL_QUEST_RECORD_BYTES;
    }
    put32(out + o, fnv1a(out, o)); o += 4;
    *bytes = o;
    return FGO_OK;
}

fgo_status fgo_local_quest_decode(const uint8_t *b, uint64_t bytes, fgo_local_quest *out) {
    static fgo_local_quest q; size_t o = 8; unsigned count;
    if (!b || !out || bytes < 4 + 4 + 2 + 4 || bytes > FGO_LOCAL_QUEST_BLOB_MAX) return FGO_INVALID;
    if (memcmp(b, "FQST", 4) || get32(b + 4) != FGO_LOCAL_QUEST_VERSION) return FGO_INVALID;
    if (get32(b + bytes - 4) != fnv1a(b, (size_t)bytes - 4)) return FGO_INVALID;
    count = get16(b + o); o += 2;
    if (count > FGO_LOCAL_QUEST_MAX || o + (size_t)FGO_LOCAL_QUEST_RECORD_BYTES * count + 4 != bytes) return FGO_INVALID;
    memset(&q, 0, sizeof q);
    q.count = (uint16_t)count;
    for (unsigned i = 0; i < count; ++i) {
        fgo_quest_record *r = &q.records[i]; const uint8_t flags = b[o + 8];
        if (flags & 0xf0) return FGO_INVALID;
        r->singularity_id = (int32_t)get32(b + o); r->quest_id = get32(b + o + 4);
        r->is_opened = flags & 1; r->is_mission_all_clear = flags >> 1 & 1; r->is_qp_appear = flags >> 2 & 1; r->is_get_first_clear_reward = flags >> 3 & 1;
        r->best_result = (int16_t)get16(b + o + 9); r->now_mission_no = (int16_t)get16(b + o + 11);
        r->quest_clear_for_mission = (int32_t)get32(b + o + 13); r->clear_time = (int32_t)get32(b + o + 17);
        r->result_rank = (int32_t)get32(b + o + 21); r->best_clear_time = (int32_t)get32(b + o + 25);
        r->best_result_rank = (int32_t)get32(b + o + 29);
        o += FGO_LOCAL_QUEST_RECORD_BYTES;
    }
    if (!fgo_local_quest_valid(&q)) return FGO_INVALID;
    *out = q;
    return FGO_OK;
}

fgo_status fgo_local_quest_load(const fgo_arcade_storage *s, fgo_local_quest *out) {
    static uint8_t blob[FGO_LOCAL_QUEST_BLOB_MAX + 1]; uint64_t bytes = 0; fgo_status st;
    if (!s || !s->read || !out) return FGO_INVALID;
    st = s->read(s->user, FGO_LOCAL_QUEST_KEY, blob, sizeof blob, &bytes);
    if (st == FGO_UNAVAILABLE) { memset(out, 0, sizeof *out); return FGO_OK; }   /* no result yet */
    if (st != FGO_OK) return st;
    return fgo_local_quest_decode(blob, bytes, out);
}

fgo_status fgo_local_quest_put(const fgo_arcade_storage *s, const fgo_quest_record *records, uint32_t count) {
    static fgo_local_quest q; static uint8_t blob[FGO_LOCAL_QUEST_BLOB_MAX]; uint64_t bytes = 0; fgo_status st;
    if (!s || !s->read || !s->write || !records || count < 1 || count > FGO_LOCAL_QUEST_MAX) return FGO_INVALID;
    for (uint32_t i = 0; i < count; ++i) {
        if (!record_valid(&records[i])) return FGO_INVALID;
        for (uint32_t k = 0; k < i; ++k) if (records[k].quest_id == records[i].quest_id) return FGO_INVALID;
    }
    if ((st = fgo_local_quest_load(s, &q)) != FGO_OK) return st;
    for (uint32_t i = 0; i < count; ++i) {
        unsigned at = 0;
        while (at < q.count && q.records[at].quest_id < records[i].quest_id) ++at;
        if (at < q.count && q.records[at].quest_id == records[i].quest_id) { q.records[at] = records[i]; continue; }
        if (q.count >= FGO_LOCAL_QUEST_MAX) return FGO_INVALID;
        memmove(&q.records[at + 1], &q.records[at], sizeof q.records[0] * (q.count - at));
        q.records[at] = records[i]; ++q.count;
    }
    if ((st = fgo_local_quest_encode(&q, blob, sizeof blob, &bytes)) != FGO_OK) return st;
    return s->write(s->user, FGO_LOCAL_QUEST_KEY, blob, bytes);
}

uint32_t fgo_local_quest_of(const fgo_local_quest *q, int32_t singularity_id, fgo_quest_record *out, uint32_t capacity) {
    uint32_t n = 0;
    for (unsigned i = 0; q && i < q->count; ++i)
        if (q->records[i].singularity_id == singularity_id) { if (out && n < capacity) out[n] = q->records[i]; ++n; }
    return n;
}

uint32_t fgo_local_quest_json(const fgo_quest_record *records, uint32_t count, char *out, uint32_t capacity) {
    size_t o = 0;
    if (!out || !capacity || (count && !records)) return 0;
#define EMIT(...) do { int w_ = snprintf(out + o, capacity - o, __VA_ARGS__); if (w_ < 0 || (size_t)w_ >= capacity - o) return 0; o += (size_t)w_; } while (0)
    EMIT("[");
    for (uint32_t i = 0; i < count; ++i) {
        const fgo_quest_record *r = &records[i];
        EMIT("%s{\"exp_mtrl_appear_list\":[],\"cmn_mtrl_appear_list\":[],\"ascnsn_mtrl_appear_list\":[],\"skl_mtrl_appear_list\":[],"
             "\"singularity_id\":%ld,\"quest_id\":%lu,\"is_opened\":%s,\"best_result\":%d,\"is_mission_all_clear\":%s,\"now_mission_no\":%d,"
             "\"time_for_sync\":\"2000-01-01T00:00:00+09:00\",\"is_qp_appear\":%s,\"is_get_first_clear_reward\":%s,\"fxd_prntng_tckt_appear_list\":[],"
             "\"quest_clear_for_mission\":%ld,\"best_clear_time\":%ld,\"best_result_rank\":%ld}",
             i ? "," : "", (long)r->singularity_id, (unsigned long)r->quest_id, r->is_opened ? "true" : "false", (int)r->best_result,
             r->is_mission_all_clear ? "true" : "false", (int)r->now_mission_no, r->is_qp_appear ? "true" : "false",
             r->is_get_first_clear_reward ? "true" : "false", (long)r->quest_clear_for_mission, (long)r->best_clear_time, (long)r->best_result_rank);
    }
    EMIT("]");
#undef EMIT
    return (uint32_t)o;
}
