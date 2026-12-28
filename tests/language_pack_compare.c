/* The Rust language pack (src/runtime-rs) against the C one: same status, entries, range, counts and image bytes, on
   random lists, damaged lists and random images. Optional arguments: <executable-text.json> <ago.exe>, read only. */
#define fgo_lang_strings_parse c_parse
#define fgo_lang_strings_free c_free
#define fgo_lang_strings_apply c_apply
#define fgo_lang_strings_span c_span
#include "../src/runtime/language_pack.c"
#undef fgo_lang_strings_parse
#undef fgo_lang_strings_free
#undef fgo_lang_strings_apply
#undef fgo_lang_strings_span
#include <stdio.h>
fgo_status fgo_lang_strings_parse(const char *, size_t, fgo_lang_strings *);
void fgo_lang_strings_free(fgo_lang_strings *);
fgo_status fgo_lang_strings_apply(const fgo_lang_strings *, uint8_t *, uint64_t, fgo_lang_apply_stats *);
void fgo_lang_strings_span(const fgo_lang_strings *, const uint8_t *, uint64_t, uint64_t *, uint64_t *);

static uint64_t seed = 0x9e3779b97f4a7c15u;
static uint32_t rnd(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17; return (uint32_t)(seed >> 20) % n; }
static int whole;   /* the real pack: always the complete list */
static unsigned long accepted, refused, stricter, applied;
#define SAME(test) do { if (!(test)) { fprintf(stderr, "C and Rust differ, line %d: %s\n", __LINE__, #test); return 0; } } while (0)

/* The one intended difference: "ago.exe||" followed by a sign or a space (strtoul) is refused by Rust. */
static int odd_number(const char *t, size_t n) {
    for (size_t i = 0; i + 2 < n; ++i) if (t[i] == '|' && t[i + 1] == '|' && !(t[i + 2] >= '0' && t[i + 2] <= '9') && t[i + 2] != '"') return 1;
    return 0;
}
static int compare(const char *json, size_t n, const uint8_t *image, size_t bytes) {
    fgo_lang_strings a, b;
    const fgo_status sa = c_parse(json, n, &a), sb = fgo_lang_strings_parse(json, n, &b);
    if (sa == FGO_OK && sb == FGO_INVALID && odd_number(json, n)) { ++stricter; c_free(&a); return 1; }
    SAME(sa == sb);
    if (sa) { SAME(!b.items && !b.storage && !b.count); ++refused; return 1; }
    ++accepted;
    SAME(a.count == b.count);
    for (uint32_t i = 0; i < a.count; ++i) {
        const fgo_lang_string *x = &a.items[i], *y = &b.items[i];
        SAME(x->file_offset == y->file_offset && x->original_bytes == y->original_bytes && x->translated_bytes == y->translated_bytes);
        SAME(!memcmp(x->original, y->original, x->original_bytes + 1u) && !memcmp(x->translated, y->translated, x->translated_bytes + 1u));
    }
    /* as the runner's FGO_LANGUAGE_EXE_RANGE does: a part of the list moved to its front */
    if (!whole && a.count > 2 && rnd(2)) {
        const uint32_t lo = rnd(a.count - 1), hi = lo + 1 + rnd(a.count - lo); uint32_t k = 0;
        for (uint32_t i = lo; i < hi && i < a.count; ++i, ++k) { a.items[k] = a.items[i]; b.items[k] = b.items[i]; }
        a.count = b.count = k;
    }
    uint64_t f1, e1, f2, e2;
    c_span(&a, image, bytes, &f1, &e1); fgo_lang_strings_span(&b, image, bytes, &f2, &e2);
    SAME(f1 == f2 && e1 == e2);
    uint8_t *m1 = malloc(bytes + 1), *m2 = malloc(bytes + 1);
    memcpy(m1, image, bytes); memcpy(m2, image, bytes);
    for (int again = 0; again < 2; ++again) {
        fgo_lang_apply_stats p, q;
        SAME(c_apply(&a, m1, bytes, &p) == fgo_lang_strings_apply(&b, m2, bytes, &q));
        SAME(!memcmp(&p, &q, sizeof p) && !memcmp(m1, m2, bytes));
        applied += p.applied;
    }
    free(m1); free(m2); c_free(&a); fgo_lang_strings_free(&b);
    SAME(!b.items && !b.storage && !b.count);
    return 1;
}

