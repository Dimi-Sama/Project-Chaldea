/* guest_crt.h and guest_stdio.h in Rust (src/runtime-rs/src/guest/crt): their C++ names for the functions there.
 * Hooks::raise leaves by a jump or not at all: a C++ exception cannot go through the Rust functions. */
#include "guest_stdio.h"

extern "C" {
int *fgo_guest_errno(void); int fgo_guest_errno_from_host(int); void fgo_guest_crt_set_hooks(const gcrt::Hooks *);
const gcrt::Entry *fgo_guest_crt_lookup(const char *); const gcrt::Entry *fgo_guest_crt_entries(size_t *); const gcrt::Entry *fgo_guest_stream_lookup(const char *);
size_t fgo_guest_wide_length(const char16_t *); int fgo_guest_scan(unsigned long long, const char *, size_t, const char *, gcrt::u64);
bool fgo_guest_format(unsigned long long, const char *, gcrt::u64, gcrt::Sink *); bool fgo_guest_format_wide(unsigned long long, const char16_t *, gcrt::u64, gcrt::Sink *);
const gstdio::Os *fgo_guest_stream_host(void); void *fgo_guest_stream_open(intptr_t, const char *, const gstdio::Os *); void *fgo_guest_stream_standard(unsigned);
bool fgo_guest_stream_is(const void *); int fgo_guest_stream_close(void *); int fgo_guest_stream_flush(void *);
size_t fgo_guest_stream_read(void *, size_t, size_t, size_t, void *); size_t fgo_guest_stream_write(const void *, size_t, size_t, void *);
int fgo_guest_stream_getc(void *); int fgo_guest_stream_putc(int, void *); int fgo_guest_stream_ungetc(int, void *);
char *fgo_guest_stream_gets(char *, int, void *); int fgo_guest_stream_puts(const char *, void *);
int fgo_guest_stream_seek(void *, long long, int); long long fgo_guest_stream_tell(void *); void fgo_guest_stream_rewind(void *);
int fgo_guest_stream_eof(void *); int fgo_guest_stream_error(void *); void fgo_guest_stream_clear(void *);
int fgo_guest_stream_get_place(void *, long long *); int fgo_guest_stream_set_place(void *, const long long *);
int fgo_guest_stream_setvbuf(void *, char *, int, size_t); void fgo_guest_stream_lock(void *); void fgo_guest_stream_unlock(void *);
void fgo_guest_stream_buffer(void *, char ***, char ***, int **); int fgo_guest_stream_printf(unsigned long long, void *, const char *, gcrt::u64);
}
namespace gcrt {
int *guest_errno() { return fgo_guest_errno(); }
int ucrt_errno(int e) { return fgo_guest_errno_from_host(e); }
void set_hooks(const Hooks &h) { fgo_guest_crt_set_hooks(&h); }
const Entry *lookup(const char *name) { return fgo_guest_crt_lookup(name); }
const Entry *entries(size_t *count) { return fgo_guest_crt_entries(count); }
size_t wlen(const char16_t *s) { return fgo_guest_wide_length(s); }
bool format(unsigned long long options, const char *fmt, u64 va, Sink &out) { return fgo_guest_format(options, fmt, va, &out); }
bool format_wide(unsigned long long options, const char16_t *fmt, u64 va, Sink &out) { return fgo_guest_format_wide(options, fmt, va, &out); }
int scan_string(unsigned long long options, const char *input, size_t count, const char *fmt, u64 va) { return fgo_guest_scan(options, input, count, fmt, va); }
}
namespace gstdio {
const Os &host_os() { return *fgo_guest_stream_host(); }
void *open(intptr_t fd, const char *mode, const Os &os) { return fgo_guest_stream_open(fd, mode, &os); }
void *standard(unsigned i) { return fgo_guest_stream_standard(i); }
bool is_stream(const void *s) { return fgo_guest_stream_is(s); }
int fclose(void *s) { return fgo_guest_stream_close(s); }
int fflush(void *s) { return fgo_guest_stream_flush(s); }
size_t fread(void *b, size_t size, size_t count, void *s) { return fgo_guest_stream_read(b, SIZE_MAX, size, count, s); }
size_t fread_s(void *b, size_t room, size_t size, size_t count, void *s) { return fgo_guest_stream_read(b, room, size, count, s); }
size_t fwrite(const void *b, size_t size, size_t count, void *s) { return fgo_guest_stream_write(b, size, count, s); }
int fgetc(void *s) { return fgo_guest_stream_getc(s); }
int fputc(int c, void *s) { return fgo_guest_stream_putc(c, s); }
int ungetc(int c, void *s) { return fgo_guest_stream_ungetc(c, s); }
char *fgets(char *b, int count, void *s) { return fgo_guest_stream_gets(b, count, s); }
int fputs(const char *text, void *s) { return fgo_guest_stream_puts(text, s); }
int fseek(void *s, long long offset, int whence) { return fgo_guest_stream_seek(s, offset, whence); }
long long ftell(void *s) { return fgo_guest_stream_tell(s); }
void rewind(void *s) { fgo_guest_stream_rewind(s); }
int feof(void *s) { return fgo_guest_stream_eof(s); }
int ferror(void *s) { return fgo_guest_stream_error(s); }
void clearerr(void *s) { fgo_guest_stream_clear(s); }
int fgetpos(void *s, long long *p) { return fgo_guest_stream_get_place(s, p); }
int fsetpos(void *s, const long long *p) { return fgo_guest_stream_set_place(s, p); }
int setvbuf(void *s, char *b, int mode, size_t size) { return fgo_guest_stream_setvbuf(s, b, mode, size); }
void lock(void *s) { fgo_guest_stream_lock(s); }
void unlock(void *s) { fgo_guest_stream_unlock(s); }
void buffer_pointers(void *s, char ***base, char ***ptr, int **count) { fgo_guest_stream_buffer(s, base, ptr, count); }
int vfprintf(unsigned long long options, void *s, const char *fmt, u64 va) { return fgo_guest_stream_printf(options, s, fmt, va); }
const gcrt::Entry *lookup(const char *name) { return fgo_guest_stream_lookup(name); }
}
