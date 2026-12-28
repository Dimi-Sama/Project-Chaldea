#ifndef FGO_INDEXED_PROBE_WIN32_H
#define FGO_INDEXED_PROBE_WIN32_H
#include "indexed_diagnostic.h"
#ifdef __cplusplus
extern "C" {
#endif

enum { FGO_INDEXED_WIN32_REGION_LIMIT = 64 };
/* Current-process metadata only. mapped means MEM_COMMIT; readable additionally
   requires a readable protection with no guard/noaccess. region_* describes
   the first address. contiguous_bytes extends through readable regions to the
   first unreadable boundary, or is a lower bound if contiguous_truncated=1.
   Successful inquiry returns OK even when the required range is unreadable or
   exceeds that span; the capture validator decides acceptance. Numeric errors
   return INVALID; failed VirtualQuery/invalid region metadata returns IO_ERROR.
   Ownership remains UNKNOWN: MEM_PRIVATE is not proof of guest heap lifetime. */
fgo_status fgo_indexed_probe_win32(void *user,uint64_t address,uint32_t required_bytes,
                                 fgo_indexed_diagnostic_span *out);
/* The same inquiry for a caller that only needs to know whether required_bytes are readable: it stops walking regions
   as soon as the verified readable run covers them, and then reports that run as a bounded prefix
   (contiguous_truncated=1). An unreadable or shorter span gives exactly the result of the full inquiry. */
fgo_status fgo_indexed_probe_span_win32(void *user,uint64_t address,uint32_t required_bytes,
                                      fgo_indexed_diagnostic_span *out);
/* Revalidates every 1..16-byte request, then uses the existing guest atomic
   memory-copy domain. out must be caller-private live storage. No SEH, RPM or
   alternate read route is provided. A readable page is NOT a lifetime lease;
   the caller must retain the allocation and keep protections stable throughout
   both validation and copy. These routines cannot guarantee arbitrary pointers
   against concurrent unmapping or protection changes. */
fgo_status fgo_indexed_read_win32(void *user,uint64_t address,uint8_t *out,uint32_t bytes);

#ifdef __cplusplus
}
#endif
#endif
