#ifndef FGO_GUEST_VK_PIPELINE_H
#define FGO_GUEST_VK_PIPELINE_H
#include "guest_vk_resources.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct fgo_vk_guest_pipelines fgo_vk_guest_pipelines;
#define FGO_VK_GUEST_TEXTURE64_LIMIT 8
#define FGO_VK_GUEST_VERTEX_FORMAT_LIMIT 16
typedef struct {
    /* GL's separate format and attribute binding state. No vertex buffer,
       disabled-attribute value or draw ABI is supplied by this record. */
    uint32_t size,type,normalized,relative_offset,binding;
} fgo_vk_guest_vertex_format;
/* GL vocabulary fields copied from the current stream. Capability bit numbers
   match guest_vk.c. Validation makes no draw or clip-space equivalence claim. */
typedef struct {
    uint32_t version,capabilities,topology,indexed_draw;
    uint32_t depth_write,depth_function,cull_face,front_face,polygon_mode;
    uint32_t blend_source_rgb,blend_target_rgb,blend_source_alpha,blend_target_alpha,blend_equation;
    uint32_t stencil_function,stencil_mask,stencil_fail,stencil_depth_fail,stencil_pass;
    int32_t stencil_reference;
    uint32_t color_mask;float line_width;
    float depth_bias_constant,depth_bias_slope,depth_bias_clamp;
    uint32_t clip_origin,clip_depth,validation_only;
    /* Explicit caller proof: attribute formats/relative offsets remain GL's
       initial size4/FLOAT/offset0. These declarations create no vertex data
       and are usable only for validation; disabled-attribute values and real
       draw bindings still need their separate proven lowering. */
    uint32_t validation_default_vertex_formats;
    /* Optional explicit validation state. Count0 preserves the older initial
       format proof above. Count16 requires that proof flag to be0 and carries
       every tracked format into the native cache key. Actual input formats
       still require a supported lowering and native vertex-format capability.
       Validation alone never makes drawing available; indexed UI separately
       requires its exact active formats, strides and resource contract. */
    uint32_t validation_vertex_format_count;
    fgo_vk_guest_vertex_format vertex_formats[FGO_VK_GUEST_VERTEX_FORMAT_LIMIT];
    /* Binding-indexed strides. Indexed UI requires binding0 stride24; these
       values join the native cache key and never supply resource ownership. */
    uint32_t vertex_strides[FGO_VK_GUEST_VERTEX_FORMAT_LIMIT];
} fgo_vk_guest_pipeline_state;
typedef struct {
    uint32_t set,binding,count;VkDescriptorType type;VkShaderStageFlags stages;
    uint64_t minimum_bytes;
} fgo_vk_guest_pipeline_binding;
typedef struct {
    uint32_t gl_location,array_element,uniform_offset,token_bytes,array_stride;
    uint32_t uniform_set,uniform_binding,set,binding,consumer_slot;
    uint32_t storage_kind,host_storage_bytes;
    VkShaderStageFlagBits stage;
    VkShaderStageFlags compatible_stages;
    /* Multiple stages are permitted only for the same proved original host
       uniform identity. The future binder must compare immutable snapshots. */
    /* Draw prerequisite: read full64 from an immutable original byte snapshot,
       validate resident sampler2D tuple and retain it until GPU completion. */
} fgo_vk_guest_texture64_preflight;
enum {FGO_VK_GUEST_TOKEN_NATIVE_UBO=1,FGO_VK_GUEST_TOKEN_HOST_GL=2};
enum {FGO_VK_GUEST_PIPELINE_VALIDATION=0,FGO_VK_GUEST_PIPELINE_DEPTH=1,FGO_VK_GUEST_PIPELINE_INDEXED_COLOR=2};
enum { FGO_VK_GUEST_SAMPLED_FLOAT=1,FGO_VK_GUEST_SAMPLED_INT=2,FGO_VK_GUEST_SAMPLED_UINT=3 };
typedef struct {
    uint32_t set,binding,dimension,arrayed,multisampled,depth;
    uint32_t scalar_kind,scalar_bytes;
    /* Dimension/Depth use the compiled SPIR-V image type, not inferred Vk type. */
} fgo_vk_guest_sampled_image;
typedef struct {
    VkPipeline pipeline;VkPipelineLayout layout;
    /* Diagnostic fingerprint of the exact native cache key, including owned
       module/pass identities. Local to this run; never a guest-facing handle. */
    uint64_t cache_key;
    VkDescriptorSetLayout descriptor_layouts[4];uint32_t descriptor_set_count;
    uint32_t program,validation_only,draw_ready,pipeline_kind;
    VkPipelineBindPoint bind_point;
    const fgo_vk_guest_pipeline_binding *bindings;uint32_t binding_count;
    const fgo_vk_guest_texture64_preflight *texture64_preflight;uint32_t texture64_preflight_count;
    const fgo_vk_guest_sampled_image *sampled_images;uint32_t sampled_image_count;
    /* Borrowed until forget/close; no descriptor sets or uniform data invented. */
} fgo_vk_guest_pipeline_receipt;
typedef struct {
    uint64_t requested,created,cache_hits,unavailable,failed,destroyed,live;
    /* Successful native pipeline results only; these sum to created. */
    uint64_t graphics_created,compute_created;
    /* Returned native handles and matching VkDestroy calls include partial
       creation rollback, so lifetime accounting does not hide failed attempts. */
    uint64_t native_pipeline_handles_created,native_pipeline_handles_released;
    uint64_t descriptor_layouts_created,descriptor_layouts_released;
    uint64_t pipeline_layouts_created,pipeline_layouts_released;
    uint64_t caches_created,caches_released;
} fgo_vk_guest_pipeline_stats;
fgo_status fgo_vk_guest_pipelines_open(const fgo_vk_guest_environment *,fgo_vk_guest_pipelines **);
/* stage layout paths are the translator's versioned private .layout.tsv.
   Currently vertex with an optional fragment stage, initial float attribute
   formats or explicit FLOAT1..4/unnormalized UBYTE4 formats, one colour/depth
   target and validation-only TriangleList are supported. Formats, offsets and
   bindings require actual device support; vertex-backed drawing still fails. */
