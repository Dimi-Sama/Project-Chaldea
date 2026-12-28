/* Portable codec/recovery fixture with an OWNED synthetic atomic host. This
   proves the adapter contract, not native filesystem durability. No game data. */
#include "arcade_storage.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "arcade storage line%d: %s\n", __LINE__, #x); goto failed; } ++checks; } while (0)
typedef struct { char path[FGO_ARCADE_DURABLE_PATH_BYTES]; uint8_t *data; uint64_t bytes; } file;
typedef struct {
    file files[16]; uint32_t count, reads, replaces, fail_before, fail_after, reenter;
    const char *fail_path;
    fgo_arcade_storage api;
    fgo_arcade_durable_storage *owner;
    uint32_t reentry_blocked;
} host;
static file *find(host *h, const char *path) {
    for (uint32_t i = 0; i < h->count; ++i) if (!strcmp(h->files[i].path, path)) return &h->files[i];
    return NULL;
}
static fgo_status read_file(void *user, const char *path, void *out, uint64_t capacity, uint64_t *bytes) {
    host *h = user; ++h->reads;
    if (h->reenter) {
        h->reenter = 0; uint8_t value = 0; uint64_t length = 0; fgo_arcade_durable_stats stats;
        if (h->api.read(h->api.user, "backup.00", &value, 1, &length) == FGO_INVALID &&
            fgo_arcade_durable_destroy(h->owner) == FGO_INVALID && fgo_arcade_durable_stats_get(h->owner, &stats) == FGO_INVALID) ++h->reentry_blocked;
    }
    if (h->fail_path && !strcmp(path, h->fail_path)) return FGO_IO_ERROR;
    file *f = find(h, path); if (!f) return FGO_UNAVAILABLE;
    if (f->bytes > capacity) return FGO_IO_ERROR;
    if (f->bytes) memcpy(out, f->data, (size_t)f->bytes);
    *bytes = f->bytes; return FGO_OK;
}
static fgo_status replace(void *user, const char *path, const void *data, uint64_t bytes) {
    host *h = user; ++h->replaces;
    if (h->fail_before) { --h->fail_before; return FGO_IO_ERROR; }
    file *f = find(h, path);
    if (!f) { if (h->count == 16) return FGO_UNAVAILABLE; f = &h->files[h->count++]; strcpy(f->path, path); }
    uint8_t *copy = malloc((size_t)bytes); if (!copy) return FGO_UNAVAILABLE;
    memcpy(copy, data, (size_t)bytes); free(f->data); f->data = copy; f->bytes = bytes;
    /* A reported post-replace flush failure is genuinely an uncertain commit:
       the new complete record is visible, but no success/durability is claimed. */
    if (h->fail_after) { --h->fail_after; return FGO_IO_ERROR; }
    return FGO_OK;
}
static void clear(host *h) { for (uint32_t i = 0; i < h->count; ++i) free(h->files[i].data); memset(h, 0, sizeof *h); }
static uint32_t crc(const uint8_t *p, uint64_t n, int envelope) {
    uint32_t table[256];
    for (uint32_t i = 0; i < 256; ++i) { uint32_t v = i; for (unsigned bit = 0; bit < 8; ++bit) v = (v & 1) ? (v >> 1) ^ UINT32_C(0xedb88320) : v >> 1; table[i] = v; }
    uint32_t value = UINT32_MAX;
    for (uint64_t i = 0; i < n; ++i) { uint8_t b = envelope && i >= 44 && i < 48 ? 0 : p[i]; value = table[(value ^ b) & 255] ^ (value >> 8); }
    return ~value;
}
static void put32(uint8_t *p, uint32_t value) { for (unsigned i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (i * 8)); }
static void recalculate(file *f) { put32(f->data + 44, crc(f->data, f->bytes, 1)); }
int main(void) {
    unsigned checks = 0; int result = 1; host h = {0}; fgo_arcade_durable_storage *storage = NULL; fgo_arcade_storage api = {0};
    fgo_arcade_durable_desc desc = {1, 1, "owned", 64, {1, &h, read_file, replace}};
    fgo_arcade_durable_desc invalid = desc;
    invalid.host.replace_durable = NULL;
    CHECK(fgo_arcade_durable_create(&invalid, &storage, &api) == FGO_UNAVAILABLE && !storage && !api.user && !api.read && !api.write);
    invalid = desc; invalid.profile = ".."; CHECK(fgo_arcade_durable_create(&invalid, &storage, &api) == FGO_INVALID);
    invalid.profile = "."; CHECK(fgo_arcade_durable_create(&invalid, &storage, &api) == FGO_INVALID);
    invalid.profile = "../escape"; CHECK(fgo_arcade_durable_create(&invalid, &storage, &api) == FGO_INVALID);
    invalid = desc; invalid.payload_schema = 0; CHECK(fgo_arcade_durable_create(&invalid, &storage, &api) == FGO_INVALID);
    invalid = desc; invalid.max_blob_bytes = UINT64_MAX; CHECK(fgo_arcade_durable_create(&invalid, &storage, &api) == FGO_INVALID);
    CHECK(fgo_arcade_durable_create(&desc, &storage, &api) == FGO_OK && storage && api.user == storage && api.read && api.write);
    h.api = api; h.owner = storage;
    CHECK(crc((const uint8_t *)"123456789", 9, 0) == UINT32_C(0xcbf43926));
    uint8_t out[64]; memset(out, 0xa5, sizeof out); uint64_t bytes = 777;
    CHECK(api.read(api.user, "backup.00", out, sizeof out, &bytes) == FGO_UNAVAILABLE && bytes == 777 && out[0] == 0xa5);
    CHECK(api.write(api.user, "../escape", "x", 1) == FGO_INVALID);
    CHECK(api.write(api.user, "UPPER", "x", 1) == FGO_INVALID);
    CHECK(api.write(api.user, "backup.00", out, 65) == FGO_INVALID);
    CHECK(!h.count && !h.replaces);
    const uint8_t first[] = {1, 2, 3, 4}, second[] = {8, 7, 6, 5}, third[] = {0x11, 0x22, 0x33, 0x44};
    CHECK(api.write(api.user, "backup.00", first, sizeof first) == FGO_OK);
    file *a = find(&h, "arcade/owned/blob.backup.00.0.fgs"); CHECK(a && h.count == 1 && a->bytes == 56 + 5 + 9 + 4);
    CHECK(!memcmp(a->data, "FGOBLOB1", 8) && a->data[8] == 1 && a->data[12] == 56 && a->data[16] == 1 &&
          a->data[24] == 4 && a->data[32] == 9 && a->data[36] == 5 && a->data[40] == 1 && !memcmp(a->data + 56, "ownedbackup.00", 14));
    CHECK(api.read(api.user, "backup.00", out, sizeof out, &bytes) == FGO_OK && bytes == 4 && !memcmp(out, first, 4));
    memset(out, 0xa5, sizeof out); bytes = 777;
    CHECK(api.read(api.user, "backup.00", out, 3, &bytes) == FGO_INVALID && bytes == 777 && out[0] == 0xa5);
    CHECK(api.write(api.user, "backup.00", second, sizeof second) == FGO_OK);
    file *b = find(&h, "arcade/owned/blob.backup.00.1.fgs"); CHECK(b && h.count == 2 && b->data[16] == 2);
    CHECK(fgo_arcade_durable_destroy(storage) == FGO_OK); storage = NULL;
    CHECK(fgo_arcade_durable_create(&desc, &storage, &api) == FGO_OK); h.api = api; h.owner = storage;
    CHECK(api.read(api.user, "backup.00", out, sizeof out, &bytes) == FGO_OK && !memcmp(out, second, 4));
    uint32_t replacements = h.replaces;
    /* A failure on either slot propagates; a valid old slot is not an access
       workaround. No output bytes or sequence write is permitted. */
    h.fail_path = b->path; memset(out, 0xa5, sizeof out); bytes = 777;
    CHECK(api.read(api.user, "backup.00", out, sizeof out, &bytes) == FGO_IO_ERROR && out[0] == 0xa5 && bytes == 777);
    CHECK(api.write(api.user, "backup.00", third, 4) == FGO_IO_ERROR && h.replaces == replacements); h.fail_path = NULL;
    /* Genuine corruption of the owned newest record recovers verified first. */
    b->data[b->bytes - 1] ^= 1;
    CHECK(api.read(api.user, "backup.00", out, sizeof out, &bytes) == FGO_OK && !memcmp(out, first, 4));
    fgo_arcade_durable_stats stats = {0}; CHECK(fgo_arcade_durable_stats_get(storage, &stats) == FGO_OK && stats.recovered && stats.invalid_slots && stats.host_errors == 2);
    CHECK(api.write(api.user, "backup.00", second, 4) == FGO_OK && b->data[16] == 2);
    uint64_t saved_size = b->bytes; b->bytes = 12;
    CHECK(api.read(api.user, "backup.00", out, sizeof out, &bytes) == FGO_OK && !memcmp(out, first, 4)); b->bytes = saved_size;
    CHECK(api.write(api.user, "backup.00", third, 4) == FGO_OK && a->data[16] == 3);
    h.fail_before = 1; replacements = h.replaces;
    CHECK(api.write(api.user, "backup.00", first, 4) == FGO_IO_ERROR && h.replaces == replacements + 1);
    CHECK(api.read(api.user, "backup.00", out, sizeof out, &bytes) == FGO_OK && !memcmp(out, third, 4));
    CHECK(fgo_arcade_durable_stats_get(storage, &stats) == FGO_OK); uint64_t committed = stats.committed;
    h.fail_after = 1;
    CHECK(api.write(api.user, "backup.00", second, 4) == FGO_IO_ERROR);
    CHECK(fgo_arcade_durable_stats_get(storage, &stats) == FGO_OK && stats.committed == committed);
    CHECK(api.read(api.user, "backup.00", out, sizeof out, &bytes) == FGO_OK && !memcmp(out, second, 4) && b->data[16] == 4);
    h.reenter = 1; CHECK(api.read(api.user, "backup.00", out, sizeof out, &bytes) == FGO_OK && h.reentry_blocked == 1);
    /* CRC-good future schema/header remains unsupported, never overwritten. */
    put32(b->data + 40, 2); recalculate(b); replacements = h.replaces;
    CHECK(api.read(api.user, "backup.00", out, sizeof out, &bytes) == FGO_INVALID);
    CHECK(api.write(api.user, "backup.00", first, 4) == FGO_INVALID && h.replaces == replacements);
    put32(b->data + 40, 1); put32(b->data + 8, 2); recalculate(b);
    CHECK(api.write(api.user, "backup.00", first, 4) == FGO_INVALID && h.replaces == replacements);
    put32(b->data + 8, 1); put32(b->data + 12, 64); recalculate(b);
    CHECK(api.write(api.user, "backup.00", first, 4) == FGO_INVALID && h.replaces == replacements);
    put32(b->data + 12, 56); b->data[56] = 'x'; recalculate(b);
    CHECK(api.write(api.user, "backup.00", first, 4) == FGO_INVALID && h.replaces == replacements);
    b->data[56] = 'o'; recalculate(b);
    CHECK(api.read(api.user, "backup.00", out, sizeof out, &bytes) == FGO_OK && !memcmp(out, second, 4));
    /* Equal generations with conflicting records are ambiguous. */
    a->data[16] = 4; recalculate(a);
    CHECK(api.read(api.user, "backup.00", out, sizeof out, &bytes) == FGO_IO_ERROR);
    a->data[16] = 3; recalculate(a);
    memset(b->data + 16, 0xff, 8); recalculate(b);
    CHECK(api.read(api.user, "backup.00", out, sizeof out, &bytes) == FGO_OK && !memcmp(out, second, 4));
    CHECK(api.write(api.user, "backup.00", first, 4) == FGO_UNAVAILABLE && h.replaces == replacements);
    memset(b->data + 16, 0, 8); b->data[16] = 4; recalculate(b);
    /* Two damaged generations fail; no fabricated empty backup is returned. */
    a->data[a->bytes - 1] ^= 1; b->data[b->bytes - 1] ^= 1; memset(out, 0xa5, sizeof out); bytes = 777;
    CHECK(api.read(api.user, "backup.00", out, sizeof out, &bytes) == FGO_IO_ERROR && out[0] == 0xa5 && bytes == 777);
    CHECK(api.write(api.user, "backup.00", first, 4) == FGO_IO_ERROR && h.replaces == replacements);
    CHECK(api.write(api.user, "empty", NULL, 0) == FGO_OK);
    CHECK(api.read(api.user, "empty", NULL, 0, &bytes) == FGO_OK && bytes == 0);
    CHECK(api.write(api.user, "con", first, 4) == FGO_OK && find(&h, "arcade/owned/blob.con.0.fgs"));
    CHECK(fgo_arcade_durable_destroy(storage) == FGO_OK); storage = NULL;
    clear(&h); result = 0;
    printf("PASS: %u checks; owned synthetic atomic-host blob codec, restart recovery, schema/checksum/key isolation, uncertain commit and access-failure propagation; native durability not claimed\n", checks);
failed:
    if (storage) fgo_arcade_durable_destroy(storage);
    clear(&h); return result;
}
