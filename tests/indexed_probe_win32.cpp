/* Owned VirtualAlloc pages only. No image, GL, guest callback or external PID. */
#include "indexed_probe_win32.h"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <limits>

static unsigned checks;
#define CHECK(x) do { ++checks;if(!(x)){std::fprintf(stderr,"indexed Win32 probe check %u line %d: %s\n",checks,__LINE__,#x);return 1;} } while(0)
struct OwnedPages {
    uint8_t *data;size_t bytes;
    explicit OwnedPages(size_t size):data(static_cast<uint8_t *>(VirtualAlloc(nullptr,size,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE))),bytes(size) {}
    ~OwnedPages(){if(data)VirtualFree(data,0,MEM_RELEASE);}
};
static uint64_t address(const void *p){return reinterpret_cast<uintptr_t>(p);}
static bool set_protect(void *p,size_t bytes,DWORD protection){DWORD old=0;return VirtualProtect(p,bytes,protection,&old)!=0;}
static DWORD protect_at(const void *p){MEMORY_BASIC_INFORMATION region={};return VirtualQuery(p,&region,sizeof region)==sizeof region?region.Protect:0;}

int main(){
    SYSTEM_INFO system={};GetSystemInfo(&system);const size_t page=system.dwPageSize;
    CHECK(page>=16);
    OwnedPages pages(4*page);CHECK(pages.data);
    std::memset(pages.data,0xa5,pages.bytes);
    CHECK(set_protect(pages.data+page,page,PAGE_READONLY));
    CHECK(set_protect(pages.data+2*page,page,PAGE_READWRITE|PAGE_GUARD));
    CHECK(set_protect(pages.data+3*page,page,PAGE_NOACCESS));
    fgo_indexed_diagnostic_span span={};
    const auto start=address(pages.data+page-8);
    CHECK(fgo_indexed_probe_win32(nullptr,start,16,&span)==FGO_OK);
    CHECK(span.address==start && span.contiguous_bytes==page+8);
    CHECK(span.mapped==1 && span.readable==1 && span.contiguous_truncated==0);
    CHECK(span.region_base==address(pages.data) && span.region_bytes==page);
    CHECK(span.allocation_base==address(pages.data) && span.protect==PAGE_READWRITE);
    CHECK(span.page_size==page && span.region_class==FGO_INDEXED_REGION_UNKNOWN);
    uint8_t out[16];std::memset(out,0x77,sizeof out);
    CHECK(fgo_indexed_read_win32(nullptr,start,out,sizeof out)==FGO_OK);
    for(auto value:out)CHECK(value==0xa5);
    CHECK(fgo_indexed_probe_win32(nullptr,address(pages.data+page),static_cast<uint32_t>(page+1),&span)==FGO_OK);
    CHECK(span.contiguous_bytes==page && span.protect==PAGE_READONLY);
    CHECK(span.readable && span.region_base==address(pages.data+page));

    /* First unreadable boundary and cross-boundary reads are refused BEFORE
       touching the guard/noaccess page; destination and protections stay intact. */
    for(const auto offset:{2*page-8,2*page,3*page}){
        std::memset(out,0x77,sizeof out);
        CHECK(fgo_indexed_read_win32(nullptr,address(pages.data+offset),out,16)==FGO_UNAVAILABLE);
        for(auto value:out)CHECK(value==0x77);
    }
    CHECK(protect_at(pages.data+2*page)==(PAGE_READWRITE|PAGE_GUARD));
    CHECK(protect_at(pages.data+3*page)==PAGE_NOACCESS);
    CHECK(fgo_indexed_probe_win32(nullptr,address(pages.data+2*page),4,&span)==FGO_OK);
    CHECK(span.mapped && !span.readable && span.contiguous_bytes==0);
    CHECK(span.protect==(PAGE_READWRITE|PAGE_GUARD));

    /* The span inquiry stops once the requested bytes are covered (a bounded prefix), and answers exactly like the
       full inquiry when they are not: across the read-write/read-only boundary, short of the guard page, unreadable. */
    fgo_indexed_diagnostic_span covered={};
    CHECK(fgo_indexed_probe_span_win32(nullptr,start,8,&covered)==FGO_OK);
    CHECK(covered.address==start && covered.mapped==1 && covered.readable==1 && covered.contiguous_bytes==8 && covered.contiguous_truncated==1);
    CHECK(covered.region_base==address(pages.data) && covered.region_bytes==page && covered.protect==PAGE_READWRITE);
    CHECK(fgo_indexed_probe_span_win32(nullptr,start,16,&covered)==FGO_OK);
    CHECK(covered.readable==1 && covered.contiguous_bytes==page+8 && covered.contiguous_bytes>=16);
    CHECK(fgo_indexed_probe_span_win32(nullptr,address(pages.data+page),static_cast<uint32_t>(page+1),&covered)==FGO_OK);
    CHECK(covered.readable==1 && covered.contiguous_bytes==page && covered.contiguous_truncated==0);
    CHECK(fgo_indexed_probe_span_win32(nullptr,address(pages.data+2*page),4,&covered)==FGO_OK);
    CHECK(covered.mapped && !covered.readable && covered.contiguous_bytes==0);
    CHECK(fgo_indexed_probe_span_win32(nullptr,0,4,&covered)==FGO_INVALID);

    /* A changed protection is checked again for every new read request. */
    CHECK(fgo_indexed_probe_win32(nullptr,address(pages.data),16,&span)==FGO_OK && span.readable);
    CHECK(set_protect(pages.data,page,PAGE_NOACCESS));
    std::memset(out,0x77,sizeof out);
    CHECK(fgo_indexed_read_win32(nullptr,address(pages.data),out,16)==FGO_UNAVAILABLE);
    for(auto value:out)CHECK(value==0x77);
    CHECK(set_protect(pages.data,page,PAGE_READWRITE));

    /* Executable data is never executed. Execute-only must still be rejected. */
    const DWORD allowed[]={PAGE_READONLY,PAGE_READWRITE,PAGE_EXECUTE_READ,PAGE_EXECUTE_READWRITE};
    for(const auto protection:allowed){
        CHECK(set_protect(pages.data,page,protection));
        CHECK(fgo_indexed_probe_win32(nullptr,address(pages.data),4,&span)==FGO_OK);
        CHECK(span.readable && span.protect==protection);
        CHECK(fgo_indexed_read_win32(nullptr,address(pages.data),out,4)==FGO_OK);
        CHECK(protect_at(pages.data)==protection);
    }
    CHECK(set_protect(pages.data,page,PAGE_EXECUTE));
    CHECK(fgo_indexed_probe_win32(nullptr,address(pages.data),4,&span)==FGO_OK);
    CHECK(span.mapped && !span.readable && span.protect==PAGE_EXECUTE);
    CHECK(fgo_indexed_read_win32(nullptr,address(pages.data),out,4)==FGO_UNAVAILABLE);
    CHECK(set_protect(pages.data,page,PAGE_READWRITE));

    CHECK(fgo_indexed_probe_win32(nullptr,0,4,&span)==FGO_INVALID);
    CHECK(fgo_indexed_probe_win32(nullptr,address(pages.data),0,&span)==FGO_INVALID);
    CHECK(fgo_indexed_probe_win32(nullptr,std::numeric_limits<uint64_t>::max()-2,4,&span)==FGO_INVALID);
    CHECK(fgo_indexed_probe_win32(nullptr,address(pages.data),4,nullptr)==FGO_INVALID);
    CHECK(fgo_indexed_read_win32(nullptr,0,out,4)==FGO_INVALID);
    CHECK(fgo_indexed_read_win32(nullptr,address(pages.data),out,0)==FGO_INVALID);
    CHECK(fgo_indexed_read_win32(nullptr,address(pages.data),out,17)==FGO_INVALID);
    CHECK(fgo_indexed_read_win32(nullptr,address(pages.data),nullptr,4)==FGO_INVALID);
    CHECK(fgo_indexed_read_win32(nullptr,address(pages.data),pages.data,4)==FGO_INVALID);
    void *reserved=VirtualAlloc(nullptr,page,MEM_RESERVE,PAGE_NOACCESS);CHECK(reserved);
    CHECK(fgo_indexed_probe_win32(nullptr,address(reserved),4,&span)==FGO_OK);
    CHECK(!span.mapped && !span.readable && span.contiguous_bytes==0);
    CHECK(fgo_indexed_read_win32(nullptr,address(reserved),out,4)==FGO_UNAVAILABLE);
    CHECK(VirtualFree(reserved,0,MEM_RELEASE));

    /* More than 64 deliberately distinct readable regions: record the known
       prefix explicitly, without calling it the maximum contiguous extent. */
    OwnedPages many((FGO_INDEXED_WIN32_REGION_LIMIT+2)*page);CHECK(many.data);
    std::memset(many.data,0x5a,many.bytes);
    for(unsigned i=0;i<FGO_INDEXED_WIN32_REGION_LIMIT+1;++i)
        CHECK(set_protect(many.data+i*page,page,i%2?PAGE_READONLY:PAGE_READWRITE));
    CHECK(set_protect(many.data+(FGO_INDEXED_WIN32_REGION_LIMIT+1)*page,page,PAGE_NOACCESS));
    CHECK(fgo_indexed_probe_win32(nullptr,address(many.data),16,&span)==FGO_OK);
    CHECK(span.contiguous_bytes==FGO_INDEXED_WIN32_REGION_LIMIT*page && span.contiguous_truncated==1);
    CHECK(fgo_indexed_read_win32(nullptr,address(many.data),out,16)==FGO_OK);
    CHECK(fgo_indexed_probe_win32(nullptr,address(many.data+FGO_INDEXED_WIN32_REGION_LIMIT*page),16,&span)==FGO_OK);
    CHECK(span.contiguous_bytes==page && !span.contiguous_truncated);

    CHECK(set_protect(pages.data+2*page,2*page,PAGE_READWRITE));
    for(size_t i=0;i<pages.bytes;++i)CHECK(pages.data[i]==0xa5);
    CHECK(set_protect(many.data,many.bytes,PAGE_READWRITE));
    for(size_t i=0;i<many.bytes;++i)CHECK(many.data[i]==0x5a);
    std::printf("PASS indexed Win32 probe: %u checks; owned pages, readonly revalidation, bounded metadata, no renderer\n",checks);
    return 0;
}