fgo_status fgo_vk_guest_pipelines_validate(fgo_vk_guest_pipelines *,uint32_t program,
    const VkPipelineShaderStageCreateInfo *stages,uint32_t stage_count,const char *const *layout_paths,
    const fgo_vk_guest_pipeline_state *,VkRenderPass,VkFormat color,VkFormat depth,VkSampleCountFlagBits,
    fgo_vk_guest_pipeline_receipt *);
/* Compute validation uses its actual compiled local size and descriptor layout.
   There is no render pass, graphics state, dispatch or fabricated buffer data. */
fgo_status fgo_vk_guest_pipelines_validate_compute(fgo_vk_guest_pipelines *,uint32_t program,
    const VkPipelineShaderStageCreateInfo *,const char *layout_path,fgo_vk_guest_pipeline_receipt *);
/* Narrow actual depth-copy pipeline: D32 depth-only target, one layer, no
   vertex inputs, GL lower-left/zero-to-one clip, ALWAYS depth write. The
   receipt covers native pipeline suitability; resource/descriptor/viewport
   binding and guest draw arguments remain execution prerequisites. */
fgo_status fgo_vk_guest_pipelines_prepare_draw(fgo_vk_guest_pipelines *,uint32_t program,
    const VkPipelineShaderStageCreateInfo *,uint32_t stage_count,const char *const *layout_paths,
    const fgo_vk_guest_pipeline_state *,const fgo_vk_guest_target *,fgo_vk_guest_pipeline_receipt *);
/* Narrow actual indexed UI pipeline: RGBA8 color-only target, one layer/slot,
   packed stride24 geometry, alpha blend, depth disabled and proved VS clip
   conversion. The draw service owns bounded index/vertex/uniform snapshots
   and retained resident texture tuples until actual GPU completion. */
fgo_status fgo_vk_guest_pipelines_prepare_indexed(fgo_vk_guest_pipelines *,uint32_t program,
    const VkPipelineShaderStageCreateInfo *,uint32_t stage_count,const char *const *layout_paths,
    const fgo_vk_guest_pipeline_state *,const fgo_vk_guest_target *,fgo_vk_guest_pipeline_receipt *);
fgo_status fgo_vk_guest_pipelines_forget(fgo_vk_guest_pipelines *,uint32_t program);
fgo_status fgo_vk_guest_pipelines_stats(fgo_vk_guest_pipelines *,fgo_vk_guest_pipeline_stats *);
/* Flushes recording work and waits the actual queue before destroying objects.
   Queue failure retains the service; success consumes it. */
fgo_status fgo_vk_guest_pipelines_close(fgo_vk_guest_pipelines *);
/* Measured ledger after successful destruction; on failure the report shows
   retained ownership and the service remains valid for a later close retry. */
fgo_status fgo_vk_guest_pipelines_close_report(fgo_vk_guest_pipelines *,fgo_vk_guest_pipeline_stats *);
#ifdef __cplusplus
}
#endif
#endif
