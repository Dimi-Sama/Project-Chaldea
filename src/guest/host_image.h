#ifndef FGO_GUEST_HOST_IMAGE_H
#define FGO_GUEST_HOST_IMAGE_H
/* Private, shared hosting mechanisms. These contain no guest CPU or EH state.
 * Every mapped byte is data, never native executable memory. */
#include "portable.h"
#include <wchar.h>
#ifdef __cplusplus
extern "C" {
#endif
enum { FGO_GUEST_HOST_SECTION_LIMIT=16, FGO_GUEST_HOST_PATH_LIMIT=4096 };
typedef struct {
    char name[9];
    uint32_t rva,vsize,raw,rsize;
} fgo_guest_host_section;
typedef struct {
    unsigned char *memory,*secmap;
    fgo_guest_host_section sections[FGO_GUEST_HOST_SECTION_LIMIT];
    uint32_t section_count,headers_mapped,data_writable;
    uint64_t raw_bytes,base,bytes;
} fgo_guest_host_image;
/* CPU-neutral metadata only: profile function pointers and adapter signatures
 * remain private and are indexed without casting between guest CPU layouts. */
typedef struct { uint32_t rva; const char *symbol; } fgo_guest_host_function;
typedef struct { uint32_t slot; const char *module,*symbol; } fgo_guest_host_import;
/* Function RVAs are strictly increasing in the pinned generated tables. */
fgo_status fgo_guest_host_function_index(const fgo_guest_host_function *table,uint32_t count,
                                       uint64_t base,uint64_t guest,uint32_t *index);
fgo_status fgo_guest_host_symbol_index(const fgo_guest_host_function *table,uint32_t count,
                                     const char *symbol,uint32_t *index);
/* Exact slot/module/symbol identity, with duplicate identities rejected.
 * Calling convention, callback kind and signatures are profile responsibilities. */
fgo_status fgo_guest_host_import_index(const fgo_guest_host_import *table,uint32_t count,
                                     uint32_t slot,const char *module,const char *symbol,uint32_t *index);
/* Output structs start zeroed. On failure any acquired resources remain owned
 * by the struct and must be released with unmap; a failed release is retryable. */
fgo_status fgo_guest_host_map(fgo_guest_host_image *image,const char *work_path,
                            uint32_t headers,uint32_t writable_data);
fgo_status fgo_guest_host_unmap(fgo_guest_host_image *image);
#ifdef _WIN32
/* Keeps the program's own address free until fgo_guest_host_map takes it: called first in the process, before the graphics
   driver and the overlays other programs put into it can settle there. FGO_UNAVAILABLE: something is there already. */
fgo_status fgo_guest_host_hold(void);
#endif
void fgo_guest_host_protection(const fgo_guest_host_image *image,uint32_t *read_only,
                               uint32_t *non_executable);
fgo_status fgo_guest_host_stack_allocate(unsigned char **memory,uint64_t bytes);
fgo_status fgo_guest_host_stack_release(unsigned char **memory);
/* phase is exactly "p2", "p3", "p4" or "boot-p2"; existing directory or optional file leaf.
 * Paths are absolute UTF-8. FGO_OUTPUT_ROOT overrides the compiled checkout root;
 * output must remain under <root>/build/<phase>. Reparse ancestors and alternate
 * streams are denied on Windows. The original work-image policy is unchanged. */
fgo_status fgo_guest_host_output_path(const char *path,wchar_t wide[4096],
                                    const char *phase,uint32_t directory);
/* Unchanged generated static counters allow one successful guest lifetime per
 * process, serialized across profiles. Failed creation releases its claim only
 * after all acquired resources were released. */
fgo_status fgo_guest_host_lifecycle_claim(void);
void fgo_guest_host_lifecycle_creation_failed(void);
#ifdef __cplusplus
}
#endif
#endif
