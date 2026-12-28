/* The device's memory: C++ against Rust. Compiled twice: as it is (Rust, through vk_backend_rust.cpp), and with
 * -Dfgovk=fgovk_cxx -DREFERENCE beside vk_memory.cpp. Random allocations and releases over a driver that writes down
 * every call and refuses some: the two logs must be the same text. Also checked: no two live parts overlap. Needs no GPU. */
#include "vk_internal.h"
#include <cstdarg>
#include <set>
using namespace fgovk;
#ifdef REFERENCE
#define RUN memory_run_cxx
#else
#define RUN memory_run_rust
#endif
struct Found { uint64_t allocations, refused, blocks, overlaps, unmapped; };
static std::string text; static uint64_t rng, handles; static int refuse; static Found *found; static std::set<uint64_t> live;
static void put(const char *f, ...) { char b[300]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); text += b; }
static uint32_t rnd() { rng = rng * 6364136223846793005ull + 1442695040888963407ull; return (uint32_t)(rng >> 33); }
static uint32_t below(uint32_t n) { return rnd() % n; }
static VKAPI_ATTR VkResult VKAPI_CALL allocate(VkDevice d, const VkMemoryAllocateInfo *i, const VkAllocationCallbacks *, VkDeviceMemory *out) {
    auto *f = (const VkMemoryAllocateFlagsInfo *)i->pNext;
    put("allocate %llx %llu type %u flags %u\n", (unsigned long long)(uintptr_t)d, (unsigned long long)i->allocationSize, i->memoryTypeIndex, f ? f->flags | (uint32_t)f->sType << 4 : 0);
    if (refuse && !below((uint32_t)refuse)) { ++found->refused; put("refused\n"); return VK_ERROR_OUT_OF_DEVICE_MEMORY; }
    ++found->blocks; const uint64_t h = ++handles; live.insert(h); *out = (VkDeviceMemory)(uintptr_t)h; return VK_SUCCESS; }
static VKAPI_ATTR VkResult VKAPI_CALL map(VkDevice, VkDeviceMemory m, VkDeviceSize o, VkDeviceSize s, VkMemoryMapFlags, void **out) {
    put("map %llu %llu %llx\n", (unsigned long long)(uintptr_t)m, (unsigned long long)o, (unsigned long long)s);
    if (refuse && !below((uint32_t)refuse)) { ++found->unmapped; put("refused\n"); return VK_ERROR_MEMORY_MAP_FAILED; }
    *out = (void *)((uintptr_t)m << 32); return VK_SUCCESS; } /* never read */
static VKAPI_ATTR void VKAPI_CALL unmap(VkDevice, VkDeviceMemory m) { put("unmap %llu\n", (unsigned long long)(uintptr_t)m); }
static VKAPI_ATTR void VKAPI_CALL release(VkDevice, VkDeviceMemory m, const VkAllocationCallbacks *) { put("free %llu%s\n", (unsigned long long)(uintptr_t)m, live.erase((uint64_t)(uintptr_t)m) ? "" : " which is not there"); }
std::string RUN(uint64_t seed, Found *f) {
    text.clear(); rng = seed; handles = 0; found = f; live.clear(); refuse = seed % 3 == 0 ? 6 : 0;
    Device d; d.device = (VkDevice)(uintptr_t)0x77; d.fn.AllocateMemory = allocate; d.fn.MapMemory = map; d.fn.UnmapMemory = unmap; d.fn.FreeMemory = release;
    d.memory.memoryTypeCount = 1 + below(12); for (uint32_t i = 0; i < d.memory.memoryTypeCount; ++i) d.memory.memoryTypes[i].propertyFlags = below(32);
    d.props.limits.bufferImageGranularity = 1u << below(14);
    std::vector<Allocation> kept;
    for (int n = 0; n < 3000; ++n) {
        if (kept.empty() || below(100) < (n / 500 % 2 ? 35u : 65u)) {
            VkMemoryRequirements r; r.memoryTypeBits = below(3) ? ~0u : rnd() ^ rnd() << 16; r.alignment = below(9) ? 1ull << below(17) : 0;
            r.size = below(60) == 0 ? (32ull << 20) + below(3) : below(20) == 0 ? 1 + below(90u << 20) : below(3) ? 1 + below(5u << 20) : 1 + below(3000);
            const VkMemoryPropertyFlags required = below(2) ? 0 : 1u << below(4), preferred = below(3) ? 1u << below(5) | 1u << below(5) : 0;
            const int type = vk_memory_type(&d, r.memoryTypeBits, required, preferred); const uint32_t pool = below(2); const bool address = below(4) == 0;
            Allocation a; const bool ok = vk_allocate(&d, pool, r, type, &a, address);
            put("%d type %d pool %u address %d: %d memory %llu at %llu size %llu mapped %llx address %d\n", n, type, pool, address, ok, (unsigned long long)(uintptr_t)a.memory, (unsigned long long)a.offset,
                (unsigned long long)a.size, (unsigned long long)(uintptr_t)a.mapped, vk_memory_has_address(&d, a));
            if (ok) { ++f->allocations; if (r.alignment && a.offset % r.alignment) ++f->overlaps;
                for (auto &k : kept) if (k.memory == a.memory && k.offset < a.offset + a.size && a.offset < k.offset + k.size) ++f->overlaps;
                kept.push_back(a); }
        } else { const size_t k = below((uint32_t)kept.size()); vk_free(&d, kept[k]); if (kept[k].block || kept[k].memory) put("still there\n"); vk_free(&d, kept[k]); kept[k] = kept.back(); kept.pop_back(); }
        put("%llu bytes, %llu allocations, %llu most\n", (unsigned long long)d.allocated_bytes, (unsigned long long)d.allocation_count, (unsigned long long)d.allocated_high_water);
    }
    if (seed % 2) for (auto &k : kept) vk_free(&d, k);
    put("in use at the end: %llu\n", (unsigned long long)vk_memory_release(&d)); put("%zu blocks left\n", live.size()); return text; }
