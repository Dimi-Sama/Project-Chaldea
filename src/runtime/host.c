#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700 /* realpath */
#endif
#include "host.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdatomic.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static fgo_status wide_path(const char *path, wchar_t out[FGO_HOST_PATH_CAPACITY]) {
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, out, FGO_HOST_PATH_CAPACITY) ? FGO_OK : FGO_INVALID;
}
#else
#include <limits.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#endif

static _Thread_local fgo_host_io_error last_io_error;
void fgo_host_io_error_get(fgo_host_io_error *out) { if (out) *out=last_io_error; }
static void io_clear(void) { memset(&last_io_error,0,sizeof last_io_error); }
static fgo_status io_failure(const char *op,const char *path,fgo_status status,uint32_t error) {
    io_clear(); last_io_error.status=status; last_io_error.native_error=error;
    snprintf(last_io_error.operation,sizeof last_io_error.operation,"%s",op);
    snprintf(last_io_error.path,sizeof last_io_error.path,"%s",path?path:"");
    /* Control characters in a user-supplied path must not inject extra log records. */
    for (char *p=last_io_error.path;*p;p++) if ((unsigned char)*p<32 || *p==127 || *p=='\"') *p='?';
#ifdef _WIN32
    wchar_t wide[FGO_HOST_PATH_CAPACITY];
    if (path && !wide_path(path,wide)) {
        DWORD a=GetFileAttributesW(wide); last_io_error.exists=a!=INVALID_FILE_ATTRIBUTES;
        last_io_error.readable=last_io_error.exists;
        last_io_error.writable=last_io_error.exists && !(a&FILE_ATTRIBUTE_READONLY);
    }
#else
    struct stat st;
    if (path) { last_io_error.exists=lstat(path,&st)==0; last_io_error.readable=access(path,R_OK)==0; last_io_error.writable=access(path,W_OK)==0; }
#endif
    return status;
}
void fgo_host_io_error_record(const char *op,const char *path,fgo_status status,uint32_t error) {
    (void)io_failure(op,path,status,error);
}
#ifndef _WIN32
static fgo_status sync_parent(const char *path) {
    char parent[FGO_HOST_PATH_CAPACITY]; snprintf(parent,sizeof parent,"%s",path);
    char *slash=strrchr(parent,'/');
    if (!slash) return io_failure("parent",path,FGO_INVALID,EINVAL);
    if (slash==parent) parent[1]=0; else *slash=0;
    int fd=open(parent,O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
    if (fd<0) return io_failure("open-directory",parent,FGO_IO_ERROR,(uint32_t)errno);
    int rc; do { rc=fsync(fd); } while (rc && errno==EINTR);
    int error=rc?errno:0; if (close(fd) && !error) error=errno;
    return error?io_failure("fsync-directory",parent,FGO_IO_ERROR,(uint32_t)error):FGO_OK;
}
#endif

/* Explicit absolute UTF-8 roots. Caller supplies trusted canonical directories;
   DOS short-name/hard-link aliases are not an isolation boundary here. */
static uint32_t dot_component(const char *p) {
    while (*p) {
        while (*p == '/' || *p == '\\') p++;
        const char *start = p;
        while (*p && *p != '/' && *p != '\\') p++;
        if ((p-start == 1 && start[0] == '.') || (p-start == 2 && start[0] == '.' && start[1] == '.')) return 1;
    }
    return 0;
}
fgo_status fgo_host_root(const char *path, char out[FGO_HOST_PATH_CAPACITY]) {
    io_clear();
    if (!path || !out || strlen(path) >= FGO_HOST_PATH_CAPACITY || dot_component(path)) return io_failure("path",path,FGO_INVALID,0);
#ifdef _WIN32
    wchar_t source[FGO_HOST_PATH_CAPACITY], full[FGO_HOST_PATH_CAPACITY];
    if (!((path[0]>='A' && path[0]<='Z') || (path[0]>='a' && path[0]<='z')) || path[1] != ':' || (path[2] != '/' && path[2] != '\\')) return FGO_INVALID;
    if (wide_path(path, source)) return FGO_INVALID;
    DWORD count = GetFullPathNameW(source, FGO_HOST_PATH_CAPACITY, full, NULL);
    if (!count || count >= FGO_HOST_PATH_CAPACITY || !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, full, -1, out, FGO_HOST_PATH_CAPACITY, NULL, NULL)) return FGO_INVALID;
    for (char *p=out; *p; p++) if (*p=='\\') *p='/';
    size_t n=strlen(out); while (n>3 && out[n-1]=='/') out[--n]=0;
#else
    if (path[0] != '/' || strchr(path,'\\')) return io_failure("path",path,FGO_INVALID,0);
    size_t n=0; for (const char *p=path; *p; p++) { if (*p=='/' && n && out[n-1]=='/') continue; out[n++]=*p; }
    while (n>1 && out[n-1]=='/') n--; out[n]=0;
    /* A root is canonical: symbolic links in it are resolved here (Bazzite's /home is a link to /var/home), so that the
       component checks below, which refuse links, only judge what lies inside the root. A root that does not exist yet
       is resolved through its nearest existing ancestor. */
    {
        char resolved[PATH_MAX], probe[FGO_HOST_PATH_CAPACITY], result[FGO_HOST_PATH_CAPACITY]; size_t cut=n;
        memcpy(probe,out,n+1);
        for (;;) {
            if (realpath(probe,resolved)) break;
            if (errno!=ENOENT || cut==1) return io_failure("realpath",probe,FGO_INVALID,(uint32_t)errno);
            char *last=strrchr(probe,'/');
            cut=last==probe?1:(size_t)(last-probe);
            probe[cut]=0;
        }
        const char *rest=out+(cut<n?cut:n);
        if (strlen(resolved)+strlen(rest)+1>=FGO_HOST_PATH_CAPACITY) return FGO_INVALID;
        if (!strcmp(resolved,"/") && *rest=='/') rest++;
        /* rest points into out: formatting directly to out would overlap snprintf's source
           and can silently discard the absent suffix on glibc. */
        snprintf(result,sizeof result,"%s%s%s",resolved,(*rest&&*rest!='/'&&strcmp(resolved,"/"))?"/":"",rest);
        memcpy(out,result,strlen(result)+1);
    }
#endif
    return FGO_OK;
}

