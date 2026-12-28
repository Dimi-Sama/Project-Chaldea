#ifndef FGO_GUEST_VK_SHADERS_H
#define FGO_GUEST_VK_SHADERS_H
#include "guest_vk_resources.h"
typedef struct fgo_vk_guest_shaders fgo_vk_guest_shaders;
typedef struct {uint64_t submitted,compiled,failed,translated,programs,linked,deleted,modules_live,modules_destroyed;} fgo_vk_guest_shader_stats;
fgo_status fgo_vk_guest_shaders_open(const fgo_vk_guest_environment *,const char *private_output,fgo_vk_guest_shaders **);
fgo_status fgo_vk_guest_shaders_call(fgo_vk_guest_shaders *,const char *,const fgo_stream_args *,uint64_t *,uint32_t *handled);
fgo_status fgo_vk_guest_shaders_stats(fgo_vk_guest_shaders *,fgo_vk_guest_shader_stats *);
/* Linked program's modules are retained until program release; pipeline state
   is intentionally separate and is derived only at an actual draw. */
fgo_status fgo_vk_guest_shaders_stages(fgo_vk_guest_shaders *,uint32_t program,VkPipelineShaderStageCreateInfo *,uint32_t capacity,uint32_t *count);
fgo_status fgo_vk_guest_shaders_layouts(fgo_vk_guest_shaders *,uint32_t program,const char **,uint32_t capacity,uint32_t *count);
/* Borrowed program-owned draw stages. GL935e uses a separate vertex module
   with a proved post-main z=(z+w)*0.5 conversion; GL935f borrows originals.
   Original link modules, source and uniform snapshots remain unchanged.
   This creates no vertex data, pipeline, dispatch or draw. */
fgo_status fgo_vk_guest_shaders_draw_stages(fgo_vk_guest_shaders *,uint32_t program,uint32_t clip_depth,
    VkPipelineShaderStageCreateInfo *,const char **layout_paths,uint32_t capacity,uint32_t *count);
fgo_status fgo_vk_guest_shaders_mark_validated(fgo_vk_guest_shaders *,uint32_t program);
/* Commit only after native stage/interface/pipeline validation succeeds. */
fgo_status fgo_vk_guest_shaders_mark_linked(fgo_vk_guest_shaders *,uint32_t program);
/* Retains any proven link-specific module as program ownership; shared shader
   modules/source remain unchanged. No data or padding is fabricated. */
fgo_status fgo_vk_guest_shaders_prepare_link(fgo_vk_guest_shaders *,uint32_t program);
/* Root owns current-program state: this validates selection without shadowing
   it. Program0 clears selection; a nonzero program must already be linked. */
fgo_status fgo_vk_guest_shaders_use_program(fgo_vk_guest_shaders *,uint32_t program);
/* Only glUniform4fv is implemented. Slots are GLint location, GLsizei count,
   borrowed checked host pointer to count*4 float values. Location-1/count0
   never touch that pointer. Unknown positive locations/types fail explicitly. */
fgo_status fgo_vk_guest_shaders_uniform_call(fgo_vk_guest_shaders *,uint32_t selected_program,
    const char *name,const fgo_stream_args *,uint64_t *result,uint32_t *handled);
typedef struct {
    VkShaderStageFlagBits stage;uint32_t set,binding,initialized;
    uint64_t byte_count,revision;const uint8_t *data;
    uint64_t native_byte_count;uint32_t native_descriptor_present;
} fgo_vk_guest_uniform_storage;
/* Read-only program-owned original GL storage, initialized to GL zero defaults at
   the accepted initial link. Copy on the owner before update/delete/close;
   this borrowed view supplies no native descriptor or GPU execution proof.
   byte_count includes explicitly proven host-only token values. Native uploads
   use native_byte_count only when native_descriptor_present is 1. For host-only
   storage, set/binding are logical preflight coordinates, never a fake UBO:
   only proven vertex binding0 or fragment binding1 token contracts are accepted. */
fgo_status fgo_vk_guest_shaders_uniforms(fgo_vk_guest_shaders *,uint32_t program,
    VkShaderStageFlagBits,fgo_vk_guest_uniform_storage *);
fgo_status fgo_vk_guest_shaders_close(fgo_vk_guest_shaders *);
fgo_status fgo_vk_guest_shaders_close_report(fgo_vk_guest_shaders *,fgo_vk_guest_shader_stats *);
#endif
