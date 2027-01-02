#include "local_quest.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"local_quest check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)

typedef struct { uint8_t blob[FGO_LOCAL_QUEST_BLOB_MAX + 8]; uint64_t bytes; int present, writes, fail; } memstore;
static fgo_status mread(void *u, const char *key, void *out, uint64_t cap, uint64_t *bytes) {
    memstore *m = u;
    if (strcmp(key, FGO_LOCAL_QUEST_KEY)) return FGO_INVALID;
    if (!m->present) return FGO_UNAVAILABLE;
    if (m->bytes > cap) return FGO_INVALID;
    memcpy(out, m->blob, (size_t)m->bytes); *bytes = m->bytes;
    return FGO_OK;
}
static fgo_status mwrite(void *u, const char *key, const void *data, uint64_t bytes) {
    memstore *m = u;
    if (strcmp(key, FGO_LOCAL_QUEST_KEY) || bytes > sizeof m->blob) return FGO_INVALID;
    if (m->fail) return FGO_IO_ERROR;
    memcpy(m->blob, data, (size_t)bytes); m->bytes = bytes; m->present = 1; ++m->writes;
    return FGO_OK;
}
static fgo_quest_record rec(int32_t sing, uint32_t quest, int16_t best) {
    fgo_quest_record r; memset(&r, 0, sizeof r);
    r.singularity_id = sing; r.quest_id = quest; r.best_result = best; r.is_opened = 1;
    return r;
}