/* Check every existing component. This is an alias guard, not a hostile-race sandbox. */
static fgo_status check_path(const char *path, uint32_t create, uint32_t directory) {
    if (!path) return io_failure("path",path,FGO_INVALID,0);
    char current[FGO_HOST_PATH_CAPACITY]; size_t n=strlen(path);
    if (n>=sizeof(current)) return io_failure("path",path,FGO_INVALID,0);
    memcpy(current,path,n+1);
#ifdef _WIN32
    for (size_t i=3; i<=n; i++) if (!current[i] || current[i]=='/') {
        char saved=current[i]; current[i]=0;
        wchar_t wide[FGO_HOST_PATH_CAPACITY]; if (wide_path(current,wide)) return io_failure("path",current,FGO_INVALID,0);
        DWORD attr=GetFileAttributesW(wide);
        if (attr==INVALID_FILE_ATTRIBUTES) {
            DWORD error=GetLastError();
            if (error!=ERROR_FILE_NOT_FOUND && error!=ERROR_PATH_NOT_FOUND) return io_failure("stat",current,FGO_IO_ERROR,error);
            if (create && (i<n || directory)) {
                if (!CreateDirectoryW(wide,NULL)) return io_failure("mkdir",current,FGO_IO_ERROR,GetLastError());
                attr=GetFileAttributesW(wide); if (attr==INVALID_FILE_ATTRIBUTES) return io_failure("stat",current,FGO_IO_ERROR,GetLastError());
            } else if (i<n || directory) return io_failure("stat",current,FGO_IO_ERROR,error);
        }
        if (attr!=INVALID_FILE_ATTRIBUTES && (attr&FILE_ATTRIBUTE_REPARSE_POINT)) return io_failure("refuse-link",current,FGO_INVALID,0);
        if (attr!=INVALID_FILE_ATTRIBUTES && (i<n || directory) && !(attr&FILE_ATTRIBUTE_DIRECTORY)) return io_failure("require-directory",current,FGO_INVALID,0);
        if (attr!=INVALID_FILE_ATTRIBUTES && i==n && !directory && (attr&FILE_ATTRIBUTE_DIRECTORY)) return io_failure("require-file",current,FGO_INVALID,0);
        current[i]=saved;
    }
#else
    for (size_t i=1; i<=n; i++) if (!current[i] || current[i]=='/') {
        char saved=current[i]; current[i]=0; struct stat info;
        if (lstat(current,&info)) {
            if (errno!=ENOENT) return io_failure("lstat",current,FGO_IO_ERROR,(uint32_t)errno);
            if (create && (i<n || directory)) {
                int made=mkdir(current,0700)==0;
                if (!made && errno!=EEXIST) return io_failure("mkdir",current,FGO_IO_ERROR,(uint32_t)errno);
                if (lstat(current,&info)) return io_failure("lstat",current,FGO_IO_ERROR,(uint32_t)errno);
                /* Persist each newly created ancestor as well as the final renamed save. */
                if (made) { fgo_status committed=sync_parent(current); if (committed) return committed; }
            } else if (i<n || directory) return io_failure("lstat",current,FGO_IO_ERROR,ENOENT);
            else { current[i]=saved; continue; }
        }
        if (S_ISLNK(info.st_mode)) return io_failure("refuse-link",current,FGO_INVALID,ELOOP);
        if ((i<n || directory) && !S_ISDIR(info.st_mode)) return io_failure("require-directory",current,FGO_INVALID,ENOTDIR);
        if (i==n && !directory && !S_ISREG(info.st_mode)) return io_failure("require-file",current,FGO_INVALID,EINVAL);
        current[i]=saved;
    }
#endif
    return FGO_OK;
}
fgo_status fgo_host_directory(const char *path, uint32_t create) { io_clear(); return check_path(path,create,1); }
static FILE *open_file(const char *path, uint32_t write, uint32_t append) {
#ifdef _WIN32
    wchar_t wide[FGO_HOST_PATH_CAPACITY]; if (wide_path(path,wide)) return NULL;
    return _wfopen(wide,write ? (append ? L"ab" : L"wb") : L"rb");
#else
    return fopen(path,write ? (append ? "ab" : "wb") : "rb");
#endif
}
fgo_status fgo_host_read(const char *path, void *out, uint64_t capacity, uint64_t *bytes) {
    io_clear();
    if (!bytes || (!out && capacity) || capacity>FGO_HOST_FILE_LIMIT) return FGO_INVALID;
    fgo_status s=check_path(path,0,0); if (s) return s;
    FILE *file=open_file(path,0,0); if (!file) return io_failure("open",path,FGO_IO_ERROR,(uint32_t)errno);
    uint8_t *temporary=malloc((size_t)capacity+1); if (!temporary) { int e=errno; fclose(file); return io_failure("allocate-read",path,FGO_IO_ERROR,(uint32_t)(e?e:ENOMEM)); }
    errno=0;
    size_t count=fread(temporary,1,(size_t)capacity+1,file);
    int error=ferror(file)?(errno?errno:EIO):0; const char *op="read";
    if (fclose(file) && !error) { error=errno; op="close"; }
    s=error ? FGO_IO_ERROR : count>capacity ? FGO_UNAVAILABLE : FGO_OK;
    if (!s) { if (count) memcpy(out,temporary,count); *bytes=count; }
    free(temporary);
    return s?io_failure(error?op:"read-capacity",path,s,(uint32_t)error):FGO_OK;
}
fgo_status fgo_host_write(const char *path, const void *data, uint64_t bytes, uint32_t append) {
    io_clear();
    if ((!data && bytes) || bytes>FGO_HOST_FILE_LIMIT) return FGO_INVALID;
    fgo_status s=check_path(path,1,0); if (s) return s;
    FILE *file=open_file(path,1,append); if (!file) return io_failure("open",path,FGO_IO_ERROR,(uint32_t)errno);
    errno=0;
    int error=fwrite(data,1,(size_t)bytes,file)!=(size_t)bytes?(errno?errno:EIO):0; const char *op="write";
    if (fclose(file) && !error) { error=errno; op="close"; }
    return error?io_failure(op,path,FGO_IO_ERROR,(uint32_t)error):FGO_OK;
}
uint64_t fgo_host_monotonic_ns(void) {
#ifdef _WIN32
    LARGE_INTEGER ticks,frequency;
    if (!QueryPerformanceCounter(&ticks) || !QueryPerformanceFrequency(&frequency) || !frequency.QuadPart) return 0;
    uint64_t q=(uint64_t)ticks.QuadPart, f=(uint64_t)frequency.QuadPart;
    return (q/f)*UINT64_C(1000000000) + (uint64_t)((q%f)*1000000000.0/(double)f);
#else
    struct timespec t; if (clock_gettime(CLOCK_MONOTONIC,&t)) return 0;
    return (uint64_t)t.tv_sec*UINT64_C(1000000000)+(uint64_t)t.tv_nsec;
#endif
}

