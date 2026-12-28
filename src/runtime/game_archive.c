/* Game asset archive (FGAR) reader: see game_archive.h. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "game_archive.h"
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/types.h>
#include <unistd.h>
#endif

enum { HEADER = 128, SEGMENT_RECORD = 16, DIR_RECORD = 32, CHILD_RECORD = 4, FILE_RECORD = 72, VERSION = 1 };
static const char MAGIC[8] = { 'F', 'G', 'A', 'R', 'I', 'D', 'X', 0 };
#define NO_PARENT 0xffffffffu

typedef struct { uint64_t size; const char *name; } segment;
typedef struct { const char *path, *name; uint32_t parent, child_first, child_count, file_first, file_count; } directory;
typedef struct { const char *name; uint32_t dir, segment; uint64_t offset, size; int64_t mtime; const uint8_t *sha256; } entry;
struct fgo_archive {
    unsigned char *index; uint64_t index_size;
    uint32_t segment_count, dir_count, child_count, file_count;
    uint64_t data_bytes;
    segment *segments; directory *dirs; uint32_t *children; entry *files;
#ifdef _WIN32
    HANDLE *handles;
#else
    int *fds;
#endif
};

static uint32_t u32(const unsigned char *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint64_t u64(const unsigned char *p) { uint64_t v; memcpy(&v, p, 8); return v; }
static int failf(char *error, size_t cap, int code, const char *fmt, ...) {
    if (error && cap) { va_list a; va_start(a, fmt); vsnprintf(error, cap, fmt, a); va_end(a); }
    return code;
}

/* ---- SHA-256 (FIPS 180-4) ---- */
static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
    0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
    0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2 };
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void sha_block(uint32_t h[8], const uint8_t *p) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; ++i) {
        const uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3), s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (int i = 0; i < 64; ++i) {
        const uint32_t t1 = k + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        const uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        k = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}
void fgo_sha256_init(fgo_sha256 *s) {
    static const uint32_t init[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memcpy(s->h, init, sizeof init); s->bytes = 0; s->used = 0;
}
void fgo_sha256_update(fgo_sha256 *s, const void *data, size_t n) {
    const uint8_t *p = data; s->bytes += n;
    if (s->used) { size_t take = 64 - s->used < n ? 64 - s->used : n; memcpy(s->block + s->used, p, take); s->used += take; p += take; n -= take;
                   if (s->used == 64) { sha_block(s->h, s->block); s->used = 0; } }
    for (; n >= 64; p += 64, n -= 64) sha_block(s->h, p);
    if (n) { memcpy(s->block, p, n); s->used = n; }
}
void fgo_sha256_final(fgo_sha256 *s, uint8_t out[32]) {
    const uint64_t bits = s->bytes * 8; uint8_t pad[72] = { 0x80 }; const size_t n = (s->used < 56 ? 56 : 120) - s->used;
    for (int i = 0; i < 8; ++i) pad[n + i] = (uint8_t)(bits >> (56 - 8 * i));
    const uint64_t keep = s->bytes; fgo_sha256_update(s, pad, n + 8); s->bytes = keep;
    for (int i = 0; i < 8; ++i) { out[4 * i] = (uint8_t)(s->h[i] >> 24); out[4 * i + 1] = (uint8_t)(s->h[i] >> 16); out[4 * i + 2] = (uint8_t)(s->h[i] >> 8); out[4 * i + 3] = (uint8_t)s->h[i]; }
}

/* ---- host files ---- */
#ifdef _WIN32
typedef HANDLE host_file;
#define NO_FILE INVALID_HANDLE_VALUE
static host_file host_open(const char *path) {
    wchar_t w[4096]; if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, w, 4096)) return NO_FILE;
    return CreateFileW(w, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
}
static void host_close(host_file f) { CloseHandle(f); }
static int64_t host_size(host_file f) { LARGE_INTEGER v; return GetFileSizeEx(f, &v) ? (int64_t)v.QuadPart : -1; }
static int64_t host_pread(host_file f, void *buffer, size_t len, uint64_t offset) {
    size_t done = 0;
    while (done < len) {
        OVERLAPPED o; memset(&o, 0, sizeof o); o.Offset = (DWORD)(offset + done); o.OffsetHigh = (DWORD)((offset + done) >> 32);
        DWORD want = len - done > (1u << 30) ? (1u << 30) : (DWORD)(len - done), got = 0;
        if (!ReadFile(f, (char *)buffer + done, want, &got, &o)) { if (GetLastError() == ERROR_HANDLE_EOF) break; errno = EIO; return -1; }
        if (!got) break;
        done += got;
    }
    return (int64_t)done;
}
#else
typedef int host_file;
#define NO_FILE (-1)
static host_file host_open(const char *path) { return open(path, O_RDONLY | O_CLOEXEC); }
static void host_close(host_file f) { close(f); }
static int64_t host_size(host_file f) { const off_t end = lseek(f, 0, SEEK_END); return end < 0 ? -1 : (int64_t)end; }
static int64_t host_pread(host_file f, void *buffer, size_t len, uint64_t offset) {
    size_t done = 0;
    while (done < len) {
        const ssize_t got = pread(f, (char *)buffer + done, len - done, (off_t)(offset + done));
        if (got < 0) { if (errno == EINTR) continue; return -1; }
        if (!got) break;
        done += (size_t)got;
    }
    return (int64_t)done;
}
#endif

