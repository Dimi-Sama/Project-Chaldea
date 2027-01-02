#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "profile_store.h"
#include "local_issue.h"
#include "local_sortie.h"
#include "local_quest.h"
#include "local_play.h"
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#define SLOT_STORE "master"       /* durable namespace of a slot and of its backups */
#define SESSION_STORE "cabinet"   /* durable namespace of a developer session (experiments/real-boot/whole_main.c) */
enum { BLOB_MAX = 65536, NAME_MAX_BYTES = 256 };
static const char *const KEYS[] = { FGO_LOCAL_MASTER_KEY, "profile.local", FGO_LOCAL_ISSUE_KEY, FGO_LOCAL_SORTIE_KEY, FGO_LOCAL_QUEST_KEY, FGO_LOCAL_PLAY_KEY, "growth.local", "cards.local", "presents.local", "chapter.local" };
enum { KEY_COUNT = sizeof KEYS / sizeof *KEYS };
static const uint64_t FNV_OFFSET = UINT64_C(0xcbf29ce484222325);
static const uint64_t FNV_PRIME = UINT64_C(0x00000100000001b3);

/* ---- names ---- */
static int charset(const char *s, size_t limit) {
    size_t n = s ? strlen(s) : 0;
    if (!n || n >= limit || s[0] == '-' || s[n - 1] == '-') return 0;
    for (size_t i = 0; i < n; ++i)
        if (!((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= '0' && s[i] <= '9') || s[i] == '-')) return 0;
    return 1;
}
int fgo_profile_id_valid(const char *id) { return charset(id, FGO_PROFILE_ID_BYTES); }
static int backup_name_valid(const char *name) { return charset(name, FGO_PROFILE_BACKUP_BYTES); }

int fgo_profile_label_valid(const char *label) {
    const uint8_t *p = (const uint8_t *)label; size_t n, i = 0;
    if (!label) return 0;
    n = strlen(label);
    if (n >= FGO_PROFILE_LABEL_BYTES) return 0;
    while (i < n) {
        uint32_t cp; unsigned len;
        if (p[i] < 0x80) { cp = p[i]; len = 1; }
        else if ((p[i] & 0xe0) == 0xc0) { cp = p[i] & 0x1f; len = 2; }
        else if ((p[i] & 0xf0) == 0xe0) { cp = p[i] & 0x0f; len = 3; }
        else if ((p[i] & 0xf8) == 0xf0) { cp = p[i] & 0x07; len = 4; }
        else return 0;
        if (i + len > n) return 0;
        for (unsigned k = 1; k < len; ++k) { if ((p[i + k] & 0xc0) != 0x80) return 0; cp = (cp << 6) | (p[i + k] & 0x3f); }
        if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000)) return 0;
        if (cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff) || cp < 0x20 || (cp >= 0x7f && cp <= 0x9f)) return 0;
        i += len;
    }
    return 1;
}

static fgo_status join(const char *a, const char *b, char out[FGO_PROFILE_PATH_BYTES]) {
    int n = snprintf(out, FGO_PROFILE_PATH_BYTES, "%s/%s", a, b);
    return n > 0 && n < FGO_PROFILE_PATH_BYTES ? FGO_OK : FGO_INVALID;
}
fgo_status fgo_profile_dir(const char *root, const char *id, char out[FGO_PROFILE_PATH_BYTES]) {
    char base[FGO_HOST_PATH_CAPACITY];
    if (!root || !out || !fgo_profile_id_valid(id) || fgo_host_root(root, base) != FGO_OK) return FGO_INVALID;
    return join(base, id, out);
}

/* ---- directories ---- */
static int is_directory(const char *path) { return fgo_host_directory(path, 0) == FGO_OK; }
typedef void (*entry_fn)(void *user, const char *name, int directory);
static fgo_status list_dir(const char *path, entry_fn fn, void *user) {
#ifdef _WIN32
    char pattern[FGO_PROFILE_PATH_BYTES]; wchar_t wide[FGO_PROFILE_PATH_BYTES]; WIN32_FIND_DATAW d; HANDLE h;
    if (join(path, "*", pattern) || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, pattern, -1, wide, FGO_PROFILE_PATH_BYTES)) return FGO_INVALID;
    h = FindFirstFileW(wide, &d);
    if (h == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND ? FGO_OK : FGO_IO_ERROR;
    do {
        char name[NAME_MAX_BYTES];
        if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue;
        if (d.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) continue;          /* never follow links */
        if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, d.cFileName, -1, name, sizeof name, NULL, NULL)) continue;
        fn(user, name, (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
    } while (FindNextFileW(h, &d));
    FindClose(h);
    return FGO_OK;
#else
    DIR *dir = opendir(path); struct dirent *e;
    if (!dir) {
        int error = errno;
        if (error == ENOENT) return FGO_OK;
        fgo_host_io_error_record("opendir-profiles", path, FGO_IO_ERROR, (uint32_t)error);
        return FGO_IO_ERROR;
    }
    while ((e = readdir(dir))) {
        char full[FGO_PROFILE_PATH_BYTES]; struct stat info;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..") || strlen(e->d_name) >= NAME_MAX_BYTES) continue;
        if (join(path, e->d_name, full) || lstat(full, &info) || S_ISLNK(info.st_mode)) continue;
        fn(user, e->d_name, S_ISDIR(info.st_mode));
    }
    closedir(dir);
    return FGO_OK;
#endif
}
static void remove_tree(const char *path);
static void remove_entry(void *user, const char *name, int directory) {
    char full[FGO_PROFILE_PATH_BYTES];
    if (join((const char *)user, name, full)) return;
    if (directory) { remove_tree(full); return; }
#ifdef _WIN32
    { wchar_t wide[FGO_PROFILE_PATH_BYTES]; if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, full, -1, wide, FGO_PROFILE_PATH_BYTES)) DeleteFileW(wide); }
