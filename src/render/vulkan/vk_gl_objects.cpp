/* Vulkan renderer, guest executor: textures, samplers, texture handles. See vk_gl.h.
 * vk_gl_rust.cpp has the same functions over the Rust ones (src/runtime-rs/src/vulkan/objects.rs). */
#include "vk_gl.h"
#include <stdio.h>
#include <algorithm>

namespace fgovk {
/* ---------------------------------------------------------------- what is owned */
struct OwnedTexture : Texture {
    std::shared_ptr<OwnedTexture> owner; /* of `root` */
    std::unordered_map<uint64_t,VkImageView> views; /* attachment / storage / level views */
    /* A root texture's image and memory are released with the object itself, after the last texture view sharing them
       released its reference (tex_destroy; the last reference always drops inside a deferred destruction, after the GPU
       finished with it). */
    Device *release_device=nullptr;
    ~OwnedTexture(){if(release_device&&image){release_device->fn.DestroyImage(release_device->device,image,nullptr);vk_free(release_device,mem);}}
};
struct Objects {
    std::unordered_map<uint32_t,std::shared_ptr<OwnedTexture>> textures;
    std::unordered_map<uint32_t,SamplerState> samplers;
    std::array<std::shared_ptr<OwnedTexture>,9> dummy; /* 1x1 views for empty units, by view type */
    std::shared_ptr<OwnedTexture> color,depth; /* the default framebuffer */
    std::vector<std::pair<SamplerState,VkSampler>> vk_samplers;
    std::vector<TextureHandle> handles; std::map<std::pair<uint32_t,uint32_t>,uint32_t> handle_of; std::vector<uint32_t> free_handles; uint32_t capacity=0;
    VkDescriptorPool pool=VK_NULL_HANDLE; Allocation defaults_mem,zero_mem;
};
static Objects *of(GLExec *e){return (Objects*)e->objects;}
static OwnedTexture *owned(Texture *t){return (OwnedTexture*)t;} /* every texture is one */

Texture *tex_get(GLExec *e,uint32_t name){Objects *o=of(e);auto f=o->textures.find(name);return f==o->textures.end()?nullptr:f->second.get();}
Texture *tex_create(GLExec *e,uint32_t name,uint32_t target){auto t=std::make_shared<OwnedTexture>();t->name=name;t->target=target;of(e)->textures[name]=t;return t.get();}

fgo_status tex_storage(GLExec *e,Texture *t,uint32_t levels,uint32_t internal,uint32_t w,uint32_t h,uint32_t depth){
    e->tex_epoch++;
    if(t->allocated)return gl_fail(e,"texture storage is immutable and already allocated");
    return image_create(e,t,levels,internal,w,h,depth);
}
fgo_status tex_show(GLExec *e,uint32_t name,uint32_t target,uint32_t of_name,uint32_t internal,uint32_t level,uint32_t levels,uint32_t layer,uint32_t layers){
    OwnedTexture *v=owned(tex_get(e,name));auto f=of(e)->textures.find(of_name);if(!v||f==of(e)->textures.end()||!f->second->allocated)return gl_fail(e,"glTextureView objects");
    if(v->allocated)return gl_fail(e,"glTextureView on an initialised texture");
    bool dep=false,st=false,cp=false,r4=false;const VkFormat format=vk_format_of(internal,&dep,&st,&cp,&r4);
    if(format==VK_FORMAT_UNDEFINED){gl_note(e,"view-format","texture view format 0x%x",internal);return FGO_UNAVAILABLE;}
    const OwnedTexture *orig=f->second.get();v->owner=orig->owner?orig->owner:f->second;OwnedTexture *root=v->owner.get();v->root=root;
    v->target=target;v->image=root->image;v->format=format;v->internal=internal;v->allocated=true;
    v->levels=levels;v->layers=layers;v->view_min_level=orig->view_min_level+level;v->view_min_layer=orig->view_min_layer+layer;
    /* the size of the view's own level 0: tex_view adds view_min_level */
    v->width=std::max(1u,root->width>>v->view_min_level);v->height=std::max(1u,root->height>>v->view_min_level);v->depth=root->depth;
    v->depth_format=dep;v->stencil_format=st;v->compressed=cp;v->aspect=dep||st?((dep?VK_IMAGE_ASPECT_DEPTH_BIT:0)|(st?VK_IMAGE_ASPECT_STENCIL_BIT:0)):VK_IMAGE_ASPECT_COLOR_BIT;
    v->view_type=target==GL_TEXTURE_1D||target==GL_TEXTURE_1D_ARRAY?VK_IMAGE_VIEW_TYPE_2D:image_view_type(target);
    v->generation++;e->tex_epoch++;return FGO_OK;
}

/* ---------------------------------------------------------------- views */
VkImageView tex_view(GLExec *e,Texture *t,uint32_t level,uint32_t level_count,uint32_t layer,uint32_t layer_count,VkImageViewType type,VkImageAspectFlags aspect,VkFormat format){
    if(!t||!t->allocated)return VK_NULL_HANDLE;
    level+=t->view_min_level;layer+=t->view_min_layer;
    uint64_t key=(uint64_t)level|((uint64_t)level_count<<6)|((uint64_t)layer<<12)|((uint64_t)layer_count<<24)|((uint64_t)type<<36)|((uint64_t)aspect<<40)|((uint64_t)((uint32_t)format%1000000u+(uint32_t)format/1000000u*997u)<<44);
    auto &views=owned(t)->views;auto f=views.find(key);if(f!=views.end())return f->second;
    VkImageView v=image_view(e,t,level,level_count,layer,layer_count,type,aspect,format);if(v)views[key]=v;return v;
}
VkImageView tex_sampled_view(GLExec *e,Texture *t){
    if(!t||!t->allocated)return VK_NULL_HANDLE;
    return t->view?t->view:image_sampled_view(e,t);
}
/* a texture parameter that shapes the view changed: the view is rebuilt after the work that may use it */
void tex_invalidate_view(GLExec *e,Texture *t){
    e->tex_epoch++;
    if(!t->view)return;Device *d=e->d;VkImageView v=t->view;t->view=VK_NULL_HANDLE;vk_defer(d,[d,v](){d->fn.DestroyImageView(d->device,v,nullptr);});
}

void tex_drop_texels(GLExec *e,Texture *t){
    if(!t->buffer_view)return;Device *d=e->d;VkBufferView old=t->buffer_view;t->buffer_view=VK_NULL_HANDLE;vk_defer(d,[d,old](){d->fn.DestroyBufferView(d->device,old,nullptr);});
}
VkBufferView tex_texels(GLExec *e,Texture *t,VkBuffer buffer,uint64_t bytes,uint64_t generation){
    tex_drop_texels(e,t);t->buffer_view=image_texels(e,t,buffer,bytes);t->buffer_generation=generation;return t->buffer_view;
}

/* ---------------------------------------------------------------- samplers */
static void release_handles(GLExec *e,uint32_t texture,uint32_t sampler);
void sampler_create(GLExec *e,uint32_t name){of(e)->samplers[name]=SamplerState();}
bool sampler_delete(GLExec *e,uint32_t name){if(!of(e)->samplers.erase(name))return false;e->tex_epoch++;release_handles(e,0,name);return true;}
SamplerState *sampler_get(GLExec *e,uint32_t name){Objects *o=of(e);auto f=o->samplers.find(name);return f==o->samplers.end()?nullptr:&f->second;}
VkSampler sampler_for(GLExec *e,const SamplerState &st0,bool integer){
    SamplerState st=st0;
    if(integer){st.min_filter=st.min_filter==GL_NEAREST||st.min_filter==GL_LINEAR?GL_NEAREST:GL_NEAREST_MIPMAP_NEAREST;st.mag_filter=GL_NEAREST;st.max_aniso=1.0f;}
    for(auto &p:of(e)->vk_samplers)if(p.first==st)return p.second;
    VkSampler s=image_sampler(e,st,integer);if(s)of(e)->vk_samplers.push_back({st,s});return s;
}

/* ---------------------------------------------------------------- texture handles (NV_bindless_texture) */
static void handle_write(GLExec *e,uint32_t slot){
    const TextureHandle &h=of(e)->handles[slot];Texture *t=tex_get(e,h.texture);if(!t)return;
    VkImageView v=tex_sampled_view(e,t);if(!v)return;
    const SamplerState *own=h.sampler?sampler_get(e,h.sampler):nullptr,&st=own?*own:t->params;
    VkDescriptorImageInfo ii{sampler_for(e,st,integer_format(t->format)||(t->ds_mode==GL_STENCIL_INDEX&&t->stencil_format)),v,VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};w.dstSet=e->bindless_set;w.dstBinding=0;w.dstArrayElement=slot;w.descriptorCount=1;
    w.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;w.pImageInfo=&ii;
    e->d->fn.UpdateDescriptorSets(e->d->device,1,&w,0,nullptr);
}
uint64_t handle_get(GLExec *e,uint32_t texture,uint32_t sampler){
    Objects *o=of(e);Texture *t=tex_get(e,texture);if(!t||!t->allocated)return 0;
    auto f=o->handle_of.find({texture,sampler});if(f!=o->handle_of.end())return f->second;
    uint32_t slot;
    if(!o->free_handles.empty()){slot=o->free_handles.back();o->free_handles.pop_back();}
    else{slot=(uint32_t)o->handles.size();if(slot>=o->capacity){gl_note(e,"handles","texture handle table full (%u)",o->capacity);return 0;}o->handles.push_back({});}
    o->handles[slot]={texture,sampler,false,true};o->handle_of[{texture,sampler}]=slot;
    return slot; /* the handle is the descriptor index; slot 0 is never issued */
}
fgo_status handle_resident(GLExec *e,uint64_t handle,bool resident){
    Objects *o=of(e);if(!handle||handle>=o->handles.size()||!o->handles[handle].live)return gl_fail(e,"residency of an unknown texture handle");
    if(resident&&!o->handles[handle].resident)handle_write(e,(uint32_t)handle);
    o->handles[handle].resident=resident;return FGO_OK;
}
bool handle_at(GLExec *e,uint64_t handle,TextureHandle *out){if(handle>=of(e)->handles.size())return false;*out=of(e)->handles[handle];return true;}
uint64_t handle_count(GLExec *e){return of(e)->handles.size();}
static void release_handles(GLExec *e,uint32_t texture,uint32_t sampler){
    Objects *o=of(e);
    for(auto it=o->handle_of.begin();it!=o->handle_of.end();){
        if((texture&&it->first.first==texture)||(sampler&&it->first.second==sampler)){uint32_t slot=it->second;o->handles[slot].live=false;o->handles[slot].resident=false;
            vk_defer(e->d,[o,slot](){o->free_handles.push_back(slot);});it=o->handle_of.erase(it);}
        else ++it;}
}
static void tex_destroy(GLExec *e,std::shared_ptr<OwnedTexture> t){
    e->tex_epoch++;
    if(!t)return;release_handles(e,t->name,0);
    Device *d=e->d;
    std::vector<VkImageView> views;for(auto &v:t->views)views.push_back(v.second);if(t->view)views.push_back(t->view);
    VkBufferView bv=t->buffer_view;
    t->views.clear();t->view=VK_NULL_HANDLE;t->buffer_view=VK_NULL_HANDLE;
    /* The image of a root texture goes with the object (~OwnedTexture), which texture views keep alive through their
       reference: the game may delete a texture before the views made from it. */
    if(!t->root&&t->image)t->release_device=d;
    vk_defer(d,[d,views,bv,t]()mutable{for(auto v:views)d->fn.DestroyImageView(d->device,v,nullptr);if(bv)d->fn.DestroyBufferView(d->device,bv,nullptr);t.reset();});
}
bool tex_delete(GLExec *e,uint32_t name){
    Objects *o=of(e);auto f=o->textures.find(name);if(f==o->textures.end())return false;
    std::shared_ptr<OwnedTexture> t=std::move(f->second);o->textures.erase(f);tex_destroy(e,std::move(t));return true;
}

/* ---------------------------------------------------------------- dummies for empty units */
Texture *dummy_texture(GLExec *e,uint32_t dim,bool arrayed,bool shadow,uint32_t base){
    /* index: 0 2D, 1 2D array, 2 3D, 3 cube, 4 cube array, 5 2D depth, 6 2D array depth, 7 2D integer, 8 2D unsigned */
    uint32_t idx=dim==2?2:dim==3?(arrayed?4:3):shadow?(arrayed?6:5):arrayed?1:0;
    if(base==BT_INT)idx=7;if(base==BT_UINT)idx=8;
    auto &slot=of(e)->dummy[idx];if(slot)return slot.get();
    auto t=std::make_shared<OwnedTexture>();
    static const uint32_t targets[9]={GL_TEXTURE_2D,GL_TEXTURE_2D_ARRAY,GL_TEXTURE_3D,GL_TEXTURE_CUBE_MAP,GL_TEXTURE_CUBE_MAP_ARRAY,GL_TEXTURE_2D,GL_TEXTURE_2D_ARRAY,GL_TEXTURE_2D,GL_TEXTURE_2D};
    static const uint32_t formats[9]={0x8058,0x8058,0x8058,0x8058,0x8058,0x8CAC,0x8CAC,0x8235,0x8236};
    t->target=targets[idx];
    if(tex_storage(e,t.get(),1,formats[idx],1,1,idx==4?6:1))return nullptr;
    /* GL samples an incomplete texture as (0, 0, 0, 1); depth dummies compare against 1.0 */
    VkCommandBuffer cmd=vk_cmd(e->d);if(!cmd){tex_destroy(e,t);return nullptr;}tex_barrier_before_transfer(e);
    VkImageSubresourceRange r{t->aspect,0,1,0,VK_REMAINING_ARRAY_LAYERS};
    if(t->depth_format){VkClearDepthStencilValue v{1.0f,0};e->d->fn.CmdClearDepthStencilImage(cmd,t->image,VK_IMAGE_LAYOUT_GENERAL,&v,1,&r);}
    else{VkClearColorValue v{};v.float32[3]=1.0f;if(idx>=7)v.int32[3]=1;e->d->fn.CmdClearColorImage(cmd,t->image,VK_IMAGE_LAYOUT_GENERAL,&v,1,&r);}
    tex_barrier_after_transfer(e);
    slot=t;return t.get();
}

/* ---------------------------------------------------------------- init / shutdown */
bool obj_init(GLExec *e){
    Device *d=e->d;Objects *o=new Objects;e->objects=o;
    /* bindless: one update-after-bind array of combined image samplers, aliased by every sampler type in the shaders */
    /* The array is update-after-bind, so the descriptor-indexing limits govern it (not maxPerStageDescriptorSamplers, which
       is 64 on some devices). Those per-stage limits also count the texture units of set 2 in the same pipeline layout:
       UNIT_RESERVE descriptors are kept for them. */
    const uint32_t UNIT_RESERVE=256;
    VkPhysicalDeviceDescriptorIndexingProperties ip{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_PROPERTIES};VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};p2.pNext=&ip;
    d->fn.GetPhysicalDeviceProperties2(d->physical,&p2);
    uint32_t cap=16384;
    for(uint32_t lim:{ip.maxPerStageDescriptorUpdateAfterBindSamplers,ip.maxPerStageDescriptorUpdateAfterBindSampledImages,ip.maxDescriptorSetUpdateAfterBindSamplers,ip.maxDescriptorSetUpdateAfterBindSampledImages})
        cap=std::min(cap,lim>UNIT_RESERVE*2?lim-UNIT_RESERVE:lim/2);
    {char m[160];snprintf(m,sizeof m,"vulkan executor: bindless texture table of %u handles",cap);fgo_log(e->log,0,m);}
    o->capacity=cap;o->handles.push_back({}); /* slot 0 unused */
    VkDescriptorSetLayoutBinding b{0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,cap,VK_SHADER_STAGE_ALL,nullptr};
    VkDescriptorBindingFlags bf=VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT|VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT|(d->f12.descriptorBindingUpdateUnusedWhilePending?VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT:0);
    VkDescriptorSetLayoutBindingFlagsCreateInfo fi{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO};fi.bindingCount=1;fi.pBindingFlags=&bf;
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};li.pNext=&fi;li.flags=VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;li.bindingCount=1;li.pBindings=&b;
    if(d->fn.CreateDescriptorSetLayout(d->device,&li,nullptr,&e->bindless_layout)!=VK_SUCCESS)return false;
    VkDescriptorSetLayoutCreateInfo el{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};if(d->fn.CreateDescriptorSetLayout(d->device,&el,nullptr,&e->empty_layout)!=VK_SUCCESS)return false;
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,cap};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pi.flags=VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;pi.maxSets=1;pi.poolSizeCount=1;pi.pPoolSizes=&ps;
    if(d->fn.CreateDescriptorPool(d->device,&pi,nullptr,&o->pool)!=VK_SUCCESS)return false;
    VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};ai.descriptorPool=o->pool;ai.descriptorSetCount=1;ai.pSetLayouts=&e->bindless_layout;
    if(d->fn.AllocateDescriptorSets(d->device,&ai,&e->bindless_set)!=VK_SUCCESS)return false;
    /* generic vertex attribute defaults (0, 0, 0, 1) as float, int and uint */
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bi.size=64;bi.usage=VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if(d->fn.CreateBuffer(d->device,&bi,nullptr,&e->defaults)!=VK_SUCCESS)return false;
    VkMemoryRequirements req;d->fn.GetBufferMemoryRequirements(d->device,e->defaults,&req);
    if(!vk_allocate(d,POOL_BUFFER,req,vk_memory_type(d,req.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,0),&o->defaults_mem,false)){d->fn.DestroyBuffer(d->device,e->defaults,nullptr);e->defaults=VK_NULL_HANDLE;return false;}
    d->fn.BindBufferMemory(d->device,e->defaults,o->defaults_mem.memory,o->defaults_mem.offset);
    {float f[4]={0,0,0,1};int32_t i[4]={0,0,0,1};memcpy(o->defaults_mem.mapped,f,16);memcpy((uint8_t*)o->defaults_mem.mapped+16,i,16);memcpy((uint8_t*)o->defaults_mem.mapped+32,i,16);}
    {static const VkFormat tf[3]={VK_FORMAT_R32G32B32A32_SFLOAT,VK_FORMAT_R32G32B32A32_SINT,VK_FORMAT_R32G32B32A32_UINT};
     for(int k=0;k<3;++k){VkBufferViewCreateInfo vi{VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO};vi.buffer=e->defaults;vi.format=tf[k];vi.offset=0;vi.range=16;
         if(d->fn.CreateBufferView(d->device,&vi,nullptr,&e->default_texel[k])!=VK_SUCCESS)return false;}}
    /* an unbound uniform / storage block reads zeros (GL leaves it undefined; zeros are one of its outcomes) */
    {VkBufferCreateInfo zi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};zi.size=65536;zi.usage=VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
     if(d->fn.CreateBuffer(d->device,&zi,nullptr,&e->zero_buffer)!=VK_SUCCESS)return false;
     VkMemoryRequirements zr;d->fn.GetBufferMemoryRequirements(d->device,e->zero_buffer,&zr);
     if(!vk_allocate(d,POOL_BUFFER,zr,vk_memory_type(d,zr.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,0),&o->zero_mem,false)){d->fn.DestroyBuffer(d->device,e->zero_buffer,nullptr);e->zero_buffer=VK_NULL_HANDLE;return false;}
     d->fn.BindBufferMemory(d->device,e->zero_buffer,o->zero_mem.memory,o->zero_mem.offset);memset(o->zero_mem.mapped,0,65536);}
    /* default framebuffer: RGBA8 colour and 32-bit float depth with 8-bit stencil, at the device's render size */
    e->fb0_width=d->desc.width;e->fb0_height=d->desc.height;
    o->color=std::make_shared<OwnedTexture>();o->color->target=GL_TEXTURE_2D;e->fb0_color=o->color.get();
    o->depth=std::make_shared<OwnedTexture>();o->depth->target=GL_TEXTURE_2D;e->fb0_depth=o->depth.get();
    return !tex_storage(e,e->fb0_color,1,0x8058,e->fb0_width,e->fb0_height,1)&&!tex_storage(e,e->fb0_depth,1,0x8CAD,e->fb0_width,e->fb0_height,1);
}
void obj_shutdown(GLExec *e){
    Device *d=e->d;Objects *o=of(e);if(!o)return;
    if(o->pool)d->fn.DestroyDescriptorPool(d->device,o->pool,nullptr);
    for(auto &t:o->textures)tex_destroy(e,t.second);o->textures.clear();
    for(auto &t:o->dummy)tex_destroy(e,std::move(t));
    tex_destroy(e,std::move(o->color));tex_destroy(e,std::move(o->depth));
    vk_drain_deferred(d);
    for(auto &s:o->vk_samplers)d->fn.DestroySampler(d->device,s.second,nullptr);
    if(e->bindless_layout)d->fn.DestroyDescriptorSetLayout(d->device,e->bindless_layout,nullptr);
    if(e->empty_layout)d->fn.DestroyDescriptorSetLayout(d->device,e->empty_layout,nullptr);
    for(auto v:e->default_texel)if(v)d->fn.DestroyBufferView(d->device,v,nullptr);
    if(e->defaults){d->fn.DestroyBuffer(d->device,e->defaults,nullptr);vk_free(d,o->defaults_mem);}
    if(e->zero_buffer){d->fn.DestroyBuffer(d->device,e->zero_buffer,nullptr);vk_free(d,o->zero_mem);}
    delete o;(ObjectState&)*e=ObjectState();
}
}
