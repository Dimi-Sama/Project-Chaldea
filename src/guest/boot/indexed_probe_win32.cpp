#include "indexed_probe_win32.h"
#include "atomic_memory.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include "executor/win32_compat.h" /* VirtualQuery on the process mapping table */
#endif
#include <cstdint>
#include <limits>

namespace {
bool readable(const MEMORY_BASIC_INFORMATION &region) {
    if(region.State!=MEM_COMMIT || (region.Protect&(PAGE_GUARD|PAGE_NOACCESS)))return false;
    switch(region.Protect&0xffu){
    case PAGE_READONLY:
    case PAGE_READWRITE:
    case PAGE_WRITECOPY:
    case PAGE_EXECUTE_READ:
    case PAGE_EXECUTE_READWRITE:
    case PAGE_EXECUTE_WRITECOPY:
        return true;
    default:
        return false;
    }
}
bool region_end(const MEMORY_BASIC_INFORMATION &region,uint64_t at,uint64_t &end) {
    const auto base=static_cast<uint64_t>(reinterpret_cast<uintptr_t>(region.BaseAddress));
    const auto bytes=static_cast<uint64_t>(region.RegionSize);
    if(!bytes || base>at || bytes>std::numeric_limits<uint64_t>::max()-base)return false;
    end=base+bytes;
    return at<end;
}
bool query(uint64_t at,MEMORY_BASIC_INFORMATION &region) {
    return VirtualQuery(reinterpret_cast<const void *>(static_cast<uintptr_t>(at)),
                        &region,sizeof region)==sizeof region;
}
/* covered_is_enough: stop as soon as the verified readable run reaches required_bytes (a bounded prefix). */
fgo_status probe(void *user,uint64_t address,uint32_t required_bytes,
                 fgo_indexed_diagnostic_span *out,bool covered_is_enough) {
    (void)user;
    if(!out)return FGO_INVALID;
    *out={};out->address=address;
    SYSTEM_INFO system={};GetSystemInfo(&system);out->page_size=system.dwPageSize;
    const auto maximum=static_cast<uint64_t>(std::numeric_limits<uintptr_t>::max());
    if(!address || !required_bytes || address>maximum || required_bytes>maximum-address)
        return FGO_INVALID;
    MEMORY_BASIC_INFORMATION region={};
    if(!query(address,region))return FGO_IO_ERROR;
    out->region_base=reinterpret_cast<uintptr_t>(region.BaseAddress);
    out->region_bytes=region.RegionSize;
    out->allocation_base=reinterpret_cast<uintptr_t>(region.AllocationBase);
    out->protect=region.Protect;
    out->mapped=region.State==MEM_COMMIT;
    out->readable=readable(region);
    out->region_class=FGO_INDEXED_REGION_UNKNOWN;
    uint64_t end=0;
    if(!region_end(region,address,end))return FGO_IO_ERROR;
    if(!out->readable)return FGO_OK;

    out->contiguous_bytes=end-address;
    for(uint32_t regions=1;regions<FGO_INDEXED_WIN32_REGION_LIMIT;++regions){
        if(covered_is_enough && out->contiguous_bytes>=required_bytes){out->contiguous_truncated=1;return FGO_OK;}
        /* All arithmetic stays in uint64_t; only representable addresses reach
           VirtualQuery. Failure leaves a verified lower bound, never a maximum. */
        if(end>maximum){out->contiguous_truncated=1;return FGO_IO_ERROR;}
        MEMORY_BASIC_INFORMATION next={};
        if(!query(end,next)){out->contiguous_truncated=1;return FGO_IO_ERROR;}
        uint64_t next_end=0;
        if(!region_end(next,end,next_end)){out->contiguous_truncated=1;return FGO_IO_ERROR;}
        if(!readable(next))return FGO_OK;
        end=next_end;
        out->contiguous_bytes=end-address;
    }
    out->contiguous_truncated=1;
    return FGO_OK;
}
}

extern "C" fgo_status fgo_indexed_probe_win32(void *user,uint64_t address,
                                             uint32_t required_bytes,
                                             fgo_indexed_diagnostic_span *out) {
    return probe(user,address,required_bytes,out,false);
}
extern "C" fgo_status fgo_indexed_probe_span_win32(void *user,uint64_t address,
                                                  uint32_t required_bytes,
                                                  fgo_indexed_diagnostic_span *out) {
    return probe(user,address,required_bytes,out,true);
}

extern "C" fgo_status fgo_indexed_read_win32(void *user,uint64_t address,
                                            uint8_t *out,uint32_t bytes) {
    if(!out || !bytes || bytes>FGO_INDEXED_DIAGNOSTIC_MAX_READ)return FGO_INVALID;
    fgo_indexed_diagnostic_span span={};
    /* the bounded probe: the read needs only its own bytes verified, so the walk stops once they are covered instead of
       measuring the whole readable run (up to FGO_INDEXED_WIN32_REGION_LIMIT queries; on Linux and Android every query
       parses /proc/self/maps, which made the battle fixture's reads 63 % of the Odin 3 main thread in Orleans) */
    const auto status=fgo_indexed_probe_span_win32(user,address,bytes,&span);
    if(status!=FGO_OK)return status;
    if(!span.mapped || !span.readable || span.contiguous_bytes<bytes)return FGO_UNAVAILABLE;
    return fgo_boot_memory_read_bytes(reinterpret_cast<const void *>(static_cast<uintptr_t>(address)),out,bytes);
}
