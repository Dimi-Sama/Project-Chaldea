/* Vulkan renderer: the in-game overlay compositor (graphics.h fgo_surface_overlay; the overlay itself is
 * src/runtime/overlay, platform-neutral software drawing).
 *
 * At present, after the game's frame has been blitted into the swapchain image, each overlay layer is one quad blended
 * over it (premultiplied alpha: ONE, ONE_MINUS_SRC_ALPHA) inside the content rectangle, so the overlay never scales with
 * the game's picture and never touches the game's own images. The layer pixels are read by the fragment shader from a
 * host-visible storage buffer (no image uploads, no layout transitions): three buffer slots rotate with the presents, a
 * slot is rewritten only after the GPU finished the frame that last read it, and a layer is copied into a slot only when
 * its version changed since that slot last held it. Nothing is recorded when no layer is visible.
 *
 * FGO_VK_PRESENT_CAPTURE=n,m,... (tests): the composited swapchain image of those presents is written to
 * <capture dir>/overlay_<n>.bmp (the only capture that contains the overlay; it waits for that frame's GPU work). */
#include "vk_internal.h"
#include "vk_glsl.h"
#include "vk_gl.h"
#include <algorithm>

namespace fgovk {
static void logf(Device *d,int level,const char *fmt,...){char b[1024];va_list a;va_start(a,fmt);vsnprintf(b,sizeof b,fmt,a);va_end(a);fgo_log(d->log,level,b);}

struct OverlaySlot {
    VkBuffer buffer=VK_NULL_HANDLE; Allocation mem; uint64_t bytes=0; uint64_t serial=0; VkDescriptorSet set=VK_NULL_HANDLE;
    const uint32_t *source[FGO_OVERLAY_LAYERS]={}; uint64_t version[FGO_OVERLAY_LAYERS]={}; uint32_t w[FGO_OVERLAY_LAYERS]={},h[FGO_OVERLAY_LAYERS]={};
    uint64_t offset[FGO_OVERLAY_LAYERS]={}; /* in pixels */
};
struct Overlay {
    bool failed=false; VkFormat pipeline_format=VK_FORMAT_UNDEFINED;
    VkDescriptorSetLayout set_layout=VK_NULL_HANDLE; VkPipelineLayout layout=VK_NULL_HANDLE; VkPipeline pipeline=VK_NULL_HANDLE;
    VkDescriptorPool pool=VK_NULL_HANDLE; OverlaySlot slot[3]; uint32_t next=0;
    fgo_overlay_frame frame{}; bool have=false;
    std::vector<std::pair<VkImage,VkImageView>> views;
    uint64_t draws=0,uploads=0,upload_bytes=0,slot_waits=0;
    /* tests: composited swapchain captures */
    std::vector<uint64_t> captures; std::string dir; VkBuffer readback=VK_NULL_HANDLE; Allocation readback_mem; uint64_t readback_bytes=0;
    uint64_t pending=0,pending_serial=0; uint32_t pending_w=0,pending_h=0; VkFormat pending_format=VK_FORMAT_UNDEFINED;
};
struct Push { int32_t rect[4]; uint32_t info[4]; float view[4]; };

static const char *const VS=
    "#version 450\n"
    "layout(push_constant) uniform PC { ivec4 rect; uvec4 info; vec4 view; } pc;\n"
    "void main(){ const vec2 c[6]=vec2[](vec2(0,0),vec2(1,0),vec2(0,1),vec2(1,0),vec2(1,1),vec2(0,1));\n"
    " vec2 p=vec2(pc.rect.xy)+c[gl_VertexIndex]*vec2(pc.rect.zw); gl_Position=vec4(p/pc.view.xy*2.0-1.0,0.0,1.0); }\n";
static const char *const FS=
    "#version 450\n"
    "layout(push_constant) uniform PC { ivec4 rect; uvec4 info; vec4 view; } pc;\n"
    "layout(std430,set=0,binding=0) readonly buffer Pixels { uint px[]; } b;\n"
    "layout(location=0) out vec4 color;\n"
    "void main(){ ivec2 l=ivec2(gl_FragCoord.xy)-pc.rect.xy;\n"
    " if(l.x<0||l.y<0||l.x>=pc.rect.z||l.y>=pc.rect.w)discard;\n"
    " color=unpackUnorm4x8(b.px[pc.info.x+uint(l.y)*pc.info.y+uint(l.x)]); }\n";

static Overlay *get(Device *d){ if(!d->overlay){d->overlay=new Overlay();
    if(const char *c=getenv("FGO_VK_PRESENT_CAPTURE"))for(const char *q=c;*q;){char *end;uint64_t v=strtoull(q,&end,10);if(end==q)break;d->overlay->captures.push_back(v);q=*end==','?end+1:end;}}
    return d->overlay; }

static bool make_pipeline(Device *d,Overlay *o,VkFormat format){
    if(o->pipeline&&o->pipeline_format==format)return true;
    if(o->failed)return false;
    if(o->pipeline){vk_recorder_flush(d);d->fn.DeviceWaitIdle(d->device);d->fn.DestroyPipeline(d->device,o->pipeline,nullptr);o->pipeline=VK_NULL_HANDLE;}
    if(!o->layout){
        VkDescriptorSetLayoutBinding b{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
        VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};li.bindingCount=1;li.pBindings=&b;
        VkPushConstantRange pr{VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(Push)};
        if(d->fn.CreateDescriptorSetLayout(d->device,&li,nullptr,&o->set_layout)!=VK_SUCCESS){o->failed=true;return false;}
        VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};pli.setLayoutCount=1;pli.pSetLayouts=&o->set_layout;pli.pushConstantRangeCount=1;pli.pPushConstantRanges=&pr;
        if(d->fn.CreatePipelineLayout(d->device,&pli,nullptr,&o->layout)!=VK_SUCCESS){o->failed=true;return false;}
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,3};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pi.maxSets=3;pi.poolSizeCount=1;pi.pPoolSizes=&ps;
        if(d->fn.CreateDescriptorPool(d->device,&pi,nullptr,&o->pool)!=VK_SUCCESS){o->failed=true;return false;}
        VkDescriptorSetLayout ls[3]={o->set_layout,o->set_layout,o->set_layout};VkDescriptorSet sets[3];
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};ai.descriptorPool=o->pool;ai.descriptorSetCount=3;ai.pSetLayouts=ls;
        if(d->fn.AllocateDescriptorSets(d->device,&ai,sets)!=VK_SUCCESS){o->failed=true;return false;}
        for(int i=0;i<3;++i)o->slot[i].set=sets[i];
    }
    VkShaderModule m[2]={};
    for(int k=0;k<2;++k){std::vector<uint32_t> spirv;std::string log;
        if(!glsl_compile_vulkan_graphics(k==1,k?FS:VS,spirv,log)){logf(d,2,"overlay %s shader did not compile: %.400s",k?"fragment":"vertex",log.c_str());o->failed=true;break;}
        VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};mi.codeSize=spirv.size()*4;mi.pCode=spirv.data();
        if(d->fn.CreateShaderModule(d->device,&mi,nullptr,&m[k])!=VK_SUCCESS){o->failed=true;break;}}
    if(!o->failed){
        VkPipelineShaderStageCreateInfo st[2]={{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
        st[0].stage=VK_SHADER_STAGE_VERTEX_BIT;st[0].module=m[0];st[0].pName="main";st[1].stage=VK_SHADER_STAGE_FRAGMENT_BIT;st[1].module=m[1];st[1].pName="main";
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};vp.viewportCount=1;vp.scissorCount=1;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};rs.polygonMode=VK_POLYGON_MODE_FILL;rs.cullMode=VK_CULL_MODE_NONE;rs.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE;rs.lineWidth=1.0f;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState ba{};ba.blendEnable=VK_TRUE;ba.srcColorBlendFactor=VK_BLEND_FACTOR_ONE;ba.dstColorBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;ba.colorBlendOp=VK_BLEND_OP_ADD;
        ba.srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE;ba.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;ba.alphaBlendOp=VK_BLEND_OP_ADD;ba.colorWriteMask=0xf;
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};cb.attachmentCount=1;cb.pAttachments=&ba;
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        const VkDynamicState dyn[2]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};dy.dynamicStateCount=2;dy.pDynamicStates=dyn;
        VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};ri.colorAttachmentCount=1;ri.pColorAttachmentFormats=&format;
        VkGraphicsPipelineCreateInfo gi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};gi.pNext=&ri;gi.stageCount=2;gi.pStages=st;gi.pVertexInputState=&vi;gi.pInputAssemblyState=&ia;
        gi.pViewportState=&vp;gi.pRasterizationState=&rs;gi.pMultisampleState=&ms;gi.pDepthStencilState=&ds;gi.pColorBlendState=&cb;gi.pDynamicState=&dy;gi.layout=o->layout;
        if(d->fn.CreateGraphicsPipelines(d->device,VK_NULL_HANDLE,1,&gi,nullptr,&o->pipeline)!=VK_SUCCESS){o->pipeline=VK_NULL_HANDLE;o->failed=true;}
    }
    for(VkShaderModule s:m)if(s)d->fn.DestroyShaderModule(d->device,s,nullptr);
    if(o->failed){logf(d,2,"in-game overlay unavailable: its pipeline could not be created (the game is drawn without it)");return false;}
    o->pipeline_format=format;logf(d,1,"in-game overlay: compositor ready (swapchain format %d)",(int)format);return true;
}
/* The slot's buffer holds every layer of the frame; reallocated (old buffer retired after its GPU use) when too small. */
static bool slot_fill(Device *d,Overlay *o,OverlaySlot &s){
    uint64_t need=0;for(uint32_t i=0;i<o->frame.count;++i)need+=(uint64_t)o->frame.layer[i].w*o->frame.layer[i].h;
    need*=4;if(!need)return true;
    if(need>s.bytes){
        if(s.buffer){VkBuffer b=s.buffer;Allocation m=s.mem;vk_defer(d,[d,b,m]()mutable{d->fn.DestroyBuffer(d->device,b,nullptr);vk_free(d,m);});s.buffer=VK_NULL_HANDLE;s.mem=Allocation();s.bytes=0;}
        const uint64_t bytes=std::max<uint64_t>(need+need/4,(uint64_t)1<<20);
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=bytes;bi.usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        if(d->fn.CreateBuffer(d->device,&bi,nullptr,&s.buffer)!=VK_SUCCESS){s.buffer=VK_NULL_HANDLE;return false;}
        VkMemoryRequirements req;d->fn.GetBufferMemoryRequirements(d->device,s.buffer,&req);
        const int type=vk_memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if(type<0||!vk_allocate(d,POOL_BUFFER,req,type,&s.mem,false)||!s.mem.mapped){d->fn.DestroyBuffer(d->device,s.buffer,nullptr);s.buffer=VK_NULL_HANDLE;s.mem=Allocation();return false;}
        d->fn.BindBufferMemory(d->device,s.buffer,s.mem.memory,s.mem.offset);s.bytes=bytes;
        VkDescriptorBufferInfo info{s.buffer,0,VK_WHOLE_SIZE};VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet=s.set;w.dstBinding=0;w.descriptorCount=1;w.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;w.pBufferInfo=&info;
        d->fn.UpdateDescriptorSets(d->device,1,&w,0,nullptr);
        for(auto &v:s.version)v=0;for(auto &p:s.source)p=nullptr;
    }
    uint64_t at=0;
    for(uint32_t i=0;i<o->frame.count;++i){const fgo_overlay_layer &l=o->frame.layer[i];
        if(s.source[i]!=l.pixels||s.version[i]!=l.version||s.w[i]!=l.w||s.h[i]!=l.h||s.offset[i]!=at){
            memcpy((uint32_t*)s.mem.mapped+at,l.pixels,(size_t)l.w*l.h*4);
            s.source[i]=l.pixels;s.version[i]=l.version;s.w[i]=l.w;s.h[i]=l.h;s.offset[i]=at;++o->uploads;o->upload_bytes+=(uint64_t)l.w*l.h*4;}
        at+=(uint64_t)l.w*l.h;}
    return true;
}
static VkImageView view_of(Device *d,Overlay *o,VkImage image){
    for(auto &v:o->views)if(v.first==image)return v.second;
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};vi.image=image;vi.viewType=VK_IMAGE_VIEW_TYPE_2D;vi.format=d->swap_format;vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    VkImageView view=VK_NULL_HANDLE;if(d->fn.CreateImageView(d->device,&vi,nullptr,&view)!=VK_SUCCESS)return VK_NULL_HANDLE;
    o->views.push_back({image,view});return view;
}

