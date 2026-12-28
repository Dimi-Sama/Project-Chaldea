/* Executor of the guest command stream on the owned Vulkan device.
 *
 * The image's vocabulary is a state machine: commands set fixed-function state and
 * binding points, and a draw consumes what is current. Vulkan has no such machine,
 * so this executor keeps the current state itself and will turn it into pipelines,
 * descriptor writes and vertex/index bindings when a draw arrives.
 *
 * Native resources, shader translation, validation pipelines and program state
 * are implemented. Actual depth-only drawing has a separate checked contract;
 * other draw and presentation commands remain explicit UNAVAILABLE. Object,
 * address/range and toggle states stay independent.
 */
#include "backend.h"
#include "guest_vk_resources.h"
#include "guest_vk_shaders.h"
#include "guest_vk_pipeline.h"
#include "guest_vk_queries.h"
#include "guest_vk_sync.h"
#include "guest_vk_draw.h"
#include "guest_vk_indexed.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { UNIFORM_POINTS=16,STORAGE_POINTS=16,VERTEX_POINTS=16,UNITS=48,ATTRIBUTES=16 };
typedef struct { fgo_id buffer; uint64_t offset,bytes,generation; uint32_t set; } range;
typedef struct {
    /* fixed function */
    uint32_t capabilities;                 /* one bit per accepted capability, see capability() */
    uint32_t depth_write,depth_function,cull_face,front_face,polygon_mode;
    uint32_t blend_source_rgb,blend_target_rgb,blend_source_alpha,blend_target_alpha,blend_equation;
    uint32_t stencil_function,stencil_mask,stencil_fail,stencil_depth_fail,stencil_pass;int32_t stencil_reference;
    uint32_t color_mask;float line_width,clear_color[4],clear_depth;int32_t clear_stencil;
    int32_t viewport[4],scissor[4];
    /* binding points */
    range uniform_object[UNIFORM_POINTS],storage_object[STORAGE_POINTS];
    range uniform_address[UNIFORM_POINTS],vertex_address[VERTEX_POINTS],index_address;
    range vertex_object[VERTEX_POINTS];uint32_t vertex_strides[VERTEX_POINTS];
    uint32_t uniform_by_address,vertex_by_address,index_by_address;
    uint32_t buffer_target,buffer_bound;
    uint32_t attributes_enabled,attribute_binding[ATTRIBUTES];
    fgo_vk_guest_vertex_format attribute_formats[ATTRIBUTES];
    uint32_t program,framebuffer,vertex_array;
    uint32_t program_delete_pending;       /* the selected program was deleted: GL keeps it current until another is selected */
    uint32_t clip_origin,clip_depth;
} stream_state;
typedef struct {
    fgo_device *device; fgo_diagnostics log;
    stream_state state; fgo_stream_stats stats;
    fgo_vk_guest_environment environment;
    fgo_vk_guest_resources *resources;
    fgo_vk_guest_shaders *shaders;
    fgo_vk_guest_pipelines *pipelines;
    fgo_vk_guest_queries *queries;
    fgo_vk_guest_sync *sync;
    void *presentation;
    fgo_vk_guest_present_stats presentation_stats;
    fgo_vk_guest_draws *draws;
    fgo_vk_guest_indexed *indexed;
    fgo_vk_guest_indexed_stats indexed_stats;
    uint32_t gl_error;
    uint32_t closing;
    uint32_t gpu_failed;
    uint32_t rendered_capture_written;
    uint32_t presentation_failed;
    uint64_t nvx_dedicated_queries,nvx_available_queries,get_error_calls;
    char capture_dir[2048];
} guest_vk;

