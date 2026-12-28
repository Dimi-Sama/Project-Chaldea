#include "atomic_memory.h"
#include <atomic>
#include <cstring>
#include <limits>
#include "guest_memory_order.h"

/* Guest-memory atomics on an x86-64 host. Semantics are documented in atomic_memory.h.
 *
 * The translated image is x86-64 code and the host is x86-64: the host's own instructions already have the memory
 * model the image was compiled for. An ordinary guest load or store is therefore one host load or store (inline in the
 * translated code, memory_instr.h), a guest LOCK/XCHG instruction is committed with a host `lock cmpxchg` (memory_instr.h),
 * and the operations below, used by host adapters that touch guest memory, are the corresponding host atomic
 * instructions on the guest bytes themselves. All three agree by construction because they are the same mechanism:
 * the processor's. No lock table, no shadow copy.
 *
 * History: until 2026-10-12 this was a table of 4096 granule stripes that every ordinary guest access of every thread had to
 * take once a guest worker existed. It was exact but cost about half of the battle frame.
 * A host without x86-TSO ordering cannot use this file as it is and would need that domain back. */
namespace {
std::atomic<uint64_t> unsupported128{0};
bool span(const void *p,uint32_t bytes) {
    return p && bytes && reinterpret_cast<uintptr_t>(p)<=std::numeric_limits<uintptr_t>::max()-bytes;
}
fgo_status width_status(uint32_t width) {
    if(width==1 || width==2 || width==4 || width==8)return FGO_OK;
    if(width==16){unsupported128.fetch_add(1,std::memory_order_relaxed);return FGO_UNAVAILABLE;}
    return FGO_INVALID;
}
uint64_t narrow(uint64_t value,uint32_t bytes) {
    return bytes==8?value:value&((uint64_t(1)<<(8*bytes))-1);
}
/* Result/input buffers are caller-private typed objects, not another shared
   guest span. Reject direct overlaps so memcpy/output writes cannot secretly
   modify this operation's guest address outside the declared update. */
bool separate(const void *p,uint32_t bytes,const void *other,uint32_t size) {
    if(!span(p,bytes) || !span(other,size))return false;
    const auto a=reinterpret_cast<uintptr_t>(p),b=reinterpret_cast<uintptr_t>(other);
    return a+bytes<=b || b+size<=a;
}
/* The guest decides the alignment of its operands; x86 executes these instructions at any alignment (an operand that
   crosses a cache line is a split lock: slow, still atomic). The pointer casts only select the operand width.
   Hosts without x86-TSO (FGO_GUEST_ORDERED, guest_memory_order.h): the same operations through the containing-word CAS
   of the translated code's LOCK brackets, so adapters and translated code still agree on every alignment. */
template<class T> T *at(void *p) { return static_cast<T *>(p); }
template<class T> const T *at(const void *p) { return static_cast<const T *>(p); }
#if FGO_GUEST_ORDERED
bool host_exact(const void *p,uint32_t width) { return fgo_guest_atomic_supported((uint64_t)(uintptr_t)p,width); }
template<class Op> uint64_t rmw(void *p,uint32_t width,Op op) {
    uint64_t old=fgo_guest_atomic_read(p,width);
    while(!fgo_guest_atomic_cas(p,width,old,op(old),&old)) {}
    return old;
}
#endif
uint64_t load(const void *p,uint32_t width) {
#if FGO_GUEST_ORDERED
    return fgo_guest_atomic_read(p,width);
#endif
    switch(width) {
    case 1: return __atomic_load_n(at<uint8_t>(p),__ATOMIC_SEQ_CST);
    case 2: return __atomic_load_n(at<uint16_t>(p),__ATOMIC_SEQ_CST);
    case 4: return __atomic_load_n(at<uint32_t>(p),__ATOMIC_SEQ_CST);
    default: return __atomic_load_n(at<uint64_t>(p),__ATOMIC_SEQ_CST);
    }
}
uint64_t exchange(void *p,uint32_t width,uint64_t value) {
#if FGO_GUEST_ORDERED
    return fgo_guest_atomic_exchange(p,width,value);
#endif
    switch(width) {
    case 1: return __atomic_exchange_n(at<uint8_t>(p),static_cast<uint8_t>(value),__ATOMIC_SEQ_CST);
    case 2: return __atomic_exchange_n(at<uint16_t>(p),static_cast<uint16_t>(value),__ATOMIC_SEQ_CST);
    case 4: return __atomic_exchange_n(at<uint32_t>(p),static_cast<uint32_t>(value),__ATOMIC_SEQ_CST);
    default: return __atomic_exchange_n(at<uint64_t>(p),value,__ATOMIC_SEQ_CST);
    }
}
/* Returns the value observed; exchanged when it equals the (narrowed) expected value. */
template<class T> uint64_t cas(void *p,uint64_t expected,uint64_t desired,bool *done) {
    T seen=static_cast<T>(expected);
    *done=__atomic_compare_exchange_n(at<T>(p),&seen,static_cast<T>(desired),false,__ATOMIC_SEQ_CST,__ATOMIC_SEQ_CST);
    return seen;
}
uint64_t compare_exchange(void *p,uint32_t width,uint64_t expected,uint64_t desired,bool *done) {
#if FGO_GUEST_ORDERED
    uint64_t seen=0;*done=fgo_guest_atomic_cas(p,width,expected,desired,&seen)!=0;return seen;
#endif
    switch(width) {
    case 1: return cas<uint8_t>(p,expected,desired,done);
    case 2: return cas<uint16_t>(p,expected,desired,done);
    case 4: return cas<uint32_t>(p,expected,desired,done);
    default: return cas<uint64_t>(p,expected,desired,done);
    }
}
uint64_t fetch_add(void *p,uint32_t width,uint64_t value) {
#if FGO_GUEST_ORDERED
    return rmw(p,width,[value](uint64_t old){return old+value;});
#endif
    switch(width) {
    case 1: return __atomic_fetch_add(at<uint8_t>(p),static_cast<uint8_t>(value),__ATOMIC_SEQ_CST);
    case 2: return __atomic_fetch_add(at<uint16_t>(p),static_cast<uint16_t>(value),__ATOMIC_SEQ_CST);
    case 4: return __atomic_fetch_add(at<uint32_t>(p),static_cast<uint32_t>(value),__ATOMIC_SEQ_CST);
    default: return __atomic_fetch_add(at<uint64_t>(p),value,__ATOMIC_SEQ_CST);
    }
}
template<class T> uint64_t logic(void *p,uint32_t operation,uint64_t value) {
#if FGO_GUEST_ORDERED
    return rmw(p,sizeof(T),[operation,value](uint64_t old){
        return operation==FGO_BOOT_MEMORY_AND?old&value:operation==FGO_BOOT_MEMORY_OR?old|value:old^value;});
#endif
    const T v=static_cast<T>(value);
    if(operation==FGO_BOOT_MEMORY_AND)return __atomic_fetch_and(at<T>(p),v,__ATOMIC_SEQ_CST);
    if(operation==FGO_BOOT_MEMORY_OR)return __atomic_fetch_or(at<T>(p),v,__ATOMIC_SEQ_CST);
    return __atomic_fetch_xor(at<T>(p),v,__ATOMIC_SEQ_CST);
}
}

