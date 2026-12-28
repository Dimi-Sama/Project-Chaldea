/* Owned actual-device shader lifecycle fixture. Caller supplies a guarded,
   ignored build directory. No game source/image, draw, submission or frame. */
#include "guest_vk_shaders.h"
#include "guest_vk_pipeline.h"
#include "backend.h"
#include <stdio.h>
#include <string.h>
#define PTR(p) ((uint64_t)(uintptr_t)(p))
#define CHECK(x) do{if(!(x)){fprintf(stderr,"owned Vulkan shader line %d: %s\n",__LINE__,#x);goto failed;}++checks;}while(0)
static const char vertex_source[]=
    "#version 430\nvoid main(){const vec2 p[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3));"
    "gl_Position=vec4(p[gl_VertexID],0,1);}\n";
static const char fragment_source[]=
    "#version 430\nlayout(location=0)out vec4 owned_color;"
    "void main(){owned_color=vec4(0.25,0.5,0.75,1);}\n";
static const char *const variant_sources[]={
    "#version 430\nout OwnedData{vec2 coordinate;}owned_out;void main(){owned_out.coordinate=vec2(float(gl_VertexID),0.5);gl_Position=vec4(0,0,0,1);}\n",
    "#version 430\nout OwnedData{vec4 coordinate;}owned_out;void main(){owned_out.coordinate=vec4(float(gl_VertexID),0.5,0,1);gl_Position=vec4(0,0,0,1);}\n",
    "#version 430\nlayout(binding=0)uniform sampler2D owned_sampler;in OwnedData{vec4 coordinate;}frg;layout(location=0)out vec4 owned_color;void main(){owned_color=textureLod(owned_sampler,frg.coordinate.xy,0.f);}\n"
};
static const char *const uniform_sources[]={
    "#version 430\nlayout(location=3)uniform vec4 owned_values[2];void main(){gl_Position=owned_values[0]+owned_values[1];}\n",
    "#version 430\nlayout(location=1)uniform float owned_gain;layout(location=3)uniform vec4 owned_values[2];layout(location=9)uniform ivec4 owned_integer;layout(location=0)out vec4 owned_color;void main(){owned_color=owned_values[0]+owned_values[1]+vec4(owned_gain)+vec4(owned_integer);}\n",
    "#version 430\nlayout(location=3)uniform ivec4 owned_values[2];layout(location=0)out vec4 owned_color;void main(){owned_color=vec4(owned_values[0]+owned_values[1]);}\n"
};
static const char host_token_vertex[]=
    "#version 440\nout VertexData{vec4 font_color;vec4 edge_color;vec2 texcoord;}owned_out;"
    "void main(){owned_out.font_color=vec4(1);owned_out.edge_color=vec4(0);owned_out.texcoord=vec2(float(gl_VertexID)*0.1);gl_Position=vec4(0,0,0,1);}\n";
static const char host_token_fragment[]=
    "#version 440\n#extension GL_NV_gpu_shader5:enable\nlayout(location=0)uniform vec4 g_constants[1];"
    "in VertexData{vec4 font_color;vec4 edge_color;vec2 texcoord;}frg;layout(location=0)out vec4 result;"
    "void main(){uint64_t texture_handle=packUint2x32(floatBitsToUint(g_constants[0].xy));"
    "result=vec4(texture(sampler2D(texture_handle),frg.texcoord).a);"
    "result+=vec4(textureOffset(sampler2D(texture_handle),frg.texcoord,ivec2(-1,0)).a);}\n";
static const char host_size_vertex[]=
    "#version 430\n#extension GL_NV_gpu_shader5:enable\n#extension GL_ARB_shader_draw_parameters:enable\n"
    "layout(location=0)uniform vec4 g_constants[1];void main(){"
    "vec2 size=vec2(textureSize(sampler2D(packUint2x32(floatBitsToUint(g_constants[0].xy))),0));"
    "gl_Position=vec4(size,float(gl_BaseInstanceARB),1.0);}\n";
static const char cross_token_vertex[]=
    "#version 430\n#extension GL_NV_gpu_shader5:enable\n#extension GL_ARB_shader_draw_parameters:enable\n"
    "layout(location=0)uniform vec4 g_constants[1];out VertexData{vec4 color;vec4 texcoord;flat ivec2 material_params;}owned_out;"
    "void main(){vec2 size=vec2(textureSize(sampler2D(packUint2x32(floatBitsToUint(g_constants[0].xy))),0));"
    "owned_out.color=vec4(1);owned_out.texcoord=vec4(size*0.001,size*0.002);owned_out.material_params=ivec2(gl_BaseInstanceARB&1,0);"
    "gl_Position=vec4(size,float(gl_BaseInstanceARB),1.0);}\n";
static const char cross_token_fragment[]=
    "#version 430\n#extension GL_NV_gpu_shader5:enable\nlayout(location=0)uniform vec4 g_constants[1];"
    "in VertexData{vec4 color;vec4 texcoord;flat ivec2 material_params;}frg;layout(location=0)out vec4 result;"
    "void main(){result=frg.color;const int texture_count=frg.material_params.x;if(1==texture_count){"
    "uint64_t map_sampler=packUint2x32(floatBitsToUint(g_constants[0].xy));"
    "vec4 t=textureLod(sampler2D(map_sampler),frg.texcoord.xy,0.f);"
    "const float sa=textureLod(sampler2D(map_sampler),frg.texcoord.zw,0.f).a;result=t+vec4(sa);}}\n";