/* nanoseconds of a small allocation and its release beside 2000 live ones */
#ifdef REFERENCE
#define TIME memory_time_cxx
#else
#define TIME memory_time_rust
#endif
double TIME() {
    text.clear(); rng = 5; handles = 0; Found f{}; found = &f; live.clear(); refuse = 0; Device d; d.fn.AllocateMemory = allocate; d.fn.MapMemory = map; d.fn.UnmapMemory = unmap; d.fn.FreeMemory = release;
    d.memory.memoryTypeCount = 1; d.memory.memoryTypes[0].propertyFlags = 2; std::vector<Allocation> kept(2000); auto need = [] { return VkMemoryRequirements{1 + below(1u << 20), 256, 1}; };
    for (auto &a : kept) vk_allocate(&d, 1, need(), 0, &a, false);
    const int times = 300000; const uint64_t a = fgo_host_ticks();
    for (int n = 0; n < times; ++n) { auto &k = kept[below(2000)]; vk_free(&d, k); vk_allocate(&d, 1, need(), 0, &k, false); }
    const double t = fgo_host_seconds(a, fgo_host_ticks()) * 1e9 / times; vk_memory_release(&d); return t; }
#ifndef REFERENCE
double memory_time_cxx();
std::string memory_run_cxx(uint64_t seed, Found *f);
int main(int argc, char **) {
    if (argc > 1) { for (int n = 0; n < 5; ++n) { const double a = memory_time_cxx(), b = memory_time_rust(); printf("allocation and release: C++ %.0f ns, Rust %.0f ns\n", a, b); } return 0; }
    Found a{}, b{}; int differences = 0; const uint64_t seeds = 150; size_t bytes = 0;
    for (uint64_t s = 1; s <= seeds; ++s) { const std::string x = memory_run_cxx(s, &a), y = memory_run_rust(s, &b); bytes += x.size();
        if (x != y) { ++differences; size_t k = 0; while (k < x.size() && k < y.size() && x[k] == y[k]) ++k; k = k > 200 ? k - 200 : 0;
            if (differences < 4) printf("DIFFERENT, seed %llu\n--- C++\n%s\n--- Rust\n%s\n", (unsigned long long)s, x.substr(k, 500).c_str(), y.substr(k, 500).c_str()); }
        if (x.find("\n0 blocks left") == std::string::npos) { ++differences; puts("a block was not given back"); } }
    printf("%llu allocations, %llu blocks, %llu refused, %llu not mapped, %llu overlaps, %zu bytes of log\n", (unsigned long long)b.allocations, (unsigned long long)b.blocks, (unsigned long long)b.refused,
           (unsigned long long)b.unmapped, (unsigned long long)(a.overlaps + b.overlaps), bytes);
    if (b.allocations < 100000 || b.blocks < 3000 || b.refused < 200 || b.unmapped < 100 || a.overlaps + b.overlaps) { puts("not tried enough, or overlaps"); ++differences; }
    printf("%s: %d differences\n", differences ? "FAIL" : "PASS", differences); return differences != 0; }
#endif