/* An operand this host cannot update atomically (FGO_GUEST_ORDERED: crossing a 16-byte boundary) is refused. */
#if FGO_GUEST_ORDERED
#define FGO_HOST_EXACT(p,w) do { if(!host_exact((p),(w)))return FGO_UNAVAILABLE; } while(0)
#else
#define FGO_HOST_EXACT(p,w) ((void)0)
#endif
extern "C" fgo_status fgo_boot_memory_load(const void *p,uint32_t width,uint64_t *value) {
    const auto s=width_status(width);if(s)return s;FGO_HOST_EXACT(p,width);
    if(!separate(p,width,value,sizeof *value))return FGO_INVALID;
    *value=load(p,width);return FGO_OK;
}
/* A sequentially consistent store (xchg): a host adapter's store is globally visible before its next load. */
extern "C" fgo_status fgo_boot_memory_store(void *p,uint32_t width,uint64_t value) {
    const auto s=width_status(width);if(s)return s;FGO_HOST_EXACT(p,width);
    if(!span(p,width))return FGO_INVALID;
    exchange(p,width,value);return FGO_OK;
}
extern "C" fgo_status fgo_boot_memory_exchange(void *p,uint32_t width,uint64_t value,uint64_t *observed) {
    const auto s=width_status(width);if(s)return s;FGO_HOST_EXACT(p,width);
    if(!separate(p,width,observed,sizeof *observed))return FGO_INVALID;
    *observed=exchange(p,width,value);return FGO_OK;
}
extern "C" fgo_status fgo_boot_memory_compare_exchange(void *p,uint32_t width,uint64_t expected,uint64_t desired,uint64_t *observed,uint32_t *exchanged) {
    const auto s=width_status(width);if(s)return s;FGO_HOST_EXACT(p,width);
    if(!separate(p,width,observed,sizeof *observed) || !separate(p,width,exchanged,sizeof *exchanged))return FGO_INVALID;
    bool done=false;const auto seen=compare_exchange(p,width,narrow(expected,width),desired,&done);
    *observed=seen;*exchanged=done?1u:0u;return FGO_OK;
}
extern "C" fgo_status fgo_boot_memory_fetch_add(void *p,uint32_t width,uint64_t value,uint64_t *observed) {
    const auto s=width_status(width);if(s)return s;FGO_HOST_EXACT(p,width);
    if(!separate(p,width,observed,sizeof *observed))return FGO_INVALID;
    *observed=fetch_add(p,width,value);return FGO_OK;
}
extern "C" fgo_status fgo_boot_memory_fetch_logic(void *p,uint32_t width,uint32_t operation,uint64_t value,uint64_t *observed) {
    const auto s=width_status(width);if(s)return s;FGO_HOST_EXACT(p,width);
    if(operation<FGO_BOOT_MEMORY_AND || operation>FGO_BOOT_MEMORY_XOR || !separate(p,width,observed,sizeof *observed))return FGO_INVALID;
    uint64_t old=0;
    switch(width) {
    case 1: old=logic<uint8_t>(p,operation,value);break;
    case 2: old=logic<uint16_t>(p,operation,value);break;
    case 4: old=logic<uint32_t>(p,operation,value);break;
    default: old=logic<uint64_t>(p,operation,value);break;
    }
    *observed=old;return FGO_OK;
}
/* Bounded byte copies (SIMD representations, small records). As on the processor itself, a copy of 3, 5..7 or 9..16
   bytes is not one atomic access; 1/2/4/8 bytes are a single load or store. */
