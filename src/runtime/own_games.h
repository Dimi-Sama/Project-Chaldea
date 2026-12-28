/* The developer's own game directory, given to the build as FGO_OWN_GAMES ("C:/somewhere/games"): nothing is ever written there,
 * its fgo-arcade/reference is not even read, and only what is below fgo-arcade/work is run. A build without it has no such
 * directory. The Rust version is own_games in src/runtime-rs/src/host.rs. */
#ifndef FGO_OWN_GAMES_H
#define FGO_OWN_GAMES_H
#include <stddef.h>
#include <wctype.h>
/* 1: `path` (absolute, with '\') is `below` ("" or "/part/part") of that directory, or in it */
static int fgo_in_own_games(const wchar_t *path, const char *below) {
#ifdef FGO_OWN_GAMES
    const char *parts[2] = {FGO_OWN_GAMES, below};
    for (int i = 0; i < 2; ++i)
        for (const char *p = parts[i]; *p; ++p, ++path)
            if (*p == '/' ? *path != L'\\' : towlower(*path) != towlower((wint_t)(unsigned char)*p)) return 0;
    return !*path || *path == L'\\';
#else
    (void)path; (void)below;
    return 0;
#endif
}
#endif
