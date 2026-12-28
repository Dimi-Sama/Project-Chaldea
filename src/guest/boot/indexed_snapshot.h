#ifndef FGO_INDEXED_SNAPSHOT_H
#define FGO_INDEXED_SNAPSHOT_H
#include "indexed_diagnostic.h"
#ifdef __cplusplus
extern "C" {
#endif

/* Validated host snapshot of the three control arrays of the image's sprite
   multi-draw (wrapper 0xbff7d0, glMultiDrawElementsBaseVertex). The contract
   is the image's own. */
enum {
    /* The image's batch limit, not a chosen number: CMP RBX,0x200 at 0xd46270
       in the accumulator 0xd460d0, the two int[512] stack arrays of 0xd3f4e0 and
       0xd3f620, and the 512-entry zero offset table at RVA 0x14d86e0. */
    FGO_INDEXED_SNAPSHOT_MAX = 512,
    FGO_INDEXED_SNAPSHOT_MODE = 4,
    FGO_INDEXED_SNAPSHOT_TYPE = 0x1403,
    FGO_INDEXED_SNAPSHOT_INDEX_BYTES = 2,
    FGO_INDEXED_SNAPSHOT_COUNT = 0,
    FGO_INDEXED_SNAPSHOT_INDICES = 1,
    FGO_INDEXED_SNAPSHOT_BASEVERTEX = 2,
    FGO_INDEXED_SNAPSHOT_NO_ARRAY = 3
};
/* Why a call was refused. The rule number of the contract is reason / 10. */
enum {
    FGO_INDEXED_ACCEPTED = 0,
    FGO_INDEXED_BAD_REQUEST = 1,
    FGO_INDEXED_MODE_TYPE = 10,
    FGO_INDEXED_DRAWCOUNT = 20,
    FGO_INDEXED_SPAN_OVERFLOW = 30,
    FGO_INDEXED_NULL_ARRAY = 40,
    FGO_INDEXED_UNALIGNED = 41,
    FGO_INDEXED_ADDRESS_OVERFLOW = 42,
    FGO_INDEXED_STACK_DOMAIN = 50,
    FGO_INDEXED_BELOW_STACK_POINTER = 51,
    FGO_INDEXED_IMAGE_DOMAIN = 52,
    FGO_INDEXED_WRITABLE_SECTION = 53,
    FGO_INDEXED_UNREADABLE = 60,
    FGO_INDEXED_READ_FAILED = 61,
    FGO_INDEXED_NEGATIVE_COUNT = 70,
    FGO_INDEXED_COUNT_SUM = 71,
    FGO_INDEXED_NO_ELEMENT_RANGE = 80,
    FGO_INDEXED_ODD_OFFSET = 81,
    FGO_INDEXED_ELEMENT_RANGE = 82
};

/* One mapped section of the guest image. writable is its live protection. */
typedef struct {
    uint64_t base, bytes;
    uint32_t writable;
} fgo_indexed_snapshot_section;

typedef struct {
    uint32_t mode, type;
    /* Raw guest stack slot. The argument is its low 32 bits, signed; the
       wrapper stores 32 bits (0xbff818) and leaves the upper half stale. */
    uint64_t drawcount_slot;
    /* Guest addresses: count i32[], indices u64[], basevertex i32[]. */
    uint64_t count, indices, basevertex;
    /* Guest RSP at entry of the GL call and the stack allocation of the
       calling guest thread. */
    uint64_t callee_sp, stack_base, stack_bytes;
    const fgo_indexed_snapshot_section *sections;
    uint32_t section_count;
    /* Length of the last element address range the device accepted
       (glBufferAddressRangeNV 0x8f29 index 0); known=0 when none is current. */
    uint32_t element_range_known;
    uint64_t element_range_bytes;
} fgo_indexed_snapshot_request;

typedef struct {
    fgo_status status;
    uint32_t reason, array, entry;
    int32_t drawcount;
    uint32_t probe_calls, read_calls;
    uint64_t bytes_read, total_indices;
    /* Entries [0, drawcount) are valid only when status is FGO_OK. indices
       holds byte offsets into the element range, never guest pointers. */
    int32_t count[FGO_INDEXED_SNAPSHOT_MAX];
    uint64_t indices[FGO_INDEXED_SNAPSHOT_MAX];
    int32_t basevertex[FGO_INDEXED_SNAPSHOT_MAX];
} fgo_indexed_snapshot;

/* Order: mode/type, drawcount range, span sizes, address checks, ownership
   domains, then one probe per array. Only after all of them pass is each span
   read once, in order, in chunks of at most FGO_INDEXED_DIAGNOSTIC_MAX_READ
   bytes; the value checks use the copies. drawcount 0 is accepted without any
   probe or read. A refusal leaves no array data in out. This API has no write
   or dispatch callback. */
fgo_status fgo_indexed_snapshot_take(const fgo_indexed_snapshot_request *,
                                     const fgo_indexed_diagnostic_callbacks *,
                                     fgo_indexed_snapshot *out);
#ifdef __cplusplus
}
#endif
#endif