#else
    unlink(full);
#endif
}
/* Only ever called on a directory this module created in the same operation (a slot or a backup that failed). */
static void remove_tree(const char *path) {
    if (!is_directory(path)) return;
    list_dir(path, remove_entry, (void *)path);
#ifdef _WIN32
    { wchar_t wide[FGO_PROFILE_PATH_BYTES]; if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, FGO_PROFILE_PATH_BYTES)) RemoveDirectoryW(wide); }
#else
    rmdir(path);
#endif
}

/* ---- record stores ---- */
struct fgo_profile_storage { char base[FGO_PROFILE_PATH_BYTES]; fgo_arcade_durable_storage *durable; };
static fgo_status store_read(void *user, const char *relative, void *out, uint64_t capacity, uint64_t *bytes) {
    char path[FGO_PROFILE_PATH_BYTES];
    if (join(((fgo_profile_storage *)user)->base, relative, path)) return FGO_INVALID;
    return fgo_host_save_read(path, out, capacity, bytes);
}
static fgo_status store_replace(void *user, const char *relative, const void *data, uint64_t bytes) {
    char path[FGO_PROFILE_PATH_BYTES];
    if (join(((fgo_profile_storage *)user)->base, relative, path)) return FGO_INVALID;
    return fgo_host_save_replace(path, data, bytes);
}
static fgo_status store_open(const char *base, const char *space, fgo_profile_storage **owner, fgo_arcade_storage *out) {
    fgo_profile_storage *s; fgo_status st;
    if (!base || !owner || !out || strlen(base) >= FGO_PROFILE_PATH_BYTES) return FGO_INVALID;
    if (!(s = calloc(1, sizeof *s))) return FGO_UNAVAILABLE;
    strcpy(s->base, base);
    { fgo_arcade_durable_desc d = { FGO_ARCADE_DURABLE_VERSION, 1, space, 0, { FGO_ARCADE_DURABLE_VERSION, s, store_read, store_replace } };
      st = fgo_arcade_durable_create(&d, &s->durable, out); }
    if (st != FGO_OK) { free(s); return st; }
    *owner = s;
    return FGO_OK;
}
void fgo_profile_storage_close(fgo_profile_storage *s) {
    if (!s) return;
    if (s->durable) fgo_arcade_durable_destroy(s->durable);
    free(s);
}
fgo_status fgo_profile_storage_stats(fgo_profile_storage *s, fgo_arcade_durable_stats *out) {
    return s && out ? fgo_arcade_durable_stats_get(s->durable, out) : FGO_INVALID;
}
static fgo_status slot_store(const char *dir, const char *sub, fgo_profile_storage **owner, fgo_arcade_storage *out) {
    char base[FGO_PROFILE_PATH_BYTES];
    if (join(dir, sub, base)) return FGO_INVALID;
    return store_open(base, SLOT_STORE, owner, out);
}
fgo_status fgo_profile_storage_open(const char *profile_dir, fgo_profile_storage **owner, fgo_arcade_storage *out) {
    char dir[FGO_HOST_PATH_CAPACITY];
    if (!profile_dir || fgo_host_root(profile_dir, dir) != FGO_OK) return FGO_INVALID;
    if (!is_directory(dir)) return FGO_UNAVAILABLE;
    return slot_store(dir, "save", owner, out);
}

