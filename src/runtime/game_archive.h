/* Game asset archive (FGAR): a read-only, indexed container of original game files, read in place.
 *
 * Used where the game folder cannot be a plain directory tree, the PS4 package (its builder limits the number of
 * entries): App/rom (31,735 files) is one archive of a few segment files, the runtime still asks for "App/rom/...".
 * The file provider (boot_files_posix.c) serves the archive's entries as files and directories under the mounted base
 * folder; nothing else in the runtime knows about it.
 *
 * Layout (little-endian, written by scripts/ps4/build_archive.py):
 *   <name>.fgi   index: header (128 bytes, SHA-256 of the rest), segments, directories, child lists, files, strings
 *   <name>.000…  segments: file contents back to back, unaligned, uncompressed; a file never spans two segments
 * Directories are sorted by path, files by (directory, name), children by name (bytes), so a lookup is a binary search
 * per path component. Names keep their original spelling (UTF-8). Each file carries its SHA-256.
 * The index is validated when opened (checksum, bounds, ordering, segment sizes); the contents are only read on demand
 * with positioned reads, safe from any thread, each opened file having its own position. */
#ifndef FGO_GAME_ARCHIVE_H
#define FGO_GAME_ARCHIVE_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct fgo_archive fgo_archive;
typedef struct {
    const char *name;        /* last path component, original spelling */
    uint32_t dir;            /* containing directory */
    uint32_t segment;
    uint64_t offset;         /* within the segment */
    uint64_t size;
    int64_t mtime;           /* the source file's modification time (seconds since 1970) */
    const uint8_t *sha256;   /* 32 bytes */
} fgo_archive_file_info;

enum { FGO_ARCHIVE_NONE = 0, FGO_ARCHIVE_FILE = 1, FGO_ARCHIVE_DIR = 2 };

/* 0, or an errno value with a message in error */
int fgo_archive_open(const char *index_path, fgo_archive **out, char *error, size_t error_cap);
void fgo_archive_close(fgo_archive *);
uint32_t fgo_archive_file_count(const fgo_archive *);
uint32_t fgo_archive_dir_count(const fgo_archive *);
uint32_t fgo_archive_segment_count(const fgo_archive *);
uint64_t fgo_archive_data_bytes(const fgo_archive *);
const uint8_t *fgo_archive_index_sha256(const fgo_archive *);
/* rel: '/'-separated path below the archive root, exact spelling, "" = the root. FGO_ARCHIVE_FILE/DIR with *index, or NONE */
int fgo_archive_lookup(const fgo_archive *, const char *rel, uint32_t *index);
int fgo_archive_file(const fgo_archive *, uint32_t file, fgo_archive_file_info *);
const char *fgo_archive_dir_path(const fgo_archive *, uint32_t dir);   /* "" for the root */
/* the entries of a directory: its subdirectories, then its files, each sorted by name */
uint32_t fgo_archive_dir_entries(const fgo_archive *, uint32_t dir);
const char *fgo_archive_dir_entry(const fgo_archive *, uint32_t dir, uint32_t k, int *is_dir, uint32_t *index);
/* up to len bytes of a file from offset (clipped to its size); the count read, or -1 with errno */
int64_t fgo_archive_read(const fgo_archive *, uint32_t file, uint64_t offset, void *buffer, size_t len);
#ifndef _WIN32
/* a read-only stdio stream over one file (fread, fseeko, ftello, fclose…); NULL with errno */
FILE *fgo_archive_fopen(const fgo_archive *, uint32_t file);
#endif

/* SHA-256 */
typedef struct { uint32_t h[8]; uint64_t bytes; uint8_t block[64]; size_t used; } fgo_sha256;
void fgo_sha256_init(fgo_sha256 *);
void fgo_sha256_update(fgo_sha256 *, const void *, size_t);
void fgo_sha256_final(fgo_sha256 *, uint8_t out[32]);

/* the process's mounted archive: base is the host folder its root stands for (the game folder). One mount per process,
   made before the file provider is created. */
int fgo_archive_mount(const char *index_path, const char *base, char *error, size_t error_cap);
fgo_archive *fgo_archive_mounted(const char **base);

#ifdef __cplusplus
}
#endif
#endif
