#ifndef FGO_BOOT_FILE_BRIDGE_H
#define FGO_BOOT_FILE_BRIDGE_H
#include "boot_files.h"
#ifdef __cplusplus
extern "C" {
#endif
/* C06 Windows-x64 guest CRT records, evidenced by 09f2e8c and UCRT headers.
 * Output spans are caller-owned writable bytes. No CPU/register/layout casts. */
enum { FGO_BOOT_STAT64_BYTES=56,FGO_BOOT_FINDDATA64_BYTES=304 };
#define FGO_BOOT_FIND_INVALID UINT64_MAX
typedef struct fgo_boot_file_bridge fgo_boot_file_bridge;
/* Transactional writers: failure leaves every output byte unchanged. Unknown
   field ranges or unproven non-ASCII guest names fail, never truncate. Padding
   is zero, not native struct stack padding. Name[260] includes its NUL. */
int fgo_boot_file_stat64_write(const fgo_boot_file_info *,void *bytes,uint64_t capacity);
int fgo_boot_file_find64_write(const fgo_boot_file_entry *,void *bytes,uint64_t capacity);
int fgo_boot_file_stat64(fgo_boot_files *,const char *guest,void *bytes,uint64_t capacity);
/* Caller-serialized registry owns enumeration handles only; files backend is
   borrowed until bridge destruction succeeds. Tokens are local identities,
   never host pointers or native handles. Unknown/stale tokens return EBADF.
   Destroy failure retains an empty/partially closed context for owner retry. */
int fgo_boot_file_bridge_create(fgo_boot_files *,fgo_boot_file_bridge **);
int fgo_boot_file_bridge_destroy(fgo_boot_file_bridge *);
uint64_t fgo_boot_file_find_first(fgo_boot_file_bridge *,const char *pattern,void *bytes,uint64_t capacity);
int fgo_boot_file_find_next(fgo_boot_file_bridge *,uint64_t token,void *bytes,uint64_t capacity);
int fgo_boot_file_find_close(fgo_boot_file_bridge *,uint64_t token);
#ifdef __cplusplus
}
#endif
#endif