fgo_status fgo_host_save_read(const char *path,void *out,uint64_t capacity,uint64_t *bytes) {
    io_clear();
    if(!path||!bytes||(!out&&capacity)||capacity>FGO_HOST_FILE_LIMIT) return FGO_INVALID;
    fgo_status s=check_path(path,0,0);
    if(s==FGO_IO_ERROR||s==FGO_OK) {
#ifdef _WIN32
        wchar_t wide[FGO_HOST_PATH_CAPACITY]; if(wide_path(path,wide)) return FGO_INVALID;
        if(GetFileAttributesW(wide)==INVALID_FILE_ATTRIBUTES) {
            DWORD e=GetLastError(); if(e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND) { io_clear(); return FGO_UNAVAILABLE; }
        }
#else
        struct stat info; if(lstat(path,&info)&&errno==ENOENT) { io_clear(); return FGO_UNAVAILABLE; }
#endif
    }
    if(s) return s;
    s=fgo_host_read(path,out,capacity,bytes);
    if (s==FGO_UNAVAILABLE) return io_failure("read-capacity",path,FGO_INVALID,0);
    if (s) return s; /* the exact syscall's diagnostic was captured before cleanup */
    return FGO_OK; /* existing oversized file, never absent */
}

/* Single owner, same-directory temporary. Never delete an existing temporary
   belonging to another writer and never fall back to truncating the live save. */
