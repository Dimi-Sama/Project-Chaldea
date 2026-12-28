#include "language_pack.h"
#include <stdlib.h>
#include <string.h>

/* ---- a small JSON reader for an array of flat objects with string values ---- */
typedef struct { const char *p, *end; char *out; size_t out_used, out_cap; } reader;
static void skip(reader *r) { while (r->p < r->end && (*r->p == ' ' || *r->p == '\t' || *r->p == '\r' || *r->p == '\n')) ++r->p; }
static int put_utf8(reader *r, uint32_t c) {
    char b[4]; size_t n;
    if (c < 0x80) { b[0] = (char)c; n = 1; }
    else if (c < 0x800) { b[0] = (char)(0xc0 | c >> 6); b[1] = (char)(0x80 | (c & 0x3f)); n = 2; }
    else if (c < 0x10000) { b[0] = (char)(0xe0 | c >> 12); b[1] = (char)(0x80 | ((c >> 6) & 0x3f)); b[2] = (char)(0x80 | (c & 0x3f)); n = 3; }
    else { b[0] = (char)(0xf0 | c >> 18); b[1] = (char)(0x80 | ((c >> 12) & 0x3f)); b[2] = (char)(0x80 | ((c >> 6) & 0x3f)); b[3] = (char)(0x80 | (c & 0x3f)); n = 4; }
    if (r->out_used + n > r->out_cap) return 0;
    memcpy(r->out + r->out_used, b, n); r->out_used += n; return 1;
}
static int hex4(const char *p, uint32_t *v) {
    *v = 0;
    for (int i = 0; i < 4; ++i) {
        const char c = p[i]; *v <<= 4;
        if (c >= '0' && c <= '9') *v |= (uint32_t)(c - '0'); else if (c >= 'a' && c <= 'f') *v |= (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') *v |= (uint32_t)(c - 'A' + 10); else return 0;
    }
    return 1;
}
/* a string into the storage; *start / *length describe it (NUL appended) */
static int string(reader *r, size_t *start, size_t *length) {
    skip(r);
    if (r->p >= r->end || *r->p != '"') return 0;
    ++r->p; *start = r->out_used;
    while (r->p < r->end && *r->p != '"') {
        if ((unsigned char)*r->p < 0x20) return 0;
        if (*r->p != '\\') { if (r->out_used >= r->out_cap) return 0; r->out[r->out_used++] = *r->p++; continue; }
        if (++r->p >= r->end) return 0;
        uint32_t c;
        switch (*r->p) {
        case '"': c = '"'; break; case '\\': c = '\\'; break; case '/': c = '/'; break;
        case 'b': c = 8; break; case 'f': c = 12; break; case 'n': c = 10; break; case 'r': c = 13; break; case 't': c = 9; break;
        case 'u':
            if (r->end - r->p < 5 || !hex4(r->p + 1, &c)) return 0;
            r->p += 4;
            if (c >= 0xd800 && c < 0xdc00) {                       /* surrogate pair */
                uint32_t lo;
                if (r->end - r->p < 7 || r->p[1] != '\\' || r->p[2] != 'u' || !hex4(r->p + 3, &lo) || lo < 0xdc00 || lo > 0xdfff) return 0;
                c = 0x10000 + ((c - 0xd800) << 10) + (lo - 0xdc00); r->p += 6;
            } else if (c >= 0xdc00 && c < 0xe000) return 0;
            break;
        default: return 0;
        }
        ++r->p;
        if (!put_utf8(r, c)) return 0;
    }
    if (r->p >= r->end) return 0;
    ++r->p;
    if (r->out_used >= r->out_cap) return 0;
    *length = r->out_used - *start; r->out[r->out_used++] = 0;
    return 1;
}
static int expect(reader *r, char c) { skip(r); if (r->p < r->end && *r->p == c) { ++r->p; return 1; } return 0; }

static const char KEY_ORIGINAL[] = "\xe5\x8e\x9f\xe6\x96\x87";   /* 原文 */
static const char KEY_TRANSLATED[] = "\xe8\xaf\x91\xe6\x96\x87"; /* 译文 */

fgo_status fgo_lang_strings_parse(const char *json, size_t bytes, fgo_lang_strings *out) {
    if (!json || !out) return FGO_INVALID;
    memset(out, 0, sizeof *out);
    reader r = {json, json + bytes, NULL, 0, bytes + 16};
    if (bytes >= 3 && (unsigned char)json[0] == 0xef && (unsigned char)json[1] == 0xbb && (unsigned char)json[2] == 0xbf) r.p += 3;
    r.out = malloc(r.out_cap);
    out->capacity = 1024; out->items = malloc(sizeof *out->items * out->capacity);
    if (!r.out || !out->items) { free(r.out); free(out->items); memset(out, 0, sizeof *out); return FGO_UNAVAILABLE; }
    typedef struct { size_t id, id_len, original, original_len, translated, translated_len; int have; } pending;
    pending *list = malloc(sizeof *list * out->capacity);
    if (!list) { free(r.out); free(out->items); memset(out, 0, sizeof *out); return FGO_UNAVAILABLE; }
    uint32_t count = 0;
    if (!expect(&r, '[')) goto bad;
    skip(&r);
    if (r.p < r.end && *r.p == ']') { ++r.p; goto done; }
    for (;;) {
        pending e; memset(&e, 0, sizeof e);
        if (!expect(&r, '{')) goto bad;
        for (;;) {
            size_t ks, kl, vs, vl;
            if (!string(&r, &ks, &kl) || !expect(&r, ':') || !string(&r, &vs, &vl)) goto bad;
            const char *k = r.out + ks;
            if (kl == 2 && !memcmp(k, "id", 2)) { e.id = vs; e.id_len = vl; e.have |= 1; }
            else if (kl == sizeof KEY_ORIGINAL - 1 && !memcmp(k, KEY_ORIGINAL, kl)) { e.original = vs; e.original_len = vl; e.have |= 2; }
            else if (kl == sizeof KEY_TRANSLATED - 1 && !memcmp(k, KEY_TRANSLATED, kl)) { e.translated = vs; e.translated_len = vl; e.have |= 4; }
            if (expect(&r, ',')) continue;
            if (expect(&r, '}')) break;
            goto bad;
        }
        if (e.have != 7) goto bad;
        if (count == out->capacity) {
            const uint32_t cap = out->capacity * 2;
            pending *nl = realloc(list, sizeof *list * cap); if (!nl) goto bad; list = nl;
            fgo_lang_string *ni = realloc(out->items, sizeof *out->items * cap); if (!ni) goto bad; out->items = ni;
            out->capacity = cap;
        }
        list[count++] = e;
        if (expect(&r, ',')) continue;
        if (expect(&r, ']')) break;
        goto bad;
    }
done:
    skip(&r);
    if (r.p != r.end) goto bad;
    for (uint32_t i = 0; i < count; ++i) {
        const pending *e = &list[i];
        const char *id = r.out + e->id;
        const char *bar = strstr(id, "||");
        if (!bar) goto bad;
        out->items[i].file_offset = 0xffffffffu;                   /* another file than ago.exe: kept, never applied */
        if (bar - id == 7 && !memcmp(id, "ago.exe", 7)) {
            char *end = NULL; const unsigned long v = strtoul(bar + 2, &end, 10);
            if (end == bar + 2 || *end || v >= 0xffffffffu) goto bad;
            out->items[i].file_offset = (uint32_t)v;
        }
        out->items[i].original = r.out + e->original; out->items[i].original_bytes = (uint32_t)e->original_len;
        out->items[i].translated = r.out + e->translated; out->items[i].translated_bytes = (uint32_t)e->translated_len;
    }
    free(list);
    out->count = count; out->storage = r.out;
    return FGO_OK;
bad:
    free(list); free(r.out); free(out->items); memset(out, 0, sizeof *out);
    return FGO_INVALID;
}

void fgo_lang_strings_free(fgo_lang_strings *s) {
    if (!s) return;
    free(s->items); free(s->storage); memset(s, 0, sizeof *s);
}

/* file offset -> image offset through the image's own section table; 0 when outside every section's raw data */
static int image_offset(const uint8_t *image, uint64_t bytes, uint32_t file_offset, uint32_t length, uint64_t *at) {
    if (bytes < 0x400) return 0;
    uint32_t lfanew; memcpy(&lfanew, image + 0x3c, 4);
    if ((uint64_t)lfanew + 24 > bytes || memcmp(image + lfanew, "PE\0\0", 4)) return 0;
    uint16_t sections, optional; memcpy(&sections, image + lfanew + 6, 2); memcpy(&optional, image + lfanew + 20, 2);
    const uint64_t table = (uint64_t)lfanew + 24 + optional;
    if (table + (uint64_t)sections * 40 > bytes) return 0;
    for (uint16_t i = 0; i < sections; ++i) {
        uint32_t vsize, va, rsize, raw;
        memcpy(&vsize, image + table + i * 40 + 8, 4); memcpy(&va, image + table + i * 40 + 12, 4);
        memcpy(&rsize, image + table + i * 40 + 16, 4); memcpy(&raw, image + table + i * 40 + 20, 4);
        const uint32_t span = rsize < vsize ? rsize : vsize;
        if (file_offset >= raw && (uint64_t)file_offset + length <= (uint64_t)raw + span) {
            const uint64_t a = (uint64_t)va + (file_offset - raw);
            if (a + length > bytes) return 0;
            *at = a; return 1;
        }
    }
    return 0;
}

fgo_status fgo_lang_strings_apply(const fgo_lang_strings *s, uint8_t *image, uint64_t bytes, fgo_lang_apply_stats *st) {
    if (!s || !image || !st) return FGO_INVALID;
    memset(st, 0, sizeof *st);
    for (uint32_t i = 0; i < s->count; ++i) {
        const fgo_lang_string *e = &s->items[i];
        uint64_t at;
        if (e->file_offset == 0xffffffffu) { ++st->other_file; continue; }
        if (!e->original_bytes || !image_offset(image, bytes, e->file_offset, e->original_bytes + 1, &at)) { ++st->outside; continue; }
        if (memcmp(image + at, e->original, e->original_bytes) || image[at + e->original_bytes]) { ++st->mismatched; continue; }
        if (e->translated_bytes > e->original_bytes || memchr(e->translated, 0, e->translated_bytes)) { ++st->too_long; continue; }
        /* An empty translation means "no translation": the original stays (550 of the English pack's entries, among them
           character tables such as the kana rows of the name entry; emptying them stops the game at start, measured). */
        if (!e->translated_bytes || (e->translated_bytes == e->original_bytes && !memcmp(e->translated, e->original, e->original_bytes))) { ++st->unchanged; continue; }
        memcpy(image + at, e->translated, e->translated_bytes);
        memset(image + at + e->translated_bytes, 0, e->original_bytes - e->translated_bytes);
        ++st->applied;
    }
    return FGO_OK;
}

void fgo_lang_strings_span(const fgo_lang_strings *s, const uint8_t *image, uint64_t bytes, uint64_t *first, uint64_t *end) {
    *first = *end = 0;
    if (!s || !image) return;
    for (uint32_t i = 0; i < s->count; ++i) {
        uint64_t at;
        if (s->items[i].file_offset == 0xffffffffu || !s->items[i].original_bytes ||
            !image_offset(image, bytes, s->items[i].file_offset, s->items[i].original_bytes + 1, &at)) continue;
        if (!*end || at < *first) *first = at;
        if (at + s->items[i].original_bytes + 1 > *end) *end = at + s->items[i].original_bytes + 1;
    }
}