static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static size_t make_image(uint8_t *img, size_t bytes) {
    for (size_t i = 0; i < bytes; ++i) img[i] = rnd(3) ? (uint8_t)('a' + rnd(3)) : 0;
    const uint32_t header = 0x40 + rnd(0x80); const uint16_t sections = (uint16_t)rnd(4), optional = (uint16_t)rnd(0x100);
    put32(img + 0x3c, rnd(20) ? header : seed & 0xffffffffu);
    if (rnd(20)) memcpy(img + header, "PE\0\0", 4);
    memcpy(img + header + 6, &sections, 2); memcpy(img + header + 20, &optional, 2);
    for (uint32_t i = 0; i < sections; ++i) {
        uint8_t *s = img + header + 24 + optional + i * 40;
        put32(s + 8, rnd(0x900)); put32(s + 12, rnd(0x2200)); put32(s + 16, rnd(0x900)); put32(s + 20, rnd(0x1000));
        if (!rnd(30)) put32(s + 8 + 4 * rnd(4), 0xfffffff0u + rnd(16));
    }
    return rnd(10) ? bytes : rnd((uint32_t)bytes);
}
static size_t text(char *o, const char *from, size_t n) {
    static const char *const special[] = {"\\n", "\\\"", "\\\\", "\\/", "\\u3042", "\\ud83d\\ude00", "\xe3\x81\x82", "\xff", "\\u0000", "\\b\\f\\r\\t"};
    size_t k = 0; o[k++] = '"';
    if (from) for (size_t i = 0; i < n; ++i) o[k++] = from[i];
    else for (uint32_t i = rnd(5); i--;) { if (rnd(4)) o[k++] = (char)('a' + rnd(3)); else { const char *s = special[rnd(10)]; memcpy(o + k, s, strlen(s)); k += strlen(s); } }
    o[k++] = '"'; return k;
}
static size_t make_list(char *o, const uint8_t *img, size_t bytes) {
    size_t k = 0; if (!rnd(3)) { memcpy(o, "\xef\xbb\xbf", 3); k = 3; }
    o[k++] = '[';
    for (uint32_t i = 0, n = rnd(12); i < n; ++i) {
        if (i) o[k++] = ',';
        /* mostly text that is in the image: a guess through the first section */
        uint32_t at = rnd(0x1000), len = 0; char found[16];
        uint32_t h; memcpy(&h, img + 0x3c, 4);
        if (bytes == 0x2000 && h < 0x100) {
            uint16_t opt; memcpy(&opt, img + h + 20, 2); uint32_t va, raw; memcpy(&va, img + h + 36 + opt, 4); memcpy(&raw, img + h + 44 + opt, 4);
            uint32_t m = va + rnd(0x400);
            while (m < 0x1ff0 && img[m] >= 'a' && img[m] <= 'c' && len < 15) found[len++] = (char)img[m++];
            if (len && m < 0x1ff0 && !img[m]) at = raw + (m - len - va); else len = 0;
        }
        k += (size_t)sprintf(o + k, "{ \"id\" :\"%s||%u\",\t\"\xe5\x8e\x9f\xe6\x96\x87\":", rnd(8) ? "ago.exe" : "other.dll", at);
        k += text(o + k, len ? found : NULL, len);
        k += (size_t)sprintf(o + k, ",\"\xe8\xaf\x91\xe6\x96\x87\":"); k += text(o + k, NULL, 0);
        if (!rnd(6)) k += (size_t)sprintf(o + k, ",\"extra\":\"x\"");
        o[k++] = '}';
    }
    o[k++] = ']'; o[k++] = '\n';
    if (!rnd(3)) for (uint32_t i = 1 + rnd(3); i--;) { const size_t p = rnd((uint32_t)k); if (rnd(2)) o[p] = (char)rnd(256); else { memmove(o + p, o + p + 1, k - p - 1); --k; } }
    return k;
}
static char *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb"); if (!f) return NULL;
    fseek(f, 0, SEEK_END); *n = (size_t)ftell(f); rewind(f);
    char *p = malloc(*n + 1); if (p && fread(p, 1, *n, f) != *n) { free(p); p = NULL; } fclose(f); return p;
}

int main(int argc, char **argv) {
    static uint8_t img[0x2000]; static char list[16384];
    for (unsigned i = 0; i < 200000; ++i) {
        const size_t bytes = make_image(img, sizeof img), n = make_list(list, img, bytes);
        if (!compare(list, n, img, bytes)) { fprintf(stderr, "round %u: %.*s\n", i, (int)n, list); return 1; }
    }
    if (accepted < 50000 || refused < 5000 || applied < 5000) { fprintf(stderr, "weak inputs: %lu accepted, %lu refused, %lu applied\n", accepted, refused, applied); return 1; }
    printf("PASS C and Rust agree on 200000 lists: %lu accepted, %lu refused, %lu refused only by Rust (signed offsets), %lu texts applied\n", accepted, refused, stricter, applied);
    if (argc == 3) {
        size_t n, size; char *json = slurp(argv[1], &n), *exe = slurp(argv[2], &size);
        if (!json || !exe) return 2;
        /* the file as it would be mapped */
        uint32_t h; memcpy(&h, exe + 0x3c, 4); uint32_t total; memcpy(&total, exe + h + 24 + 56, 4);
        uint16_t s, opt; memcpy(&s, exe + h + 6, 2); memcpy(&opt, exe + h + 20, 2);
        uint8_t *m = calloc(1, total); memcpy(m, exe, 0x400);
        for (uint16_t i = 0; i < s; ++i) { uint32_t v[4]; memcpy(v, exe + h + 24 + opt + i * 40 + 8, 16); memcpy(m + v[1], exe + v[3], v[2] < v[0] ? v[2] : v[0]); }
        applied = 0; whole = 1;
        if (!compare(json, n, m, total)) return 1;
        printf("PASS real pack and executable: %lu texts applied, same bytes\n", applied);
    }
    return 0;
}
