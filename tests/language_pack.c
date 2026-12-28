/* Language packs (src/runtime/language_pack.h): the executable-text reader and the in-place application on an owned,
   synthetic PE image (headers + one section whose raw data starts at file offset 0x400 and is mapped at 0x1000). */
#include "language_pack.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned checks;
#define CHECK(test) do { checks++;if(!(test)){fprintf(stderr,"language pack contract line %d: %s\n",__LINE__,#test);return 1;} } while(0)

static void make_image(uint8_t *img, size_t bytes) {
    memset(img, 0, bytes);
    img[0] = 'M'; img[1] = 'Z';
    const uint32_t lfanew = 0x80; memcpy(img + 0x3c, &lfanew, 4);
    memcpy(img + lfanew, "PE\0\0", 4);
    const uint16_t sections = 1, optional = 0xf0; memcpy(img + lfanew + 6, &sections, 2); memcpy(img + lfanew + 20, &optional, 2);
    uint8_t *s = img + lfanew + 24 + optional;
    memcpy(s, ".rdata\0\0", 8);
    const uint32_t vsize = 0x800, va = 0x1000, rsize = 0x800, raw = 0x400;
    memcpy(s + 8, &vsize, 4); memcpy(s + 12, &va, 4); memcpy(s + 16, &rsize, 4); memcpy(s + 20, &raw, 4);
}

