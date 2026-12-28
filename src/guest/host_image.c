/* Shared private host services extracted from the accepted P2/R2 boundary.
 * R3's evidenced image profile additionally copies headers and permits .data
 * writes. Original instructions remain inaccessible as executable memory. */
#include "host_image.h"
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include "../runtime/own_games.h"
#define HOST_IMAGE_BASE UINT64_C(0x140000000)
#define HOST_IMAGE_SIZE UINT64_C(0x2039000)
/* These IDs match R2's byte-pinned zlib_instr.h region classifications. */
enum { HOST_TEXT=1, HOST_RDATA=2, HOST_DATA=3, HOST_BSS=4 };
static atomic_flag lifecycle_claimed=ATOMIC_FLAG_INIT;
static atomic_int held;   /* the program's place is reserved, and still empty */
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
static fgo_status wide_absolute(const char *path,wchar_t out[4096]) {
    wchar_t wide[4096];
    if (!path || strlen(path)>=4096 || !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,wide,4096)) return FGO_INVALID;
    if (!((wide[0]>=L'A' && wide[0]<=L'Z') || (wide[0]>=L'a' && wide[0]<=L'z')) || wide[1]!=L':' || (wide[2]!=L'/' && wide[2]!=L'\\')) return FGO_INVALID;
    DWORD n=GetFullPathNameW(wide,4096,out,NULL);
    if (!n || n>=4096) return FGO_INVALID;
    for (wchar_t *p=out;*p;p++) if (*p==L'/') *p=L'\\';
    if (wcschr(out+2,L':')) return FGO_INVALID;
    return FGO_OK;
}
static uint32_t in_tree(const wchar_t *path,const wchar_t *root) {
    size_t n=wcslen(root);
    return wcslen(path)>=n && !_wcsnicmp(path,root,n) && (path[n]==0 || path[n]==L'\\');
}
static fgo_status guard_components(wchar_t path[4096],uint32_t absent_leaf,uint32_t directory) {
    size_t n=wcslen(path);
    for (size_t i=3;i<=n;i++) if (!path[i] || path[i]==L'\\') {
        wchar_t saved=path[i]; path[i]=0;
        DWORD attr=GetFileAttributesW(path); path[i]=saved;
        if (attr==INVALID_FILE_ATTRIBUTES) {
            if (i==n && absent_leaf && GetLastError()==ERROR_FILE_NOT_FOUND) return FGO_OK;
            return FGO_IO_ERROR;
        }
        if (attr&FILE_ATTRIBUTE_REPARSE_POINT) return FGO_INVALID;
        if ((i<n || directory) && !(attr&FILE_ATTRIBUTE_DIRECTORY)) return FGO_INVALID;
        if (i==n && !directory && (attr&FILE_ATTRIBUTE_DIRECTORY)) return FGO_INVALID;
    }
    return FGO_OK;
}
/* A player's game is where the player put it. In this project's own game directory only the work copy is run, never the
   reference one. */