/* Capabilities the image toggles; each becomes one bit of pipeline or dynamic state. */
static int capability(uint32_t code) {
    static const uint32_t known[]={0x0B71 /* depth test */,0x0BE2 /* blend */,0x0B44 /* cull */,0x0C11 /* scissor test */,0x0B90 /* stencil test */,
        0x0BD0 /* dither */,0x809D /* multisample */,0x809E /* alpha to coverage */,0x8D69 /* fixed-index primitive restart */,
        0x8C89 /* rasterizer discard */,0x3000 /* clip distance 0 */,0x884F /* seamless cube map */,0x8037 /* polygon offset fill */,
        0x864F /* depth clamp */,0x8DB9 /* sRGB target encoding */,0x0B10 /* point smooth: no effect on core rasterization */};
    for(unsigned i=0;i<sizeof known/sizeof *known;++i)if(known[i]==code)return (int)i;
    return -1;
}
static float f32(uint64_t bits){float value;uint32_t low=(uint32_t)bits;memcpy(&value,&low,4);return value;}
static fgo_status bind_object(guest_vk *g,range *points,uint32_t count,uint32_t index,uint32_t buffer,uint64_t offset,uint64_t bytes,int whole) {
    if(index>=count)return FGO_UNAVAILABLE;
    if(!buffer){memset(&points[index],0,sizeof *points);return FGO_OK;}
    fgo_buffer_info info;if(fgo_buffer_get_info(g->device,buffer,&info))return FGO_INVALID;
    if(whole){offset=0;bytes=info.bytes;}
    if(!bytes || offset>info.bytes || bytes>info.bytes-offset)return FGO_INVALID;
    points[index]=(range){buffer,offset,bytes,0,1};return FGO_OK;
}
/* (address,length) -> the one resident device buffer that owns the whole range. */
static fgo_status bind_address(guest_vk *g,range *point,uint64_t address,uint64_t bytes) {
    if(!address){memset(point,0,sizeof *point);g->stats.ranges_cleared++;return FGO_OK;}
    fgo_buffer_view view;fgo_status status=fgo_address_resolve(g->device,address,bytes,&view);
    if(status){fgo_log(g->log,2,"guest stream: address range does not lie in one resident device buffer");return status;}
    *point=(range){view.resource,view.offset,view.length,view.generation,1};g->stats.ranges_bound++;return FGO_OK;
}
static void current_pipeline(const stream_state *s,fgo_vk_guest_pipeline_state *p){
    memset(p,0,sizeof *p);p->version=1;p->topology=4;p->capabilities=s->capabilities;p->depth_write=s->depth_write;p->depth_function=s->depth_function;
    p->cull_face=s->cull_face;p->front_face=s->front_face;p->polygon_mode=s->polygon_mode;p->blend_source_rgb=s->blend_source_rgb;p->blend_target_rgb=s->blend_target_rgb;p->blend_source_alpha=s->blend_source_alpha;p->blend_target_alpha=s->blend_target_alpha;p->blend_equation=s->blend_equation;
    p->stencil_function=s->stencil_function;p->stencil_mask=s->stencil_mask;p->stencil_fail=s->stencil_fail;p->stencil_depth_fail=s->stencil_depth_fail;p->stencil_pass=s->stencil_pass;p->stencil_reference=s->stencil_reference;p->color_mask=s->color_mask;p->line_width=s->line_width;p->clip_origin=s->clip_origin;p->clip_depth=s->clip_depth;
    p->validation_vertex_format_count=ATTRIBUTES;memcpy(p->vertex_formats,s->attribute_formats,sizeof s->attribute_formats);memcpy(p->vertex_strides,s->vertex_strides,sizeof s->vertex_strides);
}
static fgo_buffer_view range_view(const range *r,uint32_t stride){return (fgo_buffer_view){r->set?r->buffer:0,stride,r->offset,r->bytes,r->generation};}
static fgo_status stream_call(void *self,const char *name,const fgo_stream_args *a,uint64_t *result) {
    guest_vk *g=self;if(!g || !name || !a || !result)return FGO_INVALID;
    if(g->closing||g->gpu_failed||g->presentation_failed)return FGO_UNAVAILABLE;
    stream_state *s=&g->state;fgo_status status=FGO_OK;*result=0;
    if(!strcmp(name,"wglSwapIntervalEXT")){
        /* The existing owned swapchain already selects FIFO after successful
           native creation. Acknowledge only that established interval-1
           policy; do not reconfigure the surface or claim a presentation. */
        if((int32_t)(uint32_t)a->i[0]!=1||!g->environment.live_swapchain||
           g->environment.selected_present_mode!=VK_PRESENT_MODE_FIFO_KHR){++g->stats.unavailable;return FGO_UNAVAILABLE;}
        *result=1;++g->stats.calls;return FGO_OK;
    }
    if(!strcmp(name,"glGetError")){*result=g->gl_error;g->gl_error=0;++g->get_error_calls;++g->stats.calls;return FGO_OK;}
    if(!strcmp(name,"glGetIntegerv")&&((uint32_t)a->i[0]==0x9047||(uint32_t)a->i[0]==0x9049)){
        /* NVX_gpu_memory_info is not provided/advertised by this Vulkan
           vocabulary. Its dedicated/system-free queries must fail as GL
           queries, leaving the caller's output untouched. Heap capacity or
           a per-process budget is not an equivalent free-memory value. */
        if(!a->i[1])return FGO_INVALID;
        if(!g->gl_error)g->gl_error=0x500; /* GL_INVALID_ENUM, sticky until read. */
        if((uint32_t)a->i[0]==0x9047)++g->nvx_dedicated_queries;else ++g->nvx_available_queries;
        ++g->stats.errors;++g->stats.calls;return FGO_OK;
    }
    if(!strcmp(name,"glValidateProgram")||!strcmp(name,"glLinkProgram")){
        int linking=!strcmp(name,"glLinkProgram");
        uint32_t program=(uint32_t)a->i[0];
        /* Each failing step is named in the private log: 1 attached stages,
           2 link-specific variant, 3 stage/layout lists, 4 native validation,
           5 uniform/location commit. */
#define LINK_STEP(step,value) do{fgo_status failed_=(value);if(failed_){char text_[128];snprintf(text_,sizeof text_,"guest stream: program %u %s step %u status %d",program,linking?"link":"validate",(unsigned)(step),(int)failed_);fgo_log(g->log,2,text_);return failed_;}}while(0)
        if(linking){uint32_t prepared=0;status=fgo_vk_guest_shaders_call(g->shaders,name,a,result,&prepared);LINK_STEP(1,status?status:prepared?FGO_OK:FGO_INVALID);}
        VkPipelineShaderStageCreateInfo stages[6];const char *paths[6];uint32_t count=0,layouts=0;
        if(linking){status=fgo_vk_guest_shaders_prepare_link(g->shaders,program);LINK_STEP(2,status);}
        status=fgo_vk_guest_shaders_stages(g->shaders,program,stages,6,&count);
        if(!status)status=fgo_vk_guest_shaders_layouts(g->shaders,program,paths,6,&layouts);
        LINK_STEP(3,status?status:count==layouts?FGO_OK:FGO_INVALID);
        fgo_vk_guest_pipeline_state state={0};state.version=1;state.validation_only=1;state.topology=4;
        /* A link result is a property of the program alone: it cannot depend
           on the raster state, the vertex formats or the framebuffer that
           happen to be current when the image links (the image links while
           frames are being drawn). The native validation pipeline therefore
           uses one fixed state, GL's initial state, on the device's default
           pass, with one vertex format per input chosen from the input's own
           type. It supplies no vertex data and makes no draw ready; every
           actual draw derives its own pipeline from the state of that draw. */
        state.capabilities=0;state.depth_write=1;state.depth_function=0x201;
        state.cull_face=0x405;state.front_face=0x901;state.polygon_mode=0x1b02;
        state.blend_source_rgb=1;state.blend_target_rgb=0;state.blend_source_alpha=1;state.blend_target_alpha=0;state.blend_equation=0x8006;
        state.stencil_function=0x207;state.stencil_mask=UINT32_MAX;state.stencil_fail=0x1e00;state.stencil_depth_fail=0x1e00;state.stencil_pass=0x1e00;state.stencil_reference=0;
        state.color_mask=15;state.line_width=1;state.clip_origin=0x8ca1;state.clip_depth=0x935e;
        state.validation_default_vertex_formats=1;
        fgo_vk_guest_pipeline_receipt receipt={0};
        if(count==1&&stages[0].stage==VK_SHADER_STAGE_COMPUTE_BIT)
            status=fgo_vk_guest_pipelines_validate_compute(g->pipelines,program,&stages[0],paths[0],&receipt);
        else{
            status=fgo_vk_guest_pipelines_validate(g->pipelines,program,stages,count,paths,&state,g->environment.default_render_pass,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_D32_SFLOAT,VK_SAMPLE_COUNT_1_BIT,&receipt);
        }
        LINK_STEP(4,status);
        if(!receipt.pipeline||!receipt.validation_only)return FGO_DRIVER_ERROR;
        status=linking?fgo_vk_guest_shaders_mark_linked(g->shaders,program):fgo_vk_guest_shaders_mark_validated(g->shaders,program);LINK_STEP(5,status);
#undef LINK_STEP
        ++g->stats.calls;return status;
    }
    if(!strcmp(name,"glDeleteProgram")){
        /* GL: deleting the program that is current only flags it; the object
           stays current and usable until another program (or none) is
           selected, and is released then. */
        if(s->program&&s->program==(uint32_t)a->i[0]){s->program_delete_pending=1;++g->stats.calls;return FGO_OK;}
        status=fgo_vk_guest_pipelines_forget(g->pipelines,(uint32_t)a->i[0]);if(status)return status;}
    uint32_t handled=0;
    status=fgo_vk_guest_shaders_uniform_call(g->shaders,s->program,name,a,result,&handled);
    if(handled){if(!status)++g->stats.calls;else if(status==FGO_UNAVAILABLE)++g->stats.unavailable;else ++g->stats.errors;return status;}
    status=fgo_vk_guest_sync_call(g->sync,name,a,result,&handled);
    if(handled){if(!status)++g->stats.calls;else if(status==FGO_UNAVAILABLE)++g->stats.unavailable;else ++g->stats.errors;return status;}
    if(status&&status!=FGO_UNAVAILABLE)return status;
    status=fgo_vk_guest_queries_call(g->queries,name,a,result,&handled);
    if(handled){if(!status)++g->stats.calls;else if(status==FGO_UNAVAILABLE)++g->stats.unavailable;else ++g->stats.errors;return status;}
    if(status&&status!=FGO_UNAVAILABLE)return status;
    status=fgo_vk_guest_resources_call(g->resources,name,a,result,&handled);
    if(handled){if(!status){++g->stats.calls;if(!strcmp(name,"glBindFramebuffer")&&(uint32_t)a->i[0]!=0x8ca8)s->framebuffer=(uint32_t)a->i[1];}else if(status==FGO_UNAVAILABLE)++g->stats.unavailable;else ++g->stats.errors;return status;}
    if(status&&status!=FGO_UNAVAILABLE)return status;
    status=fgo_vk_guest_shaders_call(g->shaders,name,a,result,&handled);
    if(handled){if(!status)++g->stats.calls;else if(status==FGO_UNAVAILABLE)++g->stats.unavailable;else ++g->stats.errors;return status;}
    if(status&&status!=FGO_UNAVAILABLE)return status;
    const uint32_t i0=(uint32_t)a->i[0],i1=(uint32_t)a->i[1],i2=(uint32_t)a->i[2],i3=(uint32_t)a->i[3];
    if(!strcmp(name,"glClear")){
        /* Actual reached default COLOR-only clear. Scissor, dither, sRGB
           conversion and discard need their own contract; depth/stencil or
           named-target masks are not replaced by a partial success. */
        if(s->framebuffer){
            /* Reached named-target form: colour only, every selected draw
               buffer cleared to the current clear colour. GL ignores a clear
               while rasterizer discard is enabled; a zero colour mask writes
               nothing. Scissored, partially masked and sRGB-encoded clears
               keep their own gate. */
            if(i0!=0x4000||(s->capabilities&((1u<<3)|(1u<<14))))return FGO_UNAVAILABLE;
            if((s->capabilities&(1u<<9))||!s->color_mask){++g->stats.calls;return FGO_OK;}
            if(s->color_mask!=15)return FGO_UNAVAILABLE;
            uint32_t buffers=0;status=fgo_vk_guest_resources_target_draw_count(g->resources,s->framebuffer,&buffers);
            for(uint32_t k=0;k<buffers&&!status;++k)status=fgo_vk_guest_resources_clear_target(g->resources,s->framebuffer,0x1800,k,s->clear_color,0);
            if(!status)++g->stats.calls;return status;
        }
        if(s->capabilities&((1u<<3)|(1u<<5)|(1u<<9)|(1u<<14)))return FGO_UNAVAILABLE;
        status=fgo_vk_guest_resources_clear_default(g->resources,i0,s->color_mask,0,s->clear_color);
    }
    else if(!strcmp(name,"glClearBufferfv")||!strcmp(name,"glClearBufferfi")){
        if(s->capabilities&(1u<<3))return FGO_UNAVAILABLE;
        float values[4]={0};int combined=!strcmp(name,"glClearBufferfi");
        if(combined){if(i0!=0x84f9||!s->depth_write)return FGO_UNAVAILABLE;values[0]=f32(a->x[2]);}
        else{if(i0!=0x1800&&i0!=0x1801)return FGO_UNAVAILABLE;if((i0==0x1800&&!s->color_mask)||(i0==0x1801&&!s->depth_write)){++g->stats.calls;return FGO_OK;}if(i0==0x1800&&s->color_mask!=15)return FGO_UNAVAILABLE;if(!a->i[2])return FGO_INVALID;memcpy(values,(const void *)(uintptr_t)a->i[2],i0==0x1800?16:4);}
        status=fgo_vk_guest_resources_clear_target(g->resources,s->framebuffer,i0,i1,values,combined?i3:0);
    }
    else if(!strcmp(name,"glEnable") || !strcmp(name,"glDisable")){int bit=capability(i0);if(bit<0)return FGO_UNAVAILABLE;
        if(name[2]=='E')s->capabilities|=1u<<bit;else s->capabilities&=~(1u<<bit);}
    else if(!strcmp(name,"glDepthMask"))s->depth_write=(i0&0xff)!=0;
    else if(!strcmp(name,"glDepthFunc"))s->depth_function=i0;
    else if(!strcmp(name,"glCullFace"))s->cull_face=i0;
    else if(!strcmp(name,"glFrontFace"))s->front_face=i0;
    else if(!strcmp(name,"glPolygonMode")){if(i0!=0x0408)return FGO_UNAVAILABLE;s->polygon_mode=i1;}
    else if(!strcmp(name,"glLineWidth"))s->line_width=f32(a->x[0]);
    else if(!strcmp(name,"glBlendFuncSeparate")){s->blend_source_rgb=i0;s->blend_target_rgb=i1;s->blend_source_alpha=i2;s->blend_target_alpha=i3;}
    else if(!strcmp(name,"glBlendEquation"))s->blend_equation=i0;
    else if(!strcmp(name,"glStencilFunc")){s->stencil_function=i0;s->stencil_reference=(int32_t)i1;s->stencil_mask=i2;}
    else if(!strcmp(name,"glStencilOp")){s->stencil_fail=i0;s->stencil_depth_fail=i1;s->stencil_pass=i2;}
    else if(!strcmp(name,"glColorMask"))s->color_mask=((i0&0xff)!=0)|((i1&0xff)!=0)<<1|((i2&0xff)!=0)<<2|((i3&0xff)!=0)<<3;
    else if(!strcmp(name,"glClearColor")){for(unsigned k=0;k<4;++k)s->clear_color[k]=f32(a->x[k]);}
    else if(!strcmp(name,"glClearDepthf"))s->clear_depth=f32(a->x[0]);
    else if(!strcmp(name,"glClearStencil"))s->clear_stencil=(int32_t)i0;
    else if(!strcmp(name,"glViewport")){for(unsigned k=0;k<4;++k)s->viewport[k]=(int32_t)a->i[k];}
    else if(!strcmp(name,"glScissor")){for(unsigned k=0;k<4;++k)s->scissor[k]=(int32_t)a->i[k];}
    /* Empty bindings are state; a non-empty one needs the object kind to exist here first. */
    else if(!strcmp(name,"glBindVertexArray")){if(i0)return FGO_UNAVAILABLE;s->vertex_array=0;}
    else if(!strcmp(name,"glUseProgram")){status=fgo_vk_guest_shaders_use_program(g->shaders,i0);
        if(!status){uint32_t previous=s->program;s->program=i0;
            if(s->program_delete_pending&&previous!=i0){
                /* The flagged program is no longer current: release it now. */
                fgo_stream_args released={{previous},{0}};uint64_t ignored=0;uint32_t done=0;s->program_delete_pending=0;
                status=fgo_vk_guest_pipelines_forget(g->pipelines,previous);
                if(!status)status=fgo_vk_guest_shaders_call(g->shaders,"glDeleteProgram",&released,&ignored,&done);
            }}}
    else if(!strcmp(name,"glClipControl")){if((i0!=0x8ca1&&i0!=0x8ca2)||(i1!=0x935e&&i1!=0x935f))return FGO_UNAVAILABLE;s->clip_origin=i0;s->clip_depth=i1;}
    else if(!strcmp(name,"glDrawArraysInstanced")){
        if(s->attributes_enabled||s->vertex_array)return FGO_UNAVAILABLE;
        fgo_vk_guest_draw_request request={0};request.program=s->program;request.target=s->framebuffer;request.mode=i0;request.first=i1;request.count=i2;request.instances=i3;
        memcpy(request.viewport,s->viewport,sizeof request.viewport);memcpy(request.scissor,s->scissor,sizeof request.scissor);
        fgo_vk_guest_pipeline_state *p=&request.pipeline;p->version=1;p->topology=i0;p->capabilities=s->capabilities;p->depth_write=s->depth_write;p->depth_function=s->depth_function;
        p->cull_face=s->cull_face;p->front_face=s->front_face;p->polygon_mode=s->polygon_mode;p->blend_source_rgb=s->blend_source_rgb;p->blend_target_rgb=s->blend_target_rgb;p->blend_source_alpha=s->blend_source_alpha;p->blend_target_alpha=s->blend_target_alpha;p->blend_equation=s->blend_equation;
        p->stencil_function=s->stencil_function;p->stencil_mask=s->stencil_mask;p->stencil_fail=s->stencil_fail;p->stencil_depth_fail=s->stencil_depth_fail;p->stencil_pass=s->stencil_pass;p->stencil_reference=s->stencil_reference;p->color_mask=s->color_mask;p->line_width=s->line_width;p->clip_origin=s->clip_origin;p->clip_depth=s->clip_depth;
        status=fgo_vk_guest_draws_execute(g->draws,g->resources,g->shaders,g->pipelines,&request);if(!status)++g->stats.draws;
    }
    else if(!strcmp(name,"glMultiDrawElementsBaseVertex")){
        uint32_t batches=(uint32_t)a->i[4];if(batches>FGO_VK_GUEST_INDEXED_BATCH_LIMIT||s->vertex_array||s->framebuffer||!s->vertex_by_address||!s->index_by_address)return FGO_UNAVAILABLE;
        if(batches&&(!a->i[1]||!a->i[3]||!a->i[5]))return FGO_INVALID;
        fgo_vk_guest_indexed_request request={0};request.program=s->program;request.mode=i0;request.index_type=i2;request.batch_count=batches;request.enabled_attributes=s->attributes_enabled;request.uniform_by_address=s->uniform_by_address;
        memcpy(request.viewport,s->viewport,sizeof request.viewport);memcpy(request.scissor,s->scissor,sizeof request.scissor);current_pipeline(s,&request.pipeline);request.pipeline.indexed_draw=1;
        request.vertex_range=range_view(&s->vertex_address[0],s->vertex_strides[0]);request.index_range=range_view(&s->index_address,2);request.common_uniform=range_view(&s->uniform_object[0],0);
        for(uint32_t k=0;k<batches;++k){memcpy(&request.batches[k].count,(const uint8_t*)(uintptr_t)a->i[1]+4*k,4);memcpy(&request.batches[k].base_vertex,(const uint8_t*)(uintptr_t)a->i[5]+4*k,4);memcpy(&request.batches[k].index_byte_offset,(const uint8_t*)(uintptr_t)a->i[3]+8*k,8);}
        fgo_vk_guest_indexed_stats before={0},after={0};status=fgo_vk_guest_indexed_stats_read(g->indexed,&before);
        if(!status)status=fgo_vk_guest_indexed_execute(g->indexed,g->resources,g->shaders,g->pipelines,&request);
        fgo_status diagnostic=fgo_vk_guest_indexed_stats_read(g->indexed,&after);
        if(!diagnostic&&after.retained_failure)g->gpu_failed=1;
        if(!status){if(diagnostic||after.draws<before.draws)return FGO_DRIVER_ERROR;g->stats.draws+=after.draws-before.draws;}
    }
    else if(!strcmp(name,"glBindFramebuffer")){if(i1)return FGO_UNAVAILABLE;s->framebuffer=0;}
    else if(!strcmp(name,"glBindSamplers") || !strcmp(name,"glBindTextures")){
        if((uint64_t)i0+i1>UNITS)return FGO_UNAVAILABLE;
        /* A null array or an array of zero names empties the units. */
        const uint32_t *names=(const uint32_t *)(uintptr_t)a->i[2];
        if(names)for(uint32_t k=0;k<i1;++k)if(names[k])return FGO_UNAVAILABLE;
    }
    else if(!strcmp(name,"glBindBuffer")){/* Query getters below support client memory only; a nonzero QUERY_BUFFER would reinterpret that pointer as an offset. */if(i0==0x9192&&i1)return FGO_UNAVAILABLE;if(i1){fgo_buffer_info info;if(fgo_buffer_get_info(g->device,i1,&info))return FGO_INVALID;}s->buffer_target=i0;s->buffer_bound=i1;}
    else if(!strcmp(name,"glBindBufferBase") || !strcmp(name,"glBindBufferRange")){
        int whole=name[12]=='B';
        if(i0==0x8A11){if(i2&&!whole&&a->i[3]%256)return FGO_INVALID;status=bind_object(g,s->uniform_object,UNIFORM_POINTS,i1,i2,a->i[3],a->i[4],whole);}
        else if(i0==0x90D2)status=bind_object(g,s->storage_object,STORAGE_POINTS,i1,i2,a->i[3],a->i[4],whole);
        else return FGO_UNAVAILABLE;
    }
    else if(!strcmp(name,"glBufferAddressRangeNV")){
        if(i0==0x936F && i1<UNIFORM_POINTS){if(a->i[2]%256)return FGO_INVALID;status=bind_address(g,&s->uniform_address[i1],a->i[2],a->i[3]);}
        else if(i0==0x8F20 && i1<VERTEX_POINTS)status=bind_address(g,&s->vertex_address[i1],a->i[2],a->i[3]);
        else if(i0==0x8F29 && !i1)status=bind_address(g,&s->index_address,a->i[2],a->i[3]);
        else return FGO_UNAVAILABLE;
    }
    /* Which form a draw takes its buffers from: the object bindings or the address ranges. */
    else if(!strcmp(name,"glEnableClientState") || !strcmp(name,"glDisableClientState")){if(i0!=0x936E)return FGO_UNAVAILABLE;s->uniform_by_address=name[2]=='E';}
    else if(!strcmp(name,"glEnableVertexArrayEXT") || !strcmp(name,"glDisableVertexArrayEXT")){
        if(i0)return FGO_UNAVAILABLE;
        if(i1==0x8F1E)s->vertex_by_address=name[2]=='E';else if(i1==0x8F1F)s->index_by_address=name[2]=='E';else return FGO_UNAVAILABLE;
    }
    else if(!strcmp(name,"glEnableVertexArrayAttrib") || !strcmp(name,"glDisableVertexArrayAttrib")){
        if(i0 || i1>=ATTRIBUTES)return FGO_UNAVAILABLE;
        if(name[2]=='E')s->attributes_enabled|=1u<<i1;else s->attributes_enabled&=~(1u<<i1);
    }
    else if(!strcmp(name,"glVertexArrayAttribBinding")){if(i0 || i1>=ATTRIBUTES || i2>=VERTEX_POINTS)return FGO_UNAVAILABLE;s->attribute_binding[i1]=i2;s->attribute_formats[i1].binding=i2;}
    else if(!strcmp(name,"glVertexArrayVertexBuffer")){
        int32_t stride=(int32_t)(uint32_t)a->i[4];if(i0||i1>=VERTEX_POINTS||stride<0||(uint32_t)stride>g->environment.properties.limits.maxVertexInputBindingStride)return FGO_UNAVAILABLE;
        if(!i2)memset(&s->vertex_object[i1],0,sizeof s->vertex_object[i1]);
        else{fgo_buffer_info info={0};if(fgo_buffer_get_info(g->device,i2,&info)||a->i[3]>info.bytes)return FGO_INVALID;s->vertex_object[i1]=(range){i2,a->i[3],info.bytes-a->i[3],0,1};}
        s->vertex_strides[i1]=(uint32_t)stride; /* Object/offset remain distinct and ignored by NV unified mode. */
    }
    else if(!strcmp(name,"glVertexArrayAttribFormat")){
        /* The exact owned context probe confirms VAO0 mutation on this host.
           GLboolean consumes only the low byte of its Win64 argument. */
        uint32_t normalized=(uint8_t)a->i[4],offset=(uint32_t)a->i[5];
        if(i0||i1>=ATTRIBUTES||normalized||!((i3==0x1406&&i2>=1&&i2<=4)||(i3==0x1401&&i2==4)))return FGO_UNAVAILABLE;
        s->attribute_formats[i1]=(fgo_vk_guest_vertex_format){i2,i3,normalized,offset,s->attribute_binding[i1]};
    }
    else {g->stats.unavailable++;return FGO_UNAVAILABLE;}
    if(status)return status;
    g->stats.calls++;return FGO_OK;
}
static void capture_first_clear_present(guest_vk *g){
    /* Optional diagnostic GPU-source artifact, normalized top-left. A first
       clear-only swap is not a game frame or a frontbuffer/display capture. */
    if(g->stats.presents!=1||g->stats.draws||!g->environment.present_capture)return;
    uint64_t bytes=(uint64_t)g->environment.surface_width*g->environment.surface_height*4;
    if(!bytes||bytes>SIZE_MAX)return;uint8_t *rgba=malloc((size_t)bytes);if(!rgba)return;
    if(g->environment.present_capture(g->presentation,rgba,bytes)){free(rgba);return;}
    char path[2304];int n=snprintf(path,sizeof path,"%s/vk-default-color-clear-present.ppm",g->capture_dir);
    FILE *file=n>0&&(size_t)n<sizeof path?fopen(path,"wb"):NULL;
    if(file){int ok=fprintf(file,"P6\n%u %u\n255\n",g->environment.surface_width,g->environment.surface_height)>0;
        for(uint64_t i=0;ok&&i<bytes;i+=4)if(fwrite(rgba+i,1,3,file)!=3)ok=0;
        if(fclose(file))ok=0;if(!ok)fgo_log(g->log,2,"Clear-only GPU-source diagnostic capture failed");}
    else fgo_log(g->log,2,"Clear-only GPU-source diagnostic capture unavailable");
    free(rgba);
}
static void capture_first_render_present(guest_vk *g){
    if(!g->stats.draws||g->rendered_capture_written||!g->environment.present_capture)return;
    uint64_t bytes=(uint64_t)g->environment.surface_width*g->environment.surface_height*4;
    if(!bytes||bytes>SIZE_MAX)return;uint8_t *rgba=malloc((size_t)bytes);if(!rgba)return;
    if(g->environment.present_capture(g->presentation,rgba,bytes)){free(rgba);return;}
    char path[2304];snprintf(path,sizeof path,"%s/vk-first-guest-render-source.ppm",g->capture_dir);FILE *file=fopen(path,"wb");
    if(file){int ok=fprintf(file,"P6\n%u %u\n255\n",g->environment.surface_width,g->environment.surface_height)>0;
        for(uint64_t i=0;ok&&i<bytes;i+=4)if(fwrite(rgba+i,1,3,file)!=3)ok=0;if(fclose(file))ok=0;
        if(ok)g->rendered_capture_written=1;else fgo_log(g->log,2,"Guest-rendered GPU-source capture failed");}
    free(rgba);
}
static fgo_status stream_present(void *self){
    guest_vk *g=self;if(!g)return FGO_INVALID;
    if(g->closing||g->gpu_failed||g->presentation_failed||g->state.framebuffer)return FGO_UNAVAILABLE;
    fgo_vk_guest_texture source={0};fgo_status status=fgo_vk_guest_resources_default_color(g->resources,&source);if(status)return status;
    if(!g->environment.present_open||!g->environment.present_source||!g->environment.present_close)return FGO_UNAVAILABLE;
    if(!g->presentation){status=g->environment.present_open(g->environment.user,g->environment.get_device_proc,&g->presentation);if(status){g->presentation_failed=1;return status;}}
    status=g->environment.present_source(g->presentation,&source);if(status){g->presentation_failed=1;return status;}
    ++g->stats.presents;capture_first_clear_present(g);capture_first_render_present(g);return FGO_OK;
}
static fgo_status stream_stats(void *self,fgo_stream_stats *out){guest_vk *g=self;if(!g || !out)return FGO_INVALID;
    /* Released services keep their last measured counters during a retained
       partial close. NULL ownership is not evidence of zero creation. */
    if(g->resources){fgo_vk_guest_resource_stats resources={0};fgo_status status=fgo_vk_guest_resources_stats(g->resources,&resources);if(status)return status;
        g->stats.textures=resources.textures_created;g->stats.samplers=resources.samplers_created;g->stats.targets=resources.targets_created;
        g->stats.images=resources.images_allocated;g->stats.image_views=resources.views_created;g->stats.texture_uploads=resources.uploads;g->stats.texture_upload_bytes=resources.uploaded_bytes;g->stats.image_copies=resources.copies;g->stats.image_barriers=resources.barriers;g->stats.depth_targets=resources.depth_targets;g->stats.descriptor_pairs=resources.pairs_created;}
    if(g->shaders){fgo_vk_guest_shader_stats shaders={0};fgo_status status=fgo_vk_guest_shaders_stats(g->shaders,&shaders);if(status)return status;
        g->stats.stages_submitted=shaders.submitted;g->stats.stages_compiled=shaders.compiled;g->stats.stages_failed=shaders.failed;g->stats.shader_translations=shaders.translated;g->stats.programs_submitted=shaders.programs;g->stats.programs_linked=shaders.linked;}
    if(g->pipelines){fgo_vk_guest_pipeline_stats pipelines={0};fgo_status status=fgo_vk_guest_pipelines_stats(g->pipelines,&pipelines);if(status)return status;g->stats.pipelines=pipelines.created;}
    *out=g->stats;return FGO_OK;}
