#include "master_create.h"
#include <string.h>

size_t fgo_utf8_put(uint32_t cp, char out[4]) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) { out[0] = (char)(0xc0 | cp >> 6); out[1] = (char)(0x80 | (cp & 0x3f)); return 2; }
    if (cp >= 0xd800 && cp < 0xe000) return 0;
    if (cp < 0x10000) { out[0] = (char)(0xe0 | cp >> 12); out[1] = (char)(0x80 | (cp >> 6 & 0x3f)); out[2] = (char)(0x80 | (cp & 0x3f)); return 3; }
    if (cp < 0x110000) { out[0] = (char)(0xf0 | cp >> 18); out[1] = (char)(0x80 | (cp >> 12 & 0x3f)); out[2] = (char)(0x80 | (cp >> 6 & 0x3f)); out[3] = (char)(0x80 | (cp & 0x3f)); return 4; }
    return 0;
}
/* one scalar value of a UTF-8 text; returns the bytes it used (0 at the end), *cp = 0xfffd for a malformed sequence */
static size_t utf8_next(const unsigned char *s, uint32_t *cp) {
    if (!s[0]) return 0;
    if (s[0] < 0x80) { *cp = s[0]; return 1; }
    int n = s[0] >= 0xf0 && s[0] < 0xf5 ? 3 : s[0] >= 0xe0 ? 2 : s[0] >= 0xc2 && s[0] < 0xe0 ? 1 : -1;
    if (n < 0) { *cp = 0xfffd; return 1; }
    uint32_t v = s[0] & (0x3f >> n);
    for (int i = 1; i <= n; ++i) { if ((s[i] & 0xc0) != 0x80) { *cp = 0xfffd; return (size_t)i; } v = v << 6 | (s[i] & 0x3f); }
    const uint32_t min[] = {0, 0x80, 0x800, 0x10000};
    *cp = v < min[n] || v > 0x10ffff || (v >= 0xd800 && v < 0xe000) ? 0xfffd : v;
    return (size_t)n + 1;
}

int fgo_name_char_allowed(uint32_t cp) {
    if (cp >= 0x20 && cp <= 0x7e) return 1;                         /* printable ASCII, space included */
    if (cp >= 0xc0 && cp <= 0xff) return cp != 0xd7 && cp != 0xf7;  /* Latin-1 letters (not the multiplication / division signs) */
    if (cp == 0x3000) return 1;                                      /* ideographic space */
    if (cp >= 0x3041 && cp <= 0x3096) return 1;                      /* hiragana */
    if (cp >= 0x30a1 && cp <= 0x30fa) return 1;                      /* katakana */
    if (cp == 0x30fb || cp == 0x30fc) return 1;                      /* ・ ー */
    if (cp >= 0xff01 && cp <= 0xff5e) return 1;                      /* full-width ASCII forms */
    return 0;
}
static int is_space(uint32_t cp) { return cp == 0x20 || cp == 0x3000; }

void fgo_name_clear(fgo_name_field *n) { if (n) memset(n, 0, sizeof *n); }
int fgo_name_insert(fgo_name_field *n, uint32_t cp) {
    if (!n || !fgo_name_char_allowed(cp)) return -1;
    if (n->len >= FGO_MASTER_NAME_MAX_CHARS) return 0;
    if (n->cursor > n->len) n->cursor = n->len;
    memmove(&n->cp[n->cursor + 1], &n->cp[n->cursor], (n->len - n->cursor) * sizeof n->cp[0]);
    n->cp[n->cursor++] = cp; ++n->len;
    return 1;
}
uint32_t fgo_name_insert_utf8(fgo_name_field *n, const char *utf8, uint32_t *refused) {
    uint32_t inserted = 0, cp = 0; size_t used;
    if (refused) *refused = 0;
    if (!n || !utf8) return 0;
    for (const unsigned char *s = (const unsigned char *)utf8; (used = utf8_next(s, &cp)) != 0; s += used) {
        const int r = fgo_name_insert(n, cp);
        if (r == 1) ++inserted;
        else if (r < 0) { if (refused && !*refused) *refused = cp; }
        else break;
    }
    return inserted;
}
void fgo_name_backspace(fgo_name_field *n) {
    if (!n || !n->cursor || n->cursor > n->len) return;
    memmove(&n->cp[n->cursor - 1], &n->cp[n->cursor], (n->len - n->cursor) * sizeof n->cp[0]);
    --n->cursor; --n->len;
}
void fgo_name_delete(fgo_name_field *n) {
    if (!n || n->cursor >= n->len) return;
    memmove(&n->cp[n->cursor], &n->cp[n->cursor + 1], (n->len - n->cursor - 1) * sizeof n->cp[0]);
    --n->len;
}
void fgo_name_move(fgo_name_field *n, int delta) {
    if (!n) return;
    const int64_t c = (int64_t)n->cursor + delta;
    n->cursor = c < 0 ? 0 : c > (int64_t)n->len ? n->len : (uint32_t)c;
}
void fgo_name_home(fgo_name_field *n) { if (n) n->cursor = 0; }
void fgo_name_end(fgo_name_field *n) { if (n) n->cursor = n->len; }
size_t fgo_name_utf8_prefix(const fgo_name_field *n, uint32_t chars, char *out, size_t bytes) {
    size_t at = 0;
    if (!out || !bytes) return 0;
    out[0] = 0;
    if (!n) return 0;
    for (uint32_t i = 0; i < n->len && i < chars; ++i) {
        char b[4]; const size_t k = fgo_utf8_put(n->cp[i], b);
        if (at + k + 1 > bytes) break;
        memcpy(out + at, b, k); at += k;
    }
    out[at] = 0;
    return at;
}
size_t fgo_name_utf8(const fgo_name_field *n, char *out, size_t bytes) { return fgo_name_utf8_prefix(n, n ? n->len : 0, out, bytes); }
fgo_name_problem fgo_name_check(const fgo_name_field *n, uint32_t *bad_cp) {
    if (bad_cp) *bad_cp = 0;
    if (!n || !n->len) return FGO_NAME_EMPTY;
    int blank = 1;
    for (uint32_t i = 0; i < n->len; ++i) {
        if (!fgo_name_char_allowed(n->cp[i])) { if (bad_cp) *bad_cp = n->cp[i]; return FGO_NAME_CHARACTER; }
        if (!is_space(n->cp[i])) blank = 0;
    }
    return blank ? FGO_NAME_BLANK : FGO_NAME_OK;
}
const char *fgo_name_problem_text(fgo_name_problem p) {
    switch (p) {
    case FGO_NAME_OK: return "";
    case FGO_NAME_EMPTY: return "Enter a name for your Master.";
    case FGO_NAME_BLANK: case FGO_NAME_GAME_BLANK: return "The name cannot be only spaces.";
    case FGO_NAME_CHARACTER: return "The name contains a character that cannot be used: kana, letters, digits and common symbols only.";
    case FGO_NAME_GAME_WORD: return "The game does not allow this name: it contains a word on the game's list of refused words.";
    case FGO_NAME_GAME_CHARACTER: return "The game does not allow a character of this name.";
    }
    return "The name cannot be used.";
}