/* What a store holds, judged by the owned codecs only. */
typedef struct { fgo_profile_state state; fgo_local_master master; fgo_local_issue issue; uint32_t present; uint64_t total_bytes, hash; char problem[128]; } contents;
static void damaged(contents *c, const char *why) { c->state = FGO_PROFILE_DAMAGED; snprintf(c->problem, sizeof c->problem, "%s", why); }
static void fnv1a_bytes(uint64_t *h, const uint8_t *p, uint64_t n) {
    for (uint64_t i = 0; i < n; ++i) { *h ^= p[i]; *h *= FNV_PRIME; }
}
static void digest_record(contents *c, unsigned k, const uint8_t *data, uint64_t n) {
    uint8_t idx = (uint8_t)k, len[8];
    for (unsigned i = 0; i < 8; ++i) len[i] = (uint8_t)(n >> (i * 8));
    c->present |= UINT32_C(1) << k;
    c->total_bytes += n;
    fnv1a_bytes(&c->hash, &idx, 1);
    fnv1a_bytes(&c->hash, len, 8);
    fnv1a_bytes(&c->hash, data, n);
}
static void examine(const fgo_arcade_storage *s, contents *c) {
    uint8_t raw[BLOB_MAX]; uint64_t bytes = 0; fgo_status st;
    memset(c, 0, sizeof *c);
    c->hash = FNV_OFFSET;
    st = fgo_local_master_load(s, &c->master);
    if (st == FGO_UNAVAILABLE) c->state = FGO_PROFILE_EMPTY;
    else if (st != FGO_OK) { damaged(c, "the Master record does not verify"); return; }
    else c->state = c->master.registration == FGO_MASTER_REGISTERED ? FGO_PROFILE_REGISTERED : FGO_PROFILE_PROVISIONAL;
    st = s->read(s->user, "profile.local", raw, sizeof raw, &bytes);
    if (st != FGO_OK && st != FGO_UNAVAILABLE) { damaged(c, "the local profile record does not verify"); return; }
    if (fgo_local_issue_load(s, &c->issue) != FGO_OK) { damaged(c, "the issue ledger does not verify"); return; }
    for (unsigned i = 0; i < c->issue.count; ++i)
        if (fgo_local_issue_count(&c->issue, &c->issue.cards[i]) > fgo_local_master_owned(&c->master, &c->issue.cards[i])) {
            damaged(c, "the issue ledger names a card the Master does not own"); return; }
    for (unsigned k = 0; k < KEY_COUNT; ++k) {
        bytes = 0;
        st = s->read(s->user, KEYS[k], raw, sizeof raw, &bytes);
        if (st == FGO_OK) digest_record(c, k, raw, bytes);
        else if (st != FGO_UNAVAILABLE) { damaged(c, "a local record does not verify"); return; }
    }
}
/* Copies every record `from` holds into `to` and reads it back. Keys `from` lacks are left to the caller
   (fgo_profile_restore removes stale generation files after taking the safety backup). */
static fgo_status copy_records(const fgo_arcade_storage *from, const fgo_arcade_storage *to) {
    for (unsigned k = 0; k < KEY_COUNT; ++k) {
        uint8_t a[BLOB_MAX], b[BLOB_MAX]; uint64_t na = 0, nb = 0; fgo_status st = from->read(from->user, KEYS[k], a, sizeof a, &na);
        if (st == FGO_UNAVAILABLE) continue;
        if (st != FGO_OK) return st;
        if ((st = to->write(to->user, KEYS[k], a, na)) != FGO_OK) return st;
        if ((st = to->read(to->user, KEYS[k], b, sizeof b, &nb)) != FGO_OK) return st == FGO_UNAVAILABLE ? FGO_IO_ERROR : st;
        if (na != nb || memcmp(a, b, (size_t)na)) return FGO_IO_ERROR;
    }
    return FGO_OK;
}
static fgo_status remove_file_if_present(const char *path) {
#ifdef _WIN32
    wchar_t wide[FGO_PROFILE_PATH_BYTES];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, FGO_PROFILE_PATH_BYTES)) return FGO_INVALID;
    if (DeleteFileW(wide)) return FGO_OK;
    { DWORD e = GetLastError();
      if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) return FGO_OK;
      fgo_host_io_error_record("remove-stale-blob", path, FGO_IO_ERROR, (uint32_t)e);
      return FGO_IO_ERROR; }
#else
    if (!unlink(path)) return FGO_OK;
    { int e = errno;
      if (e == ENOENT) return FGO_OK;
      fgo_host_io_error_record("remove-stale-blob", path, FGO_IO_ERROR, (uint32_t)e);
      return FGO_IO_ERROR; }
#endif
}
static fgo_status remove_key(const char *base, const char *space, const char *key) {
    for (unsigned index = 0; index < 2; ++index) {
        char rel[FGO_ARCADE_DURABLE_PATH_BYTES], path[FGO_PROFILE_PATH_BYTES]; fgo_status st;
        int n = snprintf(rel, sizeof rel, "arcade/%s/blob.%s.%u.fgs", space, key, index);
        if (n <= 0 || (size_t)n >= sizeof rel) return FGO_INVALID;
        if ((st = join(base, rel, path)) != FGO_OK) return st;
        if ((st = remove_file_if_present(path)) != FGO_OK) return st;
    }
    return FGO_OK;
}
static int same_contents(const contents *a, const contents *b) {
    return a->state == b->state && !memcmp(&a->master, &b->master, sizeof a->master) && !memcmp(&a->issue, &b->issue, sizeof a->issue) &&
           a->present == b->present && a->total_bytes == b->total_bytes && a->hash == b->hash;
}