static fgo_status stream_close(void *self){
    guest_vk *g=self;fgo_status status=FGO_OK;
    if(!g->closing){fgo_stream_stats snapshot={0};status=stream_stats(g,&snapshot);if(status)return status;g->closing=1;}
    {fgo_vk_guest_present_stats p=g->presentation_stats;
        if(g->presentation){status=g->environment.present_close(g->presentation,&p);g->presentation_stats=p;if(!status)g->presentation=NULL;}
        char path[2304];snprintf(path,sizeof path,"%s/vk-present-lifetime.json",g->capture_dir);FILE *report=fopen(path,"wb");
        if(report){fprintf(report,"{\"closeStatus\":%u,\"requests\":%llu,\"acquisitions\":%llu,\"acquireCompleted\":%llu,\"submitted\":%llu,\"completed\":%llu,\"presentCallsAccepted\":%llu,\"presented\":%llu,\"failures\":%llu,\"commandPoolsCreated\":%llu,\"commandPoolsReleased\":%llu,\"renderFencesCreated\":%llu,\"renderFencesReleased\":%llu,\"acquireFencesCreated\":%llu,\"acquireFencesReleased\":%llu,\"acquireSemaphoresCreated\":%llu,\"acquireSemaphoresReleased\":%llu,\"readbackBuffersCreated\":%llu,\"readbackBuffersReleased\":%llu,\"readbackMemoriesCreated\":%llu,\"readbackMemoriesReleased\":%llu,\"pendingAcquisition\":%u,\"pendingSubmission\":%u,\"uncertainSubmission\":%u,\"failed\":%u,\"sourceWidth\":%u,\"sourceHeight\":%u,\"destinationWidth\":%u,\"destinationHeight\":%u,\"sourceYFlipped\":%u,\"scope\":\"GPU_SOURCE_PRESENTATION_NOT_GAME_SCENE_OR_FRONTBUFFER_CAPTURE\"}\n",status,
            (unsigned long long)p.requests,(unsigned long long)p.acquisitions,(unsigned long long)p.acquire_completed,(unsigned long long)p.submissions,(unsigned long long)p.completed,(unsigned long long)p.present_calls_accepted,(unsigned long long)p.presented,(unsigned long long)p.failures,
            (unsigned long long)p.command_pools_created,(unsigned long long)p.command_pools_released,(unsigned long long)p.render_fences_created,(unsigned long long)p.render_fences_released,(unsigned long long)p.acquire_fences_created,(unsigned long long)p.acquire_fences_released,
            (unsigned long long)p.acquire_semaphores_created,(unsigned long long)p.acquire_semaphores_released,(unsigned long long)p.readback_buffers_created,(unsigned long long)p.readback_buffers_released,(unsigned long long)p.readback_memories_created,(unsigned long long)p.readback_memories_released,
            p.pending_acquisition,p.pending_submission,p.uncertain_submission,p.failed,p.source_width,p.source_height,p.destination_width,p.destination_height,p.source_y_flipped);fclose(report);}if(status)return status;}
    {fgo_vk_guest_indexed_stats i=g->indexed_stats;
        if(g->indexed){status=fgo_vk_guest_indexed_close_report(g->indexed,&i);g->indexed_stats=i;if(!status)g->indexed=NULL;}
        char path[2304];snprintf(path,sizeof path,"%s/vk-indexed-lifetime.json",g->capture_dir);FILE *report=fopen(path,"wb");
        if(report){fprintf(report,"{\"closeStatus\":%u,\"requested\":%llu,\"submitted\":%llu,\"completed\":%llu,\"failed\":%llu,\"recordedDraws\":%llu,\"recordedIndices\":%llu,\"descriptorPoolsCreated\":%llu,\"descriptorPoolsReleased\":%llu,\"uniformBuffersCreated\":%llu,\"uniformBuffersReleased\":%llu,\"uniformMemoriesCreated\":%llu,\"uniformMemoriesReleased\":%llu,\"bufferPinsStarted\":%llu,\"bufferPinsEnded\":%llu,\"bufferPinsLive\":%llu,\"commandPoolsCreated\":%llu,\"commandPoolsReleased\":%llu,\"fencesCreated\":%llu,\"fencesReleased\":%llu,\"pending\":%u,\"uncertainSubmission\":%u,\"retainedFailure\":%u}\n",status,(unsigned long long)i.requested,(unsigned long long)i.submitted,(unsigned long long)i.completed,(unsigned long long)i.failed,(unsigned long long)i.draws,(unsigned long long)i.indices,(unsigned long long)i.descriptor_pools_created,(unsigned long long)i.descriptor_pools_released,(unsigned long long)i.uniform_buffers_created,(unsigned long long)i.uniform_buffers_released,(unsigned long long)i.uniform_memories_created,(unsigned long long)i.uniform_memories_released,(unsigned long long)i.buffer_pins_started,(unsigned long long)i.buffer_pins_ended,(unsigned long long)i.buffer_pins_live,(unsigned long long)i.command_pools_created,(unsigned long long)i.command_pools_released,(unsigned long long)i.fences_created,(unsigned long long)i.fences_released,i.pending,i.uncertain_submission,i.retained_failure);fclose(report);}if(status)return status;}
    if(g->draws){fgo_vk_guest_draw_stats d={0};status=fgo_vk_guest_draws_close_report(g->draws,&d);if(!status)g->draws=NULL;
        char path[2304];snprintf(path,sizeof path,"%s/vk-draw-lifetime.json",g->capture_dir);FILE *report=fopen(path,"wb");if(report){fprintf(report,"{\"closeStatus\":%u,\"requested\":%llu,\"submitted\":%llu,\"completed\":%llu,\"failed\":%llu,\"uniformBuffersCreated\":%llu,\"uniformBuffersReleased\":%llu}\n",status,(unsigned long long)d.requested,(unsigned long long)d.submitted,(unsigned long long)d.completed,(unsigned long long)d.failed,(unsigned long long)d.uniform_buffers_created,(unsigned long long)d.uniform_buffers_released);fclose(report);}if(status)return status;}
    if(g->sync){fgo_vk_guest_sync_stats s={0};status=fgo_vk_guest_sync_close_report(g->sync,&s);if(!status)g->sync=NULL;
        char path[2304];snprintf(path,sizeof path,"%s/vk-sync-lifetime.json",g->capture_dir);FILE *report=fopen(path,"wb");
        if(report){fprintf(report,"{\"closeStatus\":%u,\"tokensCreated\":%llu,\"tokensReleased\":%llu,\"tokensLive\":%llu,\"tokensDeleted\":%llu,\"submissions\":%llu,\"completed\":%llu,\"fencesCreated\":%llu,\"fencesReleased\":%llu,\"deferredLive\":%llu,\"unpublishedLive\":%llu,\"clientWaits\":%llu,\"alreadySignaled\":%llu,\"timeoutExpired\":%llu,\"conditionSatisfied\":%llu}\n",status,(unsigned long long)s.tokens_created,(unsigned long long)s.tokens_released,(unsigned long long)s.tokens_live,(unsigned long long)s.tokens_deleted,(unsigned long long)s.submissions,(unsigned long long)s.completed,(unsigned long long)s.fences_created,(unsigned long long)s.fences_released,(unsigned long long)s.deferred_live,(unsigned long long)s.unpublished_live,(unsigned long long)s.client_waits,(unsigned long long)s.already_signaled,(unsigned long long)s.timeout_expired,(unsigned long long)s.condition_satisfied);fclose(report);}if(status)return status;}
    {char path[2304];snprintf(path,sizeof path,"%s/vk-capabilities.json",g->capture_dir);FILE *report=fopen(path,"wb");
        if(report){int wrote=fprintf(report,"{\"NVXgpuMemoryInfoSupported\":false,\"dedicatedQueriesRejected\":%llu,\"availableQueriesRejected\":%llu,\"queryValuesWritten\":0,\"getErrorCalls\":%llu,\"pendingErrorAtClose\":%u}\n",(unsigned long long)g->nvx_dedicated_queries,(unsigned long long)g->nvx_available_queries,(unsigned long long)g->get_error_calls,g->gl_error);
            int closed=fclose(report);if(wrote<0||closed)fgo_log(g->log,2,"Vulkan capability diagnostic write failed");
        }else fgo_log(g->log,2,"Vulkan capability diagnostic file unavailable");}
    if(g->queries){fgo_vk_guest_query_stats q={0};status=fgo_vk_guest_queries_close_report(g->queries,&q);if(!status)g->queries=NULL;
        char path[2304];snprintf(path,sizeof path,"%s/vk-query-lifetime.json",g->capture_dir);FILE *report=fopen(path,"wb");
        if(report){fprintf(report,"{\"closeStatus\":%u,\"timestampsWritten\":%llu,\"submissions\":%llu,\"completed\":%llu,\"resultReads\":%llu,\"namesLive\":%llu,\"queriesLive\":%llu,\"queryPoolsCreated\":%llu,\"queryPoolsReleased\":%llu,\"commandPoolsCreated\":%llu,\"commandPoolsReleased\":%llu,\"fencesCreated\":%llu,\"fencesReleased\":%llu}\n",status,(unsigned long long)q.timestamps_written,(unsigned long long)q.submissions,(unsigned long long)q.completed,(unsigned long long)q.result_reads,(unsigned long long)q.names_live,(unsigned long long)q.queries_live,(unsigned long long)q.query_pools_created,(unsigned long long)q.query_pools_released,(unsigned long long)q.command_pools_created,(unsigned long long)q.command_pools_released,(unsigned long long)q.fences_created,(unsigned long long)q.fences_released);fclose(report);}if(status)return status;}
    if(g->pipelines){
        fgo_vk_guest_pipeline_stats p={0};status=fgo_vk_guest_pipelines_close_report(g->pipelines,&p);
        if(!status)g->pipelines=NULL;
        char path[2304];snprintf(path,sizeof path,"%s/vk-pipeline-lifetime.json",g->capture_dir);FILE *report=fopen(path,"wb");
        if(report){int wrote=fprintf(report,"{\"closeStatus\":%u,\"created\":%llu,\"destroyed\":%llu,\"live\":%llu,\"graphicsCreated\":%llu,\"computeCreated\":%llu,\"pipelineHandlesCreated\":%llu,\"pipelineHandlesReleased\":%llu,\"descriptorLayoutsCreated\":%llu,\"descriptorLayoutsReleased\":%llu,\"pipelineLayoutsCreated\":%llu,\"pipelineLayoutsReleased\":%llu,\"cachesCreated\":%llu,\"cachesReleased\":%llu}\n",
            status,(unsigned long long)p.created,(unsigned long long)p.destroyed,(unsigned long long)p.live,
            (unsigned long long)p.graphics_created,(unsigned long long)p.compute_created,
            (unsigned long long)p.native_pipeline_handles_created,(unsigned long long)p.native_pipeline_handles_released,
            (unsigned long long)p.descriptor_layouts_created,(unsigned long long)p.descriptor_layouts_released,
            (unsigned long long)p.pipeline_layouts_created,(unsigned long long)p.pipeline_layouts_released,
            (unsigned long long)p.caches_created,(unsigned long long)p.caches_released);
            int closed=fclose(report);if(wrote<0||closed)fgo_log(g->log,2,"Vulkan pipeline lifetime diagnostic write failed");
        }else fgo_log(g->log,2,"Vulkan pipeline lifetime diagnostic file unavailable");
        if(status)return status;
    }
    if(g->resources){
        fgo_vk_guest_resource_stats r={0};
        status=fgo_vk_guest_resources_close_report(g->resources,&r);
        /* Successful close consumes the service even if diagnostic IO fails. */
        if(!status)g->resources=NULL;
        char path[2304];snprintf(path,sizeof path,"%s/vk-resource-lifetime.json",g->capture_dir);
        FILE *report=fopen(path,"wb");
        if(report){
            int wrote=fprintf(report,
                "{\"closeStatus\":%u,\"imagesAllocated\":%llu,\"imagesReleased\":%llu,"
                "\"viewsCreated\":%llu,\"viewsReleased\":%llu,\"bufferViewsCreated\":%llu,\"bufferViewsReleased\":%llu,"
                "\"nativeSamplersCreated\":%llu,\"nativeSamplersReleased\":%llu,\"framebuffersCreated\":%llu,\"framebuffersReleased\":%llu,"
                "\"deviceMemoriesAllocated\":%llu,\"deviceMemoriesReleased\":%llu,\"texturesLive\":%llu,\"samplersLive\":%llu,\"targetsLive\":%llu,\"pairsResident\":%llu,"
                "\"defaultColorCreated\":%llu,\"defaultColorReleased\":%llu,\"defaultColorClears\":%llu}\n",
                status,(unsigned long long)r.images_allocated,(unsigned long long)r.images_released,
                (unsigned long long)r.views_created,(unsigned long long)r.views_released,
                (unsigned long long)r.buffer_views_created,(unsigned long long)r.buffer_views_released,
                (unsigned long long)r.native_samplers_created,(unsigned long long)r.native_samplers_released,
                (unsigned long long)r.framebuffers_created,(unsigned long long)r.framebuffers_released,
                (unsigned long long)r.device_memories_allocated,(unsigned long long)r.device_memories_released,
                (unsigned long long)r.textures_live,(unsigned long long)r.samplers_live,(unsigned long long)r.targets_live,(unsigned long long)r.pairs_resident,
                (unsigned long long)r.default_color_created,(unsigned long long)r.default_color_released,(unsigned long long)r.default_color_clears);
            int closed=fclose(report);if(wrote<0||closed)fgo_log(g->log,2,"Vulkan lifetime diagnostic write failed");
        }else fgo_log(g->log,2,"Vulkan lifetime diagnostic file unavailable");
        if(status)return status;
    }
    if(g->shaders){
        fgo_vk_guest_shader_stats s={0};status=fgo_vk_guest_shaders_close_report(g->shaders,&s);if(!status)g->shaders=NULL;
        char path[2304];snprintf(path,sizeof path,"%s/vk-shader-lifetime.json",g->capture_dir);FILE *report=fopen(path,"wb");
        if(report){int wrote=fprintf(report,"{\"closeStatus\":%u,\"modulesCreated\":%llu,\"modulesDestroyed\":%llu,\"modulesLive\":%llu}\n",status,(unsigned long long)s.compiled,(unsigned long long)s.modules_destroyed,(unsigned long long)s.modules_live);
            int closed=fclose(report);if(wrote<0||closed)fgo_log(g->log,2,"Vulkan shader lifetime diagnostic write failed");
        }else fgo_log(g->log,2,"Vulkan shader lifetime diagnostic file unavailable");
        if(status)return status;
    }
    free(g);return FGO_OK;
}
static fgo_status stream_open_native(void *backend,fgo_device *device,const char *vocabulary,const char *capture_dir,fgo_stream_ops *ops,void **self,PFN_vkGetDeviceProcAddr provider) {
    if(!backend || !device || !vocabulary || !capture_dir || !ops || !self)return FGO_INVALID;
    if(strcmp(vocabulary,"guest-gl45"))return FGO_UNAVAILABLE;
    guest_vk *g=calloc(1,sizeof *g);if(!g)return FGO_UNAVAILABLE;
    g->device=device;g->log=fgo_vk2_diagnostics(backend);g->state.line_width=1;g->state.color_mask=15;g->state.depth_write=1;
    g->state.depth_function=0x201;g->state.cull_face=0x405;g->state.front_face=0x901;g->state.polygon_mode=0x1b02;
    g->state.blend_source_rgb=g->state.blend_source_alpha=1;g->state.blend_equation=0x8006;
    g->state.stencil_function=0x207;g->state.stencil_mask=UINT32_MAX;g->state.stencil_fail=g->state.stencil_depth_fail=g->state.stencil_pass=0x1e00;
    g->state.clip_origin=0x8ca1;g->state.clip_depth=0x935e;
    for(uint32_t i=0;i<ATTRIBUTES;++i){g->state.attribute_binding[i]=i;g->state.attribute_formats[i]=(fgo_vk_guest_vertex_format){4,0x1406,0,0,i};}
    if(strlen(capture_dir)>=sizeof g->capture_dir){free(g);return FGO_INVALID;}snprintf(g->capture_dir,sizeof g->capture_dir,"%s",capture_dir);
    fgo_status status=fgo_vk2_guest_environment(backend,&g->environment);
    if(!status&&provider)g->environment.get_device_proc=provider;
    if(!status)status=fgo_vk_guest_resources_open(&g->environment,device,&g->resources);
    if(!status)status=fgo_vk_guest_shaders_open(&g->environment,capture_dir,&g->shaders);
    if(!status)status=fgo_vk_guest_pipelines_open(&g->environment,&g->pipelines);
    if(!status)status=fgo_vk_guest_queries_open(&g->environment,&g->queries);
    if(!status)status=fgo_vk_guest_sync_open(&g->environment,&g->sync);
    if(!status)status=fgo_vk_guest_draws_open(&g->environment,device,capture_dir,&g->draws);
    if(!status)status=fgo_vk_guest_indexed_open(&g->environment,device,capture_dir,&g->indexed);
    if(status){
        /* Partial native ownership must remain reachable if checked rollback
           cannot complete. Core bars calls on this failed creation owner. */
        fgo_status rollback=stream_close(g);
        if(rollback){*ops=(fgo_stream_ops){stream_call,stream_present,stream_stats,stream_close};*self=g;}
        return status;
    }
    fgo_log(g->log,0,"guest stream: actual Vulkan resources and shader modules; address and object states remain separate, draw/presentation require their complete native contract");
    *ops=(fgo_stream_ops){stream_call,stream_present,stream_stats,stream_close};*self=g;return FGO_OK;
}
fgo_status fgo_vk2_stream_open(void *backend,fgo_device *device,const char *vocabulary,const char *capture_dir,fgo_stream_ops *ops,void **self){
    return stream_open_native(backend,device,vocabulary,capture_dir,ops,self,NULL);
}
fgo_status fgo_vk2_stream_open_provider_fixture(void *backend,fgo_device *device,const char *directory,PFN_vkGetDeviceProcAddr provider,fgo_stream_ops *ops,void **self){
    if(!provider||fgo_device_backend(device)!=backend)return FGO_INVALID;
    return stream_open_native(backend,device,"guest-gl45",directory,ops,self,provider);
}