fgo_status fgo_host_save_replace(const char *path,const void *data,uint64_t bytes) {
    static atomic_uint_least64_t sequence;
    io_clear();
    if(!path||(!data&&bytes)||bytes>FGO_HOST_FILE_LIMIT) return FGO_INVALID;
    fgo_status s=check_path(path,1,0); if(s) return s;
    char temp[FGO_HOST_PATH_CAPACITY];
#ifdef _WIN32
    unsigned long pid=GetCurrentProcessId();
#else
    unsigned long pid=(unsigned long)getpid();
#endif
    uint64_t generation=atomic_fetch_add_explicit(&sequence,1,memory_order_relaxed)+1;
    if(!generation) return FGO_UNAVAILABLE;
    int n=snprintf(temp,sizeof temp,"%s.tmp.%lu.%llu",path,pid,(unsigned long long)generation);
    if(n<=0||(size_t)n>=sizeof temp) return FGO_INVALID;
    s=check_path(temp,0,0); if(s) return s;
#ifdef _WIN32
    wchar_t target[FGO_HOST_PATH_CAPACITY],tmp[FGO_HOST_PATH_CAPACITY];
    if(wide_path(path,target)||wide_path(temp,tmp)) return FGO_INVALID;
    HANDLE file=CreateFileW(tmp,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
    if(file==INVALID_HANDLE_VALUE) return FGO_IO_ERROR;
    DWORD wrote=0; uint32_t ok=WriteFile(file,data,(DWORD)bytes,&wrote,NULL)&&wrote==bytes;
    if(ok) ok=FlushFileBuffers(file)!=0;
    if(!CloseHandle(file)) ok=0;
    if(ok) ok=MoveFileExW(tmp,target,MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=0;
    if(!ok) { DeleteFileW(tmp); return FGO_IO_ERROR; }
#else
    int fd=open(temp,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC|O_NOFOLLOW,0600);
    if(fd<0) return io_failure("open-temp",temp,FGO_IO_ERROR,(uint32_t)errno);
    uint64_t at=0; int error=0; const char *op="write-temp";
    while(at<bytes) { ssize_t w=write(fd,(const char*)data+at,(size_t)(bytes-at)); if(w<0&&errno==EINTR) continue; if(w<=0){error=w<0?errno:EIO;break;} at+=(uint64_t)w; }
    if(!error) { int rc; do { rc=fsync(fd); } while(rc && errno==EINTR); if(rc) { error=errno; op="fsync-temp"; } }
    if(close(fd) && !error) { error=errno; op="close-temp"; }
    if(!error && rename(temp,path)) { error=errno; op="rename-save"; }
    if(error) { unlink(temp); return io_failure(op,path,FGO_IO_ERROR,(uint32_t)error); }
    s=sync_parent(path); if(s) return s;
#endif
    return FGO_OK;
}