/* ---- lock ---- */
struct fgo_profile_lock {
#ifdef _WIN32
    HANDLE file;
#else
    int fd;
#endif
};
fgo_status fgo_profile_lock_acquire(const char *profile_dir, fgo_profile_lock **out) {
    char dir[FGO_HOST_PATH_CAPACITY], path[FGO_PROFILE_PATH_BYTES]; fgo_profile_lock *l; char text[32]; int n;
    if (!profile_dir || !out || fgo_host_root(profile_dir, dir) != FGO_OK || join(dir, "lock", path)) return FGO_INVALID;
    if (!is_directory(dir)) return FGO_INVALID;
    if (!(l = calloc(1, sizeof *l))) return FGO_UNAVAILABLE;
#ifdef _WIN32
    { wchar_t wide[FGO_PROFILE_PATH_BYTES]; DWORD wrote = 0;
      if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, FGO_PROFILE_PATH_BYTES)) { free(l); return FGO_INVALID; }
      /* Write access without sharing it: a second holder cannot open the file. Deleted when the last handle closes,
         which the system does for a process that dies. */
      l->file = CreateFileW(wide, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, NULL);
      if (l->file == INVALID_HANDLE_VALUE) {
          DWORD e = GetLastError(); free(l);
          return e == ERROR_SHARING_VIOLATION || e == ERROR_ACCESS_DENIED || e == ERROR_LOCK_VIOLATION ? FGO_UNAVAILABLE : FGO_IO_ERROR;
      }
      n = snprintf(text, sizeof text, "%lu\n", (unsigned long)GetCurrentProcessId());
      SetEndOfFile(l->file); WriteFile(l->file, text, (DWORD)n, &wrote, NULL); FlushFileBuffers(l->file); }
#else
    l->fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (l->fd < 0) {
        int error = errno; free(l);
        fgo_host_io_error_record("open-profile-lock", path, FGO_IO_ERROR, (uint32_t)error);
        return FGO_IO_ERROR;
    }
    {
        struct stat info;
        if (fstat(l->fd, &info)) {
            int error = errno; close(l->fd); free(l);
            fgo_host_io_error_record("fstat-profile-lock", path, FGO_IO_ERROR, (uint32_t)error);
            return FGO_IO_ERROR;
        }
        if (!S_ISREG(info.st_mode)) {
            close(l->fd); free(l);
            fgo_host_io_error_record("require-lock-file", path, FGO_INVALID, EINVAL);
            return FGO_INVALID;
        }
    }
    if (flock(l->fd, LOCK_EX | LOCK_NB)) {
        int error = errno; close(l->fd); free(l);
        fgo_status status = error == EWOULDBLOCK || error == EAGAIN ? FGO_UNAVAILABLE : FGO_IO_ERROR;
        fgo_host_io_error_record("flock-profile-lock", path, status, (uint32_t)error);
        return status;
    }
    n = snprintf(text, sizeof text, "%ld\n", (long)getpid());
    if (ftruncate(l->fd, 0) || write(l->fd, text, (size_t)n) != n) { /* the lock is the flock, the text is a courtesy */ }
#endif
    *out = l;
    return FGO_OK;
}
void fgo_profile_lock_release(fgo_profile_lock *l) {
    if (!l) return;
#ifdef _WIN32
    CloseHandle(l->file);
#else
    /* Keep the pathname bound to one inode. A waiter may already have opened it before this holder releases its
       flock; unlinking here would let a new opener lock a different inode while that waiter still owns the old one. */
    close(l->fd);
#endif
    free(l);
}

/* ---- metadata ---- */
/* profile.meta: launcher-side text, never read by the game. Unknown keys are ignored when read (older launchers read
   label and created only, so the session keys below are safe for them). */
typedef struct { char label[FGO_PROFILE_LABEL_BYTES]; uint64_t created, played, seconds; } meta;
static void meta_read(const char *dir, meta *m) {
    char path[FGO_PROFILE_PATH_BYTES], text[512]; uint64_t bytes = 0; char *line;
    memset(m, 0, sizeof *m);
    if (join(dir, "profile.meta", path) || fgo_host_save_read(path, text, sizeof text - 1, &bytes) != FGO_OK) return;
    text[bytes] = 0;
    for (line = text; line && *line; ) {
        char *end = strchr(line, '\n'); if (end) *end = 0;
        if (!strncmp(line, "label=", 6) && fgo_profile_label_valid(line + 6)) strcpy(m->label, line + 6);
        else if (!strncmp(line, "created=", 8)) m->created = strtoull(line + 8, NULL, 10);
        else if (!strncmp(line, "last_played=", 12)) m->played = strtoull(line + 12, NULL, 10);
        else if (!strncmp(line, "play_seconds=", 13)) m->seconds = strtoull(line + 13, NULL, 10);
        line = end ? end + 1 : NULL;
    }
}
static fgo_status meta_write(const char *dir, const meta *m) {
    char path[FGO_PROFILE_PATH_BYTES], text[512]; int n;
    if (join(dir, "profile.meta", path)) return FGO_INVALID;
    if (m->played || m->seconds)
        n = snprintf(text, sizeof text, "version=1\nlabel=%s\ncreated=%llu\nlast_played=%llu\nplay_seconds=%llu\n", m->label,
                     (unsigned long long)m->created, (unsigned long long)m->played, (unsigned long long)m->seconds);
    else n = snprintf(text, sizeof text, "version=1\nlabel=%s\ncreated=%llu\n", m->label, (unsigned long long)m->created);
    if (n <= 0 || (size_t)n >= sizeof text) return FGO_INVALID;
    return fgo_host_save_replace(path, text, (uint64_t)n);
}

