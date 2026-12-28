#include "local_profile.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do{++checks;if(!(x)){fprintf(stderr,"local_profile check %u line %d: %s\n",checks,__LINE__,#x);return 1;}}while(0)

typedef struct { uint8_t blob[64]; uint64_t bytes; int present, writes, fail_write; } memstore;
static fgo_status mread(void *u, const char *key, void *out, uint64_t cap, uint64_t *bytes) {
    memstore *m = u;
    if (strcmp(key, FGO_LOCAL_PROFILE_KEY)) return FGO_INVALID;
    if (!m->present) return FGO_UNAVAILABLE;
    if (m->bytes > cap) return FGO_INVALID;
    memcpy(out, m->blob, (size_t)m->bytes); *bytes = m->bytes;
    return FGO_OK;
}
static fgo_status mwrite(void *u, const char *key, const void *data, uint64_t bytes) {
    memstore *m = u;
    if (strcmp(key, FGO_LOCAL_PROFILE_KEY) || bytes > sizeof m->blob) return FGO_INVALID;
    if (m->fail_write) return FGO_IO_ERROR;
    memcpy(m->blob, data, (size_t)bytes); m->bytes = bytes; m->present = 1; ++m->writes;
    return FGO_OK;
}
static uint64_t entropy_calls;
static uint64_t entropy(void *u) { (void)u; ++entropy_calls; return UINT64_C(0x123456789abcdef0); }

