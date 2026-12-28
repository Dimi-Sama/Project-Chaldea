/* Vulkan renderer: presentation scaling (FGO_VK_SCALER=bilinear|fsr1).
 *
 * The game renders at its fixed 1920x1080 into the default framebuffer, UI included. When the presentation target is
 * larger (a window filling a 1440p / 4K monitor, or the test output FGO_VK_OUTPUT=WxH), the frame is scaled at present:
 *  - bilinear: one linear blit (what presentation did before);
 *  - fsr1: AMD FidelityFX Super Resolution 1, EASU (edge-adaptive spatial upsampling) then RCAS (robust contrast-adaptive
 *    sharpening, FGO_VK_FSR_SHARPNESS stops, default 0.2), as two compute passes built at run time from the official
 *    headers (scripts/fetch-fsr1.sh, commit a21ffb8, MIT; never committed). The constants come from the headers' own
 *    FsrEasuCon / FsrRcasCon. Without the headers FSR 1 is reported unavailable and bilinear is used.
 * FSR 1 runs on the gamma-encoded RGBA8 frame, as AMD recommends for EASU input. This is output upscaling of the whole
 * frame: the game's internal resolution does not change (render scaling needs the game's own render-size control).
 *
 * FGO_VK_OUTPUT=WxH (testing on any display): the scaled frame goes to an off-screen WxH image, which is shown scaled
 * to the window, and FGO_VK_OUTPUT_CAPTURE=n,m writes it to <run>/output_<n>.bmp at those presents. GPU time of the
 * scaling passes is measured with timestamps and logged at release. */
#include "vk_internal.h"
#include "vk_glsl.h"
#include <algorithm>
#ifdef FGO_HAS_FSR1
#define A_CPU 1
#include "ffx_a.h"
#include "ffx_fsr1.h"
#endif