/* ---- inspection ---- */
static void inspect_dir(const char *dir, const char *id, fgo_profile_info *out) {
    fgo_profile_storage *owner = NULL; fgo_arcade_storage s; contents c; fgo_arcade_durable_stats stats; fgo_profile_lock *lock = NULL;
    memset(out, 0, sizeof *out);
    snprintf(out->id, sizeof out->id, "%s", id);
    { meta m; meta_read(dir, &m); memcpy(out->label, m.label, sizeof out->label); out->created_unix = m.created;
      out->last_played_unix = m.played; out->play_seconds = m.seconds; }
    if (slot_store(dir, "save", &owner, &s) != FGO_OK) { out->state = FGO_PROFILE_DAMAGED; snprintf(out->problem, sizeof out->problem, "the save store cannot be opened"); return; }
    examine(&s, &c);
    out->state = c.state; snprintf(out->problem, sizeof out->problem, "%s", c.problem);
    if (c.state == FGO_PROFILE_PROVISIONAL || c.state == FGO_PROFILE_REGISTERED) {
        snprintf(out->master_name, sizeof out->master_name, "%s", c.master.name);
        out->gender = c.master.gender; out->card_count = c.master.card_count; out->issued_count = c.issue.count;
    }
    if (fgo_profile_storage_stats(owner, &stats) == FGO_OK) out->recovered_records = (uint32_t)stats.recovered;
    fgo_profile_storage_close(owner);
    { fgo_status st = fgo_profile_lock_acquire(dir, &lock);
      if (st == FGO_OK) fgo_profile_lock_release(lock); else if (st == FGO_UNAVAILABLE) out->in_use = 1; }
}
fgo_status fgo_profile_inspect(const char *root, const char *id, fgo_profile_info *out) {
    char dir[FGO_PROFILE_PATH_BYTES];
    if (!out || fgo_profile_dir(root, id, dir) != FGO_OK) return FGO_INVALID;
    if (!is_directory(dir)) return FGO_UNAVAILABLE;
    inspect_dir(dir, id, out);
    return FGO_OK;
}
typedef struct { const char *root; fgo_profile_info *out; uint32_t capacity, count; } listing;
static void list_slot(void *user, const char *name, int directory) {
    listing *l = user; char dir[FGO_PROFILE_PATH_BYTES];
    if (!directory || !fgo_profile_id_valid(name) || join(l->root, name, dir)) return;
    if (l->count < l->capacity) inspect_dir(dir, name, &l->out[l->count]);
    ++l->count;
}
static int by_age(const void *a, const void *b) {
    const fgo_profile_info *x = a, *y = b;
    if (x->created_unix != y->created_unix) return x->created_unix < y->created_unix ? -1 : 1;
    return strcmp(x->id, y->id);
}
fgo_status fgo_profile_list(const char *root, fgo_profile_info *out, uint32_t capacity, uint32_t *count) {
    char base[FGO_HOST_PATH_CAPACITY]; listing l; fgo_status st;
    if (!root || !count || (capacity && !out) || fgo_host_root(root, base) != FGO_OK) return FGO_INVALID;
    *count = 0;
    if (!is_directory(base)) return FGO_OK;
    l.root = base; l.out = out; l.capacity = capacity; l.count = 0;
    if ((st = list_dir(base, list_slot, &l)) != FGO_OK) return st;
    *count = l.count;
    if (out) qsort(out, l.count < capacity ? l.count : capacity, sizeof *out, by_age);
    return FGO_OK;
}

/* ---- creation, label ---- */
fgo_status fgo_profile_create(const char *root, const char *label, uint64_t entropy, uint64_t now_unix, char id_out[FGO_PROFILE_ID_BYTES]) {
    char id[FGO_PROFILE_ID_BYTES], dir[FGO_PROFILE_PATH_BYTES], save[FGO_PROFILE_PATH_BYTES]; fgo_status st;
    if (!id_out || !fgo_profile_label_valid(label ? label : "")) return FGO_INVALID;
    snprintf(id, sizeof id, "m-%012llx", (unsigned long long)(entropy & UINT64_C(0xffffffffffff)));
    if ((st = fgo_profile_dir(root, id, dir)) != FGO_OK) return st;
    if (fgo_host_directory(dir, 0) == FGO_OK) return FGO_UNAVAILABLE;          /* exists: never reuse a slot */
    if (join(dir, "save", save)) return FGO_INVALID;
    if ((st = fgo_host_directory(save, 1)) != FGO_OK) return st;
    { meta m; memset(&m, 0, sizeof m); snprintf(m.label, sizeof m.label, "%s", label ? label : ""); m.created = now_unix;
      if ((st = meta_write(dir, &m)) != FGO_OK) { remove_tree(dir); return st; } }
    strcpy(id_out, id);
    return FGO_OK;
}
fgo_status fgo_profile_set_label(const char *root, const char *id, const char *label) {
    char dir[FGO_PROFILE_PATH_BYTES]; meta m;
    if (!label || !fgo_profile_label_valid(label) || fgo_profile_dir(root, id, dir) != FGO_OK) return FGO_INVALID;
    if (!is_directory(dir)) return FGO_UNAVAILABLE;
    meta_read(dir, &m); snprintf(m.label, sizeof m.label, "%s", label);
    return meta_write(dir, &m);
}
fgo_status fgo_profile_note_session(const char *root, const char *id, uint64_t started_unix, uint64_t seconds) {
    char dir[FGO_PROFILE_PATH_BYTES]; meta m;
    if (fgo_profile_dir(root, id, dir) != FGO_OK) return FGO_INVALID;
    if (!is_directory(dir)) return FGO_UNAVAILABLE;
    meta_read(dir, &m);
    if (started_unix > m.played) m.played = started_unix;
    m.seconds += seconds;
    return meta_write(dir, &m);
}

