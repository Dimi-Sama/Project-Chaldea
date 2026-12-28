/* Owned UCRT stream layer: see guest_stdio.h. */
#include "guest_stdio.h"
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace gcrt { int default_text_mode(); void stdio_invalid(const char *function, const char *detail); }

#ifdef FGO_PS4
/* FreeBSD's <fcntl.h> defines these file flags as macros; the names below are the Microsoft CRT's */
#undef FAPPEND
#undef FDEV
#undef FTEXT
#undef FEOFLAG
#undef FCRLF
#endif
namespace gstdio {
typedef int32_t i32;
enum { IOREAD = 0x1, IOWRITE = 0x2, IOUPDATE = 0x4, IOEOF = 0x8, IOERROR = 0x10, IOCTRLZ = 0x20, IOBUFFER_CRT = 0x40,
       IOBUFFER_USER = 0x80, IOBUFFER_SETVBUF = 0x100, IOBUFFER_STBUF = 0x200, IOBUFFER_NONE = 0x400, IOCOMMIT = 0x800, IOALLOCATED = 0x2000 };
enum { FEOFLAG = 0x02, FCRLF = 0x04, FAPPEND = 0x20, FDEV = 0x40, FTEXT = 0x80 };
enum { INTERNAL_BUFSIZ = 4096, SMALL_BUFSIZ = 512, CR = 13, LF = 10, CTRLZ = 26 };
static const uint32_t MAGIC = 0x46494c45u; /* 'FILE' */

/* __crt_stdio_stream_data (88 bytes on x64), then this module's own state */
struct Stream {
    char *ptr; char *base; int cnt; i32 flags; i32 file; int charbuf; int bufsiz; char *tmpfname;
    unsigned char lock_area[40];                   /* CRITICAL_SECTION in the UCRT: never read by guest code */
    uint32_t magic; uint32_t osfile; intptr_t fd; const Os *os; std::recursive_mutex *mutex; bool standard;
};
static_assert(offsetof(Stream, ptr) == 0 && offsetof(Stream, base) == 8 && offsetof(Stream, cnt) == 16 && offsetof(Stream, flags) == 20 &&
              offsetof(Stream, file) == 24 && offsetof(Stream, charbuf) == 28 && offsetof(Stream, bufsiz) == 32 &&
              offsetof(Stream, tmpfname) == 40 && offsetof(Stream, lock_area) == 48 && offsetof(Stream, magic) == 88,
              "UCRT __crt_stdio_stream_data layout");

static void set_errno(int ucrt) { *gcrt::guest_errno() = ucrt; }
static void host_errno_to_guest() { set_errno(gcrt::ucrt_errno(errno)); }

/* ---------------------------------------------------------------- host descriptors */
static long long os_read(intptr_t fd, void *b, size_t n) {
#ifdef _WIN32
    return _read((int)fd, b, (unsigned)(n > INT_MAX ? INT_MAX : n));
#else
    for (;;) { ssize_t r = ::read((int)fd, b, n); if (r < 0 && errno == EINTR) continue; return r; }
#endif
}
static long long os_write(intptr_t fd, const void *b, size_t n) {
#ifdef _WIN32
    return _write((int)fd, b, (unsigned)(n > INT_MAX ? INT_MAX : n));
#else
    size_t done = 0;
    while (done < n) { ssize_t r = ::write((int)fd, (const char *)b + done, n - done); if (r < 0) { if (errno == EINTR) continue; return done ? (long long)done : -1; } if (!r) break; done += (size_t)r; }
    return (long long)done;
#endif
}
static long long os_seek(intptr_t fd, long long off, int whence) {
#ifdef _WIN32
    return _lseeki64((int)fd, off, whence);
#else
    return (long long)::lseek((int)fd, (off_t)off, whence);
#endif
}
static int os_close(intptr_t fd) {
#ifdef _WIN32
    return _close((int)fd);
#else
    return ::close((int)fd);
#endif
}
static const Os HOST = {os_read, os_write, os_seek, os_close};
const Os &host_os() { return HOST; }

/* ---------------------------------------------------------------- lowio: the descriptor level with text translation */
static long long lowio_seek(Stream *s, long long off, int whence) {
    long long r = s->os->seek(s->fd, off, whence);
    if (r < 0) { host_errno_to_guest(); return -1; }
    s->osfile &= ~(uint32_t)FEOFLAG;
    return r;
}
/* _read: binary as is; text: CRLF -> LF in place, a Ctrl+Z ends the file (lowio/read.cpp translate_text_mode_nolock) */
static int lowio_read(Stream *s, char *buffer, unsigned count) {
    if (!count || (s->osfile & FEOFLAG)) return 0;
    long long got = s->os->read(s->fd, buffer, count);
    if (got < 0) { host_errno_to_guest(); return -1; }
    if (!got || !(s->osfile & FTEXT)) return (int)got;
    if (buffer[0] == LF) s->osfile |= FCRLF; else s->osfile &= ~(uint32_t)FCRLF;
    char *end = buffer + got, *src = buffer, *dst = buffer;
    while (src < end) {
        if (*src == CTRLZ) { if (!(s->osfile & FDEV)) s->osfile |= FEOFLAG; else *dst++ = *src++; break; }
        if (*src != CR) { *dst++ = *src++; continue; }
        if (src + 1 < end) { if (src[1] == LF) { src += 2; *dst++ = LF; } else *dst++ = *src++; continue; }
        ++src; char peek; long long pr = s->os->read(s->fd, &peek, 1);
        if (pr <= 0) { *dst++ = CR; continue; }
        if (peek == LF && dst == buffer) *dst++ = LF;
        else { s->os->seek(s->fd, -1, SEEK_CUR); if (peek != LF) *dst++ = CR; }
    }
    return (int)(dst - buffer);
}
/* _write: binary as is; text: LF -> CRLF. Returns the count of caller bytes written, -1 on failure */
static int lowio_write(Stream *s, const char *data, unsigned count) {
    if (s->osfile & FAPPEND) { if (s->os->seek(s->fd, 0, SEEK_END) < 0) { host_errno_to_guest(); return -1; } }
    if (!(s->osfile & FTEXT)) {
        long long w = s->os->write(s->fd, data, count);
        if (w < 0) { host_errno_to_guest(); return -1; }
        return (int)w;
    }
    std::string out; out.reserve(count + count / 8);
    for (unsigned i = 0; i < count; ++i) { if (data[i] == LF) out += (char)CR; out += data[i]; }
    long long w = s->os->write(s->fd, out.data(), out.size());
    if (w < 0) { host_errno_to_guest(); return -1; }
    if ((size_t)w == out.size()) return (int)count;
    unsigned consumed = 0; long long raw = 0;   /* a short write: the caller bytes that fit */
    for (unsigned i = 0; i < count; ++i) { raw += data[i] == LF ? 2 : 1; if (raw > w) break; ++consumed; }
    return (int)consumed;
}

/* ---------------------------------------------------------------- stdio core */
static Stream *as_stream(void *p) { Stream *s = (Stream *)p; return s && s->magic == MAGIC ? s : nullptr; }
/* open streams, for fflush(NULL) */
static std::mutex registry_lock;
static std::vector<Stream *> registry;
static void register_stream(Stream *s) { std::lock_guard<std::mutex> l(registry_lock); registry.push_back(s); }
static void unregister_stream(Stream *s) { std::lock_guard<std::mutex> l(registry_lock); for (auto &x : registry) if (x == s) { x = registry.back(); registry.pop_back(); break; } }
bool is_stream(const void *p) { return as_stream((void *)p) != nullptr; }
static bool has_big_buffer(Stream *s) { return s->flags & (IOBUFFER_CRT | IOBUFFER_USER); }
static bool has_any_buffer(Stream *s) { return s->flags & (IOBUFFER_CRT | IOBUFFER_USER | IOBUFFER_NONE); }
static void allocate_buffer(Stream *s) {
    s->base = (char *)calloc(1, INTERNAL_BUFSIZ);
    if (s->base) { s->flags |= IOBUFFER_CRT; s->bufsiz = INTERNAL_BUFSIZ; }
    else { s->flags |= IOBUFFER_NONE; s->base = (char *)&s->charbuf; s->bufsiz = 2; }
    s->ptr = s->base; s->cnt = 0;
}
static void free_buffer(Stream *s) {
    if (s->flags & IOBUFFER_CRT) free(s->base);
    s->flags &= ~(IOBUFFER_CRT | IOBUFFER_SETVBUF);
    s->base = s->ptr = nullptr; s->cnt = 0;
}
static int refill_and_read(Stream *s) {
    if (s->flags & IOWRITE) { s->flags |= IOERROR; return EOF; }
    s->flags |= IOREAD;
    if (!has_any_buffer(s)) allocate_buffer(s);
    s->ptr = s->base;
    s->cnt = lowio_read(s, s->base, (unsigned)s->bufsiz);
    if (s->cnt == 0 || s->cnt == -1) { s->flags |= s->cnt ? IOERROR : IOEOF; s->cnt = 0; return EOF; }
    if (!(s->flags & (IOWRITE | IOUPDATE)) && (s->osfile & (FTEXT | FEOFLAG)) == (FTEXT | FEOFLAG)) s->flags |= IOCTRLZ;
    if (s->bufsiz == SMALL_BUFSIZ && (s->flags & IOBUFFER_CRT) && !(s->flags & IOBUFFER_SETVBUF)) s->bufsiz = INTERNAL_BUFSIZ;
    --s->cnt; return (unsigned char)*s->ptr++;
}
static int flush_nolock(Stream *s) {
    if ((s->flags & (IOREAD | IOWRITE)) != IOWRITE || !has_big_buffer(s)) return 0;
    const int bytes = (int)(s->ptr - s->base);
    s->ptr = s->base; s->cnt = 0;
    if (bytes <= 0) return 0;
    if (lowio_write(s, s->base, (unsigned)bytes) != bytes) { s->flags |= IOERROR; return EOF; }
    if (s->flags & IOUPDATE) s->flags &= ~IOWRITE;
    return 0;
}
static bool at_end_of_file(Stream *s) {
    if (s->flags & IOEOF) return true;
    if (has_big_buffer(s) && s->ptr == s->base) return false;
    long long cur = s->os->seek(s->fd, 0, SEEK_CUR); if (cur < 0) return false;
    long long end = s->os->seek(s->fd, 0, SEEK_END); s->os->seek(s->fd, cur, SEEK_SET);
    return end >= 0 && cur == end;
}
static int flush_and_write(Stream *s, int c) {
    if (!(s->flags & (IOWRITE | IOUPDATE))) { set_errno(9 /* EBADF */); s->flags |= IOERROR; return EOF; }
    if (s->flags & IOREAD) {
        const bool to_write = at_end_of_file(s); s->cnt = 0;
        if (!to_write) { s->flags |= IOERROR; return EOF; }
        s->ptr = s->base; s->flags &= ~IOREAD;
    }
    s->flags |= IOWRITE; s->flags &= ~IOEOF; s->cnt = 0;
    if (!has_any_buffer(s) && !s->standard) allocate_buffer(s);
    bool ok;
    if (has_big_buffer(s)) {
        const int pending = (int)(s->ptr - s->base);
        s->ptr = s->base + 1; s->cnt = s->bufsiz - 1;
        int written = 0;
        if (pending > 0) written = lowio_write(s, s->base, (unsigned)pending);
        else if (s->osfile & FAPPEND) { if (lowio_seek(s, 0, SEEK_END) == -1) { s->flags |= IOERROR; return EOF; } }
        *s->base = (char)c; ok = written == pending;
    } else { char ch = (char)c; ok = lowio_write(s, &ch, 1) == 1; }
    if (!ok) { s->flags |= IOERROR; return EOF; }
    return c & 0xff;
}
static long long ftell_nolock(Stream *s) {
    if (s->cnt < 0) s->cnt = 0;
    long long low = s->os->seek(s->fd, 0, SEEK_CUR);
    if (low < 0) { host_errno_to_guest(); return -1; }
    if (!has_big_buffer(s)) return low - s->cnt;
    long long offset = s->ptr - s->base;
    if (s->flags & (IOWRITE | IOREAD)) {
        if (s->osfile & FTEXT) for (const char *p = s->base; p < s->ptr; ++p) if (*p == LF) ++offset;
    } else if (!(s->flags & IOUPDATE)) { set_errno(22); return -1; }
    if (low == 0) return offset;
    if (s->flags & IOREAD) {
        if (s->cnt == 0) return low;
        long long read = s->cnt + (long long)(s->ptr - s->base);
        if (!(s->osfile & FTEXT)) return low - read + offset;
        long long end = s->os->seek(s->fd, 0, SEEK_END);
        if (end == low) {
            long long newlines = 0; for (const char *p = s->base; p < s->base + read; ++p) if (*p == LF) ++newlines;
            read += newlines;
            if (s->flags & IOCTRLZ) ++read;
        } else {
            if (s->os->seek(s->fd, low, SEEK_SET) == -1) { host_errno_to_guest(); return -1; }
            read = (read <= SMALL_BUFSIZ && (s->flags & IOBUFFER_CRT) && !(s->flags & IOBUFFER_SETVBUF)) ? SMALL_BUFSIZ : s->bufsiz;
            if (s->osfile & FCRLF) ++read;
        }
        return low - read + offset;
    }
    return low + offset;
}
static int fseek_nolock(Stream *s, long long offset, int whence) {
    s->flags &= ~IOEOF;
    /* binary read-only fast path: a seek inside the buffer */
    if (whence != SEEK_END && has_any_buffer(s) && !(s->flags & (IOWRITE | IOUPDATE)) && s->cnt > 0 && !(s->osfile & FTEXT)) {
        long long o = offset; bool ok = true;
        if (whence == SEEK_SET) { long long low = s->os->seek(s->fd, 0, SEEK_CUR); if (low < 0) ok = false; else o = offset - (low - s->cnt); }
        if (ok && -(long long)(s->ptr - s->base) <= o && o <= s->cnt) { s->ptr += o; s->cnt -= (int)o; return 0; }
    }
    if (whence == SEEK_CUR) { offset += ftell_nolock(s); whence = SEEK_SET; }
    flush_nolock(s);
    s->ptr = s->base; s->cnt = 0;
    if (s->flags & IOUPDATE) s->flags &= ~(IOWRITE | IOREAD);
    else if ((s->flags & (IOREAD | IOBUFFER_CRT)) == (IOREAD | IOBUFFER_CRT) && !(s->flags & IOBUFFER_SETVBUF)) s->bufsiz = SMALL_BUFSIZ;
    return lowio_seek(s, offset, whence) == -1 ? -1 : 0;
}

/* ---------------------------------------------------------------- public functions */
struct Locked { Stream *s; explicit Locked(Stream *x) : s(x) { s->mutex->lock(); } ~Locked() { s->mutex->unlock(); } };
static Stream *valid(void *p, const char *function) {
    Stream *s = as_stream(p);
    if (!s) { set_errno(22); gcrt::stdio_invalid(function, "not a stream of this runtime"); }
    return s;
}
void *open(intptr_t fd, const char *mode, const Os &os) {
    if (!mode) return nullptr;
    i32 flags = 0; uint32_t osfile = 0;
    switch (*mode) { case 'r': flags = IOREAD; break; case 'w': flags = IOWRITE; break; case 'a': flags = IOWRITE; osfile |= FAPPEND; break; default: return nullptr; }
    int text = gcrt::default_text_mode();
    for (const char *p = mode + 1; *p; ++p) {
        if (*p == '+') flags = IOUPDATE;
        else if (*p == 't') text = 1;
        else if (*p == 'b') text = 0;
        else if (*p == 'c') flags |= IOCOMMIT;
        else if (*p == 'n' || *p == 'S' || *p == 'R' || *p == 'T' || *p == 'D' || *p == 'N' || *p == 'x' || *p == ' ') {}
        else if (*p == ',') break;
        else return nullptr;
    }
    if (text) osfile |= FTEXT;
    Stream *s = (Stream *)calloc(1, sizeof(Stream));
    if (!s) return nullptr;
    s->flags = flags | IOALLOCATED; s->file = (i32)fd; s->magic = MAGIC; s->osfile = osfile; s->fd = fd; s->os = &os; s->mutex = new std::recursive_mutex;
    register_stream(s);
    return s;
}
void *standard(unsigned index) {
    static Stream streams[3];
    static std::once_flag once;
    std::call_once(once, [] {
        for (unsigned i = 0; i < 3; ++i) {
            Stream &s = streams[i]; memset(&s, 0, sizeof s);
            s.flags = i ? IOWRITE : IOREAD; s.file = (i32)i; s.magic = MAGIC; s.osfile = FTEXT | FDEV; s.fd = (intptr_t)i; s.os = &HOST;
            s.mutex = new std::recursive_mutex; s.standard = true;
            if (i == 2) { s.base = s.ptr = (char *)&s.charbuf; s.bufsiz = 2; s.flags |= IOBUFFER_NONE; } /* stderr: unbuffered */
        }
    });
    return index < 3 ? &streams[index] : nullptr;
}
int fclose(void *p) {
    Stream *s = valid(p, "fclose"); if (!s) return EOF;
    int r;
    { Locked l(s); r = flush_nolock(s); free_buffer(s); if (!s->standard) { if (s->os->close(s->fd)) { host_errno_to_guest(); r = EOF; } } }
    if (!s->standard) { unregister_stream(s); s->magic = 0; delete s->mutex; free(s); }
    return r;
}
int fflush(void *p) {
    if (!p) { /* every open stream, the standard ones included */
        std::vector<Stream *> all; { std::lock_guard<std::mutex> l(registry_lock); all = registry; }
        int r = 0; for (Stream *s : all) { Locked l(s); if (flush_nolock(s)) r = EOF; }
        for (unsigned i = 1; i < 3; ++i) { Stream *s = (Stream *)standard(i); Locked l(s); if (flush_nolock(s)) r = EOF; }
        return r;
    }
    Stream *s = valid(p, "fflush"); if (!s) return EOF;
    Locked l(s); return flush_nolock(s);
}
size_t fread_s(void *buffer, size_t buffer_size, size_t size, size_t count, void *p) {
    if (!size || !count) return 0;
    Stream *s = valid(p, "fread_s"); if (!s) return 0;
    if (!buffer || count > SIZE_MAX / size) { set_errno(22); gcrt::stdio_invalid("fread_s", "invalid buffer"); return 0; }
    Locked l(s);
    unsigned stream_buffer = has_any_buffer(s) ? (unsigned)s->bufsiz : INTERNAL_BUFSIZ;
    const size_t total = size * count; char *data = (char *)buffer; size_t remaining = total, room = buffer_size;
    while (remaining) {
        if (has_any_buffer(s) && s->cnt) {
            if (s->cnt < 0) { s->flags |= IOERROR; return (total - remaining) / size; }
            unsigned n = remaining < (size_t)s->cnt ? (unsigned)remaining : (unsigned)s->cnt;
            if (n > room) { set_errno(34); gcrt::stdio_invalid("fread_s", "buffer too small"); return (total - remaining) / size; }
            memcpy(data, s->ptr, n); remaining -= n; s->cnt -= (int)n; s->ptr += n; data += n; room -= n;
        } else if (remaining >= stream_buffer) {
            unsigned max = remaining > INT_MAX ? (unsigned)INT_MAX : (unsigned)remaining;
            unsigned n = stream_buffer ? max - max % stream_buffer : max;
            if (n > room) { set_errno(34); gcrt::stdio_invalid("fread_s", "buffer too small"); return (total - remaining) / size; }
            s->ptr = s->base; s->cnt = 0;
            int got = lowio_read(s, data, n);
            if (got == 0) { s->flags |= IOEOF; return (total - remaining) / size; }
            if (got < 0) { s->flags |= IOERROR; return (total - remaining) / size; }
            remaining -= (size_t)got; data += got; room -= (size_t)got;
        } else {
            int c = refill_and_read(s);
            if (c == EOF) return (total - remaining) / size;
            if (!room) { set_errno(34); gcrt::stdio_invalid("fread_s", "buffer too small"); return (total - remaining) / size; }
            *data++ = (char)c; --remaining; --room; stream_buffer = (unsigned)s->bufsiz;
        }
    }
    return count;
}
size_t fread(void *buffer, size_t size, size_t count, void *p) { return fread_s(buffer, SIZE_MAX, size, count, p); }
size_t fwrite(const void *buffer, size_t size, size_t count, void *p) {
    if (!size || !count) return 0;
    Stream *s = valid(p, "fwrite"); if (!s) return 0;
    Locked l(s);
    unsigned stream_buffer = has_any_buffer(s) ? (unsigned)s->bufsiz : INTERNAL_BUFSIZ;
    const size_t total = size * count; const char *data = (const char *)buffer; size_t remaining = total;
    while (remaining) {
        if (has_big_buffer(s) && s->cnt) {
            if (s->cnt < 0) { s->flags |= IOERROR; return (total - remaining) / size; }
            if (s->flags & IOREAD) return (total - remaining) / size;
            size_t n = remaining < (size_t)s->cnt ? remaining : (size_t)s->cnt;
            memcpy(s->ptr, data, n); remaining -= n; s->cnt -= (int)n; s->ptr += n; data += n;
        } else if (remaining >= stream_buffer) {
            if (has_big_buffer(s) && flush_nolock(s)) return (total - remaining) / size;
            size_t max = stream_buffer ? remaining - remaining % stream_buffer : remaining;
            unsigned n = (unsigned)(max < (size_t)UINT_MAX - 1 ? max : (size_t)UINT_MAX - 1);
            int w = lowio_write(s, data, n);
            if (w < 0) { s->flags |= IOERROR; return (total - remaining) / size; }
            unsigned done = (unsigned)w > n ? n : (unsigned)w; remaining -= done; data += done;
            if ((unsigned)w < n) { s->flags |= IOERROR; return (total - remaining) / size; }
        } else {
            if (flush_and_write(s, (unsigned char)*data) == EOF) return (total - remaining) / size;
            ++data; --remaining; stream_buffer = s->bufsiz > 0 ? (unsigned)s->bufsiz : 1;
        }
    }
    return count;
}
int fgetc(void *p) {
    Stream *s = valid(p, "fgetc"); if (!s) return EOF;
    Locked l(s);
    return --s->cnt >= 0 ? (unsigned char)*s->ptr++ : refill_and_read(s);
}
int fputc(int c, void *p) {
    Stream *s = valid(p, "fputc"); if (!s) return EOF;
    Locked l(s);
    return --s->cnt >= 0 ? (unsigned char)(*s->ptr++ = (char)c) : flush_and_write(s, c);
}
int ungetc(int c, void *p) {
    Stream *s = valid(p, "ungetc"); if (!s) return EOF;
    Locked l(s);
    if (c == EOF) return EOF;
    const bool read_only = (s->flags & IOREAD) == IOREAD, rw_write = (s->flags & (IOUPDATE | IOWRITE)) == (IOUPDATE | IOWRITE);
    if (!read_only && !rw_write) return EOF;
    if (!s->base) allocate_buffer(s);
    if (s->ptr == s->base) { if (s->cnt) return EOF; ++s->ptr; }
    --s->ptr; *s->ptr = (char)c; ++s->cnt;
    s->flags &= ~IOEOF; s->flags |= IOREAD;
    return c & 0xff;
}
char *fgets(char *buffer, int count, void *p) {
    if (!buffer || count <= 0) { set_errno(22); gcrt::stdio_invalid("fgets", "invalid buffer"); return nullptr; }
    Stream *s = valid(p, "fgets"); if (!s) return nullptr;
    Locked l(s);
    char *out = buffer;
    while (--count > 0) {
        int c = --s->cnt >= 0 ? (unsigned char)*s->ptr++ : refill_and_read(s);
        if (c == EOF) { if (out == buffer) return nullptr; break; }
        *out++ = (char)c;
        if (c == '\n') break;
    }
    *out = 0; return buffer;
}
int fputs(const char *text, void *p) {
    if (!text) { set_errno(22); gcrt::stdio_invalid("fputs", "null string"); return EOF; }
    size_t n = strlen(text);
    return fwrite(text, 1, n, p) == n ? 0 : EOF;
}
int fseek(void *p, long long offset, int whence) {
    Stream *s = valid(p, "fseek"); if (!s) return -1;
    if (whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END) { set_errno(22); gcrt::stdio_invalid("fseek", "invalid origin"); return -1; }
    Locked l(s); return fseek_nolock(s, offset, whence);
}
long long ftell(void *p) { Stream *s = valid(p, "ftell"); if (!s) return -1; Locked l(s); return ftell_nolock(s); }
void rewind(void *p) {
    Stream *s = valid(p, "rewind"); if (!s) return;
    Locked l(s);
    flush_nolock(s); s->ptr = s->base; s->cnt = 0;
    s->flags &= ~(IOERROR | IOEOF); s->osfile &= ~(uint32_t)FEOFLAG;
    if (s->flags & IOUPDATE) s->flags &= ~(IOREAD | IOWRITE);
    if (lowio_seek(s, 0, SEEK_SET) == -1) s->flags |= IOERROR;
}
int feof(void *p) { Stream *s = valid(p, "feof"); return s ? (s->flags & IOEOF) : 0; }
int ferror(void *p) { Stream *s = valid(p, "ferror"); return s ? (s->flags & IOERROR) : 0; }
void clearerr(void *p) { Stream *s = valid(p, "clearerr"); if (!s) return; Locked l(s); s->flags &= ~(IOERROR | IOEOF); s->osfile &= ~(uint32_t)FEOFLAG; }
int fgetpos(void *p, long long *pos) {
    if (!pos) { set_errno(22); gcrt::stdio_invalid("fgetpos", "null position"); return -1; }
    long long r = ftell(p); *pos = r; return r == -1 ? -1 : 0;
}
int fsetpos(void *p, const long long *pos) {
    if (!pos) { set_errno(22); gcrt::stdio_invalid("fsetpos", "null position"); return -1; }
    return fseek(p, *pos, SEEK_SET);
}
int setvbuf(void *p, char *buffer, int mode, size_t size) {
    Stream *s = valid(p, "setvbuf"); if (!s) return -1;
    if (mode != 0x4 /* _IONBF */ && mode != 0x0 /* _IOFBF */ && mode != 0x40 /* _IOLBF */) { set_errno(22); gcrt::stdio_invalid("setvbuf", "invalid mode"); return -1; }
    if (mode != 0x4 && (size < 2 || size > INT_MAX)) { set_errno(22); gcrt::stdio_invalid("setvbuf", "invalid size"); return -1; }
    Locked l(s);
    const size_t usable = size & ~(size_t)1;
    flush_nolock(s); free_buffer(s);
    s->flags &= ~(IOBUFFER_CRT | IOBUFFER_USER | IOBUFFER_NONE | IOBUFFER_SETVBUF | IOBUFFER_STBUF | IOCTRLZ);
    if (mode & 0x4) { s->flags |= IOBUFFER_NONE; s->bufsiz = 2; s->ptr = s->base = (char *)&s->charbuf; s->cnt = 0; return 0; }
    if (!buffer) {
        char *b = (char *)calloc(1, usable); if (!b) return -1;
        s->flags |= IOBUFFER_CRT | IOBUFFER_SETVBUF; s->bufsiz = (int)usable; s->ptr = s->base = b; s->cnt = 0; return 0;
    }
    s->flags |= IOBUFFER_USER | IOBUFFER_SETVBUF; s->bufsiz = (int)usable; s->ptr = s->base = buffer; s->cnt = 0; return 0;
}
void lock(void *p) { Stream *s = as_stream(p); if (s) s->mutex->lock(); }
void unlock(void *p) { Stream *s = as_stream(p); if (s) s->mutex->unlock(); }
void buffer_pointers(void *p, char ***base, char ***ptr, int **count) {
    Stream *s = as_stream(p);
    if (!s) { set_errno(22); gcrt::stdio_invalid("_get_stream_buffer_pointers", "not a stream"); return; }
    if (base) *base = &s->base; if (ptr) *ptr = &s->ptr; if (count) *count = &s->cnt;
}
struct StreamSink { Stream *s; };
static void stream_put(void *u, const void *chars, size_t n) { fwrite(chars, 1, n, ((StreamSink *)u)->s); }
int vfprintf(unsigned long long options, void *p, const char *format, u64 va) {
    Stream *s = valid(p, "vfprintf"); if (!s) return -1;
    if (!format) { set_errno(22); gcrt::stdio_invalid("vfprintf", "null format"); return -1; }
    Locked l(s);
    StreamSink u{s}; gcrt::Sink sink{stream_put, &u, 0, false};
    if (!gcrt::format(options, format, va, sink)) return -1;
    if (s->flags & IOERROR) return -1;
    if (s->standard && s->fd == 2) fflush(s);
    return sink.written > INT_MAX ? -1 : (int)sink.written;
}

/* ---------------------------------------------------------------- the pass-through table */
static u64 r_int(int v) { return (u64)(uint32_t)v; }
static void *F(u64 p) { return (void *)(uintptr_t)p; }
static u64 t_fflush(u64 s) { return r_int(fflush(F(s))); }
static u64 t_feof(u64 s) { return r_int(feof(F(s))); }
static u64 t_ferror(u64 s) { return r_int(ferror(F(s))); }
static u64 t_clearerr(u64 s) { clearerr(F(s)); return 0; }
static u64 t_fgetc(u64 s) { return r_int(fgetc(F(s))); }
static u64 t_fputc(u64 c, u64 s) { return r_int(fputc((int)c, F(s))); }
static u64 t_ungetc(u64 c, u64 s) { return r_int(ungetc((int)c, F(s))); }
static u64 t_fgets(u64 b, u64 n, u64 s) { return (u64)(uintptr_t)fgets((char *)F(b), (int)n, F(s)); }
static u64 t_fputs(u64 t, u64 s) { return r_int(fputs((const char *)F(t), F(s))); }
static u64 t_ftell(u64 s) { long long r = ftell(F(s)); return r > INT_MAX ? r_int(-1) : r_int((int)r); }
static u64 t_rewind(u64 s) { rewind(F(s)); return 0; }
static u64 t_fgetpos(u64 s, u64 pos) { return r_int(fgetpos(F(s), (long long *)F(pos))); }
static u64 t_fsetpos(u64 s, u64 pos) { return r_int(fsetpos(F(s), (const long long *)F(pos))); }
static u64 t_setvbuf(u64 s, u64 b, u64 mode, u64 size) { return r_int(setvbuf(F(s), (char *)F(b), (int)mode, (size_t)size)); }
static u64 t_lock(u64 s) { lock(F(s)); return 0; }
static u64 t_unlock(u64 s) { unlock(F(s)); return 0; }
static u64 t_buffer_pointers(u64 s, u64 b, u64 p, u64 c) { buffer_pointers(F(s), (char ***)F(b), (char ***)F(p), (int **)F(c)); return 0; }
static u64 t_fread_s(u64 b, u64 bs, u64 size, u64 count, u64 s) { return fread_s(F(b), (size_t)bs, (size_t)size, (size_t)count, F(s)); }
static u64 t_iob(u64 i) { return (u64)(uintptr_t)standard((unsigned)i); }
static u64 t_vfprintf(u64 options, u64 s, u64 format, u64 locale, u64 va) { (void)locale; return r_int(vfprintf(options, F(s), (const char *)F(format), va)); }
#define I(name, fn) {name, gcrt::INTEGER, (void *)(fn)}
static const gcrt::Entry TABLE[] = {
    I("fflush", t_fflush), I("feof", t_feof), I("ferror", t_ferror), I("clearerr", t_clearerr), I("fgetc", t_fgetc), I("getc", t_fgetc),
    I("fputc", t_fputc), I("ungetc", t_ungetc), I("fgets", t_fgets), I("fputs", t_fputs), I("ftell", t_ftell), I("rewind", t_rewind),
    I("fgetpos", t_fgetpos), I("fsetpos", t_fsetpos), I("setvbuf", t_setvbuf), I("_lock_file", t_lock), I("_unlock_file", t_unlock),
    I("_get_stream_buffer_pointers", t_buffer_pointers), I("fread_s", t_fread_s), I("__acrt_iob_func", t_iob),
    I("__stdio_common_vfprintf", t_vfprintf),
};
#undef I
const gcrt::Entry *lookup(const char *name) {
    for (const auto &e : TABLE) if (!strcmp(e.name, name)) return &e;
    return nullptr;
}
}
