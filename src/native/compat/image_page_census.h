/* Runtime census of the original image's pages (native-engine reconstruction, audit 3.1): which pages of ago.exe's mapped
 * sections a session actually touches, and which of them it changes. Opt-in diagnostic, FGO_IMAGE_PAGE_CENSUS=1.
 *
 * Method (Windows): just before the first guest instruction, the image range is trimmed from the process working set
 * (VirtualUnlock on unlocked pages); a sampler thread then asks QueryWorkingSetEx once a second which image pages are
 * resident again, i.e. were touched (by translated code or by the host on its behalf). Nothing about the pages'
 * protection changes, so the game runs as usual. At the end every page is also compared with the file's bytes:
 * "modified" pages hold state the session wrote. Limits: a page touched and trimmed again by the OS between two samples
 * is missed (needs memory pressure); pages touched before the trim (loader, language pack) count only if touched again.
 * Other hosts: no census (the functions do nothing).
 */
#ifndef FGO_NATIVE_IMAGE_PAGE_CENSUS_H
#define FGO_NATIVE_IMAGE_PAGE_CENSUS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Starts the census when FGO_IMAGE_PAGE_CENSUS=1; returns 1 when running. */
int fgo_image_census_start(uint64_t base, uint64_t size);
/* Takes a last sample, compares the touched pages with the file (exe_path) and writes one TSV row per page
   (rva, touched, modified) to out_path. */
void fgo_image_census_finish(const char *out_path, const char *exe_path);

#ifdef __cplusplus
}
#endif

#endif
