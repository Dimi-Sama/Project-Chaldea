/* POSIX implementation of host_image.h (Linux): the same contracts as host_image.c.
 *
 * The guest image is mapped at its original base as data (read/write while it is filled, then read-only except .data),
 * never executable. Paths are UTF-8; every root is resolved with realpath first, so a symbolic link in the root itself
 * (Bazzite's /home -> /var/home) is accepted while a link below the root is refused, like a reparse point on Windows.
 *
 * Roots (there is no fixed installation path on a Linux machine):
 *   FGO_WORK_ROOT    the directory that must contain the game image (the owner's working copy, never the reference copy);
 *                    required.
 *   FGO_OUTPUT_ROOT  the directory whose build/<phase> tree receives run output; default: the checkout this library was
 *                    configured from (FGO_OWNED_CHECKOUT). */
#define _GNU_SOURCE
#include "host_image.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#ifndef FGO_PS4
#include <pthread.h>
#endif
#ifdef FGO_PS4
/* PS4: the image and the stacks are direct memory (src/platform/ps4/ps4_memory.c); no procfs */
#include "ps4_memory.h"
#define mmap fgo_ps4_mmap
#define munmap fgo_ps4_munmap
#define mprotect fgo_ps4_mprotect
#endif
#define HOST_IMAGE_BASE UINT64_C(0x140000000)
#define HOST_IMAGE_SIZE UINT64_C(0x2039000)
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
enum { HOST_TEXT=1, HOST_RDATA=2, HOST_DATA=3, HOST_BSS=4 };
static atomic_flag lifecycle_claimed=ATOMIC_FLAG_INIT;
fgo_status fgo_guest_host_function_index(const fgo_guest_host_function *table,uint32_t count,
                                       uint64_t base,uint64_t guest,uint32_t *index) {
    if (!table || !index) return FGO_INVALID;
    if (guest<base || guest-base>UINT32_MAX) return FGO_UNAVAILABLE;
    uint32_t rva=(uint32_t)(guest-base),lo=0,hi=count;
    while (lo<hi) { uint32_t mid=lo+(hi-lo)/2; if (table[mid].rva<rva) lo=mid+1; else hi=mid; }
    if (lo==count || table[lo].rva!=rva) return FGO_UNAVAILABLE;
    *index=lo; return FGO_OK;
}
fgo_status fgo_guest_host_symbol_index(const fgo_guest_host_function *table,uint32_t count,
                                     const char *symbol,uint32_t *index) {
    if (!table || !symbol || !index) return FGO_INVALID;
    uint32_t found=0,match=0;
    for (uint32_t i=0;i<count;i++) {
        if (!table[i].symbol) return FGO_INVALID;
        if (!strcmp(table[i].symbol,symbol)) { found++; match=i; }
    }
    if (found>1) return FGO_INVALID;
    if (!found) return FGO_UNAVAILABLE;
    *index=match; return FGO_OK;
}
fgo_status fgo_guest_host_import_index(const fgo_guest_host_import *table,uint32_t count,
                                     uint32_t slot,const char *module,const char *symbol,uint32_t *index) {
    if (!table || !module || !symbol || !index) return FGO_INVALID;
    uint32_t found=0,match=0;
    for (uint32_t i=0;i<count;i++) {
        if (!table[i].module || !table[i].symbol) return FGO_INVALID;
        if (table[i].slot==slot && !strcmp(table[i].module,module) && !strcmp(table[i].symbol,symbol)) { found++; match=i; }
    }
    if (found>1) return FGO_INVALID;
    if (!found) return FGO_UNAVAILABLE;
    *index=match; return FGO_OK;
}
fgo_status fgo_guest_host_lifecycle_claim(void) {
    return atomic_flag_test_and_set_explicit(&lifecycle_claimed,memory_order_acquire) ? FGO_UNAVAILABLE : FGO_OK;
}
void fgo_guest_host_lifecycle_creation_failed(void) {
    atomic_flag_clear_explicit(&lifecycle_claimed,memory_order_release);
}
static unsigned read16(const unsigned char *p) { return (unsigned)p[0] | (unsigned)p[1]<<8; }
static unsigned read32(const unsigned char *p) { return read16(p) | read16(p+2)<<16; }
static uint64_t read64(const unsigned char *p) { return (uint64_t)read32(p) | (uint64_t)read32(p+4)<<32; }
/* path inside root (both canonical): equal, or root followed by '/' */
static uint32_t in_tree(const char *path,const char *root) {
    size_t n=strlen(root);
    if (n>1 && root[n-1]=='/') n--;
    if (n==1 && root[0]=='/') return path[0]=='/';
    return strncmp(path,root,n)==0 && (path[n]==0 || path[n]=='/');
}
/* the canonical form of an absolute path whose leaf may be absent (allow_absent_leaf): realpath of the parent plus the
   leaf name, the leaf itself checked to be no symbolic link */
