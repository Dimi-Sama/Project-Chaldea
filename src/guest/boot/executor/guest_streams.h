/* The iostream and locale members of MSVCP140 that the game imports, in Rust (src/runtime-rs/src/guest/streams.rs).
 * Without cargo, guest_msvcp_streams.inc does the same inside whole_boot.cpp. */
#ifndef GUEST_STREAMS_H
#define GUEST_STREAMS_H

#include "lift_rt.h"

/* An import: thread = what the host gave for the calling thread, the arguments and the result are in the registers. */
typedef void (*fgo_guest_adapter)(void *thread, cpu_t *s);
typedef struct fgo_guest_streams_host {
    /* Calls a function that the game can call; the host's record of the import being served is as before afterwards.
     * 0: a C++ exception of the game is passing: the adapter returns at once. */
    int (*call)(void *thread, cpu_t *s, u64 function, const u64 *arguments, int count, u64 *result);
    int (*does_nothing)(u64 function);                                   /* leads to basic_streambuf's own _Lock or _Unlock */
    void (*unsupported)(void *thread, cpu_t *s, const char *what);       /* must not return */
    void (*log)(void *thread, const char *text);
    u64 (*host_function)(const char *name, fgo_guest_adapter function);  /* an address that the game can call */
    void (*standard_error)(const void *bytes, size_t count);
} fgo_guest_streams_host;

void fgo_guest_streams_init(const fgo_guest_streams_host *host);         /* before the game's first call; again: nothing */
fgo_guest_adapter fgo_guest_streams_lookup(const char *decorated);       /* 0 = not one of these */
u64 fgo_guest_streams_data(const char *decorated);                       /* the library's own objects; 0 = not one of these */

#endif
