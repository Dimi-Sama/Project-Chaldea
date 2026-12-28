/* Owned implementation of the Microsoft C runtime functions the image imports as "pass-through" (whole_boot.cpp): the
 * Universal CRT and vcruntime semantics the image was compiled against, on any host. On a Windows host the executor can
 * forward those imports to the system's own DLLs instead (the historical default); on Linux these are the only
 * implementation. Behavioural reference: the installed UCRT sources (Windows Kits 10.0.26100 Source/ucrt) and vcruntime
 * sources (MSVC 14.44 crt/src/vcruntime); nothing is copied from them.
 *
 * Guest ABI facts this module relies on: the image is x86-64 Windows code; its memory is the host's (a guest pointer is a
 * host pointer); `long` is 32 bits, `wchar_t` is 16 bits, `va_list` is a pointer to consecutive 8-byte argument slots,
 * `errno` values are the UCRT's, `struct tm` is nine ints, `time_t` is 64 bits.
 *
 * Every function of the table takes its arguments as the integer registers / stack slots of the Microsoft x64 call
 * (u64 each) or, for the floating-point kinds, the C floating-point arguments; the executor marshals them. */
#ifndef FGO_GUEST_CRT_H
#define FGO_GUEST_CRT_H
#include <stddef.h>
#include <stdint.h>

namespace gcrt {
typedef unsigned long long u64;

/* the calling shape of an owned function (the executor's K_PASS_* kinds) */
enum Shape { INTEGER, F_F, F_FF, D_D, D_DD, D_INTEGERS, THIS_D, THIS_F };
struct Entry { const char *name; Shape shape; void *fn; };
/* owned implementation of an imported C runtime / vcruntime / kernel32 function, or null when this module has none */
const Entry *lookup(const char *name);
/* every name of the table, for the report and the tests */
const Entry *entries(size_t *count);

/* Services the embedding executor provides. */
struct Hooks {
    /* the UCRT's invalid-parameter path (a null pointer, a too small buffer, an invalid format ...): the installed guest
       handler runs, or, without one, the original would end the process. Returns when the call may return its error. */
    void (*invalid_parameter)(const char *function, const char *detail);
    /* a guest exception the runtime would throw (std::bad_cast, std::bad_typeid): never returns */
    void (*raise)(const char *type, const char *message);
};
void set_hooks(const Hooks &);

/* errno as the guest sees it (UCRT numbering), per thread */
int *guest_errno();
/* a host errno value in UCRT numbering */
int ucrt_errno(int host_errno);
/* GetLastError / SetLastError equivalents are the host's (win32_posix on Linux) */

/* Formatting engine (printf family) on a Microsoft va_list: exposed for the stdio module and the tests. Output goes to
   `out` (any length); returns false on an invalid format or argument (the invalid-parameter path already ran). */
struct Sink { void (*put)(void *user, const void *chars, size_t count); void *user; size_t written; bool failed; };
bool format(unsigned long long options, const char *fmt, u64 va, Sink &out);
bool format_wide(unsigned long long options, const char16_t *fmt, u64 va, Sink &out);
/* scanf engine on a string source; returns the conversion count, -1 (EOF) at an input failure before the first one */
int scan_string(unsigned long long options, const char *input, size_t input_count, const char *fmt, u64 va);

/* UTF-16 helpers for host code */
size_t wlen(const char16_t *s);
}

#endif
