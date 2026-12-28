/* Owned backend-3 ring policy regression. No Vulkan loader, GPU, game image,
 * Vulkan memory allocation, or waiting is involved. The actual vk_ring_alloc calls
 * metadata-only chunks and timeline callbacks that reject an impossible wait.
 */
#include "vk_internal.h"
#include <array>
#include <cstdio>
#include <stdexcept>
#include <vector>

using namespace fgovk;

static void require(bool condition,const char *message) {
    if(!condition)throw std::runtime_error(message);
}
static void diagnostic(void *,uint32_t,const char *) {}

struct Timeline {
    uint64_t completed=3,submitted=6;
    unsigned growth_attempts=0,impossible_waits=0;
    std::vector<uint64_t> waits;
};
static Timeline *timeline;
static VKAPI_ATTR VkResult VKAPI_CALL counter(VkDevice,VkSemaphore,uint64_t *out) {
    *out=timeline->completed;return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL wait(VkDevice,const VkSemaphoreWaitInfo *info,uint64_t) {
    if(info->semaphoreCount!=1)return VK_ERROR_DEVICE_LOST;
    const uint64_t value=info->pValues[0];timeline->waits.push_back(value);
    fprintf(stderr,"mock timeline wait=%llu lastSubmitted=%llu completed=%llu\n",
            (unsigned long long)value,(unsigned long long)timeline->submitted,(unsigned long long)timeline->completed);
    if(value>timeline->submitted){++timeline->impossible_waits;return VK_ERROR_DEVICE_LOST;}
    timeline->completed=value;return VK_SUCCESS;
}
static VKAPI_ATTR VkResult VKAPI_CALL unexpected_growth(VkDevice,const VkBufferCreateInfo *,
                                                       const VkAllocationCallbacks *,VkBuffer *) {
    ++timeline->growth_attempts;return VK_ERROR_OUT_OF_HOST_MEMORY;
}

struct Fixture {
    Timeline time;
    Device d{};
    Submissions::Context recording{};
    std::array<std::array<uint8_t,32>,64> bytes{};
    Fixture() {
        timeline=&time;d.log={diagnostic,nullptr};
        d.fn.GetSemaphoreCounterValue=counter;d.fn.WaitSemaphores=wait;
        d.fn.CreateBuffer=unexpected_growth;
        d.serial=time.submitted;d.completed=time.completed;
        recording.serial=time.submitted+1;d.sub.open_cmd=(VkCommandBuffer)(uintptr_t)1;d.sub.open_serial=recording.serial;
        d.ring.resize(bytes.size());
        for(size_t i=0;i<d.ring.size();++i){auto &c=d.ring[i];
            c.handle=(VkBuffer)(uintptr_t)(i+1);c.mem.mapped=bytes[i].data();
            c.size=16;c.used=16;c.serial=recording.serial;c.cycle=10+i;}
    }
    ~Fixture(){timeline=nullptr;}
    bool allocate(VkBuffer *buffer,uint64_t *offset,void **mapped) {
        return vk_ring_alloc(&d,16,16,buffer,offset,mapped);
    }
    void unchanged_capacity() {
        require(d.ring.size()==bytes.size()&&!time.growth_attempts,"ring grew despite its fixed metadata capacity");
        require(!time.impossible_waits,"ring waited for a serial that has never been submitted");
    }
};

static void all_unsubmitted() {
    Fixture f;VkBuffer buffer=VK_NULL_HANDLE;uint64_t offset=~uint64_t(0);void *mapped=nullptr;
    const bool allocated=f.allocate(&buffer,&offset,&mapped);
    f.unchanged_capacity();
    require(!allocated,"ring reused a chunk referenced by the open, unsubmitted recording");
    require(f.time.waits.empty(),"all-unsubmitted exhaustion attempted a timeline wait");
    require(f.d.ring_current==0&&f.d.ring[1].cycle==11,"failed allocation recycled a live chunk");
}
static void completed_nonadjacent() {
    Fixture f;constexpr uint32_t available=9;auto &c=f.d.ring[available];
    c.serial=f.time.completed;const uint64_t old_cycle=c.cycle;
    VkBuffer buffer=VK_NULL_HANDLE;uint64_t offset=~uint64_t(0);void *mapped=nullptr;
    const bool allocated=f.allocate(&buffer,&offset,&mapped);
    f.unchanged_capacity();
    require(allocated,"ring missed a completed nonadjacent chunk");
    require(f.time.waits.empty(),"ring waited despite a completed nonadjacent chunk");
    require(f.d.ring_current==available&&buffer==c.handle&&offset==0&&mapped==f.bytes[available].data(),
            "ring did not allocate from the completed chunk");
    require(c.cycle==old_cycle+1&&c.serial==f.recording.serial,"safe recycle lost its cycle or new GPU lifetime");
}
static void oldest_submitted() {
    Fixture f;constexpr uint32_t oldest=47;
    f.d.ring[1].serial=6;f.d.ring[5].serial=5;f.d.ring[oldest].serial=4;
    const uint64_t old_cycle=f.d.ring[oldest].cycle;
    VkBuffer buffer=VK_NULL_HANDLE;uint64_t offset=~uint64_t(0);void *mapped=nullptr;
    const bool allocated=f.allocate(&buffer,&offset,&mapped);
    f.unchanged_capacity();
    require(allocated,"ring could not reclaim the oldest submitted chunk");
    require(f.time.waits.size()==1&&f.time.waits[0]==4,"ring did not wait for the oldest submitted serial");
    require(f.d.ring_current==oldest&&buffer==f.d.ring[oldest].handle&&offset==0&&mapped==f.bytes[oldest].data(),
            "ring reused another chunk after waiting for the oldest submission");
    require(f.d.ring[oldest].cycle==old_cycle+1&&f.d.ring[oldest].serial==f.recording.serial,
            "waited recycle lost its cycle or new GPU lifetime");
}
int main() {
    const struct {const char *name;void (*run)();} cases[]={
        {"all-unsubmitted refuses without waiting",all_unsubmitted},
        {"completed nonadjacent chunk reused",completed_nonadjacent},
        {"oldest submitted chunk selected",oldest_submitted}};
    unsigned failed=0;
    for(const auto &c:cases){try{c.run();fprintf(stderr,"PASS %s\n",c.name);}
        catch(const std::exception &error){++failed;fprintf(stderr,"FAIL %s: %s\n",c.name,error.what());}}
    fprintf(stderr,"backend-3 ring metadata: %zu cases, %u failed; no GPU or heavyweight memory allocation\n",
            sizeof cases/sizeof *cases,failed);
    return failed?1:0;
}
