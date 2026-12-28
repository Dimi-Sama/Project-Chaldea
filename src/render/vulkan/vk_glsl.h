/* GLSL translation for the Vulkan renderer.
 *
 * The translated image compiles OpenGL 4.5 GLSL written for the NVIDIA driver: bindless texture handles
 * (`sampler2D(uint64_t)`), C-style GPU pointers (GL_NV_shader_buffer_load: `float *p`, pointer arithmetic, `packPtr`),
 * default-block uniforms with explicit locations, gl_DrawIDARB and gl_ClipDistance under glEnable control. This module
 * turns such a stage into Vulkan SPIR-V with standard, vendor-neutral constructs only:
 *
 *   texture handles  -> one bindless descriptor array per sampler type (set 1, binding 0), indexed by the handle's low word
 *   GPU pointers     -> uint64_t byte addresses dereferenced through GL_EXT_buffer_reference (buffer device address)
 *   default uniforms -> a per-stage uniform block (set 0, binding 16 + stage), laid out by glslang, reflected from SPIR-V
 *   uniform blocks   -> set 0, binding = GL binding;  storage blocks -> set 3, binding = GL binding
 *   texture units    -> set 2, binding = unit;  image units -> set 2, binding 64 + unit
 *   gl_DrawIDARB     -> push constant (multi-draws are issued one draw at a time)
 *   gl_ClipDistance  -> written only when the pipeline's specialization constant enables that plane (GL_CLIP_DISTANCEi)
 *
 * Nothing is simplified: a construct the translator does not understand is a compile failure with a reason, which the
 * executor reports to the guest as a failed compile (COMPILE_STATUS false, the log in the info log).
 */
