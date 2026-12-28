/* Guest command executor of the Vulkan renderer: the image's OpenGL 4.5 vocabulary (with the NVIDIA
 * bindless, unified-memory and multi-draw extensions it uses) executed by the device's Vulkan objects. Private to
 * src/render/vulkan. The object model mirrors the GL one the image drives: names are allocated here, buffers are the
 * portable device's resources (graphics.h), everything else is owned by this executor.
 *
 * Conventions: images keep the guest's row order (row 0 is the guest's bottom row) and are rendered with a positive
 * viewport, so guest window coordinates, gl_FragCoord, scissors and texture rows are the same numbers in Vulkan; the
 * frame is flipped once, at presentation. Every image lives in VK_IMAGE_LAYOUT_GENERAL; ordering between passes is
 * expressed with memory barriers (see sync_* in vk_gl_draw.cpp). */
#ifndef FGO_VK_GL_H
#define FGO_VK_GL_H
#include "vk_internal.h"
#include "vk_glsl.h"
#include <string.h>
#include <array>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace fgovk {
/* ---- GL enums used here */
enum : uint32_t {
    GL_TEXTURE_1D=0x0DE0,GL_TEXTURE_2D=0x0DE1,GL_TEXTURE_3D=0x806F,GL_TEXTURE_CUBE_MAP=0x8513,GL_TEXTURE_2D_ARRAY=0x8C1A,GL_TEXTURE_CUBE_MAP_ARRAY=0x9009,
    GL_TEXTURE_BUFFER=0x8C2A,GL_TEXTURE_2D_MULTISAMPLE=0x9100,GL_TEXTURE_RECTANGLE=0x84F5,GL_TEXTURE_1D_ARRAY=0x8C18,
    GL_TEXTURE0=0x84C0,
    GL_UNIFORM_BUFFER=0x8A11,GL_SHADER_STORAGE_BUFFER=0x90D2,GL_ARRAY_BUFFER=0x8892,GL_ELEMENT_ARRAY_BUFFER=0x8893,GL_DRAW_INDIRECT_BUFFER=0x8F3F,
    GL_VERTEX_ATTRIB_ARRAY_UNIFIED_NV=0x8F1E,GL_ELEMENT_ARRAY_UNIFIED_NV=0x8F1F,GL_VERTEX_ATTRIB_ARRAY_ADDRESS_NV=0x8F20,GL_ELEMENT_ARRAY_ADDRESS_NV=0x8F29,
    GL_UNIFORM_BUFFER_UNIFIED_NV=0x936E,GL_UNIFORM_BUFFER_ADDRESS_NV=0x936F,GL_DRAW_INDIRECT_UNIFIED_NV=0x8F40,
    GL_FRAMEBUFFER=0x8D40,GL_READ_FRAMEBUFFER=0x8CA8,GL_DRAW_FRAMEBUFFER=0x8CA9,GL_COLOR_ATTACHMENT0=0x8CE0,GL_DEPTH_ATTACHMENT=0x8D00,GL_STENCIL_ATTACHMENT=0x8D20,
    GL_DEPTH_STENCIL_ATTACHMENT=0x821A,GL_FRAMEBUFFER_COMPLETE=0x8CD5,GL_NONE=0,GL_BACK=0x0405,GL_FRONT=0x0404,GL_FRONT_AND_BACK=0x0408,
    GL_COLOR=0x1800,GL_DEPTH=0x1801,GL_STENCIL=0x1802,GL_DEPTH_STENCIL=0x84F9,
    GL_COLOR_BUFFER_BIT=0x4000,GL_DEPTH_BUFFER_BIT=0x0100,GL_STENCIL_BUFFER_BIT=0x0400,
    GL_VERTEX_SHADER=0x8B31,GL_FRAGMENT_SHADER=0x8B30,GL_GEOMETRY_SHADER=0x8DD9,GL_TESS_CONTROL_SHADER=0x8E88,GL_TESS_EVALUATION_SHADER=0x8E87,GL_COMPUTE_SHADER=0x91B9,
    GL_COMPILE_STATUS=0x8B81,GL_LINK_STATUS=0x8B82,GL_VALIDATE_STATUS=0x8B83,GL_INFO_LOG_LENGTH=0x8B84,GL_SHADER_TYPE=0x8B4F,GL_DELETE_STATUS=0x8B80,
    GL_ATTACHED_SHADERS=0x8B85,GL_ACTIVE_UNIFORMS=0x8B86,GL_SHADER_SOURCE_LENGTH=0x8B88,
    GL_TIMESTAMP=0x8E28,GL_SAMPLES_PASSED=0x8914,GL_ANY_SAMPLES_PASSED=0x8C2F,GL_ANY_SAMPLES_PASSED_CONSERVATIVE=0x8D6A,GL_TIME_ELAPSED=0x88BF,
    GL_QUERY_RESULT=0x8866,GL_QUERY_RESULT_AVAILABLE=0x8867,GL_QUERY_RESULT_NO_WAIT=0x9194,
    GL_SYNC_GPU_COMMANDS_COMPLETE=0x9117,GL_ALREADY_SIGNALED=0x911A,GL_TIMEOUT_EXPIRED=0x911B,GL_CONDITION_SATISFIED=0x911C,GL_WAIT_FAILED=0x911D,GL_SYNC_FLUSH_COMMANDS_BIT=1,
    GL_POINTS=0,GL_LINES=1,GL_LINE_LOOP=2,GL_LINE_STRIP=3,GL_TRIANGLES=4,GL_TRIANGLE_STRIP=5,GL_TRIANGLE_FAN=6,GL_LINES_ADJACENCY=0xA,GL_LINE_STRIP_ADJACENCY=0xB,
    GL_TRIANGLES_ADJACENCY=0xC,GL_TRIANGLE_STRIP_ADJACENCY=0xD,GL_PATCHES=0xE,
    GL_UNSIGNED_BYTE=0x1401,GL_BYTE=0x1400,GL_UNSIGNED_SHORT=0x1403,GL_SHORT=0x1402,GL_UNSIGNED_INT=0x1405,GL_INT=0x1404,GL_FLOAT=0x1406,GL_HALF_FLOAT=0x140B,
    GL_DOUBLE=0x140A,GL_INT_2_10_10_10_REV=0x8D9F,GL_UNSIGNED_INT_2_10_10_10_REV=0x8368,GL_UNSIGNED_INT_10F_11F_11F_REV=0x8C3B,GL_UNSIGNED_SHORT_4_4_4_4_REV=0x8365,
    GL_UNSIGNED_SHORT_4_4_4_4=0x8033,GL_UNSIGNED_INT_8_8_8_8_REV=0x8367,GL_UNSIGNED_INT_24_8=0x84FA,GL_FLOAT_32_UNSIGNED_INT_24_8_REV=0x8DAD,
    GL_RED=0x1903,GL_RG=0x8227,GL_RGB=0x1907,GL_RGBA=0x1908,GL_BGRA=0x80E1,GL_BGR=0x80E0,GL_RED_INTEGER=0x8D94,GL_RG_INTEGER=0x8228,GL_RGBA_INTEGER=0x8D99,
    GL_DEPTH_COMPONENT=0x1902,GL_STENCIL_INDEX=0x1901,GL_ALPHA=0x1906,
    GL_UNPACK_ALIGNMENT=0x0CF5,GL_UNPACK_ROW_LENGTH=0x0CF2,GL_UNPACK_SKIP_ROWS=0x0CF3,GL_UNPACK_SKIP_PIXELS=0x0CF4,GL_UNPACK_IMAGE_HEIGHT=0x806E,GL_PACK_ALIGNMENT=0x0D05,
    GL_TEXTURE_MIN_FILTER=0x2801,GL_TEXTURE_MAG_FILTER=0x2800,GL_TEXTURE_WRAP_S=0x2802,GL_TEXTURE_WRAP_T=0x2803,GL_TEXTURE_WRAP_R=0x8072,
    GL_TEXTURE_MIN_LOD=0x813A,GL_TEXTURE_MAX_LOD=0x813B,GL_TEXTURE_BASE_LEVEL=0x813C,GL_TEXTURE_MAX_LEVEL=0x813D,GL_TEXTURE_LOD_BIAS=0x8501,
    GL_TEXTURE_COMPARE_MODE=0x884C,GL_TEXTURE_COMPARE_FUNC=0x884D,GL_COMPARE_REF_TO_TEXTURE=0x884E,GL_TEXTURE_MAX_ANISOTROPY=0x84FE,GL_TEXTURE_BORDER_COLOR=0x1004,
    GL_TEXTURE_SWIZZLE_R=0x8E42,GL_TEXTURE_SWIZZLE_G=0x8E43,GL_TEXTURE_SWIZZLE_B=0x8E44,GL_TEXTURE_SWIZZLE_A=0x8E45,GL_DEPTH_STENCIL_TEXTURE_MODE=0x90EA,
    GL_NEAREST=0x2600,GL_LINEAR=0x2601,GL_NEAREST_MIPMAP_NEAREST=0x2700,GL_LINEAR_MIPMAP_NEAREST=0x2701,GL_NEAREST_MIPMAP_LINEAR=0x2702,GL_LINEAR_MIPMAP_LINEAR=0x2703,
    GL_REPEAT=0x2901,GL_CLAMP_TO_EDGE=0x812F,GL_CLAMP_TO_BORDER=0x812D,GL_MIRRORED_REPEAT=0x8370,GL_MIRROR_CLAMP_TO_EDGE=0x8743,
    GL_NEVER=0x0200,GL_LESS=0x0201,GL_EQUAL=0x0202,GL_LEQUAL=0x0203,GL_GREATER=0x0204,GL_NOTEQUAL=0x0205,GL_GEQUAL=0x0206,GL_ALWAYS=0x0207,
    GL_KEEP=0x1E00,GL_REPLACE=0x1E01,GL_INCR=0x1E02,GL_DECR=0x1E03,GL_INVERT=0x150A,GL_INCR_WRAP=0x8507,GL_DECR_WRAP=0x8508,GL_ZERO=0,GL_ONE=1,
    GL_SRC_COLOR=0x0300,GL_ONE_MINUS_SRC_COLOR=0x0301,GL_SRC_ALPHA=0x0302,GL_ONE_MINUS_SRC_ALPHA=0x0303,GL_DST_ALPHA=0x0304,GL_ONE_MINUS_DST_ALPHA=0x0305,
    GL_DST_COLOR=0x0306,GL_ONE_MINUS_DST_COLOR=0x0307,GL_SRC_ALPHA_SATURATE=0x0308,GL_CONSTANT_COLOR=0x8001,GL_ONE_MINUS_CONSTANT_COLOR=0x8002,
    GL_CONSTANT_ALPHA=0x8003,GL_ONE_MINUS_CONSTANT_ALPHA=0x8004,GL_SRC1_COLOR=0x88F9,GL_ONE_MINUS_SRC1_COLOR=0x88FA,GL_SRC1_ALPHA=0x8589,GL_ONE_MINUS_SRC1_ALPHA=0x88FB,
    GL_FUNC_ADD=0x8006,GL_FUNC_SUBTRACT=0x800A,GL_FUNC_REVERSE_SUBTRACT=0x800B,GL_MIN=0x8007,GL_MAX=0x8008,
    GL_CW=0x0900,GL_CCW=0x0901,GL_POINT=0x1B00,GL_LINE=0x1B01,GL_FILL=0x1B02,
    GL_LOWER_LEFT=0x8CA1,GL_UPPER_LEFT=0x8CA2,GL_NEGATIVE_ONE_TO_ONE=0x935E,GL_ZERO_TO_ONE=0x935F,
    GL_BLEND=0x0BE2,GL_DEPTH_TEST=0x0B71,GL_CULL_FACE=0x0B44,GL_SCISSOR_TEST=0x0C11,GL_STENCIL_TEST=0x0B90,GL_DITHER=0x0BD0,GL_MULTISAMPLE=0x809D,
    GL_SAMPLE_ALPHA_TO_COVERAGE=0x809E,GL_TEXTURE_CUBE_MAP_SEAMLESS=0x884F,GL_RASTERIZER_DISCARD=0x8C89,GL_PRIMITIVE_RESTART_FIXED_INDEX=0x8D69,
    GL_PRIMITIVE_RESTART=0x8F9D,GL_CLIP_DISTANCE0=0x3000,GL_DEPTH_CLAMP=0x864F,GL_POLYGON_OFFSET_FILL=0x8037,GL_PROGRAM_POINT_SIZE=0x8642,GL_FRAMEBUFFER_SRGB=0x8DB9,
    GL_LINE_SMOOTH=0x0B20,GL_POLYGON_SMOOTH=0x0B41,GL_SAMPLE_SHADING=0x8C36,GL_DEPTH_BOUNDS_TEST_EXT=0x8890,GL_DEBUG_OUTPUT=0x92E0,GL_DEBUG_OUTPUT_SYNCHRONOUS=0x8242,
    GL_READ_ONLY=0x88B8,GL_WRITE_ONLY=0x88B9,GL_READ_WRITE=0x88BA,
    GL_NO_ERROR=0,GL_INVALID_ENUM=0x0500,GL_INVALID_VALUE=0x0501,GL_INVALID_OPERATION=0x0502,GL_OUT_OF_MEMORY=0x0505,
    GL_VERSION=0x1F02,GL_VENDOR=0x1F00,GL_RENDERER=0x1F01,GL_EXTENSIONS=0x1F03,GL_SHADING_LANGUAGE_VERSION=0x8B8C
};