fgo_status vk_overlay_set(Device *d,const fgo_overlay_frame *frame,fgo_overlay_target *target){
    if(fgo_host_thread_id()!=d->owner)return FGO_INVALID; /* the guest thread; no stream drain here */
    Overlay *o=get(d);
    o->have=frame&&frame->count;if(o->have)o->frame=*frame;else o->frame.count=0;
    for(uint32_t i=0;o->have&&i<o->frame.count;++i){const fgo_overlay_layer &l=o->frame.layer[i];if(!l.pixels||!l.w||!l.h||l.w>8192||l.h>8192)return FGO_INVALID;}
    if(target){
        *target=fgo_overlay_target{};
        target->view_width=d->overlay_view.width;target->view_height=d->overlay_view.height;target->swap_width=d->swap_extent.width;target->swap_height=d->swap_extent.height;
        target->frame_width=d->desc.width;target->frame_height=d->desc.height;target->presents=d->present_count;target->gpu_frame_ms=-1.0f;
        if (d->stream) target->gpu_frame_ms = d->stream->gpu_ms;
        snprintf(target->device,sizeof target->device,"%s",d->device_name.c_str());
        {uint32_t mw=0,mh=0,ww=0,wh=0,hz=0;if(d->win&&d->win->monitor(&mw,&mh,&ww,&wh,&hz)){target->display_width=mw;target->display_height=mh;target->display_hz=hz;}}
        snprintf(target->api,sizeof target->api,"Vulkan %u.%u.%u",VK_API_VERSION_MAJOR(d->props.apiVersion),VK_API_VERSION_MINOR(d->props.apiVersion),VK_API_VERSION_PATCH(d->props.apiVersion));
        snprintf(target->present_mode,sizeof target->present_mode,"%s",d->present_mode==VK_PRESENT_MODE_MAILBOX_KHR?"mailbox":d->present_mode==VK_PRESENT_MODE_IMMEDIATE_KHR?"immediate":"fifo");
    }
    return FGO_OK;
}
bool vk_overlay_wants_capture(Device *d,uint64_t present){Overlay *o=d->overlay;return o&&std::find(o->captures.begin(),o->captures.end(),present)!=o->captures.end();}