static host_file *segment_files(fgo_archive *a) {
#ifdef _WIN32
    return a->handles;
#else
    return a->fds;
#endif
}

void fgo_archive_close(fgo_archive *a) {
    if (!a) return;
    host_file *f = segment_files(a);
    if (f) for (uint32_t i = 0; i < a->segment_count; ++i) if (f[i] != NO_FILE) host_close(f[i]);
    free(f); free(a->segments); free(a->dirs); free(a->children); free(a->files); free(a->index); free(a);
}

/* a NUL-terminated name inside the strings table */
static const char *string_at(const unsigned char *strings, uint64_t size, uint32_t off, uint32_t len) {
    if ((uint64_t)off + len >= size || strings[off + len] || memchr(strings + off, 0, len)) return NULL;
    return (const char *)strings + off;
}
static int valid_name(const char *n) { return *n && strcmp(n, ".") && strcmp(n, "..") && !strchr(n, '/') && !strchr(n, '\\'); }

int fgo_archive_open(const char *index_path, fgo_archive **out, char *error, size_t cap) {
    if (!index_path || !out) return failf(error, cap, EINVAL, "no index");
    *out = NULL;
    host_file f = host_open(index_path);
    if (f == NO_FILE) return failf(error, cap, ENOENT, "index %s cannot be opened", index_path);
    const int64_t size = host_size(f);
    if (size < HEADER || size > (int64_t)1 << 31) { host_close(f); return failf(error, cap, EINVAL, "index %s: size %lld", index_path, (long long)size); }
    fgo_archive *a = calloc(1, sizeof *a);
    if (!a || !(a->index = malloc((size_t)size))) { host_close(f); free(a); return failf(error, cap, ENOMEM, "index %s: no memory", index_path); }
    a->index_size = (uint64_t)size;
    const int64_t got = host_pread(f, a->index, (size_t)size, 0);
    host_close(f);
    int code = EINVAL;
#define BAD(...) do { code = failf(error, cap, EINVAL, __VA_ARGS__); goto fail; } while (0)
    if (got != size) BAD("index %s: short read", index_path);
    const unsigned char *h = a->index;
    if (memcmp(h, MAGIC, 8) || u32(h + 8) != VERSION || u32(h + 12) != HEADER || u64(h + 16) != (uint64_t)size)
        BAD("index %s: not an FGAR version %d index", index_path, VERSION);
    { fgo_sha256 s; uint8_t sum[32]; fgo_sha256_init(&s); fgo_sha256_update(&s, h + HEADER, (size_t)size - HEADER); fgo_sha256_final(&s, sum);
      if (memcmp(sum, h + 96, 32)) BAD("index %s: checksum mismatch (damaged index)", index_path); }
    a->segment_count = u32(h + 24); a->dir_count = u32(h + 28); a->file_count = u32(h + 32); a->child_count = u32(h + 36);
    const uint64_t seg_off = u64(h + 40), dir_off = u64(h + 48), child_off = u64(h + 56), file_off = u64(h + 64), str_off = u64(h + 72), str_size = u64(h + 80);
    const uint64_t declared_bytes = u64(h + 88);
    const struct { uint64_t off, count, rec; } tables[] = { { seg_off, a->segment_count, SEGMENT_RECORD }, { dir_off, a->dir_count, DIR_RECORD },
        { child_off, a->child_count, CHILD_RECORD }, { file_off, a->file_count, FILE_RECORD }, { str_off, str_size, 1 } };
    for (size_t i = 0; i < sizeof tables / sizeof *tables; ++i)
        if (tables[i].off < HEADER || tables[i].off > (uint64_t)size || tables[i].count > ((uint64_t)size - tables[i].off) / tables[i].rec) BAD("index %s: table %u out of bounds", index_path, (unsigned)i);
    if (!a->dir_count || !a->segment_count || !str_size) BAD("index %s: empty", index_path);
    const unsigned char *strings = h + str_off;
    a->segments = calloc(a->segment_count, sizeof *a->segments); a->dirs = calloc(a->dir_count, sizeof *a->dirs);
    a->children = calloc(a->child_count ? a->child_count : 1, sizeof *a->children); a->files = calloc(a->file_count ? a->file_count : 1, sizeof *a->files);
    host_file *files = calloc(a->segment_count, sizeof *files);
#ifdef _WIN32
    a->handles = files;
#else
    a->fds = files;
#endif
    if (!a->segments || !a->dirs || !a->children || !a->files || !files) { code = failf(error, cap, ENOMEM, "index %s: no memory", index_path); goto fail; }
    for (uint32_t i = 0; i < a->segment_count; ++i) files[i] = NO_FILE;
    /* segments: files beside the index, of the recorded size */
    {   char dir[4096]; snprintf(dir, sizeof dir, "%s", index_path);
        char *cut = strrchr(dir, '/'); char *cut2 = strrchr(dir, '\\'); if (cut2 && (!cut || cut2 > cut)) cut = cut2;
        if (cut) cut[1] = 0; else dir[0] = 0;
        for (uint32_t i = 0; i < a->segment_count; ++i) {
            const unsigned char *r = h + seg_off + (uint64_t)i * SEGMENT_RECORD;
            const char *name = string_at(strings, str_size, u32(r + 8), u32(r + 12));
            if (!name || !valid_name(name)) BAD("index %s: segment %u has no valid name", index_path, i);
            a->segments[i].size = u64(r); a->segments[i].name = name;
            char p[4600]; snprintf(p, sizeof p, "%s%s", dir, name);
            if ((files[i] = host_open(p)) == NO_FILE) { code = failf(error, cap, ENOENT, "segment %s cannot be opened", p); goto fail; }
            const int64_t actual = host_size(files[i]);
            if (actual < 0 || (uint64_t)actual != a->segments[i].size) BAD("segment %s: %lld bytes, the index says %llu", p, (long long)actual, (unsigned long long)a->segments[i].size);
        }
    }
    /* directories: root first, sorted by path, path = parent path + "/" + name */
    for (uint32_t i = 0; i < a->dir_count; ++i) {
        const unsigned char *r = h + dir_off + (uint64_t)i * DIR_RECORD;
        directory *d = &a->dirs[i];
        d->path = string_at(strings, str_size, u32(r), u32(r + 4));
        d->parent = u32(r + 8); d->child_first = u32(r + 12); d->child_count = u32(r + 16); d->file_first = u32(r + 20); d->file_count = u32(r + 24);
        if (!d->path) BAD("index %s: directory %u has no path", index_path, i);
        if (!i) { if (*d->path || d->parent != NO_PARENT) BAD("index %s: directory 0 is not the root", index_path); d->name = d->path; }
        else {
            if (d->parent >= i || strcmp(a->dirs[i - 1].path, d->path) >= 0) BAD("index %s: directory %u out of order", index_path, i);
            const char *pp = a->dirs[d->parent].path; const size_t pn = strlen(pp);
            d->name = d->path + (pn ? pn + 1 : 0);
            if (strncmp(d->path, pp, pn) || (pn && d->path[pn] != '/') || !valid_name(d->name)) BAD("index %s: directory %u path does not extend its parent", index_path, i);
        }
        if (d->child_first > a->child_count || d->child_count > a->child_count - d->child_first) BAD("index %s: directory %u children out of range", index_path, i);
        if (d->file_first > a->file_count || d->file_count > a->file_count - d->file_first) BAD("index %s: directory %u files out of range", index_path, i);
    }
    for (uint32_t i = 0; i < a->child_count; ++i) a->children[i] = u32(h + child_off + (uint64_t)i * CHILD_RECORD);
    for (uint32_t i = 0; i < a->dir_count; ++i) {
        const directory *d = &a->dirs[i];
        for (uint32_t k = 0; k < d->child_count; ++k) {
            const uint32_t c = a->children[d->child_first + k];
            if (c >= a->dir_count || a->dirs[c].parent != i || (k && strcmp(a->dirs[a->children[d->child_first + k - 1]].name, a->dirs[c].name) >= 0))
                BAD("index %s: children of directory %u invalid", index_path, i);
        }
    }
    /* files: grouped by directory in directory order, sorted by name, laid out in index order without overlap */
    {   uint64_t total = 0;
        for (uint32_t i = 0; i < a->file_count; ++i) {
            const unsigned char *r = h + file_off + (uint64_t)i * FILE_RECORD;
            entry *e = &a->files[i];
            e->dir = u32(r); e->name = string_at(strings, str_size, u32(r + 4), u32(r + 8)); e->segment = u32(r + 12);
            e->offset = u64(r + 16); e->size = u64(r + 24); e->mtime = (int64_t)u64(r + 32); e->sha256 = r + 40;
            if (!e->name || !valid_name(e->name) || e->dir >= a->dir_count || e->segment >= a->segment_count) BAD("index %s: file %u invalid", index_path, i);
            if (e->offset > a->segments[e->segment].size || e->size > a->segments[e->segment].size - e->offset) BAD("index %s: file %u outside its segment", index_path, i);
            if (i) { const entry *p = &a->files[i - 1];
                if (e->dir < p->dir || (e->dir == p->dir && strcmp(p->name, e->name) >= 0)) BAD("index %s: file %u out of order", index_path, i);
                if (e->segment < p->segment || (e->segment == p->segment && e->offset < p->offset + p->size)) BAD("index %s: file %u overlaps file %u", index_path, i, i - 1); }
            total += e->size;
        }
        /* the directories' file ranges partition the files in order, each file inside its own directory's range */
        uint32_t sum = 0;
        for (uint32_t d = 0; d < a->dir_count; ++d) {
            if (a->dirs[d].file_first != sum) BAD("index %s: directory %u file range is not contiguous", index_path, d);
            for (uint32_t i = 0; i < a->dirs[d].file_count; ++i) if (a->files[sum + i].dir != d) BAD("index %s: file %u not in its directory's range", index_path, sum + i);
            sum += a->dirs[d].file_count;
        }
        if (sum != a->file_count) BAD("index %s: file ranges do not cover the files", index_path);
        if (total != declared_bytes) BAD("index %s: %llu bytes of files, the header says %llu", index_path, (unsigned long long)total, (unsigned long long)declared_bytes);
        a->data_bytes = total;
    }
    /* a name is a file or a directory, never both */
    for (uint32_t i = 0; i < a->file_count; ++i) {
        const directory *d = &a->dirs[a->files[i].dir]; uint32_t lo = 0, hi = d->child_count;
        while (lo < hi) { const uint32_t mid = lo + (hi - lo) / 2; const int c = strcmp(a->dirs[a->children[d->child_first + mid]].name, a->files[i].name); if (!c) BAD("index %s: %s is a file and a directory", index_path, a->files[i].name); if (c < 0) lo = mid + 1; else hi = mid; }
    }
#undef BAD
    *out = a; return 0;
fail:
    fgo_archive_close(a); return code;
}