extern "C" fgo_status fgo_boot_memory_read_bytes(const void *p,void *out,uint32_t bytes) {
    if(bytes>16 || !separate(p,bytes,out,bytes))return FGO_INVALID;
    if((bytes==1 || bytes==2 || bytes==4 || bytes==8) && (!FGO_GUEST_ORDERED || fgo_guest_atomic_supported((uint64_t)(uintptr_t)p,bytes))){const uint64_t value=load(p,bytes);std::memcpy(out,&value,bytes);}
    else if(bytes==16){const fgo_gmo_u128 v=fgo_guest_load128(p);std::memcpy(out,&v,16);} /* one 16-byte load */
    else std::memcpy(out,p,bytes);
    return FGO_OK;
}
extern "C" fgo_status fgo_boot_memory_write_bytes(void *p,const void *in,uint32_t bytes) {
    if(bytes>16 || !separate(p,bytes,in,bytes))return FGO_INVALID;
    if((bytes==1 || bytes==2 || bytes==4 || bytes==8) && (!FGO_GUEST_ORDERED || fgo_guest_atomic_supported((uint64_t)(uintptr_t)p,bytes))){uint64_t value=0;std::memcpy(&value,in,bytes);exchange(p,bytes,value);}
    else if(bytes==16){fgo_gmo_u128 v;std::memcpy(&v,in,16);fgo_guest_store128(p,v);std::atomic_thread_fence(std::memory_order_seq_cst);} /* one 16-byte store */
    else {std::memcpy(p,in,bytes);std::atomic_thread_fence(std::memory_order_seq_cst);}
    return FGO_OK;
}
extern "C" fgo_status fgo_boot_memory_compare_exchange128(void *p,const uint64_t expected[2],const uint64_t desired[2],uint64_t observed[2],uint32_t *exchanged) {
    (void)p;(void)expected;(void)desired;(void)observed;(void)exchanged;
    unsupported128.fetch_add(1,std::memory_order_relaxed);return FGO_UNAVAILABLE;
}
extern "C" uint64_t fgo_boot_memory_unsupported128_count(void) { return unsupported128.load(std::memory_order_relaxed); }