struct SamplerState {
    uint32_t min_filter=GL_NEAREST_MIPMAP_LINEAR,mag_filter=GL_LINEAR,wrap_s=GL_REPEAT,wrap_t=GL_REPEAT,wrap_r=GL_REPEAT;
    float min_lod=-1000.0f,max_lod=1000.0f,lod_bias=0.0f,max_aniso=1.0f;float border[4]={0,0,0,0};
    uint32_t compare_mode=GL_NONE,compare_func=GL_LEQUAL;
    bool operator==(const SamplerState &o)const{return !memcmp(this,&o,sizeof *this);}
};

/* What the executor sees of a texture; vk_gl_objects.cpp or src/runtime-rs/src/vulkan/objects.rs owns it, with its views. */
struct Texture {
    uint32_t name=0,target=0;bool allocated=false;
    VkImage image=VK_NULL_HANDLE;Allocation mem;VkFormat format=VK_FORMAT_UNDEFINED;uint32_t internal=0;
    uint32_t width=0,height=0,depth=1,layers=1,levels=1;VkImageAspectFlags aspect=0;bool depth_format=false,stencil_format=false,compressed=false,rgba4=false;
    VkImageView view=VK_NULL_HANDLE;VkImageViewType view_type=VK_IMAGE_VIEW_TYPE_2D;
    uint32_t view_min_level=0,view_min_layer=0; /* of a texture view, in its parent's image */
    uint32_t buffer=0;uint64_t buffer_offset=0,buffer_size=0;VkBufferView buffer_view=VK_NULL_HANDLE;uint64_t buffer_generation=0; /* texture buffer */
    SamplerState params;uint32_t base_level=0,max_level=1000;uint32_t swizzle[4]={0x1903,0x1904,0x1905,0x1906};uint32_t ds_mode=0x1902;
    uint64_t generation=0;
    Texture *root=nullptr; /* glTextureView: the texture whose image this one shows; it lives as long as its views do */
};
/* The objects' own state, and what of it the executor reads. */
struct ObjectState {
    void *objects=nullptr; /* the textures, samplers and handles: vk_gl_objects.cpp's or Rust's */
    /* Texture epoch: any change a set 2 descriptor depends on (storage, views, parameters, samplers, texel buffers,
       deletions) increments it, which retires every program's reusable set 2. */
    uint64_t tex_epoch=1;
    VkDescriptorSetLayout bindless_layout=VK_NULL_HANDLE,empty_layout=VK_NULL_HANDLE; VkDescriptorSet bindless_set=VK_NULL_HANDLE;
    /* default generic vertex attribute values (0,0,0,1): float, int, uint */
    VkBuffer defaults=VK_NULL_HANDLE,zero_buffer=VK_NULL_HANDLE; VkBufferView default_texel[3]={};
    Texture *fb0_color=nullptr,*fb0_depth=nullptr; uint32_t fb0_width=0,fb0_height=0; /* the default framebuffer */
};
struct TextureHandle { uint32_t texture=0,sampler=0; bool resident=false,live=false; };
struct Attachment { uint32_t texture=0,level=0;int32_t layer=-1; };
struct AttachmentRef { Texture *t=nullptr; uint32_t level=0; int32_t layer=-1; };

