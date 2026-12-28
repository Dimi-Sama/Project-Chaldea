/* Owned byte storage and native test workers only; no game/image dependency. */
#include "atomic_memory.h"
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>
#include <thread>
#include <vector>
#define CHECK(x) do { if(!(x)){std::fprintf(stderr,"BOOT atomic check line %d failed: %s\n",__LINE__,#x);return 1;}++checks; } while(0)
using Clock=std::chrono::steady_clock;
static bool wait(std::atomic<bool> &flag) {
    const auto end=Clock::now()+std::chrono::seconds(2);
    while(!flag.load(std::memory_order_acquire) && Clock::now()<end)std::this_thread::yield();
    return flag.load(std::memory_order_acquire);
}
class Barrier {
    std::mutex mutex;std::condition_variable cv;
    unsigned arrived=0,generation=0;bool broken=false;
public:
    bool arrive() {
        std::unique_lock<std::mutex> lock(mutex);if(broken)return false;
        const auto g=generation;
        if(++arrived==3){arrived=0;++generation;cv.notify_all();return true;}
        if(!cv.wait_for(lock,std::chrono::seconds(5),[&]{return broken || g!=generation;})){broken=true;cv.notify_all();}
        return !broken;
    }
};
int main() {
    unsigned checks=0;
    alignas(64) std::array<unsigned char,256> bytes{};
    auto address=bytes.data()+7;uint64_t value=0,old=0;uint32_t exchanged=0;
    for(uint32_t width:{1u,2u,4u,8u}) {
        const auto mask=width==8?UINT64_MAX:((uint64_t(1)<<(width*8))-1);
        CHECK(fgo_boot_memory_store(address,width,UINT64_MAX)==FGO_OK);
        CHECK(fgo_boot_memory_load(address,width,&value)==FGO_OK && value==mask);
        CHECK(fgo_boot_memory_fetch_add(address,width,1,&old)==FGO_OK && old==mask);
        CHECK(fgo_boot_memory_load(address,width,&value)==FGO_OK && value==0);
        CHECK(fgo_boot_memory_exchange(address,width,0x31,&old)==FGO_OK && old==0);
        CHECK(fgo_boot_memory_compare_exchange(address,width,0x30,0x52,&old,&exchanged)==FGO_OK && old==0x31 && !exchanged);
        CHECK(fgo_boot_memory_compare_exchange(address,width,0x31,0x52,&old,&exchanged)==FGO_OK && old==0x31 && exchanged);
        CHECK(fgo_boot_memory_fetch_logic(address,width,FGO_BOOT_MEMORY_OR,0x0f,&old)==FGO_OK && old==0x52);
        CHECK(fgo_boot_memory_fetch_logic(address,width,FGO_BOOT_MEMORY_AND,0x0f,&old)==FGO_OK && old==0x5f);
        CHECK(fgo_boot_memory_fetch_logic(address,width,FGO_BOOT_MEMORY_XOR,0x03,&old)==FGO_OK && old==0x0f);
        CHECK(fgo_boot_memory_load(address,width,&value)==FGO_OK && value==0x0c);
    }
    std::array<unsigned char,16> pattern{},copy{};
    for(size_t i=0;i<pattern.size();++i)pattern[i]=static_cast<unsigned char>(i*7);
    CHECK(fgo_boot_memory_write_bytes(address,pattern.data(),16)==FGO_OK);
    CHECK(fgo_boot_memory_read_bytes(address,copy.data(),16)==FGO_OK && copy==pattern);
    CHECK(fgo_boot_memory_store(address+3,1,0x9a)==FGO_OK);
    CHECK(fgo_boot_memory_read_bytes(address,copy.data(),16)==FGO_OK && copy[3]==0x9a && copy[2]==pattern[2] && copy[4]==pattern[4]);
    const auto saved=bytes;
    value=0x1234;
    CHECK(fgo_boot_memory_load(address,3,&value)==FGO_INVALID && value==0x1234);
    CHECK(fgo_boot_memory_store(nullptr,8,1)==FGO_INVALID);
    CHECK(fgo_boot_memory_load(reinterpret_cast<void *>(std::numeric_limits<uintptr_t>::max()-3),8,&value)==FGO_INVALID);
    CHECK(fgo_boot_memory_read_bytes(address,address+1,8)==FGO_INVALID);
    CHECK(fgo_boot_memory_write_bytes(address,pattern.data(),17)==FGO_INVALID);
    CHECK(fgo_boot_memory_fetch_logic(address,8,99,1,&value)==FGO_INVALID);
    const auto count128=fgo_boot_memory_unsupported128_count();
    uint64_t expected128[2]={},desired128[2]={1,2},observed128[2]={3,4};exchanged=7;
    CHECK(fgo_boot_memory_compare_exchange128(address,expected128,desired128,observed128,&exchanged)==FGO_UNAVAILABLE && observed128[0]==3 && observed128[1]==4 && exchanged==7);
    CHECK(fgo_boot_memory_unsupported128_count()==count128+1 && bytes==saved);
    /* The bracket form of a guest LOCK instruction is tested where it is implemented: lift_atomic_native (memory_instr.h). */
    CHECK(fgo_boot_memory_store(address,8,0)==FGO_OK);

    /* Exact shared counter: all updates on raw unaligned bytes are RMW. */
    std::atomic<bool> failed{false};std::vector<std::thread> workers;
    for(unsigned t=0;t<4;++t)workers.emplace_back([&]{for(unsigned i=0;i<10000;++i){uint64_t prior=0;if(fgo_boot_memory_fetch_add(address,8,1,&prior)!=FGO_OK)failed=true;}});
    for(auto &t:workers)t.join();workers.clear();
    CHECK(!failed && fgo_boot_memory_load(address,8,&value)==FGO_OK && value==40000);

    /* Spin-lock acquire uses implicit XCHG; release uses ordinary ST. */
    CHECK(fgo_boot_memory_store(address,1,0)==FGO_OK);uint64_t protected_counter=0;
    for(unsigned t=0;t<4;++t)workers.emplace_back([&]{for(unsigned i=0;i<2000;++i){
        const auto deadline=Clock::now()+std::chrono::seconds(5);uint64_t prior=1;
        do{if(fgo_boot_memory_exchange(address,1,1,&prior)!=FGO_OK){failed=true;return;}if(prior)std::this_thread::yield();if(Clock::now()>deadline){failed=true;return;}}while(prior);
        ++protected_counter;if(fgo_boot_memory_store(address,1,0)!=FGO_OK){failed=true;return;}
    }});
    for(auto &t:workers)t.join();workers.clear();
    CHECK(!failed && protected_counter==8000);

    /* CAS retry-loop also runs against raw unaligned storage. */
    CHECK(fgo_boot_memory_store(address,8,0)==FGO_OK);
    for(unsigned t=0;t<4;++t)workers.emplace_back([&]{for(unsigned i=0;i<2000;++i){
        uint64_t prior=0;if(fgo_boot_memory_load(address,8,&prior)!=FGO_OK){failed=true;return;}
        for(;;){uint64_t seen=0;uint32_t changed=0;if(fgo_boot_memory_compare_exchange(address,8,prior,prior+1,&seen,&changed)!=FGO_OK){failed=true;return;}if(changed)break;prior=seen;}
    }});
    for(auto &t:workers)t.join();workers.clear();
    CHECK(!failed && fgo_boot_memory_load(address,8,&value)==FGO_OK && value==8000);

    /* Concurrent mixed-width aliasing: a byte store and 64-bit exchange must
       share the same granule domain. No torn intermediate word is accepted. */
    constexpr uint64_t a=UINT64_C(0xaaaaaaaaaaaaaaaa),b=UINT64_C(0x5555555555555555);
    constexpr uint64_t byte_mask=UINT64_C(0xff000000);
    CHECK(fgo_boot_memory_store(address,8,a)==FGO_OK);
    std::atomic<bool> begin_overlap{false};
    std::thread word_writer([&]{while(!begin_overlap.load(std::memory_order_acquire))std::this_thread::yield();for(unsigned i=0;i<10000;++i){uint64_t prior=0;if(fgo_boot_memory_exchange(address,8,(i&1)?a:b,&prior)!=FGO_OK)failed=true;}});
    std::thread byte_writer([&]{while(!begin_overlap.load(std::memory_order_acquire))std::this_thread::yield();for(unsigned i=0;i<10000;++i)if(fgo_boot_memory_store(address+3,1,0xff)!=FGO_OK)failed=true;});
    std::thread word_reader([&]{while(!begin_overlap.load(std::memory_order_acquire))std::this_thread::yield();for(unsigned i=0;i<20000;++i){uint64_t seen=0;if(fgo_boot_memory_load(address,8,&seen)!=FGO_OK || (seen!=a && seen!=b && seen!=(a|byte_mask) && seen!=(b|byte_mask)))failed=true;}});
    begin_overlap.store(true,std::memory_order_release);word_writer.join();byte_writer.join();word_reader.join();
    CHECK(!failed);

    /* Store buffering: the forbidden both-zero result cannot occur with this
       stronger ordering model. Host barrier coordinates only owned rounds. */
    auto x=bytes.data()+64;auto y=bytes.data()+128;
    Barrier barrier;uint64_t first=0,second=0;unsigned both_zero=0;
    std::thread one([&]{for(unsigned i=0;i<3000;++i){if(!barrier.arrive())return;if(fgo_boot_memory_store(x,8,1)!=FGO_OK || fgo_boot_memory_load(y,8,&first)!=FGO_OK)failed=true;if(!barrier.arrive())return;}});
    std::thread two([&]{for(unsigned i=0;i<3000;++i){if(!barrier.arrive())return;if(fgo_boot_memory_store(y,8,1)!=FGO_OK || fgo_boot_memory_load(x,8,&second)!=FGO_OK)failed=true;if(!barrier.arrive())return;}});
    bool barriers_ok=true;
    for(unsigned i=0;i<3000;++i){
        if(fgo_boot_memory_store(x,8,0)!=FGO_OK || fgo_boot_memory_store(y,8,0)!=FGO_OK)failed=true;
        if(!barrier.arrive() || !barrier.arrive()){barriers_ok=false;break;}
        if(!first && !second)++both_zero;
    }
    one.join();two.join();
    CHECK(barriers_ok && !failed && both_zero==0);
    std::printf("PASS: owned BOOT atomics (%u checks), widths1/2/4/8, overlap/unaligned, XCHG/CAS/XADD/logic, spin/retry,3000 SC rounds, host atomic instructions on the guest bytes; atomic128 unsupported\n",checks);
    return 0;
}
