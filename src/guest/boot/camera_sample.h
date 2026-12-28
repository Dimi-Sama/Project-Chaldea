#ifndef FGO_BOOT_CAMERA_SAMPLE_H
#define FGO_BOOT_CAMERA_SAMPLE_H
#include <cstdint>
#include <cstddef>
#include <cstring>

namespace fgo_camera_metadata {
constexpr std::size_t max_record_bytes=4*0x1f8;
inline bool finite32(const void *source) {
    std::uint32_t bits;std::memcpy(&bits,source,4);
    return (bits&0x7f800000u)!=0x7f800000u;
}
// Any 64-bit unsigned output: the executor's u64 is unsigned long long, std::uint64_t is unsigned long on LP64 Linux.
template<class Hash> bool floats_hash(const std::uint8_t *source,unsigned count,Hash *hash) {
    static_assert(sizeof(Hash)==8&&Hash(-1)>Hash(0),"64-bit unsigned hash");
    std::uint64_t value=UINT64_C(14695981039346656037);
    for(unsigned i=0;i<count;++i){std::uint32_t bits;std::memcpy(&bits,source+4*i,4);
        if((bits&0x7f800000u)==0x7f800000u)return false;
        if((bits&0x7fffffffu)==0)bits=0; // Canonicalize only actual signed zero, independent of DAZ/FTZ.
        std::uint8_t bytes[4];std::memcpy(bytes,&bits,4);
        for(std::uint8_t byte:bytes){value^=byte;value*=UINT64_C(1099511628211);}}
    *hash=(Hash)value;return true;
}
// Caller separately proves the source's complete ownership and lifetime. The
// existing guest-memory reader accepts at most 16 bytes, even for larger records.
template<class Reader> bool copy_records(const void *source,void *output,std::size_t bytes,Reader read) {
    if(!bytes||bytes>max_record_bytes)return false;
    const auto *in=static_cast<const std::uint8_t*>(source);auto *out=static_cast<std::uint8_t*>(output);
    for(std::size_t offset=0;offset<bytes;){
        const std::size_t chunk=bytes-offset<16?bytes-offset:16;
        if(read(in+offset,out+offset,(std::uint32_t)chunk)!=0)return false;
        offset+=chunk;
    }
    return true;
}
}
#endif
