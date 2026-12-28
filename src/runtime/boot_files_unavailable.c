/* C06 is implemented against the evidenced Windows UCRT only. This fallback
 * exposes the same host API, but never creates resources or guesses another
 * platform's filesystem/native FILE semantics. Outputs remain unchanged,
 * except create clears the caller's context pointer and raw FD open sets -1. */
#include "boot_files.h"
#include <errno.h>

static int unavailable(void) { errno=ENOSYS; return -1; }

fgo_status fgo_boot_files_create(const fgo_boot_files_desc *desc,fgo_boot_files **out) {
    (void)desc; if(out) *out=NULL; unavailable(); return FGO_UNAVAILABLE;
}
int fgo_boot_files_destroy(fgo_boot_files *files) {
    (void)files; return unavailable();
}
int fgo_boot_files_resolve(fgo_boot_files *files,const char *guest,uint32_t writing,uint32_t *root,char *relative,uint64_t capacity) {
    (void)files; (void)guest; (void)writing; (void)root; (void)relative; (void)capacity; return unavailable();
}
fgo_boot_file *fgo_boot_files_open(fgo_boot_files *files,const char *guest,const char *mode) {
    (void)files; (void)guest; (void)mode; unavailable(); return NULL;
}
int fgo_boot_files_fd_open(fgo_boot_files *files,const char *guest,int flags,int share,int permissions,int secure,int *out) {
    (void)files;(void)guest;(void)flags;(void)share;(void)permissions;(void)secure;
    if(out)*out=-1;unavailable();return ENOSYS;
}
int fgo_boot_files_fd_close(fgo_boot_files *files,int fd) { (void)files;(void)fd;return unavailable(); }
int fgo_boot_files_stat(fgo_boot_files *files,const char *guest,fgo_boot_file_info *info) {
    (void)files; (void)guest; (void)info; return unavailable();
}
int fgo_boot_files_mkdir(fgo_boot_files *files,const char *guest) {
    (void)files; (void)guest; return unavailable();
}
int fgo_boot_files_rmdir(fgo_boot_files *files,const char *guest) {
    (void)files; (void)guest; return unavailable();
}
int fgo_boot_files_remove(fgo_boot_files *files,const char *guest) {
    (void)files; (void)guest; return unavailable();
}
int fgo_boot_files_rename(fgo_boot_files *files,const char *from,const char *to) {
    (void)files; (void)from; (void)to; return unavailable();
}
uint64_t fgo_boot_files_read(fgo_boot_file *file,void *bytes,uint64_t size,uint64_t count) {
    (void)file; (void)bytes; (void)size; (void)count; unavailable(); return 0;
}
uint64_t fgo_boot_files_write(fgo_boot_file *file,const void *bytes,uint64_t size,uint64_t count) {
    (void)file; (void)bytes; (void)size; (void)count; unavailable(); return 0;
}
int fgo_boot_files_seek(fgo_boot_file *file,int64_t offset,uint32_t origin) {
    (void)file; (void)offset; (void)origin; return unavailable();
}
int64_t fgo_boot_files_tell(fgo_boot_file *file) {
    (void)file; return unavailable();
}
int fgo_boot_files_flush(fgo_boot_file *file) {
    (void)file; return unavailable();
}
int fgo_boot_files_close(fgo_boot_file *file) {
    (void)file; return unavailable();
}
void *fgo_boot_files_borrow_native_file(fgo_boot_file *file) {
    (void)file; unavailable(); return NULL;
}
void *fgo_boot_files_transfer_native_file(fgo_boot_file *file) {
    (void)file; unavailable(); return NULL;
}
int fgo_boot_files_native_closed(fgo_boot_file *file) {
    (void)file; return unavailable();
}
fgo_boot_file *fgo_boot_files_lookup_native_file(fgo_boot_files *files,const void *native) {
    (void)files; (void)native; unavailable(); return NULL;
}
fgo_boot_find *fgo_boot_files_find_first(fgo_boot_files *files,const char *pattern,fgo_boot_file_entry *entry) {
    (void)files; (void)pattern; (void)entry; unavailable(); return NULL;
}
int fgo_boot_files_find_next(fgo_boot_find *find,fgo_boot_file_entry *entry) {
    (void)find; (void)entry; return unavailable();
}
int fgo_boot_files_find_close(fgo_boot_find *find) {
    (void)find; return unavailable();
}
int fgo_boot_files_app_directory(fgo_boot_files *files,char *bytes,uint64_t capacity,uint64_t *required) {
    (void)files; (void)bytes; (void)capacity; (void)required; return unavailable();
}