/* ---- backup ---- */
static void stamp(uint64_t now_unix, char out[16]) {
    time_t t = (time_t)now_unix; struct tm tm;
#ifdef _WIN32
    if (gmtime_s(&tm, &t)) memset(&tm, 0, sizeof tm);
#else
    if (!gmtime_r(&t, &tm)) memset(&tm, 0, sizeof tm);
#endif
    snprintf(out, 16, "%04d%02d%02d-%02d%02d%02d", (tm.tm_year + 1900) % 10000, (tm.tm_mon + 1) % 100, tm.tm_mday % 100, tm.tm_hour % 100, tm.tm_min % 100, tm.tm_sec % 100);
}
typedef struct { char newest[FGO_PROFILE_BACKUP_BYTES]; } newest_backup;
static void pick_newest(void *user, const char *name, int directory) {
    newest_backup *n = user;
    if (directory && charset(name, FGO_PROFILE_BACKUP_BYTES) && strcmp(name, n->newest) > 0) strcpy(n->newest, name);
}
/* 1 if the slot's newest backup verifies and holds exactly `now`. */
static int newest_backup_equals(const char *backups, const contents *now) {
    newest_backup n; char src[FGO_PROFILE_PATH_BYTES]; fgo_profile_storage *s = NULL; fgo_arcade_storage bs; contents held; int same;
    n.newest[0] = 0;
    if (!is_directory(backups) || list_dir(backups, pick_newest, &n) != FGO_OK || !n.newest[0] || join(backups, n.newest, src)) return 0;
    if (store_open(src, SLOT_STORE, &s, &bs) != FGO_OK) return 0;
    examine(&bs, &held); same = same_contents(&held, now);
    fgo_profile_storage_close(s);
    return same;
}
/* Caller holds the slot's lock. */
static fgo_status backup_locked(const char *dir, const char *tag, uint64_t now_unix, uint32_t only_changed, char name_out[FGO_PROFILE_BACKUP_BYTES]) {
    fgo_profile_storage *live = NULL, *copy = NULL; fgo_arcade_storage ls, cs; contents before, after;
    char when[16], name[FGO_PROFILE_BACKUP_BYTES], backups[FGO_PROFILE_PATH_BYTES], dest[FGO_PROFILE_PATH_BYTES]; fgo_status st; unsigned n;
    name_out[0] = 0;
    if (tag && *tag) { if (strlen(tag) > 16) return FGO_INVALID; for (const char *p = tag; *p; ++p) if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9'))) return FGO_INVALID; }
    if ((st = slot_store(dir, "save", &live, &ls)) != FGO_OK) return st;
    examine(&ls, &before);
    if (before.state == FGO_PROFILE_EMPTY || before.state == FGO_PROFILE_DAMAGED) { fgo_profile_storage_close(live); return before.state == FGO_PROFILE_EMPTY ? FGO_UNAVAILABLE : FGO_INVALID; }
    stamp(now_unix, when);
    if (join(dir, "backups", backups)) { fgo_profile_storage_close(live); return FGO_INVALID; }
    if (only_changed && newest_backup_equals(backups, &before)) { fgo_profile_storage_close(live); return FGO_OK; }
    for (n = 1; n < 1000; ++n) {
        if (tag && *tag) { if (n == 1) snprintf(name, sizeof name, "%s-%s", when, tag); else snprintf(name, sizeof name, "%s-%s-%u", when, tag, n); }
        else { if (n == 1) snprintf(name, sizeof name, "%s", when); else snprintf(name, sizeof name, "%s-%u", when, n); }
        if (join(backups, name, dest)) { fgo_profile_storage_close(live); return FGO_INVALID; }
        if (fgo_host_directory(dest, 0) != FGO_OK) break;
    }
    if (n == 1000) { fgo_profile_storage_close(live); return FGO_UNAVAILABLE; }
    st = fgo_host_directory(dest, 1);
    if (st == FGO_OK) st = store_open(dest, SLOT_STORE, &copy, &cs);
    if (st == FGO_OK) st = copy_records(&ls, &cs);
    if (st == FGO_OK) { examine(&cs, &after); if (!same_contents(&before, &after)) st = FGO_IO_ERROR; }
    fgo_profile_storage_close(copy); fgo_profile_storage_close(live);
    if (st != FGO_OK) { remove_tree(dest); return st; }
    strcpy(name_out, name);
    return FGO_OK;
}
fgo_status fgo_profile_backup(const char *root, const char *id, const char *tag, uint64_t now_unix, char name_out[FGO_PROFILE_BACKUP_BYTES]) {
    char dir[FGO_PROFILE_PATH_BYTES]; fgo_profile_lock *lock = NULL; fgo_status st;
    if (!name_out || fgo_profile_dir(root, id, dir) != FGO_OK) return FGO_INVALID;
    name_out[0] = 0;
    if (!is_directory(dir)) return FGO_UNAVAILABLE;
    if ((st = fgo_profile_lock_acquire(dir, &lock)) != FGO_OK) return st;
    st = backup_locked(dir, tag, now_unix, 0, name_out);
    fgo_profile_lock_release(lock);
    return st;
}
fgo_status fgo_profile_backup_changed(const char *root, const char *id, const char *tag, uint64_t now_unix, char name_out[FGO_PROFILE_BACKUP_BYTES]) {
    char dir[FGO_PROFILE_PATH_BYTES]; fgo_profile_lock *lock = NULL; fgo_status st;
    if (!name_out || fgo_profile_dir(root, id, dir) != FGO_OK) return FGO_INVALID;
    name_out[0] = 0;
    if (!is_directory(dir)) return FGO_UNAVAILABLE;
    if ((st = fgo_profile_lock_acquire(dir, &lock)) != FGO_OK) return st;
    st = backup_locked(dir, tag, now_unix, 1, name_out);
    fgo_profile_lock_release(lock);
    return st;
}
typedef struct { char (*names)[FGO_PROFILE_BACKUP_BYTES]; uint32_t capacity, count; } backup_listing;
static void list_backup(void *user, const char *name, int directory) {
    backup_listing *l = user;
    if (!directory || !backup_name_valid(name)) return;
    if (l->count < l->capacity) strcpy(l->names[l->count], name);
    ++l->count;
}
static int by_name(const void *a, const void *b) { return strcmp((const char *)a, (const char *)b); }
fgo_status fgo_profile_backup_list(const char *root, const char *id, char (*names)[FGO_PROFILE_BACKUP_BYTES], uint32_t capacity, uint32_t *count) {
    char dir[FGO_PROFILE_PATH_BYTES], backups[FGO_PROFILE_PATH_BYTES]; backup_listing l; fgo_status st;
    if (!count || (capacity && !names) || fgo_profile_dir(root, id, dir) != FGO_OK || join(dir, "backups", backups)) return FGO_INVALID;
    *count = 0;
    if (!is_directory(dir)) return FGO_UNAVAILABLE;
    if (!is_directory(backups)) return FGO_OK;
    l.names = names; l.capacity = capacity; l.count = 0;
    if ((st = list_dir(backups, list_backup, &l)) != FGO_OK) return st;
    *count = l.count;
    if (names) qsort(names, l.count < capacity ? l.count : capacity, sizeof *names, by_name);
    return FGO_OK;
}

/* ---- restore ---- */
fgo_status fgo_profile_restore(const char *root, const char *id, const char *backup, uint64_t now_unix,
                               char safety_out[FGO_PROFILE_BACKUP_BYTES]) {
    char dir[FGO_PROFILE_PATH_BYTES], backups[FGO_PROFILE_PATH_BYTES], src[FGO_PROFILE_PATH_BYTES];
    fgo_profile_lock *lock = NULL; fgo_profile_storage *from = NULL, *live = NULL; fgo_arcade_storage fs, ls;
    contents wanted, current, after; fgo_status st;
    if (!safety_out || !backup_name_valid(backup) || fgo_profile_dir(root, id, dir) != FGO_OK || join(dir, "backups", backups) || join(backups, backup, src)) return FGO_INVALID;
    safety_out[0] = 0;
    if (!is_directory(dir) || !is_directory(src)) return FGO_UNAVAILABLE;
    if ((st = fgo_profile_lock_acquire(dir, &lock)) != FGO_OK) return st;
    st = store_open(src, SLOT_STORE, &from, &fs);
    if (st == FGO_OK) { examine(&fs, &wanted); if (wanted.state != FGO_PROFILE_REGISTERED && wanted.state != FGO_PROFILE_PROVISIONAL) st = FGO_INVALID; }
    if (st == FGO_OK) st = slot_store(dir, "save", &live, &ls);
    if (st == FGO_OK) {
        examine(&ls, &current);
        if (current.state == FGO_PROFILE_DAMAGED) st = FGO_INVALID;
        else if (current.state != FGO_PROFILE_EMPTY) st = backup_locked(dir, "prerestore", now_unix, 0, safety_out);
    }
    if (st == FGO_OK) st = copy_records(&fs, &ls);
    if (st == FGO_OK) {
        for (unsigned k = 0; k < KEY_COUNT && st == FGO_OK; ++k)
            if (!(wanted.present & (UINT32_C(1) << k))) st = remove_key(live->base, SLOT_STORE, KEYS[k]);
    }
    if (st == FGO_OK) { examine(&ls, &after); if (!same_contents(&wanted, &after)) st = FGO_IO_ERROR; }
    fgo_profile_storage_close(live); fgo_profile_storage_close(from);
    fgo_profile_lock_release(lock);
    return st;
}

/* ---- a new slot from verified records (import, restore into a new slot) ---- */
static fgo_status new_slot_from(const char *root, const char *source, const char *space, const char *label, uint64_t entropy, uint64_t now_unix,
                                char id_out[FGO_PROFILE_ID_BYTES]) {
    char dir[FGO_PROFILE_PATH_BYTES], id[FGO_PROFILE_ID_BYTES];
    fgo_profile_storage *from = NULL, *to = NULL; fgo_arcade_storage fs, ts; fgo_profile_lock *lock = NULL;
    contents wanted, after; fgo_status st;
    id_out[0] = 0;
    if (!is_directory(source)) return FGO_UNAVAILABLE;
    if ((st = store_open(source, space, &from, &fs)) != FGO_OK) return st;
    examine(&fs, &wanted);
    if (wanted.state != FGO_PROFILE_REGISTERED) { fgo_profile_storage_close(from); return wanted.state == FGO_PROFILE_DAMAGED ? FGO_INVALID : FGO_UNAVAILABLE; }
    if ((st = fgo_profile_create(root, label, entropy, now_unix, id)) != FGO_OK) { fgo_profile_storage_close(from); return st; }
    st = fgo_profile_dir(root, id, dir);
    if (st == FGO_OK) st = fgo_profile_lock_acquire(dir, &lock);
    if (st == FGO_OK) st = slot_store(dir, "save", &to, &ts);
    if (st == FGO_OK) st = copy_records(&fs, &ts);
    if (st == FGO_OK) { examine(&ts, &after); if (!same_contents(&wanted, &after)) st = FGO_IO_ERROR; }
    fgo_profile_storage_close(to); fgo_profile_storage_close(from);
    fgo_profile_lock_release(lock);
    if (st != FGO_OK) { remove_tree(dir); return st; }
    strcpy(id_out, id);
    return FGO_OK;
}
fgo_status fgo_profile_import(const char *root, const char *source_state_dir, const char *label, uint64_t entropy, uint64_t now_unix,
                              char id_out[FGO_PROFILE_ID_BYTES]) {
    char source[FGO_HOST_PATH_CAPACITY];
    if (!id_out || !source_state_dir || fgo_host_root(source_state_dir, source) != FGO_OK) return FGO_INVALID;
    return new_slot_from(root, source, SESSION_STORE, label, entropy, now_unix, id_out);
}
fgo_status fgo_profile_restore_new(const char *root, const char *id, const char *backup, const char *label, uint64_t entropy,
                                   uint64_t now_unix, char id_out[FGO_PROFILE_ID_BYTES]) {
    char dir[FGO_PROFILE_PATH_BYTES], backups[FGO_PROFILE_PATH_BYTES], src[FGO_PROFILE_PATH_BYTES];
    if (!id_out || !backup_name_valid(backup) || fgo_profile_dir(root, id, dir) != FGO_OK || join(dir, "backups", backups) || join(backups, backup, src)) return FGO_INVALID;
    return new_slot_from(root, src, SLOT_STORE, label, entropy, now_unix, id_out);
}

/* ---- recoverable deletion ---- */
fgo_status fgo_profile_archive(const char *root, const char *id, uint64_t now_unix, char name_out[FGO_PROFILE_PATH_BYTES]) {
    char base[FGO_HOST_PATH_CAPACITY], dir[FGO_PROFILE_PATH_BYTES], trash[FGO_PROFILE_PATH_BYTES], dest[FGO_PROFILE_PATH_BYTES], when[16], name[96];
    fgo_profile_lock *lock = NULL; fgo_status st; unsigned n;
    if (!name_out || fgo_profile_dir(root, id, dir) != FGO_OK || fgo_host_root(root, base) != FGO_OK || join(base, ".deleted", trash)) return FGO_INVALID;
    name_out[0] = 0;
    if (!is_directory(dir)) return FGO_UNAVAILABLE;
    if ((st = fgo_profile_lock_acquire(dir, &lock)) != FGO_OK) return st;   /* in use by a game: refused */
    fgo_profile_lock_release(lock);                                          /* the lock file goes with the handle */
    if ((st = fgo_host_directory(trash, 1)) != FGO_OK) return st;
    stamp(now_unix, when);
    for (n = 1; n < 100; ++n) {
        if (n == 1) snprintf(name, sizeof name, "%s-%s", id, when); else snprintf(name, sizeof name, "%s-%s-%u", id, when, n);
        if (join(trash, name, dest)) return FGO_INVALID;
        if (fgo_host_directory(dest, 0) != FGO_OK) break;
    }
    if (n == 100) return FGO_UNAVAILABLE;
#ifdef _WIN32
    { wchar_t from[FGO_PROFILE_PATH_BYTES], to[FGO_PROFILE_PATH_BYTES];
      if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, dir, -1, from, FGO_PROFILE_PATH_BYTES) ||
          !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, dest, -1, to, FGO_PROFILE_PATH_BYTES)) return FGO_INVALID;
      if (!MoveFileExW(from, to, 0)) { fgo_host_io_error_record("archive-profile", dir, FGO_IO_ERROR, (uint32_t)GetLastError()); return FGO_IO_ERROR; } }
#else
    if (rename(dir, dest)) { fgo_host_io_error_record("archive-profile", dir, FGO_IO_ERROR, (uint32_t)errno); return FGO_IO_ERROR; }
#endif
    snprintf(name_out, FGO_PROFILE_PATH_BYTES, "%s", dest);
    return FGO_OK;
}