int main(void) {
    unsigned checks = 0;
    memstore m = {{0}, 0, 0, 0, 0};
    fgo_local_profile_desc d = {FGO_LOCAL_PROFILE_VERSION, {&m, mread, mwrite}, entropy, NULL};
    fgo_local_profile *p = NULL, *q = NULL;
    fgo_local_identity a, b;

    /* creation: once, persisted, stable across reopen, entropy not consulted again */
    CHECK(fgo_local_profile_open(NULL, &p) == FGO_INVALID);
    d.interface_version = 2; CHECK(fgo_local_profile_open(&d, &p) == FGO_INVALID && !p); d.interface_version = 1;
    CHECK(fgo_local_profile_open(&d, &p) == FGO_OK && p && m.writes == 1 && entropy_calls == 1);
    CHECK(fgo_local_profile_identity(p, &a) == FGO_OK && fgo_local_identity_valid(&a));
    CHECK(a.profile_id >= 0x10000000u && a.profile_id <= 0x7ffffffeu);
    CHECK(fgo_local_profile_open(&d, &q) == FGO_OK && m.writes == 1 && entropy_calls == 1);
    CHECK(fgo_local_profile_identity(q, &b) == FGO_OK && !memcmp(&a, &b, sizeof a));
    fgo_local_profile_close(p); fgo_local_profile_close(q);

    /* the code is a local, zero-prefixed packed-decimal rendering: never a plausible production code */
    for (int i = 0; i < 6; ++i) CHECK(a.code[i] == 0);
    for (int i = 6; i < 10; ++i) CHECK((a.code[i] >> 4) <= 9 && (a.code[i] & 15) <= 9);
    fgo_local_identity fixed; fgo_local_identity_from_id(0x12345678u, &fixed); /* 305419896 -> 05419896 */
    CHECK(fixed.code[6] == 0x05 && fixed.code[7] == 0x41 && fixed.code[8] == 0x98 && fixed.code[9] == 0x96);
    fixed.code[9] ^= 1; CHECK(!fgo_local_identity_valid(&fixed));
    fgo_local_identity zero; fgo_local_identity_from_id(0, &zero); CHECK(!fgo_local_identity_valid(&zero));
    fgo_local_identity_from_id(0xffffffffu, &zero); CHECK(!fgo_local_identity_valid(&zero));

    /* damage is explicit and never repaired by overwrite */
    memstore bad = m; bad.blob[9] ^= 0x40;
    fgo_local_profile_desc bd = d; bd.storage.user = &bad;
    CHECK(fgo_local_profile_open(&bd, &q) == FGO_INVALID && !q && bad.writes == m.writes);
    bad = m; bad.bytes = 31; CHECK(fgo_local_profile_open(&bd, &q) == FGO_INVALID);
    bad = m; bad.blob[4] = 2; CHECK(fgo_local_profile_open(&bd, &q) == FGO_INVALID);

    /* first creation needs an entropy source; a failing store reports the failure and keeps nothing */
    memstore empty = {{0}, 0, 0, 0, 0};
    fgo_local_profile_desc ed = d; ed.storage.user = &empty; ed.entropy = NULL;
    CHECK(fgo_local_profile_open(&ed, &q) == FGO_UNAVAILABLE && !empty.present);
    ed.entropy = entropy; empty.fail_write = 1;
    CHECK(fgo_local_profile_open(&ed, &q) == FGO_IO_ERROR && !q && !empty.present);

    /* reader: the unit contract */
    fgo_local_reader_policy pol = {1, 3000};
    fgo_local_reader *r = NULL;
    CHECK(fgo_local_reader_create(&a, &pol, &r) == FGO_OK && r);
    fgo_local_card c;
    CHECK(fgo_local_reader_active(r, 0) && fgo_local_reader_ready(r, 0) && fgo_local_reader_connected(r, 0));
    CHECK(!fgo_local_reader_busy(r, 0) && !fgo_local_reader_has_error(r, 0) && !fgo_local_reader_confirm_pending(r, 0));
    fgo_local_reader_card(r, 0, &c);
    CHECK(!c.valid && c.aime_id == 0xffffffffu); /* nothing presented yet */
    CHECK(!fgo_local_reader_cancel(r, 1)); /* nothing to cancel while idle */

    CHECK(fgo_local_reader_start(r, 0, 1000) == 1);
    CHECK(fgo_local_reader_busy(r, 1000) && !fgo_local_reader_start(r, 0, 1100)); /* refused while busy */
    fgo_local_reader_card(r, 3999, &c); CHECK(c.aime_id == 0xffffffffu && fgo_local_reader_busy(r, 3999));
    fgo_local_reader_card(r, 4000, &c); /* 3000 ns after the poll began */
    CHECK(!fgo_local_reader_busy(r, 4000) && c.aime_id == a.profile_id && !memcmp(c.access_code, a.code, 10));
    CHECK(!c.valid && !c.mobile && !c.sega_id_registered);
    for (int i = 0; i < FGO_LOCAL_OFFLINE_ID_BYTES; ++i) CHECK(c.offline_id[i] == 0);
    CHECK(!fgo_local_reader_has_error(r, 4000) && !fgo_local_reader_error(r, 4000));
    fgo_local_reader_stats s; fgo_local_reader_stats_get(r, &s);
    CHECK(s.state == FGO_READER_IDLE && s.sub == 1 && s.presentations == 1 && s.starts == 1 && s.starts_refused == 1);
    /* time never goes backwards; an older query does not undo anything */
    fgo_local_reader_update(r, 10); fgo_local_reader_card(r, 10, &c); CHECK(c.aime_id == a.profile_id);

    /* a new start clears the record; cancel ends idle with nothing presented */
    CHECK(fgo_local_reader_start(r, 1, 5000) == 1);
    fgo_local_reader_card(r, 5000, &c); CHECK(c.aime_id == 0xffffffffu && fgo_local_reader_busy(r, 5000));
    CHECK(fgo_local_reader_cancel(r, 5100) == 1 && !fgo_local_reader_busy(r, 5100));
    fgo_local_reader_card(r, 9000, &c); CHECK(c.aime_id == 0xffffffffu);
    fgo_local_reader_stats_get(r, &s); CHECK(s.cancels == 1 && s.presentations == 1);
    /* confirmation is never entered locally: pending is false and an answer is refused */
    CHECK(!fgo_local_reader_confirm_pending(r, 9000) && !fgo_local_reader_confirm_kind(r, 9000) && !fgo_local_reader_confirm_answer(r, 1, 9000));
    fgo_local_reader_destroy(r);

    /* a reader that never presents only waits */
    fgo_local_reader_policy never = {1, UINT64_MAX};
    CHECK(fgo_local_reader_create(&a, &never, &r) == FGO_OK);
    CHECK(fgo_local_reader_start(r, 0, 0) && fgo_local_reader_busy(r, UINT64_C(1) << 60));
    fgo_local_reader_destroy(r);
    /* an immediate reader presents on start */
    fgo_local_reader_policy now0 = {1, 0};
    CHECK(fgo_local_reader_create(&a, &now0, &r) == FGO_OK && fgo_local_reader_start(r, 0, 7) && !fgo_local_reader_busy(r, 7));
    fgo_local_reader_destroy(r);
    /* invalid inputs */
    CHECK(fgo_local_reader_create(&zero, &pol, &r) == FGO_INVALID && !r);
    pol.interface_version = 9; CHECK(fgo_local_reader_create(&a, &pol, &r) == FGO_INVALID);
    printf("local_profile: %u checks passed\n", checks);
    return 0;
}