namespace fgovk {
static void logf(Device *d,int level,const char *fmt,...){char b[1024];va_list a;va_start(a,fmt);vsnprintf(b,sizeof b,fmt,a);va_end(a);fgo_log(d->log,level,b);}

enum { SCALE_BILINEAR=0, SCALE_FSR1=1 };
struct ScaleImage { VkImage image=VK_NULL_HANDLE; Allocation mem; VkImageView view=VK_NULL_HANDLE; };
struct Scaler {
    int mode=SCALE_BILINEAR; float sharpness=0.2f;
    uint32_t out_w=0,out_h=0; bool virtual_output=false; std::vector<uint64_t> captures; std::string capture_dir;
    VkDescriptorSetLayout layout=VK_NULL_HANDLE; VkPipelineLayout pl=VK_NULL_HANDLE; VkPipeline easu=VK_NULL_HANDLE,rcas=VK_NULL_HANDLE;
    VkDescriptorPool pool=VK_NULL_HANDLE; VkDescriptorSet set_easu=VK_NULL_HANDLE,set_rcas=VK_NULL_HANDLE; VkSampler sampler=VK_NULL_HANDLE;
    ScaleImage a,b; uint32_t img_w=0,img_h=0; VkImage src=VK_NULL_HANDLE; VkImageView src_view=VK_NULL_HANDLE;
    VkQueryPool ts=VK_NULL_HANDLE; uint32_t ts_slot=0; std::vector<std::pair<uint32_t,uint64_t>> ts_pending; std::vector<float> gpu_ms;
    VkBuffer readback=VK_NULL_HANDLE; Allocation readback_mem; uint64_t readback_size=0; uint64_t pending_capture=0,pending_serial=0;
};

static std::string read_file(const std::string &path){std::string s;if(FILE *f=fopen(path.c_str(),"rb")){char b[65536];size_t n;while((n=fread(b,1,sizeof b,f))>0)s.append(b,n);fclose(f);}return s;}

static bool fsr_pipelines(Device *d,Scaler *s){
#ifndef FGO_HAS_FSR1
    (void)s;logf(d,2,"FGO_VK_SCALER=fsr1: this build has no FSR 1 headers (sh scripts/fetch-fsr1.sh, then rebuild): bilinear is used");return false;
#else
    std::string dir=FGO_FSR1_DIR;if(const char *e=getenv("FGO_FSR1_DIR"))dir=e;
    const std::string a=read_file(dir+"/ffx_a.h"),f=read_file(dir+"/ffx_fsr1.h");
    if(a.empty()||f.empty()){logf(d,2,"FSR 1 headers not found in %s: bilinear is used",dir.c_str());return false;}
    const std::string common=
        "#version 450\n"
        "layout(push_constant) uniform Const { uvec4 con0; uvec4 con1; uvec4 con2; uvec4 con3; uvec4 extent; } pc;\n"
        "layout(set=0,binding=0) uniform sampler2D src;\n"
        "layout(set=0,binding=1,rgba8) uniform writeonly image2D dst;\n"
        "#define A_GPU 1\n#define A_GLSL 1\n"+a+"\n";
    const std::string tail=
        "layout(local_size_x=64) in;\n"
        "void main(){ AU2 gxy=ARmp8x8(gl_LocalInvocationID.x)+AU2(gl_WorkGroupID.x<<4u,gl_WorkGroupID.y<<4u);\n"
        " Filter(gxy); gxy.x+=8u; Filter(gxy); gxy.y+=8u; Filter(gxy); gxy.x-=8u; Filter(gxy); }\n";
    const std::string easu=common+
        "#define FSR_EASU_F 1\n"
        "AF4 FsrEasuRF(AF2 p){ return textureGather(src,p,0); }\n"
        "AF4 FsrEasuGF(AF2 p){ return textureGather(src,p,1); }\n"
        "AF4 FsrEasuBF(AF2 p){ return textureGather(src,p,2); }\n"+f+"\n"
        "void Filter(AU2 pos){ if(pos.x>=pc.extent.x||pos.y>=pc.extent.y)return; AF3 c; FsrEasuF(c,pos,pc.con0,pc.con1,pc.con2,pc.con3); imageStore(dst,ASU2(pos),AF4(c,1.0)); }\n"+tail;
    const std::string rcas=common+
        "#define FSR_RCAS_F 1\n"
        "AF4 FsrRcasLoadF(ASU2 p){ return texelFetch(src,p,0); }\n"
        "void FsrRcasInputF(inout AF1 r,inout AF1 g,inout AF1 b){}\n"+f+"\n"
        "void Filter(AU2 pos){ if(pos.x>=pc.extent.x||pos.y>=pc.extent.y)return; AF3 c; FsrRcasF(c.r,c.g,c.b,pos,pc.con0); imageStore(dst,ASU2(pos),AF4(c,1.0)); }\n"+tail;
    VkDescriptorSetLayoutBinding bnd[2]={{0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},{1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};li.bindingCount=2;li.pBindings=bnd;
    if(d->fn.CreateDescriptorSetLayout(d->device,&li,nullptr,&s->layout)!=VK_SUCCESS)return false;
    VkPushConstantRange pr{VK_SHADER_STAGE_COMPUTE_BIT,0,80};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};pli.setLayoutCount=1;pli.pSetLayouts=&s->layout;pli.pushConstantRangeCount=1;pli.pPushConstantRanges=&pr;
    if(d->fn.CreatePipelineLayout(d->device,&pli,nullptr,&s->pl)!=VK_SUCCESS)return false;
    for(int k=0;k<2;++k){
        std::vector<uint32_t> spirv;std::string log;
        if(!glsl_compile_vulkan_compute(k?rcas:easu,spirv,log)){logf(d,2,"FSR 1 %s shader did not compile: %.400s",k?"RCAS":"EASU",log.c_str());return false;}
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};mi.codeSize=spirv.size()*4;mi.pCode=spirv.data();VkShaderModule m;
        if(d->fn.CreateShaderModule(d->device,&mi,nullptr,&m)!=VK_SUCCESS)return false;
        VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};ci.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        ci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;ci.stage.module=m;ci.stage.pName="main";ci.layout=s->pl;
        VkResult r=d->fn.CreateComputePipelines(d->device,VK_NULL_HANDLE,1,&ci,nullptr,k?&s->rcas:&s->easu);d->fn.DestroyShaderModule(d->device,m,nullptr);
        if(r!=VK_SUCCESS)return false;}
    VkDescriptorPoolSize ps[2]={{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,2},{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,2}};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pi.maxSets=2;pi.poolSizeCount=2;pi.pPoolSizes=ps;
    if(d->fn.CreateDescriptorPool(d->device,&pi,nullptr,&s->pool)!=VK_SUCCESS)return false;
    VkDescriptorSetLayout ls[2]={s->layout,s->layout};VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};ai.descriptorPool=s->pool;ai.descriptorSetCount=2;ai.pSetLayouts=ls;
    VkDescriptorSet sets[2];if(d->fn.AllocateDescriptorSets(d->device,&ai,sets)!=VK_SUCCESS)return false;s->set_easu=sets[0];s->set_rcas=sets[1];
    return true;
