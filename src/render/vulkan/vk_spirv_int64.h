/* 64-bit integers without shaderInt64.
 *
 * The game's shaders hold bindless texture handles and GPU addresses as 64-bit integers, and a few of them do 64-bit integer
 * arithmetic (pointer offsets, the rain splash emitter's packed position word). A device without
 * VkPhysicalDeviceFeatures::shaderInt64 (the stock Adreno 740 driver) cannot run a module that declares the Int64 capability.
 * spirv_lower_int64 rewrites such a module, after glslang produced it and before reflection, so that every 64-bit integer is a
 * pair of 32-bit words (uvec2: x = bits 0..31, y = bits 32..63, the same eight bytes in memory at the same offsets and
 * strides) and every operation on it is the exact 32-bit sequence:
 *   add / sub / negate      with carry and borrow;
 *   mul                     low 64 bits of the product (UMulExtended of the low words plus the two cross products);
 *   shifts                  any count (taken modulo 64), logical and arithmetic;
 *   and / or / xor / not    component-wise;
 *   == != < <= > >=         signed and unsigned (high words compared first, low words unsigned);
 *   conversions             32 <-> 64 (zero / sign extension, truncation), to 32-bit float correctly rounded (a sticky bit
 *                           keeps round-to-nearest-even exact), bitcasts to and from uvec2 / ivec2 and to and from physical
 *                           storage buffer pointers (GL_EXT_buffer_reference_uvec2's form);
 *   loads, stores, copies, composites, select, phi, calls: unchanged apart from the type.
 * Anything else that touches a 64-bit integer (division, 64-bit atomics, subgroup operations, extended instructions, 64-bit
 * vectors, 64-bit array sizes or specialisation constants, conversions from float) is refused with the instruction named:
 * the stage then fails to compile instead of rendering something different. The Int64 capability is removed.
 *
 * Reflection sees uvec2 where the source had a 64-bit integer: int64_members lists the (struct type, member) pairs that were
 * 64-bit integers or arrays of them, with their signedness, so uniform uploads keep their 64-bit meaning. */
#ifndef FGO_VK_SPIRV_INT64_H
#define FGO_VK_SPIRV_INT64_H
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace fgovk {
struct Int64Lowering {
    std::map<std::pair<uint32_t, uint32_t>, bool> int64_members; /* (struct id, member index) -> signed */
    unsigned lowered = 0;                                         /* instructions rewritten */
    std::map<uint32_t, unsigned> opcodes;                         /* rewritten instructions per SPIR-V opcode (diagnostics) */
    bool changed = false;                                         /* the module had 64-bit integers */
};
/* true on success (also when there was nothing to do); false and a reason in log when an operation cannot be lowered exactly */
bool spirv_lower_int64(std::vector<uint32_t> &spirv, Int64Lowering &info, std::string &log);
/* Optional rewrite (FGO_GLSL_SPLIT_COMPOSITE_STORES=1): every plain OpStore of a struct or array through a
   PhysicalStorageBuffer pointer becomes one store per member (recursively, alignment from the member offsets), the same bytes.
   Written while bisecting the Adreno 740 refusal of the GPU particle reset shader; the cause turned out to be OpCopyLogical
   (below, measured with tests/vk_pipeline_probe.cpp), so it is off by default. */
bool spirv_split_buffer_composite_stores(std::vector<uint32_t> &spirv, unsigned &split, std::string &log);
/* Driver workaround (Adreno 740 stock driver 0676.76: a pipeline whose shader contains OpCopyLogical is refused with
   VK_ERROR_UNKNOWN; tests/vk_pipeline_probe.cpp bisection of the game's GPU particle reset shader): OpCopyLogical (SPIR-V 1.4,
   a struct or array copied between two layouts, e.g. a function struct stored into a buffer record) is rewritten as member
   extracts and a composite construct, recursively, which is how SPIR-V before 1.4 expresses the same copy. */
bool spirv_expand_copy_logical(std::vector<uint32_t> &spirv, unsigned &expanded, std::string &log);
/* true when the module declares no 64-bit integer type and no Int64 capability */
bool spirv_free_of_int64(const std::vector<uint32_t> &spirv);
}
#endif