#ifndef FGO_VK_GLSL_H
#define FGO_VK_GLSL_H
#include <stdint.h>
#include <map>
#include <string>
#include <vector>
namespace fgovk {
enum Stage { ST_VERTEX=0, ST_TESS_CONTROL, ST_TESS_EVAL, ST_GEOMETRY, ST_FRAGMENT, ST_COMPUTE, ST_COUNT };
enum { SET_UBO=0, SET_BINDLESS=1, SET_UNITS=2, SET_SSBO=3, SET_COUNT=4 };
enum { DEFAULT_BLOCK_BINDING=16 /* + stage */, IMAGE_UNIT_BASE=64, MAX_UBO_BINDINGS=16, MAX_UNITS=64 };
enum { SPEC_CLIP_MASK=0 /* constant_id */ };
/* Push constant block shared by every stage: draw_id replaces gl_DrawIDARB. */
struct PushConstants { int32_t draw_id; int32_t pad[3]; };
enum BaseType { BT_FLOAT=0, BT_INT, BT_UINT, BT_BOOL, BT_DOUBLE, BT_INT64, BT_UINT64, BT_OTHER };
struct UniformInfo {
    std::string name;            /* GL name, without "[0]" */
    uint32_t offset=0, base=BT_FLOAT, components=1, columns=1;
    uint32_t array=0;            /* 0: not an array */
    uint32_t array_stride=0, matrix_stride=0;
    int explicit_location=-1;    /* layout(location=N) in the source */
};
struct InterfaceVar { std::string name; uint32_t location=0; size_t location_word=0; bool has_location=false;
                      uint32_t base=BT_FLOAT, components=4, locations=1; /* vertex inputs: scalar type, vector size, locations used */ };
/* Descriptor kinds, independent of Vulkan headers. */
enum DescKind { DK_UBO=0, DK_SSBO, DK_SAMPLED, DK_TEXEL_BUFFER, DK_STORAGE_IMAGE, DK_STORAGE_TEXEL_BUFFER, DK_BINDLESS };
struct DescriptorInfo { uint32_t set=0, binding=0, kind=DK_UBO, count=1; std::string name;
                        uint32_t size=0;               /* blocks: declared size in bytes (0: runtime-sized) */
                        uint32_t dim=1; bool arrayed=false, shadow=false, multisampled=false; uint32_t base=BT_FLOAT; /* images (SPIR-V Dim) */ };
struct StageModule {
    Stage stage=ST_VERTEX; bool ok=false; std::string log;
    std::string vulkan_source;           /* the translated text (diagnostics) */
    std::vector<uint32_t> spirv;
    std::vector<DescriptorInfo> descriptors;
    uint32_t default_block_size=0; std::vector<UniformInfo> uniforms;
    std::vector<InterfaceVar> inputs, outputs;
    bool uses_draw_id=false, writes_clip_distance=false, uses_pointers=false, uses_bindless=false;
    uint32_t fragment_outputs=0;          /* bit mask of written color locations */
    uint32_t local_size[3]={1,1,1};
    std::vector<std::string> bindless_types; /* e.g. "2D", "Cube" */
    std::vector<std::pair<std::string,int>> explicit_locations; /* default-block uniforms declared with layout(location) */
    uint32_t shader_opt=0;                /* FGO_SHADER_OPT rewrites this stage took (vk_glsl_opt.inc, SHADER_OPT_*) */
    /* glsl_lower_int64: the module had 64-bit integers, now pairs of 32-bit words (vk_spirv_int64.h); the default-block
       members that were 64-bit integers (struct id, member) -> signed, so reflection reports them as such */
    bool int64_lowered=false; std::map<std::pair<uint32_t,uint32_t>,bool> int64_members;
};
/* One-time process initialisation of the compiler (thread safe, idempotent). */
void glsl_init();
/* Translation cache directory (created when missing; empty = no cache). Entries are private derived data of the guest's
   shaders: they belong in ignored build output, never in the repository. Validation runs bypass the cache. */
void glsl_set_cache_dir(const std::string &dir);
void glsl_cache_stats(uint64_t *hits, uint64_t *misses);
/* Devices without VK_EXT_shader_atomic_float: float atomicAdd through a pointer is translated to a compare-and-swap loop.
   Set before compiling; part of the cache key. */
extern bool glsl_emulate_float_atomics;
/* Devices without shaderInt64 (the stock Adreno 740 driver): every module's 64-bit integers are lowered to pairs of 32-bit
   words after compilation (vk_spirv_int64.h), on fresh compiles and cache loads alike, so the translation cache holds the
   same modules in both modes. Set before compiling (vk_backend.cpp, from the device's features; FGO_GLSL_NO_INT64=1
   forces it on any device for comparison). */
extern bool glsl_lower_int64;
/* Bindless handles read only from uniforms get no nonuniformEXT (vk_glsl.cpp, uniform_handles): 1 on, 0 off, -1 (default)
   from FGO_GLSL_UNIFORM_HANDLES at the first translation. Part of the cache key. */
extern int glsl_uniform_handles;
/* FGO_SHADER_OPT (experimental, default off; vk_glsl_opt.inc): stage-interface rewrites of the game's lit stage shaders.
   glsl_shader_opt: the allowed rewrites (-1 until read from the environment at the first translation); part of the cache key.
   A program uses the SHADER_OPT_INTERFACE rewrites only when its vertex and fragment stages both took the same ones. */
enum { SHADER_OPT_TANGENT_FRAME=1, SHADER_OPT_SHADOW_POSITION=2, SHADER_OPT_ATTR_SELECT=4, SHADER_OPT_VERIFY=16, SHADER_OPT_TEXCOORD=32,
       SHADER_OPT_INTERFACE=SHADER_OPT_TANGENT_FRAME|SHADER_OPT_SHADOW_POSITION|SHADER_OPT_VERIFY|SHADER_OPT_TEXCOORD };
extern int glsl_shader_opt;
uint32_t glsl_shader_opt_mask();
/* glsl_compile with an explicit set of allowed rewrites (program_link's fallback, tests) */
bool glsl_compile_opt(Stage stage,const std::string &gl_source,StageModule &out,uint32_t allowed);
/* An owned Vulkan GLSL compute shader, compiled as written (the presentation scaler). */
bool glsl_compile_vulkan_compute(const std::string &src, std::vector<uint32_t> &spirv, std::string &log);
/* An owned Vulkan GLSL vertex or fragment shader, compiled as written (the in-game overlay). */
bool glsl_compile_vulkan_graphics(bool fragment, const std::string &src, std::vector<uint32_t> &spirv, std::string &log);
/* Run the SPIR-V validator (SPIRV-Tools, Vulkan 1.2 rules) on every module; its findings fail the compile. */
extern bool glsl_validation;
/* Translate and compile one stage. gl_sources: the guest's strings, concatenated. */
bool glsl_compile(Stage stage, const std::string &gl_source, StageModule &out);
/* Link-time interface matching (GL matches by name, Vulkan by location): each consumer input takes the location of the
   producer output with the same name; consumer inputs without a producer get locations above every producer output.
   Patches the consumer's SPIR-V in place. Returns false with a log when the stages cannot be matched. */
bool glsl_link(std::vector<StageModule*> &stages, std::string &log);
/* Translation only (no compile), for tests. */
bool glsl_translate(Stage stage, const std::string &gl_source, std::string &vulkan_source, std::string &log, StageModule *flags);
}
#endif