#endif
}

bool vk_scaler_init(Device *d,const char *capture_dir){
    const char *m=getenv("FGO_VK_SCALER"),*o=getenv("FGO_VK_OUTPUT");
    if(!(m&&*m)&&!(o&&*o))return false;
    Scaler *s=new Scaler();d->scaler=s;if(capture_dir)s->capture_dir=capture_dir;
    if(o&&*o){unsigned w=0,h=0;if(sscanf(o,"%ux%u",&w,&h)==2&&w>=64&&h>=64&&w<=8192&&h<=8192){s->out_w=w;s->out_h=h;s->virtual_output=true;}
        else logf(d,2,"FGO_VK_OUTPUT=%s is not WxH: ignored",o);}
    if(const char *c=getenv("FGO_VK_OUTPUT_CAPTURE"))for(const char *q=c;*q;){char *end;uint64_t v=strtoull(q,&end,10);if(end==q)break;s->captures.push_back(v);q=*end==','?end+1:end;}
    if(const char *sh=getenv("FGO_VK_FSR_SHARPNESS"))s->sharpness=std::max(0.0f,std::min(2.0f,(float)atof(sh)));
    if(m&&!strcmp(m,"fsr1"))s->mode=fsr_pipelines(d,s)?SCALE_FSR1:SCALE_BILINEAR;
    else if(m&&*m&&strcmp(m,"bilinear"))logf(d,2,"FGO_VK_SCALER=%s is not bilinear or fsr1: bilinear is used",m);
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};si.magFilter=si.minFilter=VK_FILTER_LINEAR;si.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU=si.addressModeV=si.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;si.maxLod=0.25f;d->fn.CreateSampler(d->device,&si,nullptr,&s->sampler);
    VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};qi.queryType=VK_QUERY_TYPE_TIMESTAMP;qi.queryCount=16;d->fn.CreateQueryPool(d->device,&qi,nullptr,&s->ts);
    logf(d,1,"presentation scaler: %s%s%s",s->mode==SCALE_FSR1?"FSR 1 (EASU + RCAS)":"bilinear",s->virtual_output?", test output ":"",
         s->virtual_output?(std::to_string(s->out_w)+"x"+std::to_string(s->out_h)).c_str():"");
    return true;
}

