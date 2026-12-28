/* Owned two-generation blob codec; atomicity/durability are host capabilities,
   not properties of C stdio. Payload bytes have no recovered guest ABI here. */
#include "arcade_storage.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <limits.h>
enum { HEADER_BYTES = 56, CRC_OFFSET = 44 };
static const uint8_t magic[8] = {'F','G','O','B','L','O','B','1'};
struct fgo_arcade_durable_storage {
    fgo_arcade_durable_host host;
    char profile[FGO_ARCADE_DURABLE_PROFILE_BYTES];
    uint32_t schema, busy;
    uint64_t limit, file_limit;
    fgo_arcade_durable_stats stats;
};
typedef struct {
    uint8_t *file;
    uint64_t bytes, sequence, payload_offset, payload_bytes;
    uint32_t valid, missing, corrupt;
} slot;
static int name_valid(const char *name, uint32_t capacity) {
    if (!name || !name[0]) return 0;
    for (uint32_t i = 0; i < capacity; ++i) {
        unsigned char c = (unsigned char)name[i];
        if (!c) return 1;
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return 0;
    }
    return 0;
}
static uint32_t get32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t get64(const uint8_t *p) { return get32(p) | (uint64_t)get32(p + 4) << 32; }
static void put32(uint8_t *p, uint32_t value) { for (uint32_t i = 0; i < 4; ++i) p[i] = (uint8_t)(value >> (i * 8)); }
static void put64(uint8_t *p, uint64_t value) { put32(p, (uint32_t)value); put32(p + 4, (uint32_t)(value >> 32)); }
/* CRC32 detects accidental corruption, not malicious modification or identity
   authentication. Both CRC field bytes and reserved bytes have fixed encoding. */
static uint32_t checksum(const uint8_t *p, uint64_t bytes) {
    uint32_t crc = UINT32_MAX;
    for (uint64_t i = 0; i < bytes; ++i) {
        uint8_t value = i >= CRC_OFFSET && i < CRC_OFFSET + 4 ? 0 : p[i];
        crc ^= value;
        for (uint32_t bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & (0u - (crc & 1u)));
    }
    return ~crc;
}
static fgo_status path(fgo_arcade_durable_storage *s, const char *key, uint32_t index, char out[FGO_ARCADE_DURABLE_PATH_BYTES]) {
    int n = snprintf(out, FGO_ARCADE_DURABLE_PATH_BYTES, "arcade/%s/blob.%s.%u.fgs", s->profile, key, index);
    return n > 0 && n < FGO_ARCADE_DURABLE_PATH_BYTES ? FGO_OK : FGO_INVALID;
}
/* A CRC-good unknown codec/schema or identity is a future/incompatible record,
   never permission to overwrite it. Corrupt bytes alone permit slot recovery. */