int main(void) {
    unsigned checks = 0;
    static memstore st, other; static fgo_local_quest q, back; static uint8_t blob[FGO_LOCAL_QUEST_BLOB_MAX]; static char text[8192];
    fgo_arcade_storage s = {&st, mread, mwrite}, s2 = {&other, mread, mwrite};
    fgo_quest_record r[4], got[8]; uint64_t bytes = 0;

    /* never written: an empty store, no result */
    CHECK(fgo_local_quest_load(&s, &q) == FGO_OK && q.count == 0 && st.writes == 0);
    CHECK(fgo_local_quest_of(&q, 0, got, 8) == 0);

    /* codec: round trip of every member, exact length, checksum, version, sorted ids, flags */
    memset(&q, 0, sizeof q); q.count = 2;
    q.records[0] = rec(0, 1, 0); q.records[0].is_mission_all_clear = 1; q.records[0].now_mission_no = -3; q.records[0].quest_clear_for_mission = 7;
    q.records[0].clear_time = 95; q.records[0].result_rank = 4; q.records[0].best_clear_time = 95; q.records[0].best_result_rank = 4; q.records[0].is_qp_appear = 1; q.records[0].is_get_first_clear_reward = 1;
    q.records[1] = rec(0, 4, -1); q.records[1].is_opened = 0; q.records[1].singularity_id = -2;
    CHECK(fgo_local_quest_valid(&q) && fgo_local_quest_encode(&q, blob, sizeof blob, &bytes) == FGO_OK && bytes == 14 + 66);
    CHECK(fgo_local_quest_decode(blob, bytes, &back) == FGO_OK && back.count == 2 && !memcmp(&back.records[0], &q.records[0], sizeof q.records[0]) && !memcmp(&back.records[1], &q.records[1], sizeof q.records[1]));
    CHECK(fgo_local_quest_decode(blob, bytes - 1, &back) == FGO_INVALID && fgo_local_quest_decode(blob, bytes + 1, &back) == FGO_INVALID);
    blob[20] ^= 1; CHECK(fgo_local_quest_decode(blob, bytes, &back) == FGO_INVALID); blob[20] ^= 1;
    blob[4] = 9; CHECK(fgo_local_quest_decode(blob, bytes, &back) == FGO_INVALID); blob[4] = 1;
    CHECK(fgo_local_quest_encode(&q, blob, bytes - 1, &bytes) == FGO_INVALID);
    q.records[1].quest_id = 1; CHECK(!fgo_local_quest_valid(&q));                       /* duplicate id */
    q.records[1].quest_id = 4; q.records[1].best_result = -2; CHECK(!fgo_local_quest_valid(&q));
    q.records[1].best_result = -1; q.records[1].is_opened = 2; CHECK(!fgo_local_quest_valid(&q));
    q.records[1].is_opened = 0; q.records[1].quest_id = 0; CHECK(!fgo_local_quest_valid(&q));
    CHECK(!fgo_local_quest_valid(NULL) && fgo_local_quest_decode(NULL, 14, &back) == FGO_INVALID);

    /* put: insert in quest order, replace an existing quest with the newer upload, one write per put */
    r[0] = rec(0, 7, -1); r[1] = rec(0, 1, 0);
    CHECK(fgo_local_quest_put(&s, r, 2) == FGO_OK && st.writes == 1);
    CHECK(fgo_local_quest_load(&s, &q) == FGO_OK && q.count == 2 && q.records[0].quest_id == 1 && q.records[1].quest_id == 7);
    r[0] = rec(0, 1, 0); r[0].best_clear_time = 120; r[1] = rec(0, 4, -1); r[2] = rec(1, 100, -1);
    CHECK(fgo_local_quest_put(&s, r, 3) == FGO_OK && st.writes == 2);
    CHECK(fgo_local_quest_load(&s, &q) == FGO_OK && q.count == 4 && q.records[0].best_clear_time == 120 && q.records[1].quest_id == 4 && q.records[3].quest_id == 100);
    CHECK(fgo_local_quest_of(&q, 0, got, 8) == 3 && got[0].quest_id == 1 && got[1].quest_id == 4 && got[2].quest_id == 7);
    CHECK(fgo_local_quest_of(&q, 1, got, 8) == 1 && got[0].quest_id == 100 && fgo_local_quest_of(&q, 5, got, 8) == 0);
    CHECK(fgo_local_quest_of(&q, 0, got, 1) == 3 && got[0].quest_id == 1);               /* the total even with less room */
    /* refused: bad records, duplicates in one put, count limits; nothing written */
    r[0] = rec(0, 1, -5); CHECK(fgo_local_quest_put(&s, r, 1) == FGO_INVALID);
    r[0] = rec(0, 9, 0); r[1] = rec(0, 9, 0); CHECK(fgo_local_quest_put(&s, r, 2) == FGO_INVALID);
    CHECK(fgo_local_quest_put(&s, r, 0) == FGO_INVALID && fgo_local_quest_put(&s, NULL, 1) == FGO_INVALID && st.writes == 2);
    /* a failed write leaves the stored progress as it was */
    st.fail = 1; r[0] = rec(0, 1, 0); r[0].best_clear_time = 1;
    CHECK(fgo_local_quest_put(&s, r, 1) == FGO_IO_ERROR); st.fail = 0;
    CHECK(fgo_local_quest_load(&s, &q) == FGO_OK && q.records[0].best_clear_time == 120);
    /* a damaged blob is refused and never overwritten */
    st.blob[12] ^= 0x10;
    CHECK(fgo_local_quest_load(&s, &q) == FGO_INVALID && fgo_local_quest_put(&s, r, 1) == FGO_INVALID && st.writes == 2);
    st.blob[12] ^= 0x10;
    /* another Master's slot is independent */
    CHECK(fgo_local_quest_load(&s2, &q) == FGO_OK && q.count == 0);
    /* a full store refuses a new quest but still replaces an existing one */
    CHECK(FGO_LOCAL_QUEST_MAX == 1000 && FGO_LOCAL_QUEST_BLOB_MAX == 33014);
    {   static fgo_quest_record many[FGO_LOCAL_QUEST_MAX];
        for (unsigned i = 0; i < FGO_LOCAL_QUEST_MAX; ++i) many[i] = rec(0, 1000 + i, -1);
        CHECK(fgo_local_quest_put(&s2, many, FGO_LOCAL_QUEST_MAX) == FGO_OK && other.bytes <= FGO_LOCAL_QUEST_BLOB_MAX);
        r[0] = rec(0, 5, -1); CHECK(fgo_local_quest_put(&s2, r, 1) == FGO_INVALID);
        r[0] = rec(0, 1000, 0); CHECK(fgo_local_quest_put(&s2, r, 1) == FGO_OK);
        CHECK(fgo_local_quest_load(&s2, &q) == FGO_OK && q.count == FGO_LOCAL_QUEST_MAX && q.records[0].best_result == 0); }

    /* the answer text: every member the image's reader 0xedbef0 requires, booleans as JSON booleans */
    CHECK(fgo_local_quest_load(&s, &q) == FGO_OK && fgo_local_quest_of(&q, 0, got, 8) == 3);
    {   const uint32_t n = fgo_local_quest_json(got, 3, text, sizeof text);
        static const char *keys[] = {"exp_mtrl_appear_list", "cmn_mtrl_appear_list", "ascnsn_mtrl_appear_list", "skl_mtrl_appear_list", "singularity_id",
            "quest_id", "is_opened", "best_result", "is_mission_all_clear", "now_mission_no", "time_for_sync", "is_qp_appear",
            "is_get_first_clear_reward", "fxd_prntng_tckt_appear_list", "quest_clear_for_mission", "best_clear_time", "best_result_rank"};
        CHECK(n > 0 && n == strlen(text) && text[0] == '[' && text[n - 1] == ']');
        for (unsigned k = 0; k < sizeof keys / sizeof *keys; ++k) { char want[64]; snprintf(want, sizeof want, "\"%s\":", keys[k]); CHECK(strstr(text, want) != NULL); }
        CHECK(strstr(text, "\"quest_id\":1,\"is_opened\":true,\"best_result\":0,") != NULL);
        CHECK(strstr(text, "\"quest_id\":4,\"is_opened\":true,\"best_result\":-1,") != NULL);
        CHECK(strstr(text, "\"best_clear_time\":120,") != NULL);
        CHECK(fgo_local_quest_json(got, 3, text, 40) == 0);                                   /* too small: nothing claimed */
        CHECK(fgo_local_quest_json(got, 0, text, sizeof text) == 2 && !strcmp(text, "[]")); }

    printf("local_quest_contract: %u checks passed\n", checks);
    return 0;
}