/* ================================================================ on-screen keyboard
   Pages of FGO_OSK_COLUMNS characters per row, written as UTF-8 strings (one character per cell, "_" = empty cell). The kana
   pages follow the gojuuon order of a Japanese name keyboard; the katakana page is the hiragana page shifted by 0x60. */
static const char *const kana_rows[] = {
    "あいうえおかきくけこ", "さしすせそたちつてと", "なにぬねのはひふへほ", "まみむめもやゆよわを", "らりるれろんー・＿＿",
    "がぎぐげござじずぜぞ", "だぢづでどばびぶべぼ", "ぱぴぷぺぽぁぃぅぇぉ", "っゃゅょゎゔ＿＿＿＿"};
static const char *const latin_rows[] = {
    "ABCDEFGHIJ", "KLMNOPQRST", "UVWXYZ.-'&", "abcdefghij", "klmnopqrst", "uvwxyz!?,_", "1234567890"};
static const char *const accented_rows[] = {
    "ÀÁÂÄÃÅÆÇÈÉ", "ÊËÌÍÎÏÑÒÓÔ", "ÖÕØÙÚÛÜÝ__", "àáâäãåæçèé", "êëìíîïñòóô", "öõøùúûüýÿß"};
static const char *const page_names[FGO_OSK_PAGES] = {"ABC abc", "\xc3\x80 \xc3\xa9 \xc3\xb1", "\xe3\x81\x82 Hiragana", "\xe3\x82\xa2 Katakana"};
const char *fgo_osk_page_name(int page) { return page >= 0 && page < FGO_OSK_PAGES ? page_names[page] : ""; }
int fgo_osk_rows(int page) {
    switch (page) {
    case FGO_OSK_HIRAGANA: case FGO_OSK_KATAKANA: return (int)(sizeof kana_rows / sizeof kana_rows[0]);
    case FGO_OSK_LATIN: return (int)(sizeof latin_rows / sizeof latin_rows[0]);
    case FGO_OSK_ACCENTED: return (int)(sizeof accented_rows / sizeof accented_rows[0]);
    }
    return 0;
}
uint32_t fgo_osk_cell(int page, int row, int column) {
    if (row < 0 || row >= fgo_osk_rows(page) || column < 0 || column >= FGO_OSK_COLUMNS) return 0;
    const char *text = page == FGO_OSK_LATIN ? latin_rows[row] : page == FGO_OSK_ACCENTED ? accented_rows[row] : kana_rows[row];
    const unsigned char *s = (const unsigned char *)text; uint32_t cp = 0; size_t used;
    for (int c = 0; (used = utf8_next(s, &cp)) != 0; s += used, ++c) {
        if (c != column) continue;
        if (cp == '_' || cp == 0xff3f) return 0;  /* "_" / "＿" mark an empty cell */
        if (page == FGO_OSK_KATAKANA && cp >= 0x3041 && cp <= 0x3096) cp += 0x60;
        return cp;
    }
    return 0;
}