static fgo_status decode(fgo_arcade_durable_storage *s, const char *key, slot *item) {
    const uint8_t *p = item->file;
    uint64_t bytes = item->bytes;
    if (bytes < HEADER_BYTES || get32(p + CRC_OFFSET) != checksum(p, bytes)) { item->corrupt = 1; return FGO_OK; }
    if (memcmp(p, magic, 8) || get32(p + 12) != HEADER_BYTES || get32(p + 8) != FGO_ARCADE_DURABLE_VERSION ||
        get32(p + 40) != s->schema || get64(p + 48)) return FGO_INVALID;
    uint32_t key_bytes = get32(p + 32), profile_bytes = get32(p + 36);
    uint64_t payload_bytes = get64(p + 24), sequence = get64(p + 16);
    if (!key_bytes || key_bytes >= FGO_ARCADE_KEY_BYTES || !profile_bytes || profile_bytes >= FGO_ARCADE_DURABLE_PROFILE_BYTES ||
        !sequence || payload_bytes > s->limit || HEADER_BYTES + (uint64_t)key_bytes + profile_bytes + payload_bytes != bytes) {
        item->corrupt = 1; return FGO_OK;
    }
    if (key_bytes != strlen(key) || profile_bytes != strlen(s->profile) ||
        memcmp(p + HEADER_BYTES, s->profile, profile_bytes) || memcmp(p + HEADER_BYTES + profile_bytes, key, key_bytes)) return FGO_INVALID;
    item->sequence = sequence;
    item->payload_bytes = payload_bytes;
    item->payload_offset = HEADER_BYTES + profile_bytes + key_bytes;
    item->valid = 1;
    return FGO_OK;
}
static void release_slots(slot items[2]) { free(items[0].file); free(items[1].file); }
static fgo_status load(fgo_arcade_durable_storage *s, const char *key, slot items[2], uint32_t *selected) {
    *selected = 2;
    for (uint32_t i = 0; i < 2; ++i) {
        char relative[FGO_ARCADE_DURABLE_PATH_BYTES];
        fgo_status status = path(s, key, i, relative);
        if (status) return status;
        items[i].file = malloc((size_t)s->file_limit);
        /* Storage UNAVAILABLE means missing to the arcade service. An
           allocation failure must not make an existing record appear absent. */
        if (!items[i].file) return FGO_IO_ERROR;
        status = s->host.read_file(s->host.user, relative, items[i].file, s->file_limit, &items[i].bytes);
        if (status == FGO_UNAVAILABLE) { items[i].missing = 1; continue; }
        if (status) { ++s->stats.host_errors; return status; }
        if (items[i].bytes > s->file_limit) { ++s->stats.host_errors; return FGO_IO_ERROR; }
        status = decode(s, key, &items[i]);
        if (status) return status;
        if (items[i].corrupt) ++s->stats.invalid_slots;
    }
    if (items[0].valid && items[1].valid && items[0].sequence == items[1].sequence) {
        /* Equal generation is acceptable only for the exact same record. */
        if (items[0].bytes != items[1].bytes || memcmp(items[0].file, items[1].file, (size_t)items[0].bytes)) return FGO_IO_ERROR;
    }
    if (items[0].valid) *selected = 0;
    if (items[1].valid && (*selected == 2 || items[1].sequence > items[*selected].sequence)) *selected = 1;
    if (*selected == 2) {
        if (items[0].missing && items[1].missing) return FGO_OK;
        return FGO_IO_ERROR;
    }
    if (items[1 - *selected].corrupt) ++s->stats.recovered;
    s->stats.latest_sequence = items[*selected].sequence;
    return FGO_OK;
}
static fgo_status read_blob(void *user, const char *key, void *out, uint64_t capacity, uint64_t *bytes) {
    fgo_arcade_durable_storage *s = user;
    if (!s || s->busy || !name_valid(key, FGO_ARCADE_KEY_BYTES) || !bytes || (capacity && !out)) return FGO_INVALID;
    s->busy = 1; ++s->stats.reads;
    slot items[2] = {{0}}; uint32_t selected;
    fgo_status status = load(s, key, items, &selected);
    if (!status && selected == 2) { ++s->stats.missing; status = FGO_UNAVAILABLE; }
    if (!status && items[selected].payload_bytes > capacity) status = FGO_INVALID;
    if (!status) {
        if (items[selected].payload_bytes) memcpy(out, items[selected].file + items[selected].payload_offset, (size_t)items[selected].payload_bytes);
        *bytes = items[selected].payload_bytes;
    }
    release_slots(items); s->busy = 0;
    return status;
}
static fgo_status write_blob(void *user, const char *key, const void *data, uint64_t bytes) {
    fgo_arcade_durable_storage *s = user;
    if (!s || s->busy || !name_valid(key, FGO_ARCADE_KEY_BYTES) || (bytes && !data) || bytes > s->limit) return FGO_INVALID;
    s->busy = 1; ++s->stats.writes;
    slot items[2] = {{0}}; uint32_t selected;
    fgo_status status = load(s, key, items, &selected);
    uint8_t *record = NULL;
    if (status) goto done;
    uint64_t previous = selected == 2 ? 0 : items[selected].sequence;
    if (previous == UINT64_MAX) { status = FGO_UNAVAILABLE; goto done; }
    uint32_t destination = selected == 2 ? 0 : 1 - selected;
    uint32_t profile_bytes = (uint32_t)strlen(s->profile), key_bytes = (uint32_t)strlen(key);
    uint64_t count = HEADER_BYTES + profile_bytes + key_bytes + bytes;
    record = calloc(1, (size_t)count);
    if (!record) { status = FGO_UNAVAILABLE; goto done; }
    memcpy(record, magic, 8); put32(record + 8, FGO_ARCADE_DURABLE_VERSION); put32(record + 12, HEADER_BYTES);
    put64(record + 16, previous + 1); put64(record + 24, bytes); put32(record + 32, key_bytes);
    put32(record + 36, profile_bytes); put32(record + 40, s->schema);
    memcpy(record + HEADER_BYTES, s->profile, profile_bytes);
    memcpy(record + HEADER_BYTES + profile_bytes, key, key_bytes);
    if (bytes) memcpy(record + HEADER_BYTES + profile_bytes + key_bytes, data, (size_t)bytes);
    put32(record + CRC_OFFSET, checksum(record, count));
    char relative[FGO_ARCADE_DURABLE_PATH_BYTES];
    status = path(s, key, destination, relative);
    if (!status) status = s->host.replace_durable(s->host.user, relative, record, count);
    if (!status) { ++s->stats.committed; s->stats.latest_sequence = previous + 1; }
    else ++s->stats.host_errors;
done:
    free(record); release_slots(items); s->busy = 0;
    return status;
}
fgo_status fgo_arcade_durable_create(const fgo_arcade_durable_desc *d, fgo_arcade_durable_storage **out, fgo_arcade_storage *api) {
    if (!out || !api) return FGO_INVALID;
    *out = NULL; memset(api, 0, sizeof *api);
    if (!d || d->interface_version != FGO_ARCADE_DURABLE_VERSION || !d->payload_schema ||
        !name_valid(d->profile, FGO_ARCADE_DURABLE_PROFILE_BYTES) || !strcmp(d->profile, ".") || !strcmp(d->profile, "..") ||
        d->host.interface_version != FGO_ARCADE_DURABLE_VERSION) return FGO_INVALID;
    if (!d->host.read_file || !d->host.replace_durable) return FGO_UNAVAILABLE;
    uint64_t maximum = FGO_ARCADE_DURABLE_FILE_LIMIT - HEADER_BYTES - (FGO_ARCADE_DURABLE_PROFILE_BYTES - 1) - (FGO_ARCADE_KEY_BYTES - 1);
    uint64_t limit = d->max_blob_bytes ? d->max_blob_bytes : maximum;
    if (limit > maximum || FGO_ARCADE_DURABLE_FILE_LIMIT > SIZE_MAX) return FGO_INVALID;
    fgo_arcade_durable_storage *s = calloc(1, sizeof *s);
    if (!s) return FGO_UNAVAILABLE;
    s->host = d->host; strcpy(s->profile, d->profile); s->schema = d->payload_schema; s->limit = limit;
    s->file_limit = HEADER_BYTES + strlen(s->profile) + FGO_ARCADE_KEY_BYTES - 1 + limit;
    *api = (fgo_arcade_storage){s, read_blob, write_blob}; *out = s;
    return FGO_OK;
}
fgo_status fgo_arcade_durable_stats_get(fgo_arcade_durable_storage *s, fgo_arcade_durable_stats *out) {
    if (!s || !out || s->busy) return FGO_INVALID;
    *out = s->stats; return FGO_OK;
}
fgo_status fgo_arcade_durable_destroy(fgo_arcade_durable_storage *s) {
    if (!s || s->busy) return FGO_INVALID;
    free(s); return FGO_OK;
}