struct VertexAttrib { bool enabled=false,normalized=false,integer=false,longs=false;uint32_t size=4,type=GL_FLOAT,relative=0,binding=0; };
struct VertexBinding { uint32_t buffer=0;uint64_t offset=0;uint32_t stride=16,divisor=0;uint64_t address=0,length=0; };
struct IndexedBinding { uint32_t buffer=0;uint64_t offset=0,size=0; };
struct AddressRange { uint64_t address=0,length=0; };
struct BlendState { bool enable=false;uint32_t src_rgb=GL_ONE,dst_rgb=GL_ZERO,src_a=GL_ONE,dst_a=GL_ZERO,eq_rgb=GL_FUNC_ADD,eq_a=GL_FUNC_ADD;uint8_t mask=0xF; };
/* at most 16 bindings (15 = the default-attribute values): a fixed array, no allocation per draw */
struct BindingList { uint32_t v[16]; uint32_t n=0; void push_back(uint32_t x){if(n<16)v[n++]=x;} bool empty()const{return !n;} const uint32_t *begin()const{return v;} const uint32_t *end()const{return v+n;} };

/* Shaders and programs as the executor reads them: plain, what is behind belongs to vk_gl_program.cpp or to Rust
   (programs.rs), which has the same structures. */
template <typename T> struct Span { const T *data=nullptr;uint64_t count=0;const T *begin()const{return data;}const T *end()const{return data+count;}
    size_t size()const{return (size_t)count;}bool empty()const{return !count;}const T &operator[](size_t i)const{return data[i];} };
