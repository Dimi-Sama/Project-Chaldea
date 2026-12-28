#include "../src/guest/boot/camera_sample.h"
#include "../src/guest/boot/atomic_memory.h"
#include <cstdio>
#include <array>
#include <xmmintrin.h>
#define CHECK(x) do {if(!(x)){std::fprintf(stderr,"line %d: %s\n",__LINE__,#x);return 1;}}while(0)
int main(){
    using namespace fgo_camera_metadata;
    std::array<std::uint8_t,max_record_bytes+2> source{},output{};
    for(std::size_t i=0;i<source.size();++i)source[i]=(std::uint8_t)(i*37+11);
    output.fill(0xa5);
    // Real production memory reader: a single large copy is explicitly invalid.
    CHECK(fgo_boot_memory_read_bytes(source.data()+1,output.data()+1,max_record_bytes)==FGO_INVALID);
    CHECK(copy_records(source.data()+1,output.data()+1,max_record_bytes,fgo_boot_memory_read_bytes));
    CHECK(output.front()==0xa5&&output.back()==0xa5);
    CHECK(!std::memcmp(source.data()+1,output.data()+1,max_record_bytes));
    CHECK(!copy_records(source.data(),output.data(),max_record_bytes+1,fgo_boot_memory_read_bytes));
    unsigned calls=0;
    CHECK(!copy_records(source.data(),output.data(),0x1f8,[&](const void *p,void *o,std::uint32_t n){
        ++calls;return calls==3?FGO_INVALID:fgo_boot_memory_read_bytes(p,o,n);}));
    CHECK(calls==3);
    const unsigned mxcsr=_mm_getcsr();_mm_setcsr(mxcsr|0x8040); // Real FTZ + DAZ state.
    const std::uint32_t plus=0,minus=0x80000000u,subnormal=1,largest=0x7f7fffffu;
    std::uint64_t a=0,b=0,c=0;
    CHECK(floats_hash((const std::uint8_t*)&plus,1,&a));
    CHECK(floats_hash((const std::uint8_t*)&minus,1,&b)&&a==b);
    CHECK(floats_hash((const std::uint8_t*)&subnormal,1,&c)&&c!=a);
    CHECK(finite32(&largest)&&floats_hash((const std::uint8_t*)&largest,1,&b));
    for(std::uint32_t bad:{0x7f800000u,0xff800000u,0x7fc00001u,0xff800001u}){
        CHECK(!finite32(&bad));CHECK(!floats_hash((const std::uint8_t*)&bad,1,&b));}
    _mm_setcsr(mxcsr);
    std::puts("camera metadata: bounded actual-memory copies, failure propagation and FTZ/DAZ-independent float hashes passed");return 0;
}
