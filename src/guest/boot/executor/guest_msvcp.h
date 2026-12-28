/* Guest-side adapters for MSVCP140 imports of lifted MSVC x64 code (Track R4). Generic: the image-specific
 * facts (which vftable and ThrowInfo the image declares for each standard exception) come in a profile.
 *
 * Throw helpers. std::_Xlength_error and friends throw inside the C++ runtime DLL. A translated program must
 * see a guest exception instead: an object with the layout and the type identity its own handlers and
 * destructors expect, raised through the guest exception runtime (guest_eh.c). The object is built in a
 * scratch frame below the caller, where the DLL function's own frame would be.
 *
 *   object = { vftable, const char *what, bool do_free }      std::exception, 24 bytes
 *
 * Not covered here: iostreams and locale, threads, mutexes and
 * condition variables, exception_ptr, the concurrency runtime.
 */
#ifndef GUEST_MSVCP_H
#define GUEST_MSVCP_H

#include "guest_eh.h"

typedef struct gmsvcp_exc {
    u32 vftable, throw_info;        /* RVAs in the guest image; 0 = the image has no such type */
} gmsvcp_exc;

typedef struct gmsvcp_profile {
    u64 image_base;
    gmsvcp_exc length_error, out_of_range, invalid_argument, bad_alloc;
    /* copy of a message that __std_exception_destroy will release (the host owns that pair of functions) */
    char *(*message_copy)(cpu_t *s, const char *text);
    void (*unsupported)(cpu_t *s, const char *symbol, u64 return_address); /* must not return */
} gmsvcp_profile;

typedef void (*gmsvcp_fn)(cpu_t *s, u64 return_address);

void gmsvcp_init(const gmsvcp_profile *p);
/* Adapter for a decorated MSVCP140 symbol, 0 if this file has none. On entry the guest state must be the
 * caller's state after the call returned (return address popped), as for geh_throw. */
gmsvcp_fn gmsvcp_lookup(const char *decorated);
/* how many of the adapters were called (per process, updated atomically) */
unsigned long long gmsvcp_calls(const char *decorated);

#ifdef GEH_MUTATIONS
extern int gmsvcp_mutation_wrong_type; /* sensitivity runs: _Xlength_error raises std::out_of_range */
#endif

#endif