struct Shader { uint32_t name=0,type=0;Span<char> source,log;bool compiled=false; };
struct UniformDest { uint32_t stage,offset,base,components,columns,array_stride,matrix_stride; };
struct ProgramUnit { uint32_t binding,kind,dim;bool arrayed,shadow;uint32_t base,count; }; /* count: a sampler array spans units binding..binding+count-1 */
struct Program {
    uint32_t name=0;bool linked=false,validated=false,compute=false,uses_bindless=false,uses_draw_id=false,writes_clip=false;
    /* the temporal stage (vk_temporal.inc): role at link, source hash of that role's stage, a measured revision; fragment source hash */
    uint8_t temporal_role=0;bool temporal_known=false;
    uint32_t uniform_count=0,vertex_inputs=0; /* mask of vertex input locations */ VkShaderStageFlags push_stages=0;
    uint64_t generation=0,temporal_hash=0,fs_hash=0; /* generation: goes up with every link */
    Span<const Shader*> attached;Span<char> log;
    VkDescriptorSetLayout set_layout[SET_COUNT]={};VkPipelineLayout layout=VK_NULL_HANDLE;
    Span<uint32_t> ubo_bindings;            /* GL uniform-buffer indices used (set 0, dynamic) */
    Span<uint32_t> default_stages;          /* stages with a default block (set 0, binding 16+stage, dynamic) */
    Span<uint32_t> ssbo_bindings;           /* set 3, dynamic */
    Span<ProgramUnit> units;                /* set 2 */
    uint32_t ubo_size[MAX_UBO_BINDINGS]={}; /* declared block size per index */
    const uint8_t *block[ST_COUNT]={};uint32_t block_size[ST_COUNT]={};bool block_dirty[ST_COUNT]={}; /* the default blocks; dirty: not uploaded as they are */
    uint32_t input_base[32]={};uint8_t input_head[32]={},input_span[32]={}; /* the first location and the location count of the input variable at each location (arrays) */
    struct ProgramBlocks *draws=nullptr;    /* what the draws keep of it; there once it is linked */
};
static_assert(sizeof(Shader)==48&&sizeof(ProgramUnit)==24&&sizeof(Program)==528,"programs.rs has the same");
/* where a program's default blocks were last uploaded: the first part of what the draws keep of a program (vk_gl_draw.cpp, or Rust: draws.rs) */
struct ProgramBlocks { uint64_t default_offset[ST_COUNT]={};VkBuffer default_buffer[ST_COUNT]={};uint64_t default_cycle[ST_COUNT]={};uint32_t default_chunk[ST_COUNT]={}; };
/* the programs of an executor, and what C++ and Rust share of them */
struct ProgramState {
    void *programs=nullptr; VkPipelineCache pipeline_cache=VK_NULL_HANDLE; double compile_ms=0,pipeline_ms=0; uint64_t pipelines_created=0;
    /* a pipeline the driver refused (twice): its draws are skipped, counted, instead of stopping the stream */
    bool prep_driver_refused=false;
};
struct State {
    /* objects bound */
    uint32_t program=0,draw_fb=0,read_fb=0,vao=0,array_buffer=0,element_buffer=0,indirect_buffer=0;
    uint32_t active_unit=0;
    std::array<std::array<uint32_t,8>,MAX_UNITS> unit_tex{};std::array<uint32_t,MAX_UNITS> unit_sampler{};
    struct ImageUnit { uint32_t texture=0,level=0;bool layered=false;int32_t layer=0;uint32_t access=0,format=0; };
    std::array<ImageUnit,8> image_units{};
    std::array<IndexedBinding,MAX_UBO_BINDINGS> ubo{};std::array<AddressRange,MAX_UBO_BINDINGS> ubo_address{};
    std::array<IndexedBinding,16> ssbo{};
    std::array<VertexAttrib,16> attrib{};std::array<VertexBinding,16> binding{};
    bool attrib_unified=false,element_unified=false,ubo_unified=false;AddressRange element_address;
    /* fixed function */
    bool depth_test=false,depth_write=true,cull=false,scissor_test=false,stencil_test=false,restart_fixed=false,restart=false,discard=false,
         alpha_to_coverage=false,depth_clamp=false,polygon_offset=false,sample_shading=false,depth_bounds_test=false;
    uint32_t clip_mask=0;uint32_t depth_func=GL_LESS,cull_mode=GL_BACK,front_face=GL_CCW,polygon_mode=GL_FILL;
    BlendState blend[8];float blend_color[4]={0,0,0,0};
    struct StencilFace { uint32_t func=GL_ALWAYS,ref=0,mask=0xFFFFFFFFu,fail=GL_KEEP,zfail=GL_KEEP,zpass=GL_KEEP,write=0xFFFFFFFFu; } stencil[2];
    int32_t viewport[4]={0,0,0,0};int32_t scissor[4]={0,0,0,0};float depth_range[2]={0,1};float line_width=1.0f;
    uint32_t clip_origin=GL_LOWER_LEFT,clip_depth=GL_NEGATIVE_ONE_TO_ONE;
    float clear_color[4]={0,0,0,0};float clear_depth=1.0f;int32_t clear_stencil=0;
    uint32_t unpack_alignment=4,unpack_row_length=0,unpack_skip_rows=0,unpack_skip_pixels=0,unpack_image_height=0,pack_alignment=4;
    float depth_bounds[2]={0,1};
};

