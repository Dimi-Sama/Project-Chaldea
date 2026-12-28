#ifndef FGO_LANGUAGE_PACK_H
#define FGO_LANGUAGE_PACK_H
#include "portable.h"
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Language packs. Host side, nothing stored, nothing written outside the caller's
   buffer.

   A pack is a directory laid out like the game directory: rom/... files that replace the game's own when read (served by
   the file provider's language root, boot_files.h), plus executable-text.json for text inside ago.exe: a JSON array of
   {"id":"ago.exe||<file offset>","原文":"<original>","译文":"<translation>"} (the format of the English pack the owner
   has installed, FGOAC scooby 1.1.2; nothing of it is part of this project).

   Executable text is applied to the runner's mapped copy of the image, before any guest code runs, only where the bytes at
   that file offset are exactly the original text followed by its NUL (the pack belongs to this exact build), and only when
   the translation is not longer than the original: the translation and NUL padding then occupy exactly the original bytes.
   Everything else is left as it is and counted. Japanese is the image itself (no pack). */

typedef struct { uint32_t file_offset, original_bytes, translated_bytes; const char *original, *translated; } fgo_lang_string;
typedef struct { uint32_t count, capacity; fgo_lang_string *items; char *storage; } fgo_lang_strings;
typedef struct { uint32_t applied, unchanged, mismatched, too_long, outside, other_file; } fgo_lang_apply_stats;  /* unchanged: identical or empty translation */

/* Parses the array; strings are UTF-8 after JSON unescaping. FGO_INVALID on malformed input (nothing kept). */
fgo_status fgo_lang_strings_parse(const char *json, size_t bytes, fgo_lang_strings *out);
void fgo_lang_strings_free(fgo_lang_strings *);
/* image: the mapped image (headers at offset 0, sections at their virtual addresses), image_bytes its size. The PE section
   table is read from the image's own headers to turn file offsets into addresses. */
fgo_status fgo_lang_strings_apply(const fgo_lang_strings *, uint8_t *image, uint64_t image_bytes, fgo_lang_apply_stats *);
/* The address range [first, end) of the image the apply would write, for the caller's page protection (0, 0 if none). */
void fgo_lang_strings_span(const fgo_lang_strings *, const uint8_t *image, uint64_t image_bytes, uint64_t *first, uint64_t *end);

#ifdef __cplusplus
}
#endif
#endif