static void diagnostic(void *user,uint32_t severity,const char *message){(void)user;if(severity)fprintf(stderr,"shader fixture[%u]: %s\n",severity,message);}
static fgo_status command(fgo_vk_guest_shaders *g,const char *name,fgo_stream_args a,uint64_t *result){
    uint32_t handled=0;uint64_t local=0;fgo_status s=fgo_vk_guest_shaders_call(g,name,&a,&local,&handled);
    if(result)*result=local;return handled?s:FGO_UNAVAILABLE;
}
static fgo_status compile_owned(fgo_vk_guest_shaders *g,uint32_t id,const char *text){
    int32_t bytes=(int32_t)strlen(text);fgo_stream_args a={{id,1,PTR(&text),PTR(&bytes)},{0}};
    fgo_status s=command(g,"glShaderSource",a,NULL);if(s)return s;
    a=(fgo_stream_args){{id},{0}};return command(g,"glCompileShader",a,NULL);
}
static fgo_status program_value(fgo_vk_guest_shaders *g,uint32_t id,uint32_t field,int32_t *out){
    fgo_stream_args a={{id,field,PTR(out)},{0}};return command(g,"glGetProgramiv",a,NULL);
}
static fgo_status update4(fgo_vk_guest_shaders *g,uint32_t id,int32_t location,int32_t count,const void *values){
    fgo_stream_args a={{(uint32_t)location,(uint32_t)count,PTR(values)},{0}};uint64_t result=0;uint32_t handled=0;
    fgo_status s=fgo_vk_guest_shaders_uniform_call(g,id,"glUniform4fv",&a,&result,&handled);return handled?s:FGO_UNAVAILABLE;
}
/* Malformed-sidecar tests touch only these freshly compiled OWNED artifacts. */
static int read_owned_layout(const char *path,char *out,size_t capacity){
    FILE *f=fopen(path,"rb");if(!f)return 0;size_t n=fread(out,1,capacity-1,f);int extra=fgetc(f),bad=ferror(f);
    if(fclose(f))bad=1;if(extra!=EOF||bad)return 0;out[n]=0;return 1;
}
static int write_owned_layout(const char *path,const char *text){
    FILE *f=fopen(path,"wb");if(!f)return 0;size_t n=strlen(text),written=fwrite(text,1,n,f);int closed=fclose(f);return written==n&&!closed;
}
int main(int argc,char **argv){
    unsigned checks=0;int result=1;fgo_device *device=NULL;fgo_vk_guest_shaders *shaders=NULL;fgo_vk_guest_pipelines *pipelines=NULL;fgo_stream *stream=NULL;
    fgo_vk_guest_environment env={0};fgo_vk_guest_shader_stats stats={0};fgo_vk_guest_pipeline_stats pipeline_stats={0};
    uint64_t vertex=0,fragment=0,program=0;int32_t value=-1;
    CHECK(argc==2);
    fgo_device_desc desc={64,64,4096,4096,NULL,NULL,{diagnostic,NULL}};
    CHECK(fgo_device_create(2,&desc,&device)==FGO_OK);
    CHECK(fgo_vk2_guest_environment(fgo_device_backend(device),&env)==FGO_OK && env.device && env.default_render_pass);
    CHECK(fgo_vk_guest_shaders_open(&env,argv[1],&shaders)==FGO_OK);
    CHECK(fgo_vk_guest_pipelines_open(&env,&pipelines)==FGO_OK);
    fgo_stream_args a={{0x8b31},{0}};CHECK(command(shaders,"glCreateShader",a,&vertex)==FGO_OK && vertex);
    a=(fgo_stream_args){0};CHECK(command(shaders,"glCreateProgram",a,&program)==FGO_OK && program!=vertex);
    a=(fgo_stream_args){{0x8b30},{0}};CHECK(command(shaders,"glCreateShader",a,&fragment)==FGO_OK && fragment!=vertex && fragment!=program);
    /* Wrong object kinds must not zero the supplied info-log buffer/length. */
    char log[8]="canary";int32_t length=123;
    a=(fgo_stream_args){{program,sizeof log,PTR(&length),PTR(log)},{0}};
    CHECK(command(shaders,"glGetShaderInfoLog",a,NULL)==FGO_INVALID && length==123 && !strcmp(log,"canary"));
    a.i[0]=vertex;CHECK(command(shaders,"glGetProgramInfoLog",a,NULL)==FGO_INVALID && length==123 && !strcmp(log,"canary"));
    CHECK(compile_owned(shaders,(uint32_t)vertex,vertex_source)==FGO_OK);
    CHECK(compile_owned(shaders,(uint32_t)fragment,fragment_source)==FGO_OK);
    a=(fgo_stream_args){{vertex,0x8b81,PTR(&value)},{0}};
    CHECK(command(shaders,"glGetShaderiv",a,NULL)==FGO_OK && value==1);
    a.i[0]=fragment;value=-1;CHECK(command(shaders,"glGetShaderiv",a,NULL)==FGO_OK && value==1);
    CHECK(fgo_vk_guest_shaders_stats(shaders,&stats)==FGO_OK && stats.compiled==2 && stats.modules_live==2 && !stats.failed);
    a=(fgo_stream_args){{program,vertex},{0}};CHECK(command(shaders,"glAttachShader",a,NULL)==FGO_OK);
    a.i[1]=fragment;CHECK(command(shaders,"glAttachShader",a,NULL)==FGO_OK);
    a=(fgo_stream_args){{program},{0}};CHECK(command(shaders,"glLinkProgram",a,NULL)==FGO_OK);
    CHECK(program_value(shaders,(uint32_t)program,0x8b82,&value)==FGO_OK && !value);
    CHECK(fgo_vk_guest_shaders_mark_validated(shaders,(uint32_t)program)==FGO_INVALID);
    VkPipelineShaderStageCreateInfo stages[2]={{0},{0}};const char *layouts[2]={0};uint32_t count=0,layout_count=0;
    CHECK(fgo_vk_guest_shaders_stages(shaders,(uint32_t)program,stages,1,&count)==FGO_INVALID);
    CHECK(fgo_vk_guest_shaders_stages(shaders,(uint32_t)program,stages,2,&count)==FGO_OK && count==2 &&
          stages[0].stage==VK_SHADER_STAGE_VERTEX_BIT && stages[1].stage==VK_SHADER_STAGE_FRAGMENT_BIT && stages[0].module && stages[1].module && stages[0].module!=stages[1].module);
    CHECK(fgo_vk_guest_shaders_layouts(shaders,(uint32_t)program,layouts,2,&layout_count)==FGO_OK && layout_count==2 && layouts[0] && layouts[1]);
    /* Initial GL state, for native validation only; no vertex bindings or data. */
    fgo_vk_guest_pipeline_state state={0};state.version=1;state.capabilities=1u<<8;state.topology=4;
    state.depth_write=1;state.depth_function=0x201;state.cull_face=0x405;state.front_face=0x901;state.polygon_mode=0x1b02;
    state.blend_source_rgb=state.blend_source_alpha=1;state.blend_equation=0x8006;
    state.stencil_function=0x207;state.stencil_mask=UINT32_MAX;state.stencil_fail=state.stencil_depth_fail=state.stencil_pass=0x1e00;
    state.color_mask=15;state.line_width=1;state.clip_origin=0x8ca1;state.clip_depth=0x935e;state.validation_only=1;
    fgo_vk_guest_pipeline_receipt receipt={0};
#define VALIDATE() fgo_vk_guest_pipelines_validate(pipelines,(uint32_t)program,stages,count,layouts,&state,env.default_render_pass,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_D32_SFLOAT,VK_SAMPLE_COUNT_1_BIT,&receipt)
    CHECK(VALIDATE()==FGO_OK && receipt.pipeline && receipt.layout && receipt.validation_only && !receipt.draw_ready && receipt.program==program);
    VkPipeline native=receipt.pipeline;
    CHECK(fgo_vk_guest_shaders_mark_linked(shaders,(uint32_t)program)==FGO_OK);
    CHECK(program_value(shaders,(uint32_t)program,0x8b82,&value)==FGO_OK && value==1);
    CHECK(program_value(shaders,(uint32_t)program,0x8b83,&value)==FGO_OK && !value);
    CHECK(VALIDATE()==FGO_OK && receipt.pipeline==native && receipt.validation_only && !receipt.draw_ready);
    CHECK(fgo_vk_guest_shaders_mark_validated(shaders,(uint32_t)program)==FGO_OK);
    CHECK(program_value(shaders,(uint32_t)program,0x8b83,&value)==FGO_OK && value==1);
    CHECK(fgo_vk_guest_pipelines_stats(pipelines,&pipeline_stats)==FGO_OK && pipeline_stats.created==1 && pipeline_stats.cache_hits==1 && pipeline_stats.live==1);
    a=(fgo_stream_args){{vertex},{0}};CHECK(command(shaders,"glDeleteShader",a,NULL)==FGO_OK);
    a.i[0]=fragment;CHECK(command(shaders,"glDeleteShader",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_shaders_stats(shaders,&stats)==FGO_OK && stats.modules_live==2 && stats.deleted==0);
    CHECK(fgo_vk_guest_shaders_stages(shaders,(uint32_t)program,stages,2,&count)==FGO_OK && count==2 && stages[0].module && stages[1].module);
    CHECK(fgo_vk_guest_pipelines_forget(pipelines,(uint32_t)program)==FGO_OK);
    CHECK(fgo_vk_guest_pipelines_stats(pipelines,&pipeline_stats)==FGO_OK && pipeline_stats.live==0 && pipeline_stats.destroyed==1);
    a=(fgo_stream_args){{program},{0}};CHECK(command(shaders,"glDeleteProgram",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_shaders_stats(shaders,&stats)==FGO_OK && stats.modules_live==0 && stats.deleted==2 && stats.linked==1);
    CHECK(fgo_vk_guest_shaders_stages(shaders,(uint32_t)program,stages,2,&count)==FGO_INVALID);
    CHECK(fgo_vk_guest_pipelines_close(pipelines)==FGO_OK);pipelines=NULL;
    CHECK(fgo_vk_guest_shaders_close(shaders)==FGO_OK);shaders=NULL;
    /* Fresh service: original VS2, VS4, shared FS4 plus one program-owned variant. */
    CHECK(fgo_vk_guest_shaders_open(&env,argv[1],&shaders)==FGO_OK);
    CHECK(fgo_vk_guest_pipelines_open(&env,&pipelines)==FGO_OK);
    uint64_t variant_shaders[3]={0},variant_programs[2]={0};
    VkPipelineShaderStageCreateInfo variant_stages[2][2]={0};const char *variant_layouts[2][2]={0};
    for(unsigned i=0;i<3;i++){
        a=(fgo_stream_args){{i<2?0x8b31:0x8b30},{0}};CHECK(command(shaders,"glCreateShader",a,&variant_shaders[i])==FGO_OK && variant_shaders[i]);
        CHECK(compile_owned(shaders,(uint32_t)variant_shaders[i],variant_sources[i])==FGO_OK);
    }
    for(unsigned i=0;i<2;i++){
        a=(fgo_stream_args){0};CHECK(command(shaders,"glCreateProgram",a,&variant_programs[i])==FGO_OK);
        a=(fgo_stream_args){{variant_programs[i],variant_shaders[i]},{0}};CHECK(command(shaders,"glAttachShader",a,NULL)==FGO_OK);
        a.i[1]=variant_shaders[2];CHECK(command(shaders,"glAttachShader",a,NULL)==FGO_OK);
        a=(fgo_stream_args){{variant_programs[i]},{0}};CHECK(command(shaders,"glLinkProgram",a,NULL)==FGO_OK);
        CHECK(program_value(shaders,(uint32_t)variant_programs[i],0x8b82,&value)==FGO_OK && !value);
        CHECK(fgo_vk_guest_shaders_stages(shaders,(uint32_t)variant_programs[i],variant_stages[i],2,&count)==FGO_OK && count==2);
    }
    VkShaderModule original_fragment=variant_stages[1][1].module,original_vertex=variant_stages[0][0].module;
    CHECK(original_fragment && variant_stages[0][1].module==original_fragment);
    CHECK(fgo_vk_guest_shaders_prepare_link(shaders,(uint32_t)variant_programs[0])==FGO_OK);
    CHECK(fgo_vk_guest_shaders_stages(shaders,(uint32_t)variant_programs[0],variant_stages[0],2,&count)==FGO_OK && variant_stages[0][0].module==original_vertex && variant_stages[0][1].module!=original_fragment);
    CHECK(fgo_vk_guest_shaders_prepare_link(shaders,(uint32_t)variant_programs[1])==FGO_OK);
    CHECK(fgo_vk_guest_shaders_stages(shaders,(uint32_t)variant_programs[1],variant_stages[1],2,&count)==FGO_OK && variant_stages[1][1].module==original_fragment);
    CHECK(fgo_vk_guest_shaders_stats(shaders,&stats)==FGO_OK && stats.submitted==3 && stats.compiled==4 && stats.modules_live==4 && !stats.modules_destroyed);
    for(unsigned i=0;i<2;i++){
        CHECK(fgo_vk_guest_shaders_layouts(shaders,(uint32_t)variant_programs[i],variant_layouts[i],2,&layout_count)==FGO_OK && layout_count==2);
        CHECK(program_value(shaders,(uint32_t)variant_programs[i],0x8b82,&value)==FGO_OK && !value);
        CHECK(fgo_vk_guest_pipelines_validate(pipelines,(uint32_t)variant_programs[i],variant_stages[i],2,variant_layouts[i],&state,env.default_render_pass,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_D32_SFLOAT,VK_SAMPLE_COUNT_1_BIT,&receipt)==FGO_OK && receipt.pipeline && receipt.validation_only && !receipt.draw_ready);
        CHECK(fgo_vk_guest_shaders_mark_linked(shaders,(uint32_t)variant_programs[i])==FGO_OK);
        CHECK(program_value(shaders,(uint32_t)variant_programs[i],0x8b82,&value)==FGO_OK && value==1);
    }
    CHECK(strcmp(variant_layouts[0][1],variant_layouts[1][1])!=0);
    a=(fgo_stream_args){{variant_shaders[2]},{0}};CHECK(command(shaders,"glDeleteShader",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_shaders_stats(shaders,&stats)==FGO_OK && stats.modules_live==4 && !stats.modules_destroyed);
    CHECK(fgo_vk_guest_pipelines_forget(pipelines,(uint32_t)variant_programs[0])==FGO_OK);
    a=(fgo_stream_args){{variant_programs[0]},{0}};CHECK(command(shaders,"glDeleteProgram",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_shaders_stats(shaders,&stats)==FGO_OK && stats.modules_live==3 && stats.modules_destroyed==1);
    CHECK(fgo_vk_guest_shaders_stages(shaders,(uint32_t)variant_programs[1],variant_stages[1],2,&count)==FGO_OK && variant_stages[1][1].module==original_fragment);
    CHECK(fgo_vk_guest_pipelines_stats(pipelines,&pipeline_stats)==FGO_OK && pipeline_stats.live==1 && pipeline_stats.destroyed==1);
    CHECK(fgo_vk_guest_pipelines_forget(pipelines,(uint32_t)variant_programs[1])==FGO_OK);
    a=(fgo_stream_args){{variant_programs[1]},{0}};CHECK(command(shaders,"glDeleteProgram",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_shaders_stats(shaders,&stats)==FGO_OK && stats.modules_live==2 && stats.modules_destroyed==2);
    CHECK(fgo_vk_guest_pipelines_close(pipelines)==FGO_OK);pipelines=NULL;
    CHECK(fgo_vk_guest_shaders_close_report(shaders,&stats)==FGO_OK);shaders=NULL;
    CHECK(stats.submitted==3 && stats.compiled==4 && stats.modules_destroyed==4 && !stats.modules_live);
    /* Shared modules retain independent program-owned GL values. Two stages
       use location3 at different std140 offsets; expected bytes are independent. */
    CHECK(fgo_vk_guest_shaders_open(&env,argv[1],&shaders)==FGO_OK);
    CHECK(fgo_vk_guest_pipelines_open(&env,&pipelines)==FGO_OK);
    uint64_t uniform_shaders[3]={0},uniform_programs[3]={0};
    for(unsigned i=0;i<3;i++){
        a=(fgo_stream_args){{i?0x8b30:0x8b31},{0}};CHECK(command(shaders,"glCreateShader",a,&uniform_shaders[i])==FGO_OK);
        CHECK(compile_owned(shaders,(uint32_t)uniform_shaders[i],uniform_sources[i])==FGO_OK);
    }
    for(unsigned i=0;i<3;i++){
        a=(fgo_stream_args){0};CHECK(command(shaders,"glCreateProgram",a,&uniform_programs[i])==FGO_OK);
        a=(fgo_stream_args){{uniform_programs[i],uniform_shaders[0]},{0}};CHECK(command(shaders,"glAttachShader",a,NULL)==FGO_OK);
        a.i[1]=uniform_shaders[i==2?2:1];CHECK(command(shaders,"glAttachShader",a,NULL)==FGO_OK);
        a=(fgo_stream_args){{uniform_programs[i]},{0}};CHECK(command(shaders,"glLinkProgram",a,NULL)==FGO_OK);
        CHECK(fgo_vk_guest_shaders_stages(shaders,(uint32_t)uniform_programs[i],stages,2,&count)==FGO_OK && count==2);
        CHECK(fgo_vk_guest_shaders_layouts(shaders,(uint32_t)uniform_programs[i],layouts,2,&layout_count)==FGO_OK && layout_count==2);
        CHECK(fgo_vk_guest_pipelines_validate(pipelines,(uint32_t)uniform_programs[i],stages,2,layouts,&state,env.default_render_pass,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_D32_SFLOAT,VK_SAMPLE_COUNT_1_BIT,&receipt)==FGO_OK);
        fgo_status linked=fgo_vk_guest_shaders_mark_linked(shaders,(uint32_t)uniform_programs[i]);CHECK(linked==(i==2?FGO_UNAVAILABLE:FGO_OK));
    }
    fgo_vk_guest_uniform_storage vertex_values={0},fragment_values={0},other_values={0};uint8_t expected_vertex[32]={0},expected_fragment[64]={0};
    uint32_t selected=(uint32_t)uniform_programs[0];
    CHECK(fgo_vk_guest_shaders_use_program(shaders,selected)==FGO_OK && fgo_vk_guest_shaders_use_program(shaders,0)==FGO_OK);
    CHECK(fgo_vk_guest_shaders_use_program(shaders,UINT32_MAX)==FGO_INVALID && fgo_vk_guest_shaders_use_program(shaders,(uint32_t)uniform_programs[2])==FGO_INVALID);
    CHECK(fgo_vk_guest_shaders_uniforms(shaders,(uint32_t)uniform_programs[2],VK_SHADER_STAGE_VERTEX_BIT,&other_values)==FGO_INVALID);
    CHECK(program_value(shaders,(uint32_t)uniform_programs[2],0x8b82,&value)==FGO_OK && !value);
    CHECK(fgo_vk_guest_shaders_uniforms(shaders,selected,VK_SHADER_STAGE_VERTEX_BIT,&vertex_values)==FGO_OK && vertex_values.initialized && vertex_values.set==3 && vertex_values.binding==0 && vertex_values.byte_count==32 && !vertex_values.revision);
    CHECK(fgo_vk_guest_shaders_uniforms(shaders,selected,VK_SHADER_STAGE_FRAGMENT_BIT,&fragment_values)==FGO_OK && fragment_values.initialized && fragment_values.set==3 && fragment_values.binding==1 && fragment_values.byte_count==64 && !fragment_values.revision);
    CHECK(vertex_values.native_byte_count==32 && vertex_values.native_descriptor_present && fragment_values.native_byte_count==64 && fragment_values.native_descriptor_present);
    CHECK(!memcmp(vertex_values.data,expected_vertex,32) && !memcmp(fragment_values.data,expected_fragment,64));
    CHECK(update4(shaders,selected,-1,17,(void*)(uintptr_t)1)==FGO_OK && update4(shaders,selected,3,0,(void*)(uintptr_t)1)==FGO_OK);
    CHECK(update4(shaders,selected,-2,0,NULL)==FGO_INVALID && update4(shaders,selected,3,-1,NULL)==FGO_INVALID);
    CHECK(update4(shaders,0,-1,0,NULL)==FGO_INVALID);
    CHECK(update4(shaders,selected,2,1,(void*)(uintptr_t)1)==FGO_UNAVAILABLE && update4(shaders,selected,9,1,(void*)(uintptr_t)1)==FGO_UNAVAILABLE);
    CHECK(update4(shaders,selected,4,2,(void*)(uintptr_t)1)==FGO_INVALID && update4(shaders,selected,3,INT32_MAX,(void*)(uintptr_t)1)==FGO_INVALID);
    CHECK(!memcmp(vertex_values.data,expected_vertex,32) && !memcmp(fragment_values.data,expected_fragment,64));
    float uploaded[8]={1.25f,-2.5f,3.75f,4.5f,-5.25f,6.5f,-7.75f,8.0f};
    CHECK(update4(shaders,selected,3,2,uploaded)==FGO_OK);
    memcpy(expected_vertex,uploaded,32);memcpy(expected_fragment+16,uploaded,32);
    CHECK(!memcmp(vertex_values.data,expected_vertex,32) && !memcmp(fragment_values.data,expected_fragment,64));
    CHECK(fgo_vk_guest_shaders_uniforms(shaders,selected,VK_SHADER_STAGE_VERTEX_BIT,&vertex_values)==FGO_OK && vertex_values.revision==1);
    CHECK(fgo_vk_guest_shaders_uniforms(shaders,(uint32_t)uniform_programs[1],VK_SHADER_STAGE_VERTEX_BIT,&other_values)==FGO_OK && other_values.data!=vertex_values.data && !other_values.revision);
    uint8_t zeros[64]={0};CHECK(!memcmp(other_values.data,zeros,32));
    float replacement[4]={9,10,11,12};CHECK(update4(shaders,selected,4,1,replacement)==FGO_OK);
    memcpy(expected_vertex+16,replacement,16);memcpy(expected_fragment+32,replacement,16);
    CHECK(!memcmp(vertex_values.data,expected_vertex,32) && !memcmp(fragment_values.data,expected_fragment,64));
    CHECK(update4(shaders,selected,3,2,vertex_values.data)==FGO_OK && !memcmp(vertex_values.data,expected_vertex,32));
    CHECK(fgo_vk_guest_shaders_mark_linked(shaders,selected)==FGO_OK && !memcmp(vertex_values.data,expected_vertex,32));
    uint32_t handled=99;uint64_t untouched=UINT64_MAX;a=(fgo_stream_args){{9,1,PTR(uploaded)},{0}};
    CHECK(fgo_vk_guest_shaders_uniform_call(shaders,selected,"glUniform1i",&a,&untouched,&handled)==FGO_UNAVAILABLE && !handled && untouched==UINT64_MAX);
    for(unsigned i=0;i<3;i++){
        CHECK(fgo_vk_guest_pipelines_forget(pipelines,(uint32_t)uniform_programs[i])==FGO_OK);
        a=(fgo_stream_args){{uniform_programs[i]},{0}};CHECK(command(shaders,"glDeleteProgram",a,NULL)==FGO_OK);
    }
    CHECK(fgo_vk_guest_shaders_uniforms(shaders,selected,VK_SHADER_STAGE_VERTEX_BIT,&vertex_values)==FGO_INVALID);
    CHECK(fgo_vk_guest_pipelines_close(pipelines)==FGO_OK);pipelines=NULL;
    CHECK(fgo_vk_guest_shaders_close_report(shaders,&stats)==FGO_OK);shaders=NULL;
    CHECK(stats.modules_live==0 && stats.modules_destroyed==3 && stats.compiled==3);
    /* A fixed sampler alias drops the native UBO, while original GL token
       storage remains 16 bytes. Pipeline creation proves modules only, not sampling. */
    CHECK(fgo_vk_guest_shaders_open(&env,argv[1],&shaders)==FGO_OK);
    CHECK(fgo_vk_guest_pipelines_open(&env,&pipelines)==FGO_OK);
    uint64_t token_vertex=0,token_fragment=0,token_programs[2]={0};
    a=(fgo_stream_args){{0x8b31},{0}};CHECK(command(shaders,"glCreateShader",a,&token_vertex)==FGO_OK);
    a.i[0]=0x8b30;CHECK(command(shaders,"glCreateShader",a,&token_fragment)==FGO_OK);
    CHECK(compile_owned(shaders,(uint32_t)token_vertex,host_token_vertex)==FGO_OK);
    CHECK(compile_owned(shaders,(uint32_t)token_fragment,host_token_fragment)==FGO_OK);
    for(unsigned i=0;i<2;i++){
        a=(fgo_stream_args){0};CHECK(command(shaders,"glCreateProgram",a,&token_programs[i])==FGO_OK);
        a=(fgo_stream_args){{token_programs[i],token_vertex},{0}};CHECK(command(shaders,"glAttachShader",a,NULL)==FGO_OK);
        a.i[1]=token_fragment;CHECK(command(shaders,"glAttachShader",a,NULL)==FGO_OK);
        a=(fgo_stream_args){{token_programs[i]},{0}};CHECK(command(shaders,"glLinkProgram",a,NULL)==FGO_OK);
    }
    uint32_t token_program=(uint32_t)token_programs[0];
    CHECK(fgo_vk_guest_shaders_stages(shaders,token_program,stages,2,&count)==FGO_OK && count==2);
    CHECK(fgo_vk_guest_shaders_layouts(shaders,token_program,layouts,2,&layout_count)==FGO_OK && layout_count==2);
    CHECK(fgo_vk_guest_pipelines_validate(pipelines,token_program,stages,2,layouts,&state,env.default_render_pass,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_D32_SFLOAT,VK_SAMPLE_COUNT_1_BIT,&receipt)==FGO_OK && receipt.pipeline && receipt.validation_only && !receipt.draw_ready);
    CHECK(fgo_vk_guest_shaders_mark_linked(shaders,token_program)==FGO_OK);
    fgo_vk_guest_uniform_storage token_values={0};
    CHECK(fgo_vk_guest_shaders_uniforms(shaders,token_program,VK_SHADER_STAGE_FRAGMENT_BIT,&token_values)==FGO_OK && token_values.byte_count==16 && !token_values.native_byte_count && !token_values.native_descriptor_present && token_values.initialized && token_values.set==3 && token_values.binding==1);
    CHECK(!memcmp(token_values.data,zeros,16));
    uint32_t token_words[4]={0x89abcdef,0xfedcba98,0x01238787,0x76543210};
    CHECK(update4(shaders,token_program,0,1,token_words)==FGO_OK && !memcmp(token_values.data,token_words,16));
    uint64_t full_token=0;memcpy(&full_token,token_values.data,8);CHECK(full_token==UINT64_C(0xfedcba9889abcdef));
    CHECK(update4(shaders,token_program,0,2,(void*)(uintptr_t)1)==FGO_INVALID && !memcmp(token_values.data,token_words,16));
    char original_layout[8192],malformed_layout[8192];CHECK(read_owned_layout(layouts[1],original_layout,sizeof original_layout));
    memcpy(malformed_layout,original_layout,strlen(original_layout)+1);char *host_row=strstr(malformed_layout,"HOST_TOKEN_STORAGE\t1\t0\t1\t16\t16\tfloat\t4\t4\tg_constants");CHECK(host_row);
    host_row[strlen("HOST_TOKEN_STORAGE\t")]='9';CHECK(write_owned_layout(layouts[1],malformed_layout));
    CHECK(fgo_vk_guest_shaders_mark_linked(shaders,(uint32_t)token_programs[1])==FGO_UNAVAILABLE);
    CHECK(fgo_vk_guest_shaders_use_program(shaders,(uint32_t)token_programs[1])==FGO_INVALID && !memcmp(token_values.data,token_words,16));
    CHECK(write_owned_layout(layouts[1],original_layout));
    for(unsigned i=0;i<2;i++){
        if(!i)CHECK(fgo_vk_guest_pipelines_forget(pipelines,(uint32_t)token_programs[i])==FGO_OK);
        a=(fgo_stream_args){{token_programs[i]},{0}};CHECK(command(shaders,"glDeleteProgram",a,NULL)==FGO_OK);
    }
    CHECK(fgo_vk_guest_pipelines_close(pipelines)==FGO_OK);pipelines=NULL;
    CHECK(fgo_vk_guest_shaders_close_report(shaders,&stats)==FGO_OK);shaders=NULL;
    CHECK(stats.modules_live==0 && stats.modules_destroyed==2);
    /* Vertex textureSize and native BaseInstance compile, while its GL token
       remains host-only. No descriptor binding, size query execution or draw. */
    CHECK(fgo_vk_guest_shaders_open(&env,argv[1],&shaders)==FGO_OK);
    CHECK(fgo_vk_guest_pipelines_open(&env,&pipelines)==FGO_OK);
    uint64_t size_vertex=0,size_fragment=0,size_programs[2]={0};
    a=(fgo_stream_args){{0x8b31},{0}};CHECK(command(shaders,"glCreateShader",a,&size_vertex)==FGO_OK);
    a.i[0]=0x8b30;CHECK(command(shaders,"glCreateShader",a,&size_fragment)==FGO_OK);
    CHECK(compile_owned(shaders,(uint32_t)size_vertex,host_size_vertex)==FGO_OK);
    CHECK(compile_owned(shaders,(uint32_t)size_fragment,fragment_source)==FGO_OK);
    for(unsigned i=0;i<2;i++){
        a=(fgo_stream_args){0};CHECK(command(shaders,"glCreateProgram",a,&size_programs[i])==FGO_OK);
        a=(fgo_stream_args){{size_programs[i],size_vertex},{0}};CHECK(command(shaders,"glAttachShader",a,NULL)==FGO_OK);
        a.i[1]=size_fragment;CHECK(command(shaders,"glAttachShader",a,NULL)==FGO_OK);
        a=(fgo_stream_args){{size_programs[i]},{0}};CHECK(command(shaders,"glLinkProgram",a,NULL)==FGO_OK);
    }
    uint32_t size_program=(uint32_t)size_programs[0];
    CHECK(fgo_vk_guest_shaders_stages(shaders,size_program,stages,2,&count)==FGO_OK && count==2);
    CHECK(fgo_vk_guest_shaders_layouts(shaders,size_program,layouts,2,&layout_count)==FGO_OK && layout_count==2);
    CHECK(fgo_vk_guest_pipelines_validate(pipelines,size_program,stages,2,layouts,&state,env.default_render_pass,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_D32_SFLOAT,VK_SAMPLE_COUNT_1_BIT,&receipt)==FGO_OK && receipt.pipeline && receipt.validation_only && !receipt.draw_ready);
    CHECK(fgo_vk_guest_shaders_mark_linked(shaders,size_program)==FGO_OK);
    fgo_vk_guest_uniform_storage size_values={0};
    CHECK(fgo_vk_guest_shaders_uniforms(shaders,size_program,VK_SHADER_STAGE_VERTEX_BIT,&size_values)==FGO_OK && size_values.initialized && size_values.set==3 && size_values.binding==0 && size_values.byte_count==16 && !size_values.native_byte_count && !size_values.native_descriptor_present);
    CHECK(!memcmp(size_values.data,zeros,16));
    CHECK(fgo_vk_guest_shaders_uniforms(shaders,size_program,VK_SHADER_STAGE_FRAGMENT_BIT,&other_values)==FGO_OK && !other_values.byte_count && !other_values.native_byte_count && !other_values.native_descriptor_present);
    uint32_t size_words[4]={0x76543210,0xfedcba98,0x13579bdf,0x2468ace0};
    CHECK(update4(shaders,size_program,0,1,size_words)==FGO_OK && !memcmp(size_values.data,size_words,16));
    memcpy(&full_token,size_values.data,8);CHECK(full_token==UINT64_C(0xfedcba9876543210));
    CHECK(update4(shaders,size_program,1,1,(void*)(uintptr_t)1)==FGO_UNAVAILABLE && !memcmp(size_values.data,size_words,16));
    CHECK(update4(shaders,size_program,0,2,(void*)(uintptr_t)1)==FGO_INVALID && !memcmp(size_values.data,size_words,16));
    CHECK(read_owned_layout(layouts[0],original_layout,sizeof original_layout));
    memcpy(malformed_layout,original_layout,strlen(original_layout)+1);host_row=strstr(malformed_layout,"HOST_TOKEN_STORAGE\t1\t0\t1\t16\t16\tfloat\t4\t4\tg_constants");CHECK(host_row);
    host_row[strlen("HOST_TOKEN_STORAGE\t1\t0\t1\t16\t")]='3';CHECK(write_owned_layout(layouts[0],malformed_layout));
    CHECK(fgo_vk_guest_shaders_mark_linked(shaders,(uint32_t)size_programs[1])==FGO_UNAVAILABLE && !memcmp(size_values.data,size_words,16));
    CHECK(fgo_vk_guest_shaders_uniforms(shaders,(uint32_t)size_programs[1],VK_SHADER_STAGE_VERTEX_BIT,&other_values)==FGO_INVALID);
    CHECK(write_owned_layout(layouts[0],original_layout));
    CHECK(fgo_vk_guest_shaders_use_program(shaders,size_program)==FGO_OK && fgo_vk_guest_shaders_use_program(shaders,(uint32_t)size_programs[1])==FGO_INVALID);
    for(unsigned i=0;i<2;i++){
        if(!i)CHECK(fgo_vk_guest_pipelines_forget(pipelines,(uint32_t)size_programs[i])==FGO_OK);
        a=(fgo_stream_args){{size_programs[i]},{0}};CHECK(command(shaders,"glDeleteProgram",a,NULL)==FGO_OK);
    }
    CHECK(fgo_vk_guest_pipelines_close(pipelines)==FGO_OK);pipelines=NULL;
    CHECK(fgo_vk_guest_shaders_close_report(shaders,&stats)==FGO_OK);shaders=NULL;
    CHECK(stats.modules_live==0 && stats.modules_destroyed==2);
    /* Two stages share the same original GL token identity; their separate
       host allocations receive identical snapshots, with program isolation. */
    CHECK(fgo_vk_guest_shaders_open(&env,argv[1],&shaders)==FGO_OK);
    CHECK(fgo_vk_guest_pipelines_open(&env,&pipelines)==FGO_OK);
    uint64_t cross_vertex=0,cross_fragment=0,cross_programs[3]={0};
    a=(fgo_stream_args){{0x8b31},{0}};CHECK(command(shaders,"glCreateShader",a,&cross_vertex)==FGO_OK);
    a.i[0]=0x8b30;CHECK(command(shaders,"glCreateShader",a,&cross_fragment)==FGO_OK);
    CHECK(compile_owned(shaders,(uint32_t)cross_vertex,cross_token_vertex)==FGO_OK);
    CHECK(compile_owned(shaders,(uint32_t)cross_fragment,cross_token_fragment)==FGO_OK);
    for(unsigned i=0;i<3;i++){
        a=(fgo_stream_args){0};CHECK(command(shaders,"glCreateProgram",a,&cross_programs[i])==FGO_OK);
        a=(fgo_stream_args){{cross_programs[i],cross_vertex},{0}};CHECK(command(shaders,"glAttachShader",a,NULL)==FGO_OK);
        a.i[1]=cross_fragment;CHECK(command(shaders,"glAttachShader",a,NULL)==FGO_OK);
        a=(fgo_stream_args){{cross_programs[i]},{0}};CHECK(command(shaders,"glLinkProgram",a,NULL)==FGO_OK);
        CHECK(fgo_vk_guest_shaders_stages(shaders,(uint32_t)cross_programs[i],stages,2,&count)==FGO_OK && count==2);
        CHECK(fgo_vk_guest_shaders_layouts(shaders,(uint32_t)cross_programs[i],layouts,2,&layout_count)==FGO_OK && layout_count==2);
        CHECK(fgo_vk_guest_pipelines_validate(pipelines,(uint32_t)cross_programs[i],stages,2,layouts,&state,env.default_render_pass,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_D32_SFLOAT,VK_SAMPLE_COUNT_1_BIT,&receipt)==FGO_OK && receipt.pipeline && receipt.validation_only && !receipt.draw_ready);
        CHECK(receipt.texture64_preflight_count==1 && receipt.texture64_preflight[0].compatible_stages==(VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT));
        CHECK(receipt.texture64_preflight[0].storage_kind==FGO_VK_GUEST_TOKEN_HOST_GL && receipt.texture64_preflight[0].host_storage_bytes==16 && receipt.texture64_preflight[0].uniform_set==UINT32_MAX && receipt.texture64_preflight[0].uniform_binding==UINT32_MAX);
        if(i<2)CHECK(fgo_vk_guest_shaders_mark_linked(shaders,(uint32_t)cross_programs[i])==FGO_OK);
    }
    fgo_vk_guest_uniform_storage cross_values[2][2]={0};const VkShaderStageFlagBits cross_stages[]={VK_SHADER_STAGE_VERTEX_BIT,VK_SHADER_STAGE_FRAGMENT_BIT};
    for(unsigned p=0;p<2;p++)for(unsigned s=0;s<2;s++){
        CHECK(fgo_vk_guest_shaders_uniforms(shaders,(uint32_t)cross_programs[p],cross_stages[s],&cross_values[p][s])==FGO_OK && cross_values[p][s].byte_count==16 && cross_values[p][s].native_byte_count==0 && !cross_values[p][s].native_descriptor_present && cross_values[p][s].initialized && cross_values[p][s].set==3 && cross_values[p][s].binding==s);
        CHECK(!memcmp(cross_values[p][s].data,zeros,16));
    }
    CHECK(cross_values[0][0].data!=cross_values[0][1].data && cross_values[0][0].data!=cross_values[1][0].data);
    uint32_t shared_words[4]={0x89abcdef,0xfedcba98,0x31415926,0x27182818};
    CHECK(update4(shaders,(uint32_t)cross_programs[0],0,1,shared_words)==FGO_OK);
    CHECK(!memcmp(cross_values[0][0].data,shared_words,16) && !memcmp(cross_values[0][1].data,shared_words,16));
    CHECK(!memcmp(cross_values[1][0].data,zeros,16) && !memcmp(cross_values[1][1].data,zeros,16));
    CHECK(update4(shaders,(uint32_t)cross_programs[0],0,1,cross_values[0][0].data)==FGO_OK && !memcmp(cross_values[0][1].data,shared_words,16));
    uint32_t other_words[4]={0x76543210,0xfabcde98,0x10203040,0x50607080};
    CHECK(update4(shaders,(uint32_t)cross_programs[1],0,1,other_words)==FGO_OK && !memcmp(cross_values[1][0].data,other_words,16) && !memcmp(cross_values[1][1].data,other_words,16));
    CHECK(!memcmp(cross_values[0][0].data,shared_words,16) && !memcmp(cross_values[0][1].data,shared_words,16));
    CHECK(read_owned_layout(layouts[1],original_layout,sizeof original_layout));
    memcpy(malformed_layout,original_layout,strlen(original_layout)+1);host_row=strstr(malformed_layout,"HOST_TOKEN_STORAGE\t1\t0\t1\t16\t16\tfloat\t4\t4\tg_constants");CHECK(host_row);
    host_row[strlen("HOST_TOKEN_STORAGE\t1\t0\t1\t16\t")]='3';CHECK(write_owned_layout(layouts[1],malformed_layout));
    CHECK(fgo_vk_guest_shaders_mark_linked(shaders,(uint32_t)cross_programs[2])==FGO_UNAVAILABLE);
    CHECK(fgo_vk_guest_shaders_uniforms(shaders,(uint32_t)cross_programs[2],VK_SHADER_STAGE_VERTEX_BIT,&other_values)==FGO_INVALID);
    CHECK(fgo_vk_guest_shaders_uniforms(shaders,(uint32_t)cross_programs[2],VK_SHADER_STAGE_FRAGMENT_BIT,&other_values)==FGO_INVALID);
    CHECK(!memcmp(cross_values[0][0].data,shared_words,16) && !memcmp(cross_values[0][1].data,shared_words,16));
    CHECK(write_owned_layout(layouts[1],original_layout));
    for(unsigned i=0;i<3;i++){
        CHECK(fgo_vk_guest_pipelines_forget(pipelines,(uint32_t)cross_programs[i])==FGO_OK);
        a=(fgo_stream_args){{cross_programs[i]},{0}};CHECK(command(shaders,"glDeleteProgram",a,NULL)==FGO_OK);
    }
    CHECK(fgo_vk_guest_pipelines_stats(pipelines,&pipeline_stats)==FGO_OK && pipeline_stats.created==3 && pipeline_stats.destroyed==3 && !pipeline_stats.live);
    CHECK(fgo_vk_guest_pipelines_close(pipelines)==FGO_OK);pipelines=NULL;
    CHECK(fgo_vk_guest_shaders_close_report(shaders,&stats)==FGO_OK);shaders=NULL;
    CHECK(stats.modules_live==0 && stats.modules_destroyed==2);
    /* Program-owned clip conversion creates distinct native VS objects while
       retaining every original module, linked status and uniform snapshot.
       This fixture prewarms modules/pipelines; no vertices are submitted. */
    CHECK(fgo_vk_guest_shaders_open(&env,argv[1],&shaders)==FGO_OK);
    CHECK(fgo_vk_guest_pipelines_open(&env,&pipelines)==FGO_OK);
    const char *clip_vertex="#version 430\nlayout(binding=0)uniform OwnedMatrix{vec4 rows[4];};layout(location=5)uniform vec4 owned_offset;void main(){gl_Position=vec4(float(gl_VertexID),0,-0.5,1)+rows[0]+owned_offset;if(gl_VertexID==0){return;}gl_Position.x+=rows[1].x+rows[2].x+rows[3].x;}\n";
    a=(fgo_stream_args){{0x8b31},{0}};CHECK(command(shaders,"glCreateShader",a,&vertex)==FGO_OK);
    a=(fgo_stream_args){{0x8b30},{0}};CHECK(command(shaders,"glCreateShader",a,&fragment)==FGO_OK);
    CHECK(compile_owned(shaders,(uint32_t)vertex,clip_vertex)==FGO_OK);
    CHECK(compile_owned(shaders,(uint32_t)fragment,fragment_source)==FGO_OK);
    uint64_t clip_programs[2]={0};VkPipelineShaderStageCreateInfo original_clip_stages[2],draw_clip_stages[2];const char *draw_paths[2]={0};VkShaderModule program_draw_modules[2]={0};
    for(uint32_t i=0;i<2;++i){
        a=(fgo_stream_args){0};CHECK(command(shaders,"glCreateProgram",a,&clip_programs[i])==FGO_OK);program=clip_programs[i];
        a=(fgo_stream_args){{program,vertex},{0}};CHECK(command(shaders,"glAttachShader",a,NULL)==FGO_OK);
        a.i[1]=fragment;CHECK(command(shaders,"glAttachShader",a,NULL)==FGO_OK);
        a=(fgo_stream_args){{program},{0}};CHECK(command(shaders,"glLinkProgram",a,NULL)==FGO_OK);
        CHECK(fgo_vk_guest_shaders_draw_stages(shaders,(uint32_t)program,0x935e,draw_clip_stages,draw_paths,2,&count)==FGO_INVALID);
        CHECK(fgo_vk_guest_shaders_stages(shaders,(uint32_t)program,stages,2,&count)==FGO_OK);
        CHECK(fgo_vk_guest_shaders_layouts(shaders,(uint32_t)program,layouts,2,&layout_count)==FGO_OK);
        CHECK(VALIDATE()==FGO_OK&&fgo_vk_guest_shaders_mark_linked(shaders,(uint32_t)program)==FGO_OK);
    }
    memcpy(original_clip_stages,stages,sizeof stages);
    a=(fgo_stream_args){{vertex},{0}};CHECK(command(shaders,"glDeleteShader",a,NULL)==FGO_OK);
    a.i[0]=fragment;CHECK(command(shaders,"glDeleteShader",a,NULL)==FGO_OK);
    CHECK(fgo_vk_guest_shaders_stats(shaders,&stats)==FGO_OK&&stats.modules_live==2&&stats.compiled==2);
    uint32_t clip_words[4]={0x3f000000,0x3f800000,0x40000000,0x40800000};
    CHECK(update4(shaders,(uint32_t)clip_programs[0],5,1,clip_words)==FGO_OK);
    fgo_vk_guest_uniform_storage clip_values={0};CHECK(fgo_vk_guest_shaders_uniforms(shaders,(uint32_t)clip_programs[0],VK_SHADER_STAGE_VERTEX_BIT,&clip_values)==FGO_OK);
    const uint8_t *original_clip_storage=clip_values.data;
    for(uint32_t i=0;i<2;++i){
        uint32_t draw_count=99;
        CHECK(fgo_vk_guest_shaders_draw_stages(shaders,(uint32_t)clip_programs[i],0x935e,draw_clip_stages,draw_paths,2,&draw_count)==FGO_OK&&draw_count==2);
        CHECK(draw_clip_stages[0].module!=original_clip_stages[0].module&&draw_clip_stages[1].module==original_clip_stages[1].module);
        program_draw_modules[i]=draw_clip_stages[0].module;
        CHECK(read_owned_layout(draw_paths[0],original_layout,sizeof original_layout)&&strstr(original_layout,"VERTEX_CLIP_DEPTH\t1\t37726\t37727"));
        CHECK(fgo_vk_guest_shaders_draw_stages(shaders,(uint32_t)clip_programs[i],0x935e,draw_clip_stages,draw_paths,2,&draw_count)==FGO_OK&&draw_clip_stages[0].module==program_draw_modules[i]);
        CHECK(fgo_vk_guest_shaders_draw_stages(shaders,(uint32_t)clip_programs[i],0x935f,draw_clip_stages,draw_paths,2,&draw_count)==FGO_OK&&draw_clip_stages[0].module==original_clip_stages[0].module);
        CHECK(fgo_vk_guest_shaders_stages(shaders,(uint32_t)clip_programs[i],stages,2,&count)==FGO_OK&&stages[0].module==original_clip_stages[0].module);
        CHECK(fgo_vk_guest_shaders_draw_stages(shaders,(uint32_t)clip_programs[i],0,draw_clip_stages,draw_paths,2,&draw_count)==FGO_UNAVAILABLE&&!draw_count);
    }
    CHECK(program_draw_modules[0]!=program_draw_modules[1]);
    CHECK(fgo_vk_guest_shaders_uniforms(shaders,(uint32_t)clip_programs[0],VK_SHADER_STAGE_VERTEX_BIT,&clip_values)==FGO_OK&&clip_values.data==original_clip_storage&&!memcmp(clip_values.data,clip_words,16));
    CHECK(fgo_vk_guest_shaders_stats(shaders,&stats)==FGO_OK&&stats.modules_live==4&&stats.compiled==4&&stats.submitted==2);
    for(uint32_t i=0;i<2;++i){CHECK(fgo_vk_guest_pipelines_forget(pipelines,(uint32_t)clip_programs[i])==FGO_OK);a=(fgo_stream_args){{clip_programs[i]},{0}};CHECK(command(shaders,"glDeleteProgram",a,NULL)==FGO_OK);}
    CHECK(fgo_vk_guest_shaders_stats(shaders,&stats)==FGO_OK&&!stats.modules_live&&stats.modules_destroyed==4);
    CHECK(fgo_vk_guest_pipelines_close(pipelines)==FGO_OK);pipelines=NULL;
    CHECK(fgo_vk_guest_shaders_close_report(shaders,&stats)==FGO_OK);shaders=NULL;
    CHECK(!stats.modules_live&&stats.modules_destroyed==4);
    /* Unsupported NVX telemetry leaves the entire owned output span unchanged;
       GL_INVALID_ENUM is sticky, consumed once, and can be raised again. */
    CHECK(fgo_device_stream_open(device,"guest-gl45",argv[1],&stream)==FGO_OK);
    uint64_t error=UINT64_MAX;a=(fgo_stream_args){0};
    CHECK(fgo_stream_call(stream,"glGetError",&a,&error)==FGO_OK && !error);
    uint32_t output[3]={0x12345678,0xa55af00d,0x87654321},saved[3];memcpy(saved,output,sizeof output);
    a=(fgo_stream_args){{0x9047,PTR(&output[1])},{0}};
    CHECK(fgo_stream_call(stream,"glGetIntegerv",&a,&error)==FGO_OK && !memcmp(output,saved,sizeof output));
    a.i[0]=0x9049;CHECK(fgo_stream_call(stream,"glGetIntegerv",&a,&error)==FGO_OK && !memcmp(output,saved,sizeof output));
    a=(fgo_stream_args){0};CHECK(fgo_stream_call(stream,"glGetError",&a,&error)==FGO_OK && error==0x500);
    CHECK(fgo_stream_call(stream,"glGetError",&a,&error)==FGO_OK && !error);
    a=(fgo_stream_args){{0x9047,PTR(&output[1])},{0}};
    CHECK(fgo_stream_call(stream,"glGetIntegerv",&a,&error)==FGO_OK && !memcmp(output,saved,sizeof output));
    a=(fgo_stream_args){0};CHECK(fgo_stream_call(stream,"glGetError",&a,&error)==FGO_OK && error==0x500);
    CHECK(fgo_stream_call(stream,"glGetError",&a,&error)==FGO_OK && !error);
    a=(fgo_stream_args){{UINT32_MAX,PTR(&output[1])},{0}};
    CHECK(fgo_stream_call(stream,"glGetIntegerv",&a,&error)==FGO_UNAVAILABLE && !memcmp(output,saved,sizeof output));
    fgo_stream_stats stream_stats={0};CHECK(fgo_stream_snapshot(stream,&stream_stats)==FGO_OK && !stream_stats.draws && !stream_stats.presents && stream_stats.errors==3);
    CHECK(fgo_stream_close(stream)==FGO_OK);stream=NULL;
    CHECK(fgo_device_drain(device)==FGO_OK);fgo_device_destroy(device);device=NULL;
    result=0;printf("PASS: %u owned Vulkan shader/module/pipeline lifecycle checks; delayed statuses, shared program variants, native cache release and unsupported NVX error state; no draw/frame\n",checks);
failed:
    if(stream && fgo_stream_close(stream)!=FGO_OK){fprintf(stderr,"Native stream ownership retained\n");return 1;}
    if(pipelines && fgo_vk_guest_pipelines_close(pipelines)!=FGO_OK){fprintf(stderr,"Native pipeline ownership retained\n");return 1;}
    if(shaders && fgo_vk_guest_shaders_close(shaders)!=FGO_OK)return 1;
    if(device)fgo_device_destroy(device);
    return result;
}