/* What the commands that only change state work on (vk_gl_state.cpp, or Rust); the first part of GLExec. */
struct CallState {
    const void *view=nullptr; /* what Rust sees of the executor, from state_open on */
    State s; Program *active_program=nullptr; uint32_t active_program_name=0,next_name=1,error=0;
};
struct GLExec;
typedef fgo_status (*Handler)(GLExec *,const fgo_stream_args *,uint64_t *);

enum { FRAME_TS_SLOTS=8 };

/* What the passes (vk_gl.cpp) and the draws (vk_gl_draw.cpp, or Rust: draws.rs) share. */
struct DrawState {
    void *draws=nullptr; /* the draws' own */
    VkCommandBuffer bound_cmd=VK_NULL_HANDLE; VkPipeline bound_pipeline=VK_NULL_HANDLE; VkPipelineLayout bound_layout=VK_NULL_HANDLE; VkDescriptorSet bound_sets[SET_COUNT]={};
    uint64_t draws_frame=0,descriptor_sets=0,uniform_uploads=0,uniform_bytes=0,misaligned_ubo_copies=0,neg_one_depth_draws=0,draws_skipped_refused=0; /* the last: prep_driver_refused */
    uint32_t render_width=0,render_height=0,render_layers=1,render_color_count=0; VkFormat render_colors[8]={},render_depth=VK_FORMAT_UNDEFINED,render_stencil=VK_FORMAT_UNDEFINED;
    bool rendering=false,prep_gl_error=false;
};
/* What the passes (vk_gl_pass.cpp, or Rust: passes.rs) share with vk_gl.cpp. */
struct PassState {
    void *passes=nullptr; /* the passes' own */
    const char *end_reason=nullptr; /* why the open pass is about to end */ uint32_t end_detail=0; /* with it: the glMemoryBarrier bits */
    uint32_t frame_pass=0,cur_pass=0; /* passes begun in this frame, and the open one's number */
    /* GPU frame span: a timestamp when a frame's first command buffer opens and one before its present, per frame slot of
       frame_ts_pool (FRAME_TS_SLOTS); read back once the frame completed. Includes GPU idle time inside the frame. */
    uint32_t frame_ts_slot=0; VkQueryPool frame_ts_pool=VK_NULL_HANDLE; uint64_t masked_clears=0; bool frame_ts_open=false;
};
struct BufRef { VkBuffer buffer=VK_NULL_HANDLE; uint64_t offset=0,size=0; Buffer *b=nullptr; }; /* the bytes from offset on: size of them */
/* what the diagnostics want of the next draws */
enum { WATCH_TEXT=1 /* what a draw reads, in words */, WATCH_DRAWS=2 /* draw_prepared */, WATCH_COUNTS=4 /* draw_counted, draw_done */, WATCH_TIMES=8 /* vk_draw_stage_ticks */, WATCH_MODES=16 /* the pass's mode, from bit 8 on */, WATCH_PASSES=32 /* pass_* */, WATCH_TEXTURES=64 /* texture_stored */ };
/* one draw of the GPU's; geometry: the rest is told, too */
struct Drawn { uint64_t vertices; bool geometry,indexed; uint32_t instances; uint64_t index_buffer,first,count; int64_t base_vertex; uint64_t vertex_hash; };
/* a pass that begins; key: what tells its attachments from another's */
struct PassBegin { const VkRenderingInfo *info; const AttachmentRef *colors; uint32_t count; AttachmentRef depth; const uint64_t *key; uint32_t key_words; };
enum PassStep : uint32_t { PASS_OPENING, PASS_OPENED /* these with the pass */, PASS_ENDING, PASS_ENDED /* end_reason tells why */, PASS_VISIBLE /* to everything after it */ };
enum PassCount : uint32_t { PASS_COPY, PASS_INVALIDATION };
struct WatchState {
    void *watch=nullptr; /* the diagnostics' own */
    uint64_t presents=0; const char *directory=""; /* capture_dir, for Rust */
    struct TemporalState *temporal=nullptr; /* the game's temporal reconstruction stage (vk_temporal.inc) */
};
struct FrameState {
    void *frame=nullptr; /* the frames' own (vk_gl_frame.cpp, or Rust: frame.rs) */
    float gpu_ms=-1; uint32_t swap_interval=1; /* the GPU's time for the last frame that is done, below 0: none is */
};
struct GLExec : CallState, ObjectState, ProgramState, DrawState, PassState, WatchState, FrameState {
    Device *d=nullptr; fgo_device *dev=nullptr; fgo_diagnostics log{};
    std::string capture_dir;
    /* stats and diagnostics */
    fgo_stream_stats stats{};
};
void gl_note(GLExec *e,const char *reason,const char *fmt,...);
fgo_status gl_fail(GLExec *e,const char *what);
void gl_noted(GLExec *,const char *reason,const char *text); /* gl_note, when the text is ready */
inline void tex_barrier_before_transfer(GLExec *e){vk_barrier(e->d,VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT|VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_2_TRANSFER_READ_BIT|VK_ACCESS_2_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_READ_BIT|VK_ACCESS_2_TRANSFER_WRITE_BIT);}
inline void tex_barrier_after_transfer(GLExec *e){vk_barrier(e->d,VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT|VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_2_TRANSFER_READ_BIT);}
/* commands (vk_gl_state.cpp, or Rust): the one of this name if it only changes state, else null */
Handler state_command(const char *name);
void state_open(GLExec *); /* after programs_init */
void state_close(GLExec *);
/* images (vk_gl_images.cpp, or Rust): formats, storage, uploads, views and samplers without their caches; vk_gl_objects.cpp is what calls most of them */
VkFormat vk_format_of(uint32_t internal,bool *depth,bool *stencil,bool *compressed,bool *rgba4);
bool integer_format(VkFormat);
fgo_status image_create(GLExec *,Texture *,uint32_t levels,uint32_t internal,uint32_t w,uint32_t h,uint32_t d);
fgo_status image_upload(GLExec *,Texture *,uint32_t level,int32_t x,int32_t y,int32_t z,uint32_t w,uint32_t h,uint32_t d,uint32_t format,uint32_t type,const void *pixels,uint64_t compressed_bytes,bool compressed);
VkImageViewType image_view_type(uint32_t target);
VkImageView image_view(GLExec *,Texture *,uint32_t level,uint32_t level_count,uint32_t layer,uint32_t layer_count,VkImageViewType type,VkImageAspectFlags aspect,VkFormat format); /* level and layer of the image */
VkImageView image_sampled_view(GLExec *,Texture *);
VkBufferView image_texels(GLExec *,Texture *,VkBuffer,uint64_t bytes);
VkSampler image_sampler(GLExec *,const SamplerState &,bool integer);
/* objects (vk_gl_objects.cpp, or Rust behind vk_gl_rust.cpp) */
bool obj_init(GLExec *);
void obj_shutdown(GLExec *); /* also after an obj_init that failed */
Texture *tex_get(GLExec *,uint32_t name);
Texture *tex_create(GLExec *,uint32_t name,uint32_t target);
bool tex_delete(GLExec *,uint32_t name); /* false: there is none */
fgo_status tex_storage(GLExec *,Texture *,uint32_t levels,uint32_t internal,uint32_t w,uint32_t h,uint32_t d);
fgo_status tex_show(GLExec *,uint32_t name,uint32_t target,uint32_t of,uint32_t internal,uint32_t level,uint32_t levels,uint32_t layer,uint32_t layers); /* glTextureView */
VkImageView tex_view(GLExec *,Texture *,uint32_t level,uint32_t level_count,uint32_t layer,uint32_t layer_count,VkImageViewType type,VkImageAspectFlags aspect,VkFormat format);
VkImageView tex_sampled_view(GLExec *,Texture *);
void tex_invalidate_view(GLExec *,Texture *); /* a parameter that shapes the view changed */
VkBufferView tex_texels(GLExec *,Texture *,VkBuffer,uint64_t bytes,uint64_t generation); /* of a texture buffer; replaces the last one */
void tex_drop_texels(GLExec *,Texture *);
Texture *dummy_texture(GLExec *,uint32_t dim,bool arrayed,bool shadow,uint32_t base);
void sampler_create(GLExec *,uint32_t name);
bool sampler_delete(GLExec *,uint32_t name);
SamplerState *sampler_get(GLExec *,uint32_t name);
VkSampler sampler_for(GLExec *,const SamplerState &,bool integer);
uint64_t handle_get(GLExec *,uint32_t texture,uint32_t sampler);
fgo_status handle_resident(GLExec *,uint64_t handle,bool resident);
bool handle_at(GLExec *,uint64_t handle,TextureHandle *); /* false: past the last one */
uint64_t handle_count(GLExec *);
/* programs (vk_gl_program.cpp, or Rust): the pointers are good until the shader or program is deleted; a program keeps its shaders */
void programs_init(GLExec *);
void programs_shutdown(GLExec *); /* what the GPU may still use goes with the next vk_drain_deferred */
Shader *shader_get(GLExec *,uint32_t name);
Shader *shader_create(GLExec *,uint32_t name,uint32_t type);
void shader_source(GLExec *,Shader *,const std::string &);
fgo_status shader_compile(GLExec *,Shader *);
bool shader_delete(GLExec *,uint32_t name);
Program *program_get(GLExec *,uint32_t name);
Program *program_create(GLExec *,uint32_t name);
bool program_delete(GLExec *,uint32_t name);
std::vector<Program*> program_list(GLExec *); /* by name */
bool program_attach(GLExec *,Program *,Shader *); /* false: it is attached already */
void program_detach(GLExec *,Program *,uint32_t shader);
fgo_status program_link(GLExec *,Program *);
int32_t program_uniform_location(const Program *,const char *name);
void program_set_uniform(GLExec *,Program *,int32_t location,uint32_t count,uint32_t components,uint32_t base,const void *data);
bool program_uniform_place(const Program *,const char *name,UniformDest *,uint32_t *count); /* its first place in the default blocks; count: array elements */
VkPipeline pipeline_get(GLExec *,Program *,const std::string &key,const struct GraphicsDesc &);
struct GraphicsDesc {
    uint32_t topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; uint32_t patch_points=3;
    std::vector<VkVertexInputBindingDescription> bindings; std::vector<VkVertexInputAttributeDescription> attributes;
    uint32_t color_count=0; VkFormat colors[8]={}; VkFormat depth=VK_FORMAT_UNDEFINED,stencil=VK_FORMAT_UNDEFINED;
    BlendState blend[8]; bool alpha_to_coverage=false,depth_clamp=false,depth_bounds=false; uint32_t polygon_mode=GL_FILL; uint32_t clip_mask=0xFF;
    bool diag_trivial_fs=false; /* FGO_VK_DIAG nofrag */
    /* vertex inputs bound with a *_UINT / *_SINT format in place of an unsupported *_USCALED / *_SSCALED one: the vertex
       stage converts them (vk_spirv_inputs.h); location masks */
    uint32_t int_inputs_unsigned=0, int_inputs_signed=0;
};
VkPipeline compute_pipeline_get(GLExec *,Program *);
/* draws (vk_gl_draw.cpp, or Rust) */
void draws_open(GLExec *); /* before state_open */
void draws_close(GLExec *); /* the GPU is idle; after draws_forget of every program */
fgo_status draws_turn(GLExec *); /* a frame was presented: the next one's descriptor pools */
void draws_forget(GLExec *,Program *,bool again); /* what the draws keep of a program; again: it is about to be linked */
Handler draw_command(const char *name); /* the command of this name if it draws or dispatches, else null; glDrawArrays is the game's own TAA's too (vk_gl_frame.cpp) */
fgo_status draw_arrays(GLExec *,uint32_t mode,int32_t first,uint32_t count,uint32_t instances);
fgo_status draw_failure(GLExec *); /* what a draw or clear without a pass or a pipeline is: nothing (a mistake as OpenGL defines it, a pipeline the driver refused), or a stop */
bool by_name(GLExec *,uint32_t id,uint64_t offset,BufRef *);
bool by_address(GLExec *,uint64_t address,uint64_t length,BufRef *);
/* passes (vk_gl_pass.cpp, or Rust) */
bool passes_open(GLExec *); /* after state_open and obj_init */
void passes_close(GLExec *); /* the GPU is idle; also after a passes_open that failed or never was */
Handler pass_command(const char *name); /* the command of this name if it is about passes, clears, copies of images, barriers, queries or syncs, else null */
bool framebuffer_colors(GLExec *,uint32_t name,uint32_t textures[8],uint32_t *count); /* what its draw buffers are; false: there is none */
VkCommandBuffer cmd_of(GLExec *);
bool begin_rendering(GLExec *);
void end_pass(GLExec *,const char *reason); /* the open pass, if there is one; the reason counts unless end_reason has one */
/* the frames (vk_gl_frame.cpp, or Rust): opening, the commands by name, presenting and closing; and gl_call, gl_present, gl_completed_presents (vk_internal.h) */
bool frame_open(GLExec *); /* after state_open; false: nothing is open */
void frame_close(GLExec *);
void frame_forget(GLExec *); /* its own state; the notes outlive frame_close */
/* the game's temporal reconstruction stage (vk_temporal.inc), which looks at its frames, and may draw one in its place */
bool temporal_arrays(GLExec *,uint32_t mode,int32_t first,uint32_t count,uint32_t instances,fgo_status *); /* false: a draw like any other */
void temporal_linked(GLExec *,Program *);
void temporal_over(GLExec *); /* the frame is on its way */
void temporal_close(GLExec *);
/* the diagnostics (vk_gl_watch.cpp, or Rust): what watches the passes, draws and presents, the captures and the run's report */
void watch_open(GLExec *); /* after state_open: what the environment asks for */
void watch_close(GLExec *); /* the GPU is idle */
void watch_command(GLExec *,const char *name,const fgo_stream_args *); /* with WATCH_TEXT */
void watch_timed(GLExec *,const char *name); /* a command, with Device::call_timing */
void temporal_noted(GLExec *,Program *); /* a draw, for the temporal stage if there is one (vk_gl.cpp) */
void watch_frame(GLExec *,uint64_t present); /* the frame is whole, and about to be presented */
void watch_submitted(GLExec *,uint64_t present);
void watch_presented(GLExec *); /* GLExec::presents counts it */
void watch_turn(GLExec *); /* Device::completed is up to date */
void watch_report(GLExec *);
/* pass_* only with WATCH_PASSES */
void pass_step(GLExec *,PassStep,const PassBegin *);
void pass_cleared(GLExec *,bool all_colors,bool depth,const VkRect2D &);
void pass_counted(GLExec *,PassCount);
void texture_stored(GLExec *,const Texture *,uint32_t levels,uint32_t internal,uint32_t w,uint32_t h,uint32_t depth); /* about to have storage; with WATCH_TEXTURES */
uint32_t draw_watch(GLExec *);
void draw_prepared(GLExec *,Program *);
void draw_text(GLExec *,const char *);
void draw_counted(GLExec *,const Drawn &);
void draw_done(GLExec *); /* with WATCH_COUNTS */
}
#endif