int main(void) {
    static uint8_t img[0x2000];
    make_image(img, sizeof img);
    /* original strings at file offsets 0x410 ("決定" + NUL), 0x420 ("ターミナル"), 0x440 ("あ"), 0x450 ("同じ") */
    const char *kettei = "\xe6\xb1\xba\xe5\xae\x9a", *terminal = "\xe3\x82\xbf\xe3\x83\xbc\xe3\x83\x9f\xe3\x83\x8a\xe3\x83\xab";
    memcpy(img + 0x1010, kettei, strlen(kettei) + 1);
    memcpy(img + 0x1020, terminal, strlen(terminal) + 1);
    memcpy(img + 0x1040, "\xe3\x81\x82", 4);
    memcpy(img + 0x1050, "same", 5);

    static const char json[] =
        "\xef\xbb\xbf[\n"
        "{\"id\":\"ago.exe||1040\",\"\xe5\x8e\x9f\xe6\x96\x87\":\"\\u6c7a\\u5b9a\",\"\xe8\xaf\x91\xe6\x96\x87\":\"OK\"},\n"      /* 0x410 */
        "{\"id\":\"ago.exe||1056\",\"\xe5\x8e\x9f\xe6\x96\x87\":\"\xe3\x82\xbf\xe3\x83\xbc\xe3\x83\x9f\xe3\x83\x8a\xe3\x83\xab\",\"\xe8\xaf\x91\xe6\x96\x87\":\"Terminal\\n\\\"x\\\"\"},\n"
        "{\"id\":\"ago.exe||1088\",\"\xe5\x8e\x9f\xe6\x96\x87\":\"\xe3\x81\x82\",\"\xe8\xaf\x91\xe6\x96\x87\":\"ABCD\"},\n"      /* too long */
        "{\"id\":\"ago.exe||1104\",\"\xe5\x8e\x9f\xe6\x96\x87\":\"same\",\"\xe8\xaf\x91\xe6\x96\x87\":\"same\"},\n"              /* unchanged */
        "{\"id\":\"ago.exe||1088\",\"\xe5\x8e\x9f\xe6\x96\x87\":\"\xe3\x81\x82\",\"\xe8\xaf\x91\xe6\x96\x87\":\"\"},\n"              /* empty: no translation */
        "{\"id\":\"ago.exe||1104\",\"\xe5\x8e\x9f\xe6\x96\x87\":\"diff\",\"\xe8\xaf\x91\xe6\x96\x87\":\"x\"},\n"                 /* mismatch */
        "{\"id\":\"ago.exe||99999\",\"\xe5\x8e\x9f\xe6\x96\x87\":\"q\",\"\xe8\xaf\x91\xe6\x96\x87\":\"r\"},\n"                   /* outside */
        "{\"id\":\"other.dll||16\",\"\xe5\x8e\x9f\xe6\x96\x87\":\"q\",\"\xe8\xaf\x91\xe6\x96\x87\":\"r\",\"extra\":\"\\ud83d\\ude00\"}\n"
        "]\n";
    fgo_lang_strings s;
    CHECK(fgo_lang_strings_parse(json, sizeof json - 1, &s) == FGO_OK && s.count == 8);
    CHECK(s.items[0].file_offset == 1040 && s.items[0].original_bytes == 6 && !memcmp(s.items[0].original, kettei, 6));
    CHECK(s.items[1].translated_bytes == 12 && !memcmp(s.items[1].translated, "Terminal\n\"x\"", 12));
    CHECK(s.items[7].file_offset == 0xffffffffu && s.items[4].translated_bytes == 0);
    uint64_t first, end;
    fgo_lang_strings_span(&s, img, sizeof img, &first, &end);
    CHECK(first == 0x1010 && end == 0x1055);
    fgo_lang_apply_stats st;
    CHECK(fgo_lang_strings_apply(&s, img, sizeof img, &st) == FGO_OK);
    CHECK(st.applied == 2 && st.too_long == 1 && st.unchanged == 2 && st.mismatched == 1 && st.outside == 1 && st.other_file == 1);
    CHECK(!memcmp(img + 0x1010, "OK\0\0\0\0\0", 7));                                   /* translation, then NUL padding */
    CHECK(!memcmp(img + 0x1020, "Terminal\n\"x\"\0\0\0\0", 16));
    CHECK(!memcmp(img + 0x1040, "\xe3\x81\x82", 4) && !memcmp(img + 0x1050, "same", 5));  /* untouched */
    /* applying again changes nothing more: the originals are gone, so those entries no longer match */
    CHECK(fgo_lang_strings_apply(&s, img, sizeof img, &st) == FGO_OK && st.applied == 0 && st.mismatched == 3 && st.unchanged == 2);
    fgo_lang_strings_free(&s);
    CHECK(!s.items && !s.storage && !s.count);

    CHECK(fgo_lang_strings_parse("[]", 2, &s) == FGO_OK && s.count == 0); fgo_lang_strings_free(&s);
    static const char *const bad[] = {"", "[", "{}", "[{\"id\":\"ago.exe||1\"}]", "[{\"id\":\"ago.exe||x\",\"\xe5\x8e\x9f\xe6\x96\x87\":\"a\",\"\xe8\xaf\x91\xe6\x96\x87\":\"b\"}]",
                                      "[{\"id\":\"ago.exe||1\",\"\xe5\x8e\x9f\xe6\x96\x87\":\"a\",\"\xe8\xaf\x91\xe6\x96\x87\":\"b\\q\"}]", "[{\"id\":1}]",
                                      "[{\"id\":\"ago.exe||1\",\"\xe5\x8e\x9f\xe6\x96\x87\":\"\\ud800\",\"\xe8\xaf\x91\xe6\x96\x87\":\"b\"}]", "[] x"};
    for (unsigned i = 0; i < sizeof bad / sizeof *bad; ++i) {
        CHECK(fgo_lang_strings_parse(bad[i], strlen(bad[i]), &s) == FGO_INVALID && !s.items && !s.storage);
    }
    CHECK(fgo_lang_strings_parse(NULL, 0, &s) == FGO_INVALID && fgo_lang_strings_apply(NULL, img, sizeof img, &st) == FGO_INVALID);
    /* an image without a PE header: every entry is outside */
    static uint8_t blank[0x2000];
    CHECK(fgo_lang_strings_parse(json, sizeof json - 1, &s) == FGO_OK && fgo_lang_strings_apply(&s, blank, sizeof blank, &st) == FGO_OK && st.outside == 7 && !st.applied);
    fgo_lang_strings_free(&s);
    printf("PASS language pack: %u checks; executable text reader, exact-match application, padding, refusals\n", checks);
    return 0;
}
