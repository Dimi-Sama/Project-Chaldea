/* statx() for the Qt Linux cross build. The Debian 11 sysroot's libc.so.6 is a link stub that lists statx only as a
   non-default version (statx@GLIBC_2.28), which lld does not bind to the unversioned reference QtCore makes. glibc's
   own statx is this system call. The symbol is hidden: it never leaves the shared library, and at run time the
   machine's glibc is not involved. Built by scripts/linux/build-qt6.sh and linked into the Qt libraries only. */
#include <sys/syscall.h>
#include <unistd.h>
__attribute__((visibility("hidden"))) int statx(int dirfd, const char *path, int flags, unsigned int mask, void *buffer) {
    return (int)syscall(SYS_statx, dirfd, path, flags, mask, buffer);
}
