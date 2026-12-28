/* Vertex inputs fetched as integers and converted in the shader.
 *
 * The game gives some vertex attributes as unnormalised 8- and 16-bit integers read as floats (glVertexAttribPointer with
 * normalized = GL_FALSE): Vulkan's *_USCALED / *_SSCALED vertex formats. Those formats are optional for vertex buffers and the
 * Adreno 740 stock driver has none. The same bytes fetched with the *_UINT / *_SINT format of the same layout give the same
 * integers; converting them to float in the shader (OpConvertUToF / OpConvertSToF, exact for 8- and 16-bit values) gives
 * exactly what the SCALED format gives, including the components the format does not have (0, 0, 1).
 *
 * spirv_vertex_inputs_to_int rewrites a vertex module for that: each float input variable at a location of unsigned_mask /
 * signed_mask becomes an unsigned / signed 32-bit integer variable of the same component count, and every load from it (or
 * from a component of it) is followed by the conversion to the float type the shader expected. Any other use of such a
 * variable is refused (false, reason in log). */
#ifndef FGO_VK_SPIRV_INPUTS_H
#define FGO_VK_SPIRV_INPUTS_H
#include <cstdint>
#include <string>
#include <vector>

namespace fgovk {
bool spirv_vertex_inputs_to_int(const std::vector<uint32_t> &in, uint32_t unsigned_mask, uint32_t signed_mask, std::vector<uint32_t> &out,
                                std::string &log);
}
#endif