/* Records the overlay into the swapchain image (in TRANSFER_DST_OPTIMAL after the frame's blit). Returns the layout the
   image is left in (TRANSFER_DST_OPTIMAL when nothing was drawn, COLOR_ATTACHMENT_OPTIMAL otherwise). */
VkImageLayout vk_overlay_draw(Device *d,VkCommandBuffer cmd,VkImage dst,int32_t vx,int32_t vy,uint32_t vw,uint32_t vh){
    d->overlay_view={vw,vh};
    Overlay *o=d->overlay;
    if(!o||!o->have||!o->frame.count||!vw||!vh)return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    if(!make_pipeline(d,o,d->swap_format))return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    OverlaySlot &s=o->slot[o->next];
    if(s.serial>d->completed){vk_poll(d);if(s.serial>d->completed){++o->slot_waits;if(vk_wait(d,s.serial,UINT64_MAX,nullptr))return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;}}
    if(!slot_fill(d,o,s))return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    const VkImageView view=view_of(d,o,dst);if(!view)return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    o->next=(o->next+1)%3;s.serial=vk_recording_serial(d);
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask=VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;b.srcAccessMask=VK_ACCESS_2_TRANSFER_WRITE_BIT;
    b.dstStageMask=VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;b.dstAccessMask=VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    b.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;b.newLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;b.image=dst;b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    VkMemoryBarrier2 host{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};host.srcStageMask=VK_PIPELINE_STAGE_2_HOST_BIT;host.srcAccessMask=VK_ACCESS_2_HOST_WRITE_BIT;
    host.dstStageMask=VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;host.dstAccessMask=VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};di.memoryBarrierCount=1;di.pMemoryBarriers=&host;di.imageMemoryBarrierCount=1;di.pImageMemoryBarriers=&b;
    d->fn.CmdPipelineBarrier2(cmd,&di);d->barriers++;
    VkRenderingAttachmentInfo ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};ca.imageView=view;ca.imageLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    ca.loadOp=VK_ATTACHMENT_LOAD_OP_LOAD;ca.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
    /* only the layers' bounding box (inside the content rectangle) is loaded and stored */
    int32_t x0=INT32_MAX,y0=INT32_MAX,x1=INT32_MIN,y1=INT32_MIN;
    for(uint32_t i=0;i<o->frame.count;++i){const fgo_overlay_layer &l=o->frame.layer[i];
        x0=std::min(x0,vx+l.x);y0=std::min(y0,vy+l.y);x1=std::max(x1,vx+l.x+(int32_t)l.w);y1=std::max(y1,vy+l.y+(int32_t)l.h);}
    x0=std::max(x0,vx);y0=std::max(y0,vy);x1=std::min(x1,vx+(int32_t)vw);y1=std::min(y1,vy+(int32_t)vh);
    if(x1<=x0||y1<=y0){x0=vx;y0=vy;x1=vx+1;y1=vy+1;}
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};ri.renderArea={{x0,y0},{(uint32_t)(x1-x0),(uint32_t)(y1-y0)}};ri.layerCount=1;ri.colorAttachmentCount=1;ri.pColorAttachments=&ca;
    d->fn.CmdBeginRendering(cmd,&ri);
    d->fn.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,o->pipeline);
    d->fn.CmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,o->layout,0,1,&s.set,0,nullptr);
    VkViewport v{0,0,(float)d->swap_extent.width,(float)d->swap_extent.height,0,1};d->fn.CmdSetViewport(cmd,0,1,&v);
    VkRect2D sc=ri.renderArea;d->fn.CmdSetScissor(cmd,0,1,&sc);
    for(uint32_t i=0;i<o->frame.count;++i){const fgo_overlay_layer &l=o->frame.layer[i];
        Push p{};p.rect[0]=vx+l.x;p.rect[1]=vy+l.y;p.rect[2]=(int32_t)l.w;p.rect[3]=(int32_t)l.h;p.info[0]=(uint32_t)s.offset[i];p.info[1]=l.w;
        p.view[0]=(float)d->swap_extent.width;p.view[1]=(float)d->swap_extent.height;
        d->fn.CmdPushConstants(cmd,o->layout,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof p,&p);d->fn.CmdDraw(cmd,6,1,0,0);}
    d->fn.CmdEndRendering(cmd);++o->draws;
    /* the executor's bound-state cache must not believe its own pipeline is still bound in this command buffer */
    if(d->stream){GLExec *e=d->stream;e->bound_pipeline=VK_NULL_HANDLE;e->bound_layout=VK_NULL_HANDLE;for(auto &x:e->bound_sets)x=VK_NULL_HANDLE;}
    return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
}
/* Tests: copies the composited image (before its transition to PRESENT_SRC) into a readback buffer. Returns the layout
   it leaves the image in. */