uint32_t fgo_archive_file_count(const fgo_archive *a) { return a ? a->file_count : 0; }
uint32_t fgo_archive_dir_count(const fgo_archive *a) { return a ? a->dir_count : 0; }
uint32_t fgo_archive_segment_count(const fgo_archive *a) { return a ? a->segment_count : 0; }
uint64_t fgo_archive_data_bytes(const fgo_archive *a) { return a ? a->data_bytes : 0; }
const uint8_t *fgo_archive_index_sha256(const fgo_archive *a) { return a ? a->index + 96 : NULL; }

/* the child directory / file of d named [name, name+n) */
static int find_child(const fgo_archive *a, uint32_t d, const char *name, size_t n, uint32_t *index) {
    const directory *dir = &a->dirs[d];
    uint32_t lo = 0, hi = dir->child_count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2, c = a->children[dir->child_first + mid];
        const char *s = a->dirs[c].name; int r = strncmp(s, name, n); if (!r && s[n]) r = 1;
        if (!r) { *index = c; return FGO_ARCHIVE_DIR; }
        if (r < 0) lo = mid + 1; else hi = mid;
    }
    lo = dir->file_first; hi = dir->file_first + dir->file_count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2; const char *s = a->files[mid].name;
        int r = strncmp(s, name, n); if (!r && s[n]) r = 1;
        if (!r) { *index = mid; return FGO_ARCHIVE_FILE; }
        if (r < 0) lo = mid + 1; else hi = mid;
    }
    return FGO_ARCHIVE_NONE;
}
int fgo_archive_lookup(const fgo_archive *a, const char *rel, uint32_t *index) {
    if (!a || !rel || !index) return FGO_ARCHIVE_NONE;
    uint32_t d = 0; const char *p = rel;
    while (*p == '/') ++p;
    if (!*p) { *index = 0; return FGO_ARCHIVE_DIR; }
    for (;;) {
        const char *s = p; while (*p && *p != '/') ++p;
        const size_t n = (size_t)(p - s); while (*p == '/') ++p;
        uint32_t i; const int kind = find_child(a, d, s, n, &i);
        if (!*p) { if (kind) *index = i; return kind; }
        if (kind != FGO_ARCHIVE_DIR) return FGO_ARCHIVE_NONE;
        d = i;
    }
}
int fgo_archive_file(const fgo_archive *a, uint32_t i, fgo_archive_file_info *out) {
    if (!a || i >= a->file_count || !out) return EINVAL;
    const entry *e = &a->files[i];
    *out = (fgo_archive_file_info){ e->name, e->dir, e->segment, e->offset, e->size, e->mtime, e->sha256 };
    return 0;
}
const char *fgo_archive_dir_path(const fgo_archive *a, uint32_t d) { return a && d < a->dir_count ? a->dirs[d].path : NULL; }
uint32_t fgo_archive_dir_entries(const fgo_archive *a, uint32_t d) { return a && d < a->dir_count ? a->dirs[d].child_count + a->dirs[d].file_count : 0; }
const char *fgo_archive_dir_entry(const fgo_archive *a, uint32_t d, uint32_t k, int *is_dir, uint32_t *index) {
    if (!a || d >= a->dir_count) return NULL;
    const directory *dir = &a->dirs[d]; uint32_t i;
    if (k < dir->child_count) { i = a->children[dir->child_first + k]; if (is_dir) *is_dir = 1; if (index) *index = i; return a->dirs[i].name; }
    k -= dir->child_count; if (k >= dir->file_count) return NULL;
    i = dir->file_first + k; if (is_dir) *is_dir = 0; if (index) *index = i; return a->files[i].name;
}
int64_t fgo_archive_read(const fgo_archive *a, uint32_t i, uint64_t offset, void *buffer, size_t len) {
    if (!a || i >= a->file_count || (!buffer && len)) { errno = EINVAL; return -1; }
    const entry *e = &a->files[i];
    if (offset >= e->size) return 0;
    if (len > e->size - offset) len = (size_t)(e->size - offset);
    const int64_t got = host_pread(segment_files((fgo_archive *)a)[e->segment], buffer, len, e->offset + offset);
    if (got >= 0 && (size_t)got != len) { errno = EIO; return -1; } /* the segment was validated: a short read is an I/O failure */
    return got;
}

