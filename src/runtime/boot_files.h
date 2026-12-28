#ifndef FGO_BOOT_FILES_H
#define FGO_BOOT_FILES_H
#include "portable.h"
#ifdef __cplusplus
extern "C" {
#endif
/* C06 host contract. No guest register, Win32 or guest CRT structure ABI. */
typedef struct fgo_boot_files fgo_boot_files;
typedef struct fgo_boot_file fgo_boot_file;
typedef struct fgo_boot_find fgo_boot_find;
typedef struct {
    const char *data_root_utf8,*state_root_utf8,*cache_root_utf8,*log_root_utf8;
    const char *guest_app_root_utf8;
    /* Optional language pack: a read-only directory laid out like the game directory. A read of a regular file
       under rom/ that exists there is served from it before the game directory; nothing else changes (writes, the state
       overlay, directories and listings keep their roots). NULL: none. */
    const char *language_root_utf8;
    /* PC Rebirth V0.2.6: 1 = files under rom/font/ are never served from the pack, the game keeps its own font (an installed
       English pack replaces SEGA_Skip-B.ttf, "SEGA-Skip B", with Source Han Serif under the same name). 0 = the pack's font too. */
    uint32_t language_keeps_game_font;
    /* Files never served from the pack because the game's own is not the one the pack was made for: "rom/..." names, one per
       line, any case. NULL: none. */
    const char *language_kept_utf8;
} fgo_boot_files_desc;
typedef struct {
    uint64_t bytes;
    int64_t accessed_seconds,modified_seconds,created_seconds;
    uint32_t device,remote_device,inode,mode;
    int32_t links,user,group;
} fgo_boot_file_info;
typedef struct { char name[1024]; uint64_t bytes; uint32_t attributes; int64_t created_seconds,accessed_seconds,modified_seconds; } fgo_boot_file_entry;
/* Roots exist and are canonical ordinary directories. DATA is immutable;
   write roots are explicit owned workspace paths, separate from games/DATA.
   Caller serializes operations. Reparse/traversal/excluded paths fail EACCES.
   This protects a trusted namespace, not races/hard links from an adversary. */
fgo_status fgo_boot_files_create(const fgo_boot_files_desc *,fgo_boot_files **);
/* Successful destroy consumes the context. Failure retains it for an owner
   retry; already-closed owned files are removed and never closed twice. */
int fgo_boot_files_destroy(fgo_boot_files *);
/* Relative/absolute App reads prefer STATE overlay then DATA. Writes go to
   STATE; Y:/ maps STATE/drive_y only. Other roots have explicit owned paths. */
int fgo_boot_files_resolve(fgo_boot_files *,const char *guest,uint32_t writing,uint32_t *root,char *relative,uint64_t capacity);
/* All CRT-like operations preserve actual errno, returning -1/NULL/short
   counts on failure. mkdir creates one directory only. No cwd is consulted. */
fgo_boot_file *fgo_boot_files_open(fgo_boot_files *,const char *guest,const char *mode);
/* The same resolution, roots and copy-on-write rules as fgo_boot_files_open, giving the caller an OS file descriptor opened
   in binary mode (the caller's stream layer does any text translation and owns the descriptor). For the owned C runtime,
   whose guest FILE objects are its own streams. 0 or -1 with errno. */
int fgo_boot_files_open_descriptor(fgo_boot_files *,const char *guest,const char *mode,int *descriptor);
#ifndef _WIN32
/* POSIX provider with a mounted game archive (game_archive.h): an archived file has no host descriptor, so
   fgo_boot_files_open_descriptor fails with ENOTSUP for it; this opens it instead (read-only modes), as a token that is
   never a host descriptor, with its own position. read/seek/close behave as read/lseek/close on it. Thread-safe.
   0 or -1 with errno (ENOENT: not an archived file). */
int fgo_boot_files_open_archived(fgo_boot_files *,const char *guest,const char *mode,intptr_t *token);
long long fgo_boot_files_archived_read(intptr_t token,void *buffer,size_t bytes);
long long fgo_boot_files_archived_seek(intptr_t token,long long offset,int whence);
int fgo_boot_files_archived_close(intptr_t token);
#endif
/* Reached UCRT dispatch subset, separate from FILE ownership: flags0x301,
   share0x40, permissions0x180, secure0. Returns errno_t; output=-1 on error.
   Descriptor is the actual native CRT integer, never a pointer/guest structure.
   Unknown descriptors fail EBADF without touching the native CRT. Close failure
   retains an uncertain owner and is never blindly retried (recycled FD risk).
   Nontruncating/update/read/write/seek helpers are not implemented by this seam. */
int fgo_boot_files_fd_open(fgo_boot_files *,const char *guest,int flags,int share,int permissions,int secure,int *descriptor);
int fgo_boot_files_fd_close(fgo_boot_files *,int descriptor);
int fgo_boot_files_stat(fgo_boot_files *,const char *guest,fgo_boot_file_info *);
int fgo_boot_files_mkdir(fgo_boot_files *,const char *guest);
int fgo_boot_files_rmdir(fgo_boot_files *,const char *guest);
int fgo_boot_files_remove(fgo_boot_files *,const char *guest);
int fgo_boot_files_rename(fgo_boot_files *,const char *from,const char *to);
/* MoveFileEx on two rooted guest paths (both in the writable root): flags MOVEFILE_REPLACE_EXISTING (1) and
   MOVEFILE_WRITE_THROUGH (8) only. 0 on success; otherwise -1 with *win32_error set to the system error code. */
int fgo_boot_files_move(fgo_boot_files *,const char *from,const char *to,uint32_t flags,uint32_t *win32_error);
uint64_t fgo_boot_files_read(fgo_boot_file *,void *,uint64_t size,uint64_t count);
uint64_t fgo_boot_files_write(fgo_boot_file *,const void *,uint64_t size,uint64_t count);
int fgo_boot_files_seek(fgo_boot_file *,int64_t offset,uint32_t origin);
int64_t fgo_boot_files_tell(fgo_boot_file *);
int fgo_boot_files_flush(fgo_boot_file *);
int fgo_boot_files_close(fgo_boot_file *);
/* Borrow the same-UCRT FILE pointer for the evidenced Windows native STL
   bridge. Do not close it independently: closure goes through this backend.
   A stale/mismatched pointer cannot be adopted as a backend-owned file. */
void *fgo_boot_files_borrow_native_file(fgo_boot_file *);
/* Native STL may close FILE internally. Such ownership must be transferred,
   then the caller supplies an evidenced closure notification. Destroy refuses
   EBUSY while a transfer remains unresolved; it never guesses/double-closes. */
void *fgo_boot_files_transfer_native_file(fgo_boot_file *);
int fgo_boot_files_native_closed(fgo_boot_file *);
fgo_boot_file *fgo_boot_files_lookup_native_file(fgo_boot_files *,const void *);
fgo_boot_find *fgo_boot_files_find_first(fgo_boot_files *,const char *pattern,fgo_boot_file_entry *);
int fgo_boot_files_find_next(fgo_boot_find *,fgo_boot_file_entry *);
int fgo_boot_files_find_close(fgo_boot_find *);
/* Returns configured logical App path, never the process current directory. */
int fgo_boot_files_app_directory(fgo_boot_files *,char *,uint64_t capacity,uint64_t *required);
#ifdef __cplusplus
}
#endif
#endif