static void image_free(Device *d,ScaleImage &i){
    if(i.view)d->fn.DestroyImageView(d->device,i.view,nullptr);if(i.image){d->fn.DestroyImage(d->device,i.image,nullptr);vk_free(d,i.mem);}i=ScaleImage();
}
static bool image_make(Device *d,ScaleImage &i,uint32_t w,uint32_t h){
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};ci.imageType=VK_IMAGE_TYPE_2D;ci.format=VK_FORMAT_R8G8B8A8_UNORM;ci.extent={w,h,1};ci.mipLevels=1;ci.arrayLayers=1;
    ci.samples=VK_SAMPLE_COUNT_1_BIT;ci.tiling=VK_IMAGE_TILING_OPTIMAL;ci.usage=VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if(d->fn.CreateImage(d->device,&ci,nullptr,&i.image)!=VK_SUCCESS)return false;
    VkMemoryRequirements req;d->fn.GetImageMemoryRequirements(d->device,i.image,&req);
    if(!vk_allocate(d,POOL_IMAGE,req,vk_memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT),&i.mem,false)){d->fn.DestroyImage(d->device,i.image,nullptr);i.image=VK_NULL_HANDLE;return false;}
    d->fn.BindImageMemory(d->device,i.image,i.mem.memory,i.mem.offset);
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};vi.image=i.image;vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=VK_FORMAT_R8G8B8A8_UNORM;vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    return d->fn.CreateImageView(d->device,&vi,nullptr,&i.view)==VK_SUCCESS;
}
/* resources for one input / output size (recreated when either changes; the old ones after the GPU is idle) */
static bool ensure(Device *d,Scaler *s,VkImage src,VkFormat fmt,uint32_t w,uint32_t h){
    if(s->a.image&&s->img_w==s->out_w&&s->img_h==s->out_h&&s->src==src)return true;
    vk_recorder_flush(d);d->fn.DeviceWaitIdle(d->device);
    image_free(d,s->a);image_free(d,s->b);if(s->src_view){d->fn.DestroyImageView(d->device,s->src_view,nullptr);s->src_view=VK_NULL_HANDLE;}
    s->img_w=s->img_h=0; /* until all of it is made: a failure is tried again, not taken for the old size */
    if(!image_make(d,s->a,s->out_w,s->out_h)||!image_make(d,s->b,s->out_w,s->out_h))return false;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};vi.image=src;vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=fmt;vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    if(d->fn.CreateImageView(d->device,&vi,nullptr,&s->src_view)!=VK_SUCCESS)return false;
    if(s->mode==SCALE_FSR1){
        VkDescriptorImageInfo in_e{s->sampler,s->src_view,VK_IMAGE_LAYOUT_GENERAL},out_e{VK_NULL_HANDLE,s->a.view,VK_IMAGE_LAYOUT_GENERAL};
        VkDescriptorImageInfo in_r{s->sampler,s->a.view,VK_IMAGE_LAYOUT_GENERAL},out_r{VK_NULL_HANDLE,s->b.view,VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w4[4];for(auto &x:w4){x={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};x.descriptorCount=1;}
        w4[0].dstSet=s->set_easu;w4[0].dstBinding=0;w4[0].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;w4[0].pImageInfo=&in_e;
        w4[1].dstSet=s->set_easu;w4[1].dstBinding=1;w4[1].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;w4[1].pImageInfo=&out_e;
        w4[2].dstSet=s->set_rcas;w4[2].dstBinding=0;w4[2].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;w4[2].pImageInfo=&in_r;
        w4[3].dstSet=s->set_rcas;w4[3].dstBinding=1;w4[3].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;w4[3].pImageInfo=&out_r;
        d->fn.UpdateDescriptorSets(d->device,4,w4,0,nullptr);}
    /* both images to GENERAL, the renderer's single layout */
    VkCommandBuffer cmd=vk_cmd(d);if(!cmd)return false;
    VkImageMemoryBarrier2 b[2]={{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2},{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2}};
    for(int k=0;k<2;++k){b[k].srcStageMask=VK_PIPELINE_STAGE_2_NONE;b[k].dstStageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;b[k].dstAccessMask=VK_ACCESS_2_MEMORY_READ_BIT|VK_ACCESS_2_MEMORY_WRITE_BIT;
        b[k].oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;b[k].newLayout=VK_IMAGE_LAYOUT_GENERAL;b[k].image=k?s->b.image:s->a.image;b[k].subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};}
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};di.imageMemoryBarrierCount=2;di.pImageMemoryBarriers=b;d->fn.CmdPipelineBarrier2(cmd,&di);
    s->img_w=s->out_w;s->img_h=s->out_h;s->src=src;
    logf(d,0,"presentation scaler: %ux%u -> %ux%u",w,h,s->out_w,s->out_h);
    return true;
}

/* Records the scaled frame into the scaler's output image (bottom-up, as the guest's frame) and returns it; nullptr when
   presentation does not need the scaler (same size, or no scaler). `target_w/h`: the swapchain size. */
