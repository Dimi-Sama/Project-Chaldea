#include "local_play.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"local_play check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)

typedef struct { uint8_t blob[64]; uint64_t bytes; int present, writes, fail; } memstore;
static fgo_status mread(void *u, const char *key, void *out, uint64_t cap, uint64_t *bytes) {
    memstore *m = u;
    if (strcmp(key, FGO_LOCAL_PLAY_KEY)) return FGO_INVALID;
    if (!m->present) return FGO_UNAVAILABLE;
    if (m->bytes > cap) return FGO_INVALID;
    memcpy(out, m->blob, (size_t)m->bytes); *bytes = m->bytes;
    return FGO_OK;
}
static fgo_status mwrite(void *u, const char *key, const void *data, uint64_t bytes) {
    memstore *m = u;
    if (strcmp(key, FGO_LOCAL_PLAY_KEY) || bytes > sizeof m->blob) return FGO_INVALID;
    if (m->fail) return FGO_IO_ERROR;
    memcpy(m->blob, data, (size_t)bytes); m->bytes = bytes; m->present = 1; ++m->writes;
    return FGO_OK;
}

int main(void) {
    unsigned checks = 0;
    static memstore st, other;
    fgo_arcade_storage s = {&st, mread, mwrite}, s2 = {&other, mread, mwrite};
    fgo_local_play p, back; fgo_play_outcome o; uint8_t blob[FGO_LOCAL_PLAY_BLOB_BYTES]; uint64_t bytes = 0;

    /* never written: nothing earned yet, nothing written by a load */
    CHECK(fgo_local_play_load(&s, &p) == FGO_OK && p.master_exp == 0 && st.writes == 0);

    /* codec: round trip, exact length, magic, version, checksum */
    p.master_exp = 123456;
    CHECK(fgo_local_play_encode(&p, blob, sizeof blob, &bytes) == FGO_OK && bytes == FGO_LOCAL_PLAY_BLOB_BYTES);
    CHECK(fgo_local_play_decode(blob, bytes, &back) == FGO_OK && back.master_exp == 123456);
    CHECK(fgo_local_play_decode(blob, bytes - 1, &back) == FGO_INVALID);
    blob[9] ^= 1; CHECK(fgo_local_play_decode(blob, bytes, &back) == FGO_INVALID); blob[9] ^= 1;
    blob[4] = 2; CHECK(fgo_local_play_decode(blob, bytes, &back) == FGO_INVALID); blob[4] = 1;
    blob[0] = 'X'; CHECK(fgo_local_play_decode(blob, bytes, &back) == FGO_INVALID); blob[0] = 'F';
    CHECK(fgo_local_play_encode(&p, blob, bytes - 1, &bytes) == FGO_INVALID);

    /* the client's value is stored; the same value again writes nothing (a repeated result) */
    CHECK(fgo_local_play_put_master_exp(&s, 10, &o) == FGO_OK && o == FGO_PLAY_STORED && st.writes == 1);
    CHECK(fgo_local_play_load(&s, &p) == FGO_OK && p.master_exp == 10);
    CHECK(fgo_local_play_put_master_exp(&s, 10, &o) == FGO_OK && o == FGO_PLAY_UNCHANGED && st.writes == 1);
    /* a later battle of the same session */
    CHECK(fgo_local_play_put_master_exp(&s, 25, &o) == FGO_OK && o == FGO_PLAY_STORED && st.writes == 2);
    /* a lower value (a session that did not start from the stored EXP) never lowers the store */
    CHECK(fgo_local_play_put_master_exp(&s, 7, &o) == FGO_OK && o == FGO_PLAY_KEPT && st.writes == 2);
    CHECK(fgo_local_play_load(&s, &p) == FGO_OK && p.master_exp == 25);

    /* profiles are isolated */
    CHECK(fgo_local_play_load(&s2, &p) == FGO_OK && p.master_exp == 0 && other.writes == 0);

    /* a damaged stored blob is reported and never overwritten */
    st.blob[8] ^= 0xff;
    CHECK(fgo_local_play_load(&s, &p) == FGO_INVALID);
    CHECK(fgo_local_play_put_master_exp(&s, 99, &o) == FGO_INVALID && st.writes == 2);
    st.blob[8] ^= 0xff;

    /* a failed write is reported and leaves the stored value */
    st.fail = 1;
    CHECK(fgo_local_play_put_master_exp(&s, 40, &o) == FGO_IO_ERROR);
    st.fail = 0;
    CHECK(fgo_local_play_load(&s, &p) == FGO_OK && p.master_exp == 25);

    printf("local play data contract: %u checks passed\n", checks);
    return 0;
}
