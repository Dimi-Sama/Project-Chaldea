#ifndef FGO_MASTER_CREATE_H
#define FGO_MASTER_CREATE_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

/* PC Master creation (PC Rebirth V0.2): the Master name as the player edits it in the PC
   front end, its rules, and the on-screen keyboard used with a controller.

   The rules are the original game's (CardNameEntry, 0x882550):
   - at most 12 characters: the name entry's text object is set up with a limit of 0xc (0xa6da00);
   - the name is UTF-8 in the player record (0x1c92b10 + 0x60, a std::string);
   - a name that is empty or only spaces (U+0020, U+3000), a name containing a word of the image's NG list (319 words,
     0xa6f460) or a refused character (0xa71c80) is not kept by the original: it silently gives the Master its default name
     instead. The PC front end refuses such a name with a message; the image's own three checks are run by the host
     (master_create's own checks below come first and need no game).
   - the original keyboard offers kana and full-width letters / digits; this module also accepts printable ASCII and the
     Latin-1 letters, kept exactly as typed (never converted). Kanji are not accepted: the front end's font has none, so
     the player could not see what was typed (section G.2 records which of these the game's own text was seen to draw).
   Pure data, no game access, no allocation. */
#define FGO_MASTER_NAME_MAX_CHARS 12
/* UTF-8 bytes of a full name, terminator included (12 characters of at most 3 bytes: every accepted character is BMP) */
#define FGO_MASTER_NAME_UTF8_BYTES (FGO_MASTER_NAME_MAX_CHARS * 3 + 1)

typedef struct { uint32_t cp[FGO_MASTER_NAME_MAX_CHARS]; uint32_t len, cursor; } fgo_name_field;

typedef enum {
    FGO_NAME_OK = 0,
    FGO_NAME_EMPTY,       /* no character */
    FGO_NAME_BLANK,       /* only spaces */
    FGO_NAME_CHARACTER,   /* a character outside the accepted set (bad_cp says which) */
    FGO_NAME_GAME_WORD,   /* the image's NG word list (host check) */
    FGO_NAME_GAME_CHARACTER, /* the image's character check (host check) */
    FGO_NAME_GAME_BLANK   /* the image's blank check (host check) */
} fgo_name_problem;

/* 1 if the character may appear in a Master name */
int fgo_name_char_allowed(uint32_t cp);
void fgo_name_clear(fgo_name_field *);
/* 1 inserted at the cursor; 0 the name is full; -1 the character is not accepted (nothing changes) */
int fgo_name_insert(fgo_name_field *, uint32_t cp);
/* inserts every accepted character of a UTF-8 text at the cursor while there is room; returns the count inserted;
   *refused (optional) receives the first refused code point, 0 when none */
uint32_t fgo_name_insert_utf8(fgo_name_field *, const char *utf8, uint32_t *refused);
void fgo_name_backspace(fgo_name_field *);
void fgo_name_delete(fgo_name_field *);
void fgo_name_move(fgo_name_field *, int delta);   /* cursor left (-1) / right (+1), clamped */
void fgo_name_home(fgo_name_field *);
void fgo_name_end(fgo_name_field *);
/* UTF-8 of the whole name (NUL terminated); returns the byte count (without the terminator) */
size_t fgo_name_utf8(const fgo_name_field *, char *out, size_t bytes);
/* UTF-8 of the characters before the cursor (for drawing the caret) */
size_t fgo_name_utf8_prefix(const fgo_name_field *, uint32_t chars, char *out, size_t bytes);
/* The module's own rules (not the image's); *bad_cp (optional) names the refused character */
fgo_name_problem fgo_name_check(const fgo_name_field *, uint32_t *bad_cp);
/* A sentence for the player */
const char *fgo_name_problem_text(fgo_name_problem);

/* The on-screen keyboard: pages of 10 columns. A cell is a code point, or 0 for an empty cell. */
enum { FGO_OSK_COLUMNS = 10, FGO_OSK_MAX_ROWS = 9 };
typedef enum { FGO_OSK_LATIN = 0, FGO_OSK_ACCENTED, FGO_OSK_HIRAGANA, FGO_OSK_KATAKANA, FGO_OSK_PAGES } fgo_osk_page;
const char *fgo_osk_page_name(int page);
int fgo_osk_rows(int page);
uint32_t fgo_osk_cell(int page, int row, int column);

/* UTF-8 helpers shared with the front end */
size_t fgo_utf8_put(uint32_t cp, char out[4]);   /* bytes written (0 for an invalid scalar value) */

#ifdef __cplusplus
}
#endif
#endif