VkImage vk_scaler_scale(Device *d,VkImage src,VkFormat fmt,uint32_t w,uint32_t h,uint32_t target_w,uint32_t target_h,uint32_t *out_w,uint32_t *out_h){
    Scaler *s=d->scaler;if(!s)return VK_NULL_HANDLE;
    if(!s->virtual_output){s->out_w=target_w;s->out_h=target_h;}
    if(s->out_w==w&&s->out_h==h&&!s->virtual_output)return VK_NULL_HANDLE;
    if(!ensure(d,s,src,fmt,w,h))return VK_NULL_HANDLE;
    VkCommandBuffer cmd=vk_cmd(d);if(!cmd)return VK_NULL_HANDLE;vk_end_rendering(d);
    const uint32_t slot=s->ts_slot;s->ts_slot=(s->ts_slot+1)%8;
    d->fn.ResetQueryPool(d->device,s->ts,2*slot,2);d->fn.CmdWriteTimestamp2(cmd,VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,s->ts,2*slot);
    VkImage result;
    if(s->mode==SCALE_FSR1&&s->out_w>=w&&s->out_h>=h&&(s->out_w>w||s->out_h>h)){ /* EASU upsamples; same size or smaller: the blit */
#ifdef FGO_HAS_FSR1
        vk_barrier(d,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,VK_ACCESS_2_MEMORY_WRITE_BIT,VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_SHADER_WRITE_BIT);
        struct { AU1 con[16]; uint32_t extent[4]; } pc{};
        FsrEasuCon(pc.con,pc.con+4,pc.con+8,pc.con+12,(AF1)w,(AF1)h,(AF1)w,(AF1)h,(AF1)s->out_w,(AF1)s->out_h);
        pc.extent[0]=s->out_w;pc.extent[1]=s->out_h;
        const uint32_t gx=(s->out_w+15)/16,gy=(s->out_h+15)/16;
        d->fn.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s->easu);d->fn.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s->pl,0,1,&s->set_easu,0,nullptr);
        d->fn.CmdPushConstants(cmd,s->pl,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof pc,&pc);d->fn.CmdDispatch(cmd,gx,gy,1);
        vk_barrier(d,VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,VK_ACCESS_2_SHADER_WRITE_BIT,VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_SHADER_WRITE_BIT);
        memset(pc.con,0,sizeof pc.con);FsrRcasCon(pc.con,(AF1)s->sharpness);
        d->fn.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s->rcas);d->fn.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,s->pl,0,1,&s->set_rcas,0,nullptr);
        d->fn.CmdPushConstants(cmd,s->pl,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof pc,&pc);d->fn.CmdDispatch(cmd,gx,gy,1);
        vk_barrier(d,VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,VK_ACCESS_2_SHADER_WRITE_BIT,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,VK_ACCESS_2_MEMORY_READ_BIT);
        result=s->b.image;
#else
        result=VK_NULL_HANDLE;