static fgo_status image_path(const char *path,wchar_t out[4096]) {
    fgo_status s=wide_absolute(path,out); if (s) return s;
    if (fgo_in_own_games(out,"") &&
        !fgo_in_own_games(out,"/fgo-arcade/work")) return FGO_INVALID;
    return guard_components(out,0,0);
}
fgo_status fgo_guest_host_output_path(const char *path,wchar_t wide[4096],const char *phase,uint32_t directory) {
    if (!phase || directory>1) return FGO_INVALID;
    if (strcmp(phase,"p2") && strcmp(phase,"p3") && strcmp(phase,"p4") && strcmp(phase,"boot-p2")) return FGO_INVALID;
    /* Packaged runners use the same explicit output-root contract as POSIX.
       The default remains the build checkout; only build/<phase> is writable,
       with the same containment, directory and reparse checks. */
#ifndef FGO_OWNED_CHECKOUT
#define FGO_OWNED_CHECKOUT "."
#endif
    const char *base=getenv("FGO_OUTPUT_ROOT"); if (!base || !*base) base=FGO_OWNED_CHECKOUT;
    wchar_t root[4096]; char narrow[4096];
    int rooted=snprintf(narrow,sizeof narrow,"%s/build/%s",base,phase);
    fgo_status status=FGO_INVALID;
    const char *operation="root";
    if (rooted<=0 || (size_t)rooted>=sizeof narrow || wide_absolute(narrow,root)) goto refused;
    operation="absolute-path"; status=wide_absolute(path,wide); if (status) goto refused;
    operation="containment";
    if (!in_tree(wide,root)) { status=FGO_INVALID; goto refused; }
    operation="components"; status=guard_components(wide,!directory,directory);
    if (!status) return FGO_OK;
refused:
    fprintf(stderr,"portable.guest_create function=fgo_guest_host_output_path operation=%s status=%u native_error=%lu phase=%s output_root=\"%s\" expected=\"%s\" actual=\"%s\"\n",
            operation,status,status==FGO_IO_ERROR?(unsigned long)GetLastError():0ul,phase,base,narrow,path?path:"(null)");
    return status;
}
fgo_status fgo_guest_host_unmap(fgo_guest_host_image *image) {
    if (!image) return FGO_INVALID;
    if (image->memory && !VirtualFree(image->memory,0,MEM_RELEASE)) return FGO_IO_ERROR;
    free(image->secmap); memset(image,0,sizeof(*image)); return FGO_OK;
}
fgo_status fgo_guest_host_hold(void) {
    if (atomic_load(&held)) return FGO_OK;
    if (!VirtualAlloc((void *)(uintptr_t)HOST_IMAGE_BASE,(SIZE_T)HOST_IMAGE_SIZE,MEM_RESERVE,PAGE_NOACCESS)) return FGO_UNAVAILABLE;
    atomic_store(&held,1); return FGO_OK;
}
fgo_status fgo_guest_host_map(fgo_guest_host_image *image,const char *path,uint32_t headers,uint32_t writable_data) {
    if (!image || image->memory || image->secmap || headers>1 || writable_data>1) return FGO_INVALID;
    wchar_t wide[4096]; fgo_status status=image_path(path,wide); if (status) return status;
    FILE *f=_wfopen(wide,L"rb"); if (!f) return FGO_IO_ERROR;
    unsigned char h[4096];
    if (_fseeki64(f,0,SEEK_END)) { fclose(f); return FGO_IO_ERROR; }
    __int64 length=_ftelli64(f);
    if (length<4096 || _fseeki64(f,0,SEEK_SET) || fread(h,1,sizeof h,f)!=sizeof h) { fclose(f); return FGO_INVALID; }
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
    image->memory=VirtualAlloc((void *)(uintptr_t)HOST_IMAGE_BASE,(SIZE_T)HOST_IMAGE_SIZE,atomic_exchange(&held,0) ? MEM_COMMIT : MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    if (image->memory!=(unsigned char *)(uintptr_t)HOST_IMAGE_BASE) { fclose(f); return FGO_UNAVAILABLE; }
    image->base=HOST_IMAGE_BASE; image->bytes=HOST_IMAGE_SIZE;
    image->secmap=malloc((size_t)(HOST_IMAGE_SIZE>>12));
    if (!image->secmap) { fclose(f); return FGO_UNAVAILABLE; }
    memset(image->secmap,HOST_RDATA,(size_t)(HOST_IMAGE_SIZE>>12));
    image->section_count=nsec;
    if (headers) { memcpy(image->memory,h,sizeof h); image->headers_mapped=1; }
    for (unsigned i=0;i<nsec;i++) {
        fgo_guest_host_section *s=&image->sections[i];
        if (_fseeki64(f,s->raw,SEEK_SET) || fread(image->memory+s->rva,1,s->rsize,f)!=s->rsize) { fclose(f); return FGO_IO_ERROR; }
        image->raw_bytes+=s->rsize;
        int id=!strcmp(s->name,".text") ? HOST_TEXT : !strcmp(s->name,".data") ? HOST_DATA : HOST_RDATA;
        unsigned span=s->vsize>s->rsize ? s->vsize : s->rsize;
        for (unsigned p=s->rva>>12;p<=(s->rva+span-1)>>12;p++) {
            image->secmap[p]=(unsigned char)id;
            if (id==HOST_DATA && ((uint64_t)p<<12)>=s->rva+s->rsize) image->secmap[p]=HOST_BSS;
        }
    }
    if (fclose(f)) return FGO_IO_ERROR;
    DWORD old;
    if (!VirtualProtect(image->memory,(SIZE_T)HOST_IMAGE_SIZE,PAGE_READONLY,&old)) return FGO_IO_ERROR;
    if (writable_data) {
        for (unsigned i=0;i<nsec;i++) {
            fgo_guest_host_section *s=&image->sections[i];
            if (!strcmp(s->name,".data")) {
                SIZE_T span=s->vsize>s->rsize ? s->vsize : s->rsize;
                if (!VirtualProtect(image->memory+s->rva,span,PAGE_READWRITE,&old)) return FGO_IO_ERROR;
            }
        }
        image->data_writable=1;
    }
    return FGO_OK;
}
fgo_status fgo_guest_host_stack_allocate(unsigned char **memory,uint64_t bytes) {
    if (!memory || *memory || !bytes || bytes>SIZE_MAX) return FGO_INVALID;
    *memory=VirtualAlloc(NULL,(SIZE_T)bytes,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE);
    return *memory ? FGO_OK : FGO_UNAVAILABLE;
}
fgo_status fgo_guest_host_stack_release(unsigned char **memory) {
    if (!memory) return FGO_INVALID;
    if (*memory && !VirtualFree(*memory,0,MEM_RELEASE)) return FGO_IO_ERROR;
    *memory=NULL; return FGO_OK;
}
void fgo_guest_host_protection(const fgo_guest_host_image *image,uint32_t *read_only,uint32_t *non_executable) {
    if (!read_only || !non_executable) return;
    *read_only=0; *non_executable=0;
    if (!image || !image->memory) return;
    uint64_t current=(uint64_t)(uintptr_t)image->memory,end=current+image->bytes;
    uint32_t readonly=1,noexec=1;
    while (current<end) {
        MEMORY_BASIC_INFORMATION info={0};
        if (VirtualQuery((const void *)(uintptr_t)current,&info,sizeof(info))!=sizeof(info) ||
            info.State!=MEM_COMMIT || info.AllocationBase!=image->memory) return;
        uint64_t base=(uint64_t)(uintptr_t)info.BaseAddress,size=(uint64_t)info.RegionSize;
        if (base>current || !size || size>UINT64_MAX-base || base+size<=current) return;
        if (info.Protect!=PAGE_READONLY) readonly=0;
        DWORD mode=info.Protect&0xff;
        if (mode==PAGE_EXECUTE || mode==PAGE_EXECUTE_READ || mode==PAGE_EXECUTE_READWRITE || mode==PAGE_EXECUTE_WRITECOPY) noexec=0;
        current=base+size;
    }
    *read_only=readonly; *non_executable=noexec;
}
