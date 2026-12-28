/* Owned UCRT stream layer (FILE) for the translated image: the stream object, its buffering and the low-level text-mode
 * translation, with the Universal CRT's exact rules, over a raw file descriptor of the host. The image's own std::filebuf
 * reads and advances the stream's buffer fields directly (_get_stream_buffer_pointers), so the layout of the first 88
 * bytes is the UCRT's (__crt_stdio_stream_data) and every function here keeps _ptr / _base / _cnt as the UCRT does.
 * Behavioural reference: Windows Kits 10.0.26100 Source/ucrt/stdio and lowio (nothing copied).
 *
 * Used for every guest FILE on Linux; on Windows only when the executor runs its owned runtime (validation). */
#ifndef FGO_GUEST_STDIO_H
#define FGO_GUEST_STDIO_H
#include <stddef.h>
#include <stdint.h>
#include "guest_crt.h"

namespace gstdio {
typedef unsigned long long u64;
/* raw descriptor operations of the host (POSIX: read/write/lseek/close; Windows: the CRT's binary-mode _read/... ) */
struct Os {
    long long (*read)(intptr_t fd, void *buffer, size_t bytes);
    long long (*write)(intptr_t fd, const void *buffer, size_t bytes);
    long long (*seek)(intptr_t fd, long long offset, int whence); /* SEEK_SET/CUR/END; -1 + host errno on failure */
    int (*close)(intptr_t fd);
};
const Os &host_os();
/* A new guest stream over an open descriptor. mode is the fopen mode string ("r", "rb", "w+t", "a" ...); the text/binary
   default is the guest's _fmode. The stream owns the descriptor. Null on an invalid mode. */
void *open(intptr_t fd, const char *mode, const Os &os = host_os());
/* the three standard streams (__acrt_iob_func) over the host's descriptors 0, 1, 2 */
void *standard(unsigned index);
bool is_stream(const void *stream);

/* C functions on a guest stream (UCRT semantics; errno is the guest's) */
int fclose(void *s);
int fflush(void *s);
size_t fread(void *buffer, size_t size, size_t count, void *s);
size_t fread_s(void *buffer, size_t buffer_size, size_t size, size_t count, void *s);
size_t fwrite(const void *buffer, size_t size, size_t count, void *s);
int fgetc(void *s);
int fputc(int c, void *s);
int ungetc(int c, void *s);
char *fgets(char *buffer, int count, void *s);
int fputs(const char *text, void *s);
int fseek(void *s, long long offset, int whence);
long long ftell(void *s);
void rewind(void *s);
int feof(void *s);
int ferror(void *s);
void clearerr(void *s);
int fgetpos(void *s, long long *position);
int fsetpos(void *s, const long long *position);
int setvbuf(void *s, char *buffer, int mode, size_t size);
void lock(void *s);
void unlock(void *s);
void buffer_pointers(void *s, char ***base, char ***ptr, int **count);
/* vfprintf / vfscanf of the guest (Microsoft va_list) */
int vfprintf(unsigned long long options, void *s, const char *format, u64 va);
/* the pass-through table of this module (fgetc, _lock_file, __acrt_iob_func, __stdio_common_vfprintf ...) */
const gcrt::Entry *lookup(const char *name);
}

#endif