#endif
    }else{
        vk_barrier(d,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,VK_ACCESS_2_MEMORY_WRITE_BIT,VK_PIPELINE_STAGE_2_BLIT_BIT,VK_ACCESS_2_TRANSFER_READ_BIT|VK_ACCESS_2_TRANSFER_WRITE_BIT);
        VkImageBlit bl{};bl.srcSubresource=bl.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};bl.srcOffsets[1]={(int32_t)w,(int32_t)h,1};bl.dstOffsets[1]={(int32_t)s->out_w,(int32_t)s->out_h,1};
        d->fn.CmdBlitImage(cmd,src,VK_IMAGE_LAYOUT_GENERAL,s->b.image,VK_IMAGE_LAYOUT_GENERAL,1,&bl,VK_FILTER_LINEAR);
        vk_barrier(d,VK_PIPELINE_STAGE_2_BLIT_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,VK_ACCESS_2_MEMORY_READ_BIT);
        result=s->b.image;
    }
    d->fn.CmdWriteTimestamp2(cmd,VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT,s->ts,2*slot+1);s->ts_pending.push_back({slot,vk_recording_serial(d)});
    /* test output capture */
    const uint64_t n=d->present_count+1;
    if(s->virtual_output&&std::find(s->captures.begin(),s->captures.end(),n)!=s->captures.end()){
        const uint64_t bytes=(uint64_t)s->out_w*s->out_h*4;
        if(s->readback_size<bytes){
            if(s->readback){d->fn.DestroyBuffer(d->device,s->readback,nullptr);vk_free(d,s->readback_mem);s->readback=VK_NULL_HANDLE;}
            VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=bytes;bi.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            if(d->fn.CreateBuffer(d->device,&bi,nullptr,&s->readback)==VK_SUCCESS){VkMemoryRequirements req;d->fn.GetBufferMemoryRequirements(d->device,s->readback,&req);
                if(vk_allocate(d,POOL_BUFFER,req,vk_memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT),&s->readback_mem,true)){
                    d->fn.BindBufferMemory(d->device,s->readback,s->readback_mem.memory,s->readback_mem.offset);s->readback_size=bytes;}
                else{d->fn.DestroyBuffer(d->device,s->readback,nullptr);s->readback=VK_NULL_HANDLE;}}}
        if(s->readback_size>=bytes&&s->readback_mem.mapped){
            VkBufferImageCopy c{};c.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};c.imageExtent={s->out_w,s->out_h,1};
            d->fn.CmdCopyImageToBuffer(cmd,result,VK_IMAGE_LAYOUT_GENERAL,s->readback,1,&c);
            vk_barrier(d,VK_PIPELINE_STAGE_2_COPY_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_2_HOST_BIT,VK_ACCESS_2_HOST_READ_BIT);
            s->pending_capture=n;s->pending_serial=vk_recording_serial(d);}
    }
    *out_w=s->out_w;*out_h=s->out_h;return result;
}
/* after the frame's submission: finished timestamps, and a pending test capture (written as a bottom-up 24-bit BMP) */
void vk_scaler_after_submit(Device *d){
    Scaler *s=d->scaler;if(!s)return;
    vk_poll(d);
    while(!s->ts_pending.empty()&&s->ts_pending.front().second<=d->completed){uint64_t t[2]={};const uint32_t k=s->ts_pending.front().first;s->ts_pending.erase(s->ts_pending.begin());
        if(d->fn.GetQueryPoolResults(d->device,s->ts,2*k,2,sizeof t,t,8,VK_QUERY_RESULT_64_BIT)==VK_SUCCESS&&t[1]>=t[0])s->gpu_ms.push_back((float)((double)(t[1]-t[0])*d->props.limits.timestampPeriod/1e6));}
    if(s->pending_capture&&!s->capture_dir.empty()){
        if(vk_wait(d,s->pending_serial,UINT64_MAX,nullptr))return;
        char path[1300];snprintf(path,sizeof path,"%s/output_%06llu.bmp",s->capture_dir.c_str(),(unsigned long long)s->pending_capture);
        if(FILE *f=fopen(path,"wb")){const uint32_t w=s->out_w,h=s->out_h,row=(w*3+3)&~3u;uint8_t hdr[54]={'B','M'};
            uint32_t sz=54+row*h;memcpy(hdr+2,&sz,4);uint32_t off=54;memcpy(hdr+10,&off,4);uint32_t ih=40;memcpy(hdr+14,&ih,4);memcpy(hdr+18,&w,4);int32_t hh=(int32_t)h;memcpy(hdr+22,&hh,4);
            uint16_t planes=1,bpp=24;memcpy(hdr+26,&planes,2);memcpy(hdr+28,&bpp,2);fwrite(hdr,1,54,f);
            const uint8_t *px=(const uint8_t*)s->readback_mem.mapped;std::vector<uint8_t> line(row,0);
            for(uint32_t y=0;y<h;++y){const uint8_t *p=px+(size_t)y*w*4;for(uint32_t x=0;x<w;++x){line[x*3]=p[x*4+2];line[x*3+1]=p[x*4+1];line[x*3+2]=p[x*4];}fwrite(line.data(),1,row,f);}
            fclose(f);}
        s->pending_capture=0;}
}
void vk_scaler_destroy(Device *d){
    Scaler *s=d->scaler;if(!s)return;
    if(!s->gpu_ms.empty()){std::vector<float> g=s->gpu_ms;std::sort(g.begin(),g.end());
        logf(d,0,"presentation scaler %s %ux%u: GPU %.3f ms median, %.3f p95, %.3f p99 over %zu frames",s->mode==SCALE_FSR1?"FSR 1":"bilinear",s->img_w,s->img_h,
             g[g.size()/2],g[std::min(g.size()-1,g.size()*95/100)],g[std::min(g.size()-1,g.size()*99/100)],g.size());}
    image_free(d,s->a);image_free(d,s->b);if(s->src_view)d->fn.DestroyImageView(d->device,s->src_view,nullptr);
    if(s->readback){d->fn.DestroyBuffer(d->device,s->readback,nullptr);vk_free(d,s->readback_mem);}
    if(s->easu)d->fn.DestroyPipeline(d->device,s->easu,nullptr);if(s->rcas)d->fn.DestroyPipeline(d->device,s->rcas,nullptr);
    if(s->pool)d->fn.DestroyDescriptorPool(d->device,s->pool,nullptr);if(s->pl)d->fn.DestroyPipelineLayout(d->device,s->pl,nullptr);
    if(s->layout)d->fn.DestroyDescriptorSetLayout(d->device,s->layout,nullptr);if(s->sampler)d->fn.DestroySampler(d->device,s->sampler,nullptr);
    if(s->ts)d->fn.DestroyQueryPool(d->device,s->ts,nullptr);
    delete s;d->scaler=nullptr;
}
}
