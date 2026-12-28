#ifndef FGO_GUEST_PATCHES_H
#define FGO_GUEST_PATCHES_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* What is changed in this process's mapped copy of the game's image, once, before any of the game's code runs: the text of a
   language pack, arcade labels that a PC game has no use for, and the size of a 3840x2160 picture. Each only where the image
   holds exactly the bytes that are expected; the game's file is never written. In Rust: src/runtime-rs/src/guest/patches.rs;
   without the Rust library: guest_patches.inc. */
typedef struct {
    void (*log)(const char *line);
    uint32_t (*open)(uint64_t at,uint64_t bytes,uint32_t *before);   /* makes a piece writable; 0: it cannot be */
    void (*close)(uint64_t at,uint64_t bytes,uint32_t before);
    uint64_t image,image_bytes;
} fgo_patches_host;
/* pack: the directory of a language pack, null or empty: none. range: a diagnosis, "lo-hi" applies only the entries lo..hi-1; or null */
void fgo_patches_language(const fgo_patches_host *,const char *pack,const char *range);
void fgo_patches_wording(const fgo_patches_host *);
void fgo_patches_display(const fgo_patches_host *,uint32_t width,uint32_t height);
#ifdef __cplusplus
}
#endif
#endif
