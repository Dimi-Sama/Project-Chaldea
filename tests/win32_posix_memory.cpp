/* Owned mappings only: check the host compatibility layer against the same Windows API contract.
   Warm queries deliberately precede protection transitions; no image, guest bytes or external PID. */
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include "executor/win32_compat.h"
#endif
#include <chrono>
#include <cstdint>
#include <cstdio>

static unsigned failures,checks;
#define CHECK(x) do { ++checks;if(!(x)){++failures;std::fprintf(stderr,"memory contract check %u line %d: %s\n",checks,__LINE__,#x);} } while(0)
struct OwnedPages {
    unsigned char *data;
    explicit OwnedPages(size_t bytes,DWORD type):data(static_cast<unsigned char *>(VirtualAlloc(nullptr,bytes,type,PAGE_READWRITE))) {}
    ~OwnedPages(){if(data)CHECK(VirtualFree(data,0,MEM_RELEASE)!=0);}
};
static bool query(const void *address,MEMORY_BASIC_INFORMATION *out,const char *phase) {
    const SIZE_T bytes=VirtualQuery(address,out,sizeof *out);
    if(bytes!=sizeof *out){CHECK(bytes==sizeof *out);return false;}
    std::printf("memory query phase=%s state=%lx protect=%lx region_bytes=%llu\n",phase,
        (unsigned long)out->State,(unsigned long)out->Protect,(unsigned long long)out->RegionSize);
    return true;
}
static bool inaccessible(const MEMORY_BASIC_INFORMATION &info) {
    /* Windows distinguishes reserved/decommitted pages. The POSIX model currently represents
       both as mapped PAGE_NOACCESS; neither may be reported as committed writable memory. */
    return info.State==MEM_RESERVE||(info.State==MEM_COMMIT&&info.Protect==PAGE_NOACCESS);
}
static void reserve_commit(size_t page) {
    OwnedPages pages(2*page,MEM_RESERVE);CHECK(pages.data);if(!pages.data)return;
    MEMORY_BASIC_INFORMATION before={},after={};
    const auto begin=std::chrono::steady_clock::now();
    if(!query(pages.data,&before,"reserved-cache-warm"))return;
    CHECK(inaccessible(before));
    CHECK(VirtualAlloc(pages.data,page,MEM_COMMIT,PAGE_READWRITE)==pages.data);
    if(!query(pages.data,&after,"committed-immediate"))return;
    CHECK(after.State==MEM_COMMIT&&after.Protect==PAGE_READWRITE);
    CHECK(after.BaseAddress==pages.data&&after.RegionSize==page);
    CHECK(after.AllocationBase==pages.data);
    pages.data[0]=0x51;pages.data[page-1]=0xa3; // The committed page really accepts writes.
    std::printf("memory transition reserve-commit elapsed_us=%llu\n",(unsigned long long)
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-begin).count());
}
static void decommit(size_t page) {
    OwnedPages pages(2*page,MEM_RESERVE|MEM_COMMIT);CHECK(pages.data);if(!pages.data)return;
    MEMORY_BASIC_INFORMATION before={},after={},neighbor={};
    const auto begin=std::chrono::steady_clock::now();
    if(!query(pages.data,&before,"decommit-cache-warm"))return;
    CHECK(before.State==MEM_COMMIT&&before.Protect==PAGE_READWRITE);
    pages.data[0]=0x4d;
    CHECK(VirtualFree(pages.data,page,MEM_DECOMMIT)!=0);
    if(query(pages.data,&after,"decommitted-immediate")){
        CHECK(inaccessible(after));
        CHECK(after.BaseAddress==pages.data&&after.RegionSize==page);
    }
    if(query(pages.data+page,&neighbor,"decommit-neighbor"))
        CHECK(neighbor.State==MEM_COMMIT&&neighbor.Protect==PAGE_READWRITE);
    CHECK(VirtualAlloc(pages.data,page,MEM_COMMIT,PAGE_READWRITE)==pages.data);
    CHECK(pages.data[0]==0); // Recommit starts with zeroed bytes.
    std::printf("memory transition decommit elapsed_us=%llu\n",(unsigned long long)
        std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-begin).count());
}
static void writable_boundary(size_t page) {
    OwnedPages pages(3*page,MEM_RESERVE|MEM_COMMIT);CHECK(pages.data);if(!pages.data)return;
    MEMORY_BASIC_INFORMATION warm={},left={},middle={},right={};DWORD previous=0;
    if(!query(pages.data,&warm,"boundary-cache-warm"))return;
    CHECK(VirtualProtect(pages.data+page,page,PAGE_READONLY,&previous)!=0);
    CHECK(previous==PAGE_READWRITE);
    if(query(pages.data+page-40,&left,"boundary-left")){
        CHECK(left.State==MEM_COMMIT&&left.Protect==PAGE_READWRITE);
        CHECK(left.BaseAddress==pages.data&&left.RegionSize==page);
        CHECK(left.RegionSize-((uintptr_t)(pages.data+page-40)-(uintptr_t)left.BaseAddress)==40);
    }
    if(query(pages.data+page,&middle,"boundary-readonly")){
        CHECK(middle.State==MEM_COMMIT&&middle.Protect==PAGE_READONLY);
        CHECK(middle.BaseAddress==pages.data+page&&middle.RegionSize==page);
    }
    if(query(pages.data+2*page,&right,"boundary-right")){
        CHECK(right.State==MEM_COMMIT&&right.Protect==PAGE_READWRITE);
        CHECK(right.BaseAddress==pages.data+2*page&&right.RegionSize>=page);
    }
    CHECK(VirtualProtect(pages.data+page,page,PAGE_READWRITE,&previous)!=0);
    CHECK(previous==PAGE_READONLY);
}
#ifndef _WIN32
static void direct_posix_transitions(size_t page) {
    /* Exercise changes outside VirtualAlloc/VirtualProtect: this is how host allocators and drivers
       change their own mappings. Immediate queries must see the new permissions and split/merged bounds. */
    struct Mapping {
        unsigned char *data;size_t bytes;
        explicit Mapping(size_t n):data(static_cast<unsigned char *>(mmap(nullptr,n,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0))),bytes(n) {}
        ~Mapping(){if(data!=MAP_FAILED)CHECK(munmap(data,bytes)==0);}
    } pages(3*page);
    CHECK(pages.data!=MAP_FAILED);if(pages.data==MAP_FAILED)return;
    MEMORY_BASIC_INFORMATION warm={},middle={},merged={},split={},guard={};
    if(!query(pages.data+page,&warm,"direct-mmap-cache-warm"))return;
    CHECK(warm.State==MEM_COMMIT&&warm.Protect==PAGE_NOACCESS);
    CHECK(mprotect(pages.data+page,page,PROT_READ|PROT_WRITE)==0);
    if(query(pages.data+page+40,&middle,"direct-mprotect-writable")){
        CHECK(middle.State==MEM_COMMIT&&middle.Protect==PAGE_READWRITE);
        CHECK(middle.BaseAddress==pages.data+page&&middle.RegionSize==page);
    }
    CHECK(mprotect(pages.data,page,PROT_READ|PROT_WRITE)==0);
    if(query(pages.data+page-40,&merged,"direct-mprotect-merged")){
        CHECK(merged.State==MEM_COMMIT&&merged.Protect==PAGE_READWRITE);
        CHECK(merged.BaseAddress==pages.data&&merged.RegionSize==2*page);
    }
    CHECK(mprotect(pages.data+page,page,PROT_READ)==0);
    if(query(pages.data+page-40,&split,"direct-mprotect-split")){
        CHECK(split.State==MEM_COMMIT&&split.Protect==PAGE_READWRITE);
        CHECK(split.BaseAddress==pages.data&&split.RegionSize==page);
        CHECK(split.RegionSize-((uintptr_t)(pages.data+page-40)-(uintptr_t)split.BaseAddress)==40);
    }
    if(query(pages.data+page,&middle,"direct-mprotect-readonly")){
        CHECK(middle.State==MEM_COMMIT&&middle.Protect==PAGE_READONLY);
        CHECK(middle.BaseAddress==pages.data+page&&middle.RegionSize==page);
    }
    CHECK(mprotect(pages.data+page,page,PROT_NONE)==0);
    if(query(pages.data+page,&guard,"direct-mprotect-inaccessible"))
        CHECK(guard.State==MEM_COMMIT&&guard.Protect==PAGE_NOACCESS);
}
#endif
int main() {
    SYSTEM_INFO system={};GetSystemInfo(&system);const size_t page=system.dwPageSize;
    if(page<80){std::fputs("invalid owned memory page size\n",stderr);return 1;}
    reserve_commit(page);decommit(page);writable_boundary(page);
#ifndef _WIN32
    direct_posix_transitions(page);
#endif
    std::printf("memory contract checks=%u failures=%u\n",checks,failures);
    return failures?1:0;
}