VkImageLayout vk_overlay_capture(Device *d,VkCommandBuffer cmd,VkImage dst,VkImageLayout layout,uint64_t present){
    Overlay *o=get(d);const uint32_t w=d->swap_extent.width,h=d->swap_extent.height;const uint64_t bytes=(uint64_t)w*h*4;
    if(!(d->swap_usage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT))return layout;
    if(o->readback_bytes<bytes){
        if(o->readback){vk_recorder_flush(d);d->fn.DeviceWaitIdle(d->device);d->fn.DestroyBuffer(d->device,o->readback,nullptr);vk_free(d,o->readback_mem);o->readback=VK_NULL_HANDLE;o->readback_bytes=0;}
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=bytes;bi.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        if(d->fn.CreateBuffer(d->device,&bi,nullptr,&o->readback)!=VK_SUCCESS){o->readback=VK_NULL_HANDLE;return layout;}
        VkMemoryRequirements req;d->fn.GetBufferMemoryRequirements(d->device,o->readback,&req);
        if(!vk_allocate(d,POOL_BUFFER,req,vk_memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT),&o->readback_mem,false)||!o->readback_mem.mapped){
            d->fn.DestroyBuffer(d->device,o->readback,nullptr);o->readback=VK_NULL_HANDLE;return layout;}
        d->fn.BindBufferMemory(d->device,o->readback,o->readback_mem.memory,o->readback_mem.offset);o->readback_bytes=bytes;
    }
    VkImageMemoryBarrier2 b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    b.srcStageMask=VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;b.srcAccessMask=VK_ACCESS_2_MEMORY_WRITE_BIT;b.dstStageMask=VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;b.dstAccessMask=VK_ACCESS_2_TRANSFER_READ_BIT;
    b.oldLayout=layout;b.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;b.image=dst;b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};di.imageMemoryBarrierCount=1;di.pImageMemoryBarriers=&b;d->fn.CmdPipelineBarrier2(cmd,&di);
    VkBufferImageCopy c{};c.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};c.imageExtent={w,h,1};
    d->fn.CmdCopyImageToBuffer(cmd,dst,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,o->readback,1,&c);
    vk_barrier(d,VK_PIPELINE_STAGE_2_COPY_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_2_HOST_BIT,VK_ACCESS_2_HOST_READ_BIT);
    o->pending=present;o->pending_serial=vk_recording_serial(d);o->pending_w=w;o->pending_h=h;o->pending_format=d->swap_format;
    return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
}
void vk_overlay_after_present(Device *d,const char *dir){
    Overlay *o=d->overlay;if(!o||!o->pending)return;
    if(vk_wait(d,o->pending_serial,UINT64_MAX,nullptr)){o->pending=0;return;}
    char path[1300];snprintf(path,sizeof path,"%s/overlay_%06llu.bmp",dir&&*dir?dir:".",(unsigned long long)o->pending);
    if(FILE *f=fopen(path,"wb")){const uint32_t w=o->pending_w,h=o->pending_h,row=(w*3+3)&~3u;uint8_t hdr[54]={'B','M'};
        uint32_t sz=54+row*h;memcpy(hdr+2,&sz,4);uint32_t off=54;memcpy(hdr+10,&off,4);uint32_t ih=40;memcpy(hdr+14,&ih,4);memcpy(hdr+18,&w,4);int32_t hh=-(int32_t)h;memcpy(hdr+22,&hh,4);
        uint16_t planes=1,bpp=24;memcpy(hdr+26,&planes,2);memcpy(hdr+28,&bpp,2);fwrite(hdr,1,54,f);
        const bool bgra=o->pending_format==VK_FORMAT_B8G8R8A8_UNORM||o->pending_format==VK_FORMAT_B8G8R8A8_SRGB;
        const uint8_t *px=(const uint8_t*)o->readback_mem.mapped;std::vector<uint8_t> line(row,0);
        for(uint32_t y=0;y<h;++y){const uint8_t *p=px+(size_t)y*w*4;
            for(uint32_t x=0;x<w;++x){line[x*3]=p[x*4+(bgra?0:2)];line[x*3+1]=p[x*4+1];line[x*3+2]=p[x*4+(bgra?2:0)];}fwrite(line.data(),1,row,f);}
        fclose(f);logf(d,1,"present capture %s (%ux%u, overlay included)",path,w,h);}
    o->pending=0;
}
void vk_overlay_swapchain_released(Device *d){
    Overlay *o=d->overlay;if(!o)return;
    for(auto &v:o->views)d->fn.DestroyImageView(d->device,v.second,nullptr);o->views.clear();
}
void vk_overlay_destroy(Device *d){
    Overlay *o=d->overlay;if(!o)return;
    if(o->draws)logf(d,0,"in-game overlay: %llu frames drawn, %llu layer copies (%llu bytes), %llu waits for a slot",
                     (unsigned long long)o->draws,(unsigned long long)o->uploads,(unsigned long long)o->upload_bytes,(unsigned long long)o->slot_waits);
    vk_overlay_swapchain_released(d);
    for(auto &s:o->slot)if(s.buffer){d->fn.DestroyBuffer(d->device,s.buffer,nullptr);vk_free(d,s.mem);}
    if(o->readback){d->fn.DestroyBuffer(d->device,o->readback,nullptr);vk_free(d,o->readback_mem);}
    if(o->pipeline)d->fn.DestroyPipeline(d->device,o->pipeline,nullptr);
    if(o->pool)d->fn.DestroyDescriptorPool(d->device,o->pool,nullptr);
    if(o->layout)d->fn.DestroyPipelineLayout(d->device,o->layout,nullptr);
    if(o->set_layout)d->fn.DestroyDescriptorSetLayout(d->device,o->set_layout,nullptr);
    delete o;d->overlay=nullptr;
}
}