static fgo_status canonical(const char *path,char out[PATH_MAX],uint32_t allow_absent_leaf,uint32_t directory) {
    if (!path || path[0]!='/' || strlen(path)>=PATH_MAX) return FGO_INVALID;
    struct stat st;
    if (lstat(path,&st)==0) {
        if (S_ISLNK(st.st_mode)) {
            /* a link is accepted only as a component above the checked root, never as the checked object itself */
            return FGO_INVALID;
        }
        if (directory ? !S_ISDIR(st.st_mode) : !S_ISREG(st.st_mode)) return FGO_INVALID;
        return realpath(path,out) ? FGO_OK : FGO_IO_ERROR;
    }
    if (errno!=ENOENT || !allow_absent_leaf || directory) return FGO_IO_ERROR;
    char parent[PATH_MAX]; snprintf(parent,sizeof parent,"%s",path);
    char *slash=strrchr(parent,'/'); if (!slash || !slash[1]) return FGO_INVALID;
    const char *leaf=path+(slash-parent)+1;
    if (!strcmp(leaf,".") || !strcmp(leaf,"..")) return FGO_INVALID;
    if (slash==parent) parent[1]=0; else *slash=0;
    char real[PATH_MAX]; if (!realpath(parent,real)) return FGO_IO_ERROR;
    if (snprintf(out,PATH_MAX,"%s/%s",strcmp(real,"/") ? real : "",leaf)>=PATH_MAX) return FGO_INVALID;
    return FGO_OK;
}
/* below a canonical root, no component may be a symbolic link */
static fgo_status no_link_below(const char *root,const char *requested) {
    if (!root || !requested || requested[0]!='/') return FGO_INVALID;
    if (strlen(requested)>=PATH_MAX) return FGO_INVALID;
    int below=(root[0]=='/' && root[1]==0);
    const char *p=requested;
    char cur[PATH_MAX],resolved[PATH_MAX];
    size_t cur_len=0;
    while (*p) {
        while (*p=='/') p++;
        if (!*p) break;
        const char *seg=p;
        while (*p && *p!='/') p++;
        size_t seg_len=(size_t)(p-seg);
        if (cur_len+1+seg_len>=PATH_MAX) return FGO_INVALID;
        cur[cur_len++]='/';
        memcpy(cur+cur_len,seg,seg_len);
        cur_len+=seg_len;
        cur[cur_len]=0;
        if (!below) {
            if (realpath(cur,resolved) && strcmp(resolved,root)==0) below=1;
            continue;
        }
        struct stat st;
        if (lstat(cur,&st)!=0) {
            if (errno==ENOENT) {
                const char *rest=p;
                while (*rest=='/') rest++;
                return *rest ? FGO_IO_ERROR : FGO_OK;
            }
            return FGO_IO_ERROR;
        }
        if (S_ISLNK(st.st_mode)) return FGO_INVALID;
    }
    return below ? FGO_OK : FGO_INVALID;
}
static fgo_status image_path(const char *path,char out[PATH_MAX]) {
    const char *root_env=getenv("FGO_WORK_ROOT");
    char root[PATH_MAX];
    fgo_status status=FGO_INVALID;
    const char *operation="work-root";
    int err=0;
    if (!root_env || !*root_env || !realpath(root_env,root)) goto refused;
    operation="canonical"; status=canonical(path,out,0,0); if (status) { err=errno; goto refused; }
    operation="containment";
    if (!in_tree(out,root)) { status=FGO_INVALID; goto refused; }
    return FGO_OK;
refused:
    fprintf(stderr,"portable.guest_create function=image_path operation=%s status=%u native_error=%d work_root=\"%s\" actual=\"%s\"\n",
            operation,status,status==FGO_IO_ERROR?err:0,root_env?root_env:"(unset)",path?path:"(null)");
    return status;
}
#ifndef FGO_OWNED_CHECKOUT
#define FGO_OWNED_CHECKOUT "."
#endif
fgo_status fgo_guest_host_output_path(const char *path,wchar_t wide[4096],const char *phase,uint32_t directory) {
    if (!phase || directory>1) {
        fprintf(stderr,"portable.guest_create function=fgo_guest_host_output_path operation=arguments status=%u native_error=0 phase=\"%s\" actual=\"%s\"\n",
                FGO_INVALID,phase?phase:"(null)",path?path:"(null)");
        return FGO_INVALID;
    }
    if (strcmp(phase,"p2") && strcmp(phase,"p3") && strcmp(phase,"p4") && strcmp(phase,"boot-p2")) {
        fprintf(stderr,"portable.guest_create function=fgo_guest_host_output_path operation=phase status=%u native_error=0 phase=\"%s\" actual=\"%s\"\n",
                FGO_INVALID,phase,path?path:"(null)");
        return FGO_INVALID;
    }
    const char *base=getenv("FGO_OUTPUT_ROOT"); if (!base || !*base) base=FGO_OWNED_CHECKOUT;
    char narrow[PATH_MAX],root[PATH_MAX],out[PATH_MAX];
    narrow[0]=0;
    fgo_status status=FGO_INVALID;
    const char *operation="root";
    int err=0;
    int rooted=snprintf(narrow,sizeof narrow,"%s/build/%s",base,phase);
    if (rooted<0 || rooted>=(int)sizeof narrow || !realpath(narrow,root)) goto refused;
    operation="canonical"; status=canonical(path,out,!directory,directory); if (status) { err=errno; goto refused; }
    operation="containment";
    if (!in_tree(out,root)) { status=FGO_INVALID; goto refused; }
    operation="no-link-below"; status=no_link_below(root,path); if (status) { err=errno; goto refused; }
    /* the wide copy for callers that keep one (the narrow path's bytes; Linux callers use the status only) */
    if (wide) { size_t i=0; for (;out[i] && i<4095;i++) wide[i]=(wchar_t)(unsigned char)out[i]; wide[i]=0; }
    return FGO_OK;
refused:
    fprintf(stderr,"portable.guest_create function=fgo_guest_host_output_path operation=%s status=%u native_error=%d phase=%s output_root=\"%s\" expected=\"%s\" actual=\"%s\"\n",
            operation,status,status==FGO_IO_ERROR?err:0,phase,base,narrow,path?path:"(null)");
    return status;
}
fgo_status fgo_guest_host_unmap(fgo_guest_host_image *image) {
    if (!image) return FGO_INVALID;
    if (image->memory && munmap(image->memory,(size_t)HOST_IMAGE_SIZE)) return FGO_IO_ERROR;
    free(image->secmap); memset(image,0,sizeof(*image)); return FGO_OK;
}
fgo_status fgo_guest_host_map(fgo_guest_host_image *image,const char *path,uint32_t headers,uint32_t writable_data) {
    if (!image || image->memory || image->secmap || headers>1 || writable_data>1) return FGO_INVALID;
    char real[PATH_MAX]; fgo_status status=image_path(path,real); if (status) return status;
    FILE *f=fopen(real,"rb"); if (!f) return FGO_IO_ERROR;
    unsigned char h[4096];
    if (fseeko(f,0,SEEK_END)) { fclose(f); return FGO_IO_ERROR; }
    off_t length=ftello(f);
    if (length<4096 || fseeko(f,0,SEEK_SET) || fread(h,1,sizeof h,f)!=sizeof h) { fclose(f); return FGO_INVALID; }
    unsigned lfanew=read32(h+0x3c);
    if (memcmp(h,"MZ",2) || lfanew>sizeof(h)-24 || memcmp(h+lfanew,"PE\0\0",4)) { fclose(f); return FGO_INVALID; }
    unsigned char *coff=h+lfanew+4,*opt=coff+20;
    unsigned nsec=read16(coff+2),stamp=read32(coff+4),optsz=read16(coff+16);
    uint64_t section_at=(uint64_t)lfanew+24+optsz;
    if (read16(coff)!=0x8664 || !nsec || nsec>16 || optsz<112 || section_at+40*nsec>sizeof h || read16(opt)!=0x20b ||
        read64(opt+24)!=HOST_IMAGE_BASE || read32(opt+56)!=HOST_IMAGE_SIZE || stamp!=1707454238u) { fclose(f); return FGO_INVALID; }
    for (unsigned i=0;i<nsec;i++) {
        const unsigned char *sec=h+section_at+40*i;
        fgo_guest_host_section *s=&image->sections[i];
        memcpy(s->name,sec,8); s->name[8]=0;
        for (unsigned j=0;j<8 && s->name[j];j++) {
            unsigned char c=(unsigned char)s->name[j];
            if (!((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='.' || c=='_')) { fclose(f); return FGO_INVALID; }
        }
        s->vsize=read32(sec+8); s->rva=read32(sec+12); s->rsize=read32(sec+16); s->raw=read32(sec+20);
        uint64_t span=s->vsize>s->rsize ? s->vsize : s->rsize;
        if (!span || s->rva>HOST_IMAGE_SIZE || span>HOST_IMAGE_SIZE-s->rva ||
            s->raw>(uint64_t)length || s->rsize>(uint64_t)length-s->raw || (headers && s->rva<sizeof h)) { fclose(f); return FGO_INVALID; }
        for (unsigned j=0;j<i;j++) {
            fgo_guest_host_section *prior_section=&image->sections[j];
            uint64_t prior=prior_section->vsize>prior_section->rsize ? prior_section->vsize : prior_section->rsize;
            if ((uint64_t)s->rva<prior_section->rva+prior && (uint64_t)prior_section->rva<s->rva+span) { fclose(f); return FGO_INVALID; }
        }
    }
    /* the original base or nothing: MAP_FIXED_NOREPLACE never replaces an existing mapping (a kernel older than 4.17
       ignores the flag and may place the mapping elsewhere, which is then refused) */
    void *at=mmap((void *)(uintptr_t)HOST_IMAGE_BASE,(size_t)HOST_IMAGE_SIZE,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_FIXED_NOREPLACE,-1,0);
    if (at==MAP_FAILED) { fclose(f); return FGO_UNAVAILABLE; }
    if (at!=(void *)(uintptr_t)HOST_IMAGE_BASE) { munmap(at,(size_t)HOST_IMAGE_SIZE); fclose(f); return FGO_UNAVAILABLE; }
    image->memory=(unsigned char *)at;
    image->base=HOST_IMAGE_BASE; image->bytes=HOST_IMAGE_SIZE;
    image->secmap=malloc((size_t)(HOST_IMAGE_SIZE>>12));
    if (!image->secmap) { fclose(f); return FGO_UNAVAILABLE; }
    memset(image->secmap,HOST_RDATA,(size_t)(HOST_IMAGE_SIZE>>12));
    image->section_count=nsec;
    if (headers) { memcpy(image->memory,h,sizeof h); image->headers_mapped=1; }
    for (unsigned i=0;i<nsec;i++) {
        fgo_guest_host_section *s=&image->sections[i];
        if (fseeko(f,s->raw,SEEK_SET) || fread(image->memory+s->rva,1,s->rsize,f)!=s->rsize) { fclose(f); return FGO_IO_ERROR; }
        image->raw_bytes+=s->rsize;
        int id=!strcmp(s->name,".text") ? HOST_TEXT : !strcmp(s->name,".data") ? HOST_DATA : HOST_RDATA;
        unsigned span=s->vsize>s->rsize ? s->vsize : s->rsize;
        for (unsigned p=s->rva>>12;p<=(s->rva+span-1)>>12;p++) {
            image->secmap[p]=(unsigned char)id;
            if (id==HOST_DATA && ((uint64_t)p<<12)>=s->rva+s->rsize) image->secmap[p]=HOST_BSS;
        }
    }
    if (fclose(f)) return FGO_IO_ERROR;
    if (mprotect(image->memory,(size_t)HOST_IMAGE_SIZE,PROT_READ)) return FGO_IO_ERROR;
    if (writable_data) {
        for (unsigned i=0;i<nsec;i++) {
            fgo_guest_host_section *s=&image->sections[i];
            if (!strcmp(s->name,".data")) {
                /* mprotect works on whole pages: the section starts page-aligned (its RVA), its end is rounded up */
                uint64_t span=s->vsize>s->rsize ? s->vsize : s->rsize;
                span=(span+4095)&~(uint64_t)4095;
                if (mprotect(image->memory+s->rva,(size_t)span,PROT_READ|PROT_WRITE)) return FGO_IO_ERROR;
            }
        }
        image->data_writable=1;
    }
    return FGO_OK;
}
#ifndef FGO_PS4
#define HOST_STACK_SLOTS 64
typedef struct { void *base; size_t bytes; } host_stack_entry;
static pthread_mutex_t stack_table_lock=PTHREAD_MUTEX_INITIALIZER;
static host_stack_entry stack_table[HOST_STACK_SLOTS];
static void stack_table_record(void *base,size_t bytes) {
    pthread_mutex_lock(&stack_table_lock);
    for (size_t i=0;i<HOST_STACK_SLOTS;i++) {
        if (!stack_table[i].base) { stack_table[i].base=base; stack_table[i].bytes=bytes; break; }
    }
    pthread_mutex_unlock(&stack_table_lock);
}
static size_t stack_table_take(void *base) {
    size_t bytes=0;
    pthread_mutex_lock(&stack_table_lock);
    for (size_t i=0;i<HOST_STACK_SLOTS;i++) {
        if (stack_table[i].base==base) {
            bytes=stack_table[i].bytes;
            stack_table[i].base=NULL; stack_table[i].bytes=0;
            break;
        }
    }
    pthread_mutex_unlock(&stack_table_lock);
    return bytes;
}
#endif
fgo_status fgo_guest_host_stack_allocate(unsigned char **memory,uint64_t bytes) {
    if (!memory || *memory || !bytes || bytes>SIZE_MAX) return FGO_INVALID;
    void *p=mmap(NULL,(size_t)bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS|MAP_NORESERVE,-1,0);
    if (p==MAP_FAILED) return FGO_UNAVAILABLE;
#ifndef FGO_PS4
    stack_table_record(p,(size_t)bytes);
#endif
    *memory=(unsigned char *)p; return FGO_OK;
}
/* fallback when a stack is not in the table (full table or PS4): read the mapping's extent */
static uint64_t mapping_end(uint64_t start) {
#ifdef FGO_PS4
    const size_t extent=fgo_ps4_vm_extent((uintptr_t)start); return extent ? start+extent : 0;
#endif
    FILE *f=fopen("/proc/self/maps","r"); if (!f) return 0;
    char line[512]; uint64_t end=0;
    while (fgets(line,sizeof line,f)) {
        unsigned long long a,b;
        if (sscanf(line,"%llx-%llx",&a,&b)==2 && a==start) { end=b; break; }
    }
    fclose(f); return end;
}
fgo_status fgo_guest_host_stack_release(unsigned char **memory) {
    if (!memory) return FGO_INVALID;
    if (*memory) {
        size_t bytes=0;
#ifndef FGO_PS4
        bytes=stack_table_take(*memory);
        int tracked=bytes!=0;
#endif
        if (!bytes) {
            uint64_t start=(uint64_t)(uintptr_t)*memory,end=mapping_end(start);
            if (!end || end<=start) return FGO_IO_ERROR;
            bytes=(size_t)(end-start);
        }
        if (munmap(*memory,bytes)) {
#ifndef FGO_PS4
            if (tracked) stack_table_record(*memory,bytes);
#endif
            return FGO_IO_ERROR;
        }
    }
    *memory=NULL; return FGO_OK;
}
void fgo_guest_host_protection(const fgo_guest_host_image *image,uint32_t *read_only,uint32_t *non_executable) {
    if (!read_only || !non_executable) return;
    *read_only=0; *non_executable=0;
    if (!image || !image->memory) return;
    const uint64_t begin=(uint64_t)(uintptr_t)image->memory,end=begin+image->bytes;
#ifdef FGO_PS4
    { uint64_t covered=begin; uint32_t readonly=1;
      while (covered<end) { fgo_ps4_region r; uintptr_t next=0;
          if (fgo_ps4_vm_query((uintptr_t)covered,&r,&next)!=2) return; /* a hole or an uncommitted page */
          if (r.prot&PROT_WRITE) readonly=0;
          covered=r.end; }
      *read_only=readonly; *non_executable=1; return; } /* direct memory of this runtime is never mapped executable */
#endif
    FILE *f=fopen("/proc/self/maps","r"); if (!f) return;
    char line[512]; uint64_t covered=begin; uint32_t readonly=1,noexec=1;
    while (fgets(line,sizeof line,f)) {
        unsigned long long a,b; char perms[8]={0};
        if (sscanf(line,"%llx-%llx %7s",&a,&b,perms)!=3 || b<=begin || a>=end) continue;
        if (a>covered) { fclose(f); return; } /* a hole: not one mapping of the image */
        if (perms[1]=='w') readonly=0;
        if (perms[2]=='x') noexec=0;
        covered=b;
    }
    fclose(f);
    if (covered<end) return;
    *read_only=readonly; *non_executable=noexec;
}