#ifndef _WIN32
typedef struct { const fgo_archive *a; uint32_t file; uint64_t position; } cookie;
static ssize_t cookie_read(void *c, char *buffer, size_t len) {
    cookie *k = c; const int64_t got = fgo_archive_read(k->a, k->file, k->position, buffer, len);
    if (got < 0) return -1;
    k->position += (uint64_t)got; return (ssize_t)got;
}
static ssize_t cookie_write(void *c, const char *buffer, size_t len) { (void)c; (void)buffer; (void)len; errno = EBADF; return -1; }
static int cookie_seek(void *c, off_t *offset, int whence) {
    cookie *k = c; int64_t base;
    switch (whence) { case SEEK_SET: base = 0; break; case SEEK_CUR: base = (int64_t)k->position; break; case SEEK_END: base = (int64_t)k->a->files[k->file].size; break; default: errno = EINVAL; return -1; }
    if ((*offset < 0 && base + *offset < 0) || (*offset > 0 && base > INT64_MAX - *offset)) { errno = EINVAL; return -1; }
    k->position = (uint64_t)(base + *offset); *offset = (off_t)k->position; return 0;
}
static int cookie_close(void *c) { free(c); return 0; }
#ifdef __ANDROID__
static int cookie_read_bsd(void *c, char *buffer, int len) { return (int)cookie_read(c, buffer, len < 0 ? 0 : (size_t)len); }
static int cookie_write_bsd(void *c, const char *buffer, int len) { return (int)cookie_write(c, buffer, (size_t)len); }
static off64_t cookie_seek_bsd(void *c, off64_t offset, int whence) { off_t o = (off_t)offset; return cookie_seek(c, &o, whence) ? -1 : (off64_t)o; }
#endif
FILE *fgo_archive_fopen(const fgo_archive *a, uint32_t i) {
    if (!a || i >= a->file_count) { errno = EINVAL; return NULL; }
    cookie *k = calloc(1, sizeof *k); if (!k) { errno = ENOMEM; return NULL; }
    k->a = a; k->file = i;
#ifdef __ANDROID__
    /* bionic has no fopencookie: its BSD funopen64 (API 24) with the same four operations */
    FILE *f = funopen64(k, cookie_read_bsd, cookie_write_bsd, cookie_seek_bsd, cookie_close);
#else
    cookie_io_functions_t io = { cookie_read, cookie_write, cookie_seek, cookie_close };
    FILE *f = fopencookie(k, "rb", io);
#endif
    if (!f) { const int e = errno; free(k); errno = e ? e : ENOMEM; }
    return f;
}
#endif

static fgo_archive *mounted; static char mounted_base[4096];
int fgo_archive_mount(const char *index_path, const char *base, char *error, size_t cap) {
    if (mounted) return failf(error, cap, EBUSY, "an archive is already mounted");
    if (!base || !*base || strlen(base) >= sizeof mounted_base) return failf(error, cap, EINVAL, "no base folder");
    fgo_archive *a; const int r = fgo_archive_open(index_path, &a, error, cap);
    if (r) return r;
#ifdef _WIN32
    snprintf(mounted_base, sizeof mounted_base, "%s", base);
#else
    char real[PATH_MAX]; if (!realpath(base, real)) { const int e = errno; fgo_archive_close(a); return failf(error, cap, e, "base %s: %s", base, strerror(e)); }
    snprintf(mounted_base, sizeof mounted_base, "%s", real);
#endif
    { size_t n = strlen(mounted_base); while (n > 1 && (mounted_base[n - 1] == '/' || mounted_base[n - 1] == '\\')) mounted_base[--n] = 0; }
    mounted = a; return 0;
}
fgo_archive *fgo_archive_mounted(const char **base) { if (base) *base = mounted ? mounted_base : NULL; return mounted; }
