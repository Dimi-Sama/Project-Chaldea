/* Vulkan renderer, guest executor: buffers by name or address, descriptors, draw preparation, draws and dispatches.
 * draws.rs and descriptors.rs are the Rust version; this one is used without cargo and is what it is compared with (tests/stream_compare.cpp). */
#include "vk_gl.h"
#include "vk_gl_command.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <algorithm>

namespace fgovk {
VkColorBlendEquationEXT blend_equation(const BlendState &b);
/* ---- what the draws keep */
struct DescriptorPools {
    struct Frame { std::vector<VkDescriptorPool> pools; uint32_t used=0; uint64_t serial=0; std::unordered_map<std::string,VkDescriptorSet> cache; };
    std::vector<Frame> frames; uint32_t current=0;
    uint64_t generation=1; /* bumped when a frame's pools are reset: sets of older generations may be gone */
};
/* Dynamic state groups last recorded into the open command buffer (prepare_draw); plain data, compared with memcmp. */
struct DynGroups {
    VkViewport vp; VkRect2D sc;
    struct { uint32_t cull,front,topo,restart,discard; float line; } raster;
    struct { uint32_t test,write,cmp,bounds_test; float bmin,bmax; } depth;
    struct { uint32_t test; uint32_t op[2][4]; uint32_t cmask[2],wmask[2],ref[2]; } stencil;
    float blend_const[4];
    struct { uint32_t count; VkBool32 en[8]; VkColorBlendEquationEXT eq[8]; VkColorComponentFlags wm[8]; } blend;
};
struct ProgramDraws : ProgramBlocks {
    /* last set 2 of this program: reused while the unit bindings it was built from (units_sig), the texture epoch and
       the descriptor pool generation are unchanged (bind_descriptors) */
    std::vector<uint32_t> units_sig;VkDescriptorSet units_set=VK_NULL_HANDLE;uint64_t units_epoch=0,units_pool_generation=0;
    /* last set 0 (uniform blocks): reused while its buffers and ranges are the same within one descriptor pool generation */
    std::vector<uint8_t> ubo_ents;VkDescriptorSet ubo_set=VK_NULL_HANDLE;uint64_t ubo_pool_generation=0;
    /* last set 3 (SSBO storage blocks): reused while its buffers and ranges are the same within one descriptor pool generation */
    std::vector<uint8_t> ssbo_ents;VkDescriptorSet ssbo_set=VK_NULL_HANDLE;uint64_t ssbo_pool_generation=0;
    /* per-program pipeline cache (avoids string key construction & map search across draws) */
    struct PipeEntry {
        uint64_t gen=0;uint32_t cls=0,flags=0,color_count=0;VkFormat colors[8]={};
        VkFormat depth=VK_FORMAT_UNDEFINED,stencil=VK_FORMAT_UNDEFINED;
        VertexAttrib attrib[16];uint32_t divisor[16]={};BlendState blend[8];
        VkPipeline pl=VK_NULL_HANDLE;BindingList vb;
    };
    enum { PIPE_CACHE_MAX = 4 };
    PipeEntry pipe_cache[PIPE_CACHE_MAX]{};
    uint32_t pipe_cache_count=0;
};
struct Draws {
    DescriptorPools pools; std::vector<uint32_t> bound_offsets[SET_COUNT];
    DynGroups dyn_last{}; uint64_t dyn_serial=0; bool dyn_blend_valid=false;
    struct AddressRange { uint64_t start=0; Buffer *b=nullptr; }; AddressRange ranges[8]; uint32_t range_next=0; uint64_t range_epoch=0; /* by_address */
    /* the previous draw's pipeline and what its key was made of (prepare_draw); cleared when a program releases its objects */
    struct PipeMemo { bool valid=false; const Program *p=nullptr; uint64_t gen=0; uint32_t cls=0,flags=0,color_count=0; VkFormat colors[8]={};
                      VkFormat depth=VK_FORMAT_UNDEFINED,stencil=VK_FORMAT_UNDEFINED; VertexAttrib attrib[16]; uint32_t divisor[16]={}; BlendState blend[8];
                      VkPipeline pl=VK_NULL_HANDLE; BindingList vb; } pipe_memo;
    struct VertexBufferBinding { VkBuffer buffer; VkDeviceSize offset,stride; }; VertexBufferBinding vb_last[16]{}; uint64_t vb_serial=0;
    std::unordered_map<int,bool> vertex_formats; /* which ones vertex buffers can have, asked once */
};
static Draws &kept_by(GLExec *e){return *(Draws*)e->draws;}
static ProgramDraws &kept_of(Program *p){return *(ProgramDraws*)p->draws;}
void draws_open(GLExec *e){Draws *k=new Draws();k->pools.frames.resize(4);e->draws=k;} /* descriptor pools per frame in flight */
void draws_close(GLExec *e){if(!e->draws)return;for(auto &f:kept_by(e).pools.frames)for(auto p:f.pools)e->d->fn.DestroyDescriptorPool(e->d->device,p,nullptr);delete &kept_by(e);e->draws=nullptr;}
/* descriptor pools: the next frame's pool is reused once the frame that last used it completed */
fgo_status draws_turn(GLExec *e){
    Device *d=e->d;DescriptorPools &pools=kept_by(e).pools;
    pools.frames[pools.current].serial=d->serial;
    pools.current=(pools.current+1)%(uint32_t)pools.frames.size();
    DescriptorPools::Frame &f=pools.frames[pools.current];
    if(f.serial>d->completed&&vk_wait(d,f.serial,UINT64_MAX,nullptr))return FGO_DRIVER_ERROR;
    for(auto p:f.pools)d->fn.ResetDescriptorPool(d->device,p,0);f.used=0;f.cache.clear();pools.generation++;
    return FGO_OK;
}

/* ---------------------------------------------------------------- buffers by name or by address */
bool by_name(GLExec *e,uint32_t id,uint64_t offset,BufRef *r){
    if(!id)return false;Buffer *b=vk_buffer_of(e->d,e->dev,id);if(!b||offset>b->size)return false;
    b->fresh=false;r->buffer=b->handle;r->offset=offset;r->size=b->size-offset;r->b=b;return true;
}
/* GPU addresses (NV unified memory) to buffer and offset. The last 8 buffers' address ranges are kept: consecutive draws
   address a few buffers at changing offsets. The ranges are dropped whenever any guest buffer is released. */
bool by_address(GLExec *e,uint64_t address,uint64_t length,BufRef *r){
    if(!address)return false;
    const uint64_t len=length?length:1;Draws &k=kept_by(e);
    if(k.range_epoch!=e->d->buffer_epoch){for(auto &x:k.ranges)x.b=nullptr;k.range_epoch=e->d->buffer_epoch;}
    for(auto &x:k.ranges)if(x.b&&address>=x.start&&address-x.start<x.b->size&&len<=x.b->size-(address-x.start)){
        r->buffer=x.b->handle;r->offset=address-x.start;r->size=x.b->size-r->offset;r->b=x.b;return true;}
    fgo_buffer_view v{};if(fgo_address_resolve(e->dev,address,len,&v))return false;
    if(!by_name(e,v.resource,v.offset,r))return false;
    if(r->b&&address>=v.offset){auto &x=k.ranges[k.range_next++&7];x.b=r->b;x.start=address-v.offset;}
    return true;
}
static uint64_t bound_vertex_hash(const GLExec *e,const BindingList &bindings){
    const Draws &k=*(const Draws*)e->draws;uint64_t h=0x84222325cbf29ce4ULL;for(uint32_t b:bindings){const Draws::VertexBufferBinding &v=k.vb_last[b];h=(h^(uint64_t)v.buffer)*0x100000001b3ULL;h=(h^v.offset)*0x100000001b3ULL;h=(h^b)*0x100000001b3ULL;}
    return h;
}
/* ---------------------------------------------------------------- descriptors */
static VkDescriptorPool new_pool(GLExec *e){
    VkDescriptorPoolSize sizes[]={{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,4096*8},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC,4096},{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,4096*12},
        {VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,4096*2},{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,4096},{VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER,1024}};
    VkDescriptorPoolCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};ci.maxSets=4096*3;ci.poolSizeCount=6;ci.pPoolSizes=sizes;
    VkDescriptorPool p=VK_NULL_HANDLE;e->d->fn.CreateDescriptorPool(e->d->device,&ci,nullptr,&p);return p;
}
static VkDescriptorSet alloc_set(GLExec *e,VkDescriptorSetLayout layout){
    DescriptorPools &pools=kept_by(e).pools;DescriptorPools::Frame &f=pools.frames[pools.current];
    for(;;){
        if(f.used>=f.pools.size()){VkDescriptorPool p=new_pool(e);if(!p)return VK_NULL_HANDLE;f.pools.push_back(p);}
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};ai.descriptorPool=f.pools[f.used];ai.descriptorSetCount=1;ai.pSetLayouts=&layout;
        VkDescriptorSet s;VkResult r=e->d->fn.AllocateDescriptorSets(e->d->device,&ai,&s);
        if(r==VK_SUCCESS){e->descriptor_sets++;return s;}
        if(r==VK_ERROR_OUT_OF_POOL_MEMORY||r==VK_ERROR_FRAGMENTED_POOL){f.used++;continue;}
        return VK_NULL_HANDLE;}
}
static uint32_t unit_slot(uint32_t dim,bool arrayed){ /* 0 1D, 1 2D, 2 3D, 3 cube, 4 2D array, 5 cube array, 6 buffer, 7 1D array / rect */
    switch(dim){case 0:return arrayed?7:0;case 1:return arrayed?4:1;case 2:return 2;case 3:return arrayed?5:3;case 4:return 7;case 5:return 6;default:return 1;}
}
static VkBufferView texel_view(GLExec *e,Texture *t){
    if(!t||!t->buffer)return VK_NULL_HANDLE;
    Buffer *b=vk_buffer_of(e->d,e->dev,t->buffer);if(!b)return VK_NULL_HANDLE;
    if(t->buffer_view&&t->buffer_generation==b->serial)return t->buffer_view;
    b->fresh=false;return tex_texels(e,t,b->handle,b->size,b->serial);
}
/* what the draws keep of a program: new with every link, gone with the program */
void draws_forget(GLExec *e,Program *p,bool again){kept_by(e).pipe_memo.valid=false;if(p->draws)delete &kept_of(p);p->draws=again?new ProgramDraws():nullptr;}
static bool upload_default_blocks(GLExec *e,Program *p){
    ProgramDraws &kept=kept_of(p);Device *d=e->d;const uint64_t align=std::max<uint64_t>(256,d->props.limits.minUniformBufferOffsetAlignment);
    for(uint32_t st:p->default_stages){
        if(!p->block_dirty[st]&&kept.default_buffer[st]&&
           kept.default_chunk[st]<d->ring.size()&&
           d->ring[kept.default_chunk[st]].handle==kept.default_buffer[st]&&
           d->ring[kept.default_chunk[st]].cycle==kept.default_cycle[st]&&
           !d->ring[kept.default_chunk[st]].retiring){
            /* Reuse also extends the GPU read lifetime: recycling by the original upload's serial can overwrite
               an unchanged block while this submission still reads it. Keep Gemini's upload/descriptor reuse. */
            auto &chunk=d->ring[kept.default_chunk[st]];
            chunk.serial=std::max(chunk.serial,vk_recording_serial(d));
            continue;
        }
        /* A full chunk is still protected by its last reading serial, but no
           longer accepts new cache pins. Migrate on first use after retirement;
           unchanged uniforms keep the ordinary cache hit within the new chunk. */
        VkBuffer buf;uint64_t off;void *m;if(!vk_ring_alloc(d,p->block_size[st],align,&buf,&off,&m))return false;
        memcpy(m,p->block[st],p->block_size[st]);
        kept.default_buffer[st]=buf;kept.default_offset[st]=off;
        kept.default_chunk[st]=d->ring_current;kept.default_cycle[st]=d->ring[d->ring_current].cycle;
        p->block_dirty[st]=0;
        e->uniform_uploads++;e->uniform_bytes+=p->block_size[st];
    }
    return true;
}
/* Per-draw scratch storage of the executor thread: cleared, never shrunk, so the hot path does not allocate. */
struct BufEnt{VkBuffer b;uint64_t range;};struct UnitEnt{uint64_t a,b;};struct UnitWhere{uint32_t unit_index,element;};
static std::vector<uint32_t> s_offsets,s_o0,s_o3;static std::vector<BufEnt> s_bufents;static std::vector<UnitEnt> s_unitents;static std::vector<UnitWhere> s_where;
static std::string s_key;
/* Builds (or finds this frame) and binds the program's four sets with the current GL bindings. */
static bool bind_descriptors(GLExec *e,Program *p,VkPipelineBindPoint point){
    ProgramDraws &kept=kept_of(p);Device *d=e->d;VkCommandBuffer cmd=e->bound_cmd;
    Draws &k_=kept_by(e);DescriptorPools &pools=k_.pools;const uint32_t watch=draw_watch(e);
    std::string dbg_text;std::string *dbg=watch&WATCH_TEXT?&dbg_text:nullptr;
    if(dbg){char b[64];snprintf(b,sizeof b,"draw program %u:",p->name);dbg_text=b;
        for(uint32_t a=0;a<16;++a){const VertexAttrib &at=e->s.attrib[a];if(!at.enabled)continue;const VertexBinding &vb=e->s.binding[at.binding];char ab[160];
            snprintf(ab,sizeof ab," a%u:{type %x size %u%s%s rel %u bind %u stride %u div %u%s}",a,at.type,at.size,at.normalized?" norm":"",at.integer?" int":"",at.relative,at.binding,vb.stride,vb.divisor,vb.address?" addr":"");dbg_text+=ab;}}
    if(!upload_default_blocks(e,p))return false;
    VkDescriptorSet sets[SET_COUNT]={};std::vector<uint32_t> &offsets=s_offsets;offsets.clear();
    /* set 0: uniform blocks (dynamic) */
    if(p->set_layout[SET_UBO]!=e->empty_layout){
        std::vector<BufEnt> &ents=s_bufents;ents.clear();
        const uint64_t ualign=d->props.limits.minUniformBufferOffsetAlignment;
        for(uint32_t b:p->ubo_bindings){
            BufRef r;bool ok=false;
            if(e->s.ubo_unified&&e->s.ubo_address[b].address)ok=by_address(e,e->s.ubo_address[b].address,e->s.ubo_address[b].length,&r);
            else if(e->s.ubo[b].buffer)ok=by_name(e,e->s.ubo[b].buffer,e->s.ubo[b].offset,&r),r.size=ok&&e->s.ubo[b].size?std::min<uint64_t>(r.size,e->s.ubo[b].size):r.size;
            ok=ok&&r.size; /* nothing left of it: as if there were none */
            uint64_t want=p->ubo_size[b]?p->ubo_size[b]:r.size;
            if(!ok){ents.push_back({e->zero_buffer,std::min<uint64_t>(65536,std::max<uint64_t>(want,16))});offsets.push_back(0);continue;}
            if(r.offset%ualign){ /* GPU copy of the range to an aligned place, in command order */
                uint64_t bytes=std::min(want,r.b->size-r.offset);VkBuffer rb;uint64_t ro;void *m;
                if(!vk_ring_alloc(d,bytes,256,&rb,&ro,&m))return false;
                bool was=e->rendering;if(was){end_pass(e,"ubo-realign-copy");}
                vk_barrier(d,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,VK_ACCESS_2_MEMORY_WRITE_BIT,VK_PIPELINE_STAGE_2_COPY_BIT,VK_ACCESS_2_TRANSFER_READ_BIT|VK_ACCESS_2_TRANSFER_WRITE_BIT);
                VkBufferCopy c{r.offset,ro,bytes};d->fn.CmdCopyBuffer(cmd,r.buffer,rb,1,&c);
                vk_barrier(d,VK_PIPELINE_STAGE_2_COPY_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,VK_ACCESS_2_UNIFORM_READ_BIT);
                if(was)begin_rendering(e);
                e->misaligned_ubo_copies++;r.buffer=rb;r.offset=ro;r.size=bytes;}
            uint64_t range=std::min<uint64_t>(std::min<uint64_t>(want,r.size),d->props.limits.maxUniformBufferRange);if(!range)range=std::min<uint64_t>(r.size,16);
            if(dbg){char tb[96];snprintf(tb,sizeof tb," ubo%u:%s+%llu/%llu(want %llu)",b,e->s.ubo_unified&&e->s.ubo_address[b].address?"addr":"name",(unsigned long long)r.offset,(unsigned long long)range,(unsigned long long)want);*dbg+=tb;
                if(r.b&&r.b->host_visible&&r.buffer==r.b->handle){const float *fv=(const float*)((const uint8_t*)r.b->mem.mapped+r.offset);*dbg+="[";
                    for(uint64_t q=0;q<range/4&&q<64;++q){char nb[24];snprintf(nb,sizeof nb,"%s%g",q?" ":"",fv[q]);*dbg+=nb;}*dbg+="]";
                    if(range==848){const uint64_t *hv=(const uint64_t*)((const uint8_t*)fv+224);*dbg+="{shadow handles@224:";for(int q=0;q<6;++q){char nb[24];snprintf(nb,sizeof nb," %llx",(unsigned long long)hv[q]);*dbg+=nb;}*dbg+="}";}
                    if(range>=560){const uint64_t *hv=(const uint64_t*)((const uint8_t*)fv+560);*dbg+="{u64@560:";for(uint64_t q=0;q<(range-560)/8&&q<20;++q){char nb[24];snprintf(nb,sizeof nb," %llx",(unsigned long long)hv[q]);*dbg+=nb;}*dbg+="}";}}}
            ents.push_back({r.buffer,range});offsets.push_back((uint32_t)r.offset);
        }
        for(uint32_t st:p->default_stages){ents.push_back({kept.default_buffer[st],p->block_size[st]});offsets.push_back((uint32_t)kept.default_offset[st]);}
        /* the program's previous set 0 when its buffers and ranges are the same (only the dynamic offsets differ) */
        if(!dbg&&kept.ubo_set&&kept.ubo_pool_generation==pools.generation&&kept.ubo_ents.size()==ents.size()*sizeof(BufEnt)&&
           !memcmp(kept.ubo_ents.data(),ents.data(),kept.ubo_ents.size()))sets[SET_UBO]=kept.ubo_set;
        else{
        std::string &key=s_key;key.clear();uint64_t lk=(uint64_t)p->set_layout[SET_UBO];key.append((const char*)&lk,8);key.append((const char*)ents.data(),ents.size()*sizeof(BufEnt));
        auto &cache=pools.frames[pools.current].cache;auto f=cache.find(key);
        if(f!=cache.end())sets[SET_UBO]=f->second;
        else{VkDescriptorSet s=alloc_set(e,p->set_layout[SET_UBO]);if(!s)return false;
            std::vector<VkDescriptorBufferInfo> bi(ents.size());std::vector<VkWriteDescriptorSet> w(ents.size());
            for(size_t i=0;i<ents.size();++i){bi[i]={ents[i].b,0,ents[i].range};w[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};w[i].dstSet=s;
                w[i].dstBinding=i<p->ubo_bindings.size()?p->ubo_bindings[i]:DEFAULT_BLOCK_BINDING+p->default_stages[i-p->ubo_bindings.size()];
                w[i].descriptorCount=1;w[i].descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;w[i].pBufferInfo=&bi[i];}
            d->fn.UpdateDescriptorSets(d->device,(uint32_t)w.size(),w.data(),0,nullptr);cache[key]=s;sets[SET_UBO]=s;}
        kept.ubo_set=sets[SET_UBO];kept.ubo_pool_generation=pools.generation;kept.ubo_ents.assign((const uint8_t*)ents.data(),(const uint8_t*)ents.data()+ents.size()*sizeof(BufEnt));
        }
    }
    if(p->uses_bindless)sets[SET_BINDLESS]=e->bindless_set;
    /* set 2: texture and image units (a sampler / image array at binding b spans units b..b+count-1, as in GL) */
    bool units_reused=false,units_known=false;
    if(p->set_layout[SET_UNITS]!=e->empty_layout&&!dbg){
        static std::vector<uint32_t> sig;sig.clear();
        for(const auto &u:p->units)for(uint32_t k=0;k<u.count;++k){const uint32_t unit=u.binding+k;
            if(u.kind==DK_SAMPLED){if(unit>=MAX_UNITS){sig.clear();break;}sig.push_back(e->s.unit_tex[unit][unit_slot(u.dim,u.arrayed)]);sig.push_back(e->s.unit_sampler[unit]);}
            else if(u.kind==DK_TEXEL_BUFFER){if(unit>=MAX_UNITS){sig.clear();break;}sig.push_back(e->s.unit_tex[unit][6]);sig.push_back((uint32_t)d->buffer_epoch);} /* its buffer may be another one of the same name */
            else{uint32_t iu=unit-IMAGE_UNIT_BASE;if(iu>=e->s.image_units.size()){sig.clear();break;}const auto &im=e->s.image_units[iu];
                sig.push_back(im.texture);sig.push_back((uint32_t)im.level);sig.push_back((uint32_t)im.layer);sig.push_back(im.layered?1u:0u);sig.push_back(im.format);}}
        if(!sig.empty()&&kept.units_set&&kept.units_epoch==e->tex_epoch&&kept.units_pool_generation==pools.generation&&sig==kept.units_sig){sets[SET_UNITS]=kept.units_set;units_reused=true;}
        else if(!sig.empty()){units_known=true;kept.units_sig=sig;kept.units_set=VK_NULL_HANDLE;}
    }
    if(p->set_layout[SET_UNITS]!=e->empty_layout&&!units_reused){
        std::vector<UnitEnt> &ents=s_unitents;std::vector<UnitWhere> &where=s_where;ents.clear();where.clear();
        for(uint32_t ui=0;ui<p->units.size();++ui){const auto &u=p->units[ui];
          for(uint32_t k=0;k<u.count;++k){
            const uint32_t unit=u.binding+k;
            if(u.kind==DK_SAMPLED){
                if(unit>=MAX_UNITS){gl_note(e,"unit-range","texture unit %u out of range",unit);return false;}
                uint32_t name=e->s.unit_tex[unit][unit_slot(u.dim,u.arrayed)];Texture *t=name?tex_get(e,name):nullptr;
                const bool placeholder=!t||!t->allocated;
                if(!t||!t->allocated)t=dummy_texture(e,u.dim,u.arrayed,u.shadow,u.base);
                if(!t){gl_note(e,"dummy","no placeholder texture");return false;}
                const SamplerState *st=e->s.unit_sampler[unit]?sampler_get(e,e->s.unit_sampler[unit]):nullptr;if(!st)st=&t->params;
                if(dbg){char b[160];snprintf(b,sizeof b," u%u:%s%u(dim%u%s fmt%d %ux%u cmp%u min%x s%u)",unit,placeholder?"PLACEHOLDER":"t",placeholder?name:t->name,u.dim,u.arrayed?"a":"",(int)t->format,t->width,t->height,st->compare_mode==GL_COMPARE_REF_TO_TEXTURE,st->min_filter,e->s.unit_sampler[unit]);*dbg+=b;}
                VkImageView v=tex_sampled_view(e,t);VkSampler smp=sampler_for(e,*st,u.base==BT_INT||u.base==BT_UINT);
                if(!v||!smp)return false;ents.push_back({(uint64_t)v,(uint64_t)smp});}
            else if(u.kind==DK_TEXEL_BUFFER){
                if(unit>=MAX_UNITS){gl_note(e,"unit-range","texture unit %u out of range",unit);return false;}
                uint32_t name=e->s.unit_tex[unit][6];Texture *t=name?tex_get(e,name):nullptr;VkBufferView v=texel_view(e,t);
                if(!v)v=e->default_texel[u.base==BT_INT?1:u.base==BT_UINT?2:0];ents.push_back({(uint64_t)v,0});}
            else{
                uint32_t iu=unit-IMAGE_UNIT_BASE;if(iu>=e->s.image_units.size()){gl_note(e,"image-unit","image unit %u out of range",iu);return false;}
                auto &im=e->s.image_units[iu];Texture *t=im.texture?tex_get(e,im.texture):nullptr;
                if(!t||!t->allocated){gl_note(e,"image-unbound","a shader writes an image unit with no image bound (unit %u)",iu);return false;}
                bool dep,stn,cp,r4;VkFormat f=im.format?vk_format_of(im.format,&dep,&stn,&cp,&r4):t->format;if(f==VK_FORMAT_UNDEFINED)f=t->format;
                uint32_t layer=im.layered?0:(uint32_t)std::max(0,im.layer);uint32_t lc=im.layered?t->layers:1;
                VkImageViewType vt=im.layered?t->view_type:(t->target==GL_TEXTURE_3D?VK_IMAGE_VIEW_TYPE_3D:VK_IMAGE_VIEW_TYPE_2D);
                if(!im.layered&&t->target==GL_TEXTURE_3D){layer=0;lc=1;}
                VkImageView v=tex_view(e,t,im.level,1,layer,lc,vt,VK_IMAGE_ASPECT_COLOR_BIT,f);if(!v)return false;ents.push_back({(uint64_t)v,1});}
            where.push_back({ui,k});
          }
        }
        std::string &key=s_key;key.clear();uint64_t lk=(uint64_t)p->set_layout[SET_UNITS];key.append((const char*)&lk,8);key.append((const char*)ents.data(),ents.size()*sizeof(UnitEnt));
        auto &cache=pools.frames[pools.current].cache;auto f=cache.find(key);
        if(f!=cache.end())sets[SET_UNITS]=f->second;
        else{VkDescriptorSet s=alloc_set(e,p->set_layout[SET_UNITS]);if(!s)return false;
            std::vector<VkDescriptorImageInfo> ii(ents.size());std::vector<VkBufferView> bv(ents.size());std::vector<VkWriteDescriptorSet> w(ents.size());
            for(size_t i=0;i<ents.size();++i){auto &u=p->units[where[i].unit_index];w[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};w[i].dstSet=s;w[i].dstBinding=u.binding;
                w[i].dstArrayElement=where[i].element;w[i].descriptorCount=1;
                if(u.kind==DK_SAMPLED){ii[i]={(VkSampler)ents[i].b,(VkImageView)ents[i].a,VK_IMAGE_LAYOUT_GENERAL};w[i].descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;w[i].pImageInfo=&ii[i];}
                else if(u.kind==DK_TEXEL_BUFFER){bv[i]=(VkBufferView)ents[i].a;w[i].descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;w[i].pTexelBufferView=&bv[i];}
                else{ii[i]={VK_NULL_HANDLE,(VkImageView)ents[i].a,VK_IMAGE_LAYOUT_GENERAL};w[i].descriptorType=u.kind==DK_STORAGE_TEXEL_BUFFER?VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;w[i].pImageInfo=&ii[i];}}
            d->fn.UpdateDescriptorSets(d->device,(uint32_t)w.size(),w.data(),0,nullptr);cache[key]=s;sets[SET_UNITS]=s;}
        if(units_known){kept.units_set=sets[SET_UNITS];kept.units_epoch=e->tex_epoch;kept.units_pool_generation=pools.generation;}
    }
    /* set 3: storage blocks (dynamic) */
    if(p->set_layout[SET_SSBO]!=e->empty_layout){
        std::vector<BufEnt> &ents=s_bufents;ents.clear();
        const uint64_t salign=d->props.limits.minStorageBufferOffsetAlignment;
        for(uint32_t b:p->ssbo_bindings){
            BufRef r;bool ok=e->s.ssbo[b].buffer&&by_name(e,e->s.ssbo[b].buffer,e->s.ssbo[b].offset,&r)&&r.size;
            if(!ok){ents.push_back({e->zero_buffer,65536});offsets.push_back(0);continue;}
            if(r.offset%salign){gl_note(e,"ssbo-align","storage block offset %llu not aligned to %llu",(unsigned long long)r.offset,(unsigned long long)salign);return false;}
            uint64_t range=e->s.ssbo[b].size?std::min<uint64_t>(e->s.ssbo[b].size,r.size):r.size;
            ents.push_back({r.buffer,range});offsets.push_back((uint32_t)r.offset);}
        if(!dbg&&kept.ssbo_set&&kept.ssbo_pool_generation==pools.generation&&kept.ssbo_ents.size()==ents.size()*sizeof(BufEnt)&&
           !memcmp(kept.ssbo_ents.data(),ents.data(),kept.ssbo_ents.size()))sets[SET_SSBO]=kept.ssbo_set;
        else{
        std::string &key=s_key;key.clear();uint64_t lk=(uint64_t)p->set_layout[SET_SSBO];key.append((const char*)&lk,8);key.append((const char*)ents.data(),ents.size()*sizeof(BufEnt));
        auto &cache=pools.frames[pools.current].cache;auto f=cache.find(key);
        if(f!=cache.end())sets[SET_SSBO]=f->second;
        else{VkDescriptorSet s=alloc_set(e,p->set_layout[SET_SSBO]);if(!s)return false;
            std::vector<VkDescriptorBufferInfo> bi(ents.size());std::vector<VkWriteDescriptorSet> w(ents.size());
            for(size_t i=0;i<ents.size();++i){bi[i]={ents[i].b,0,ents[i].range};w[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};w[i].dstSet=s;w[i].dstBinding=p->ssbo_bindings[i];
                w[i].descriptorCount=1;w[i].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;w[i].pBufferInfo=&bi[i];}
            d->fn.UpdateDescriptorSets(d->device,(uint32_t)w.size(),w.data(),0,nullptr);cache[key]=s;sets[SET_SSBO]=s;}
        kept.ssbo_set=sets[SET_SSBO];kept.ssbo_pool_generation=pools.generation;kept.ssbo_ents.assign((const uint8_t*)ents.data(),(const uint8_t*)ents.data()+ents.size()*sizeof(BufEnt));
        }
    }
    if(dbg)draw_text(e,dbg_text.c_str());
    /* bind what changed (one call for the whole range when the layout changed) */
    std::vector<uint32_t> &o0=s_o0,&o3=s_o3;size_t n0=p->ubo_bindings.size()+p->default_stages.size();
    o0.assign(offsets.begin(),offsets.begin()+std::min(n0,offsets.size()));o3.assign(offsets.begin()+std::min(n0,offsets.size()),offsets.end());
    const bool relayout=e->bound_layout!=p->layout;static const std::vector<uint32_t> none;
    for(int s=0;s<SET_COUNT;++s){
        if(!sets[s])continue;
        const std::vector<uint32_t> &use=s==SET_UBO?o0:s==SET_SSBO?o3:none;
        if(!relayout&&e->bound_sets[s]==sets[s]&&k_.bound_offsets[s]==use)continue;
        d->fn.CmdBindDescriptorSets(cmd,point,p->layout,(uint32_t)s,1,&sets[s],(uint32_t)use.size(),use.data());
        e->bound_sets[s]=sets[s];k_.bound_offsets[s]=use;
    }
    if(relayout){for(int s=0;s<SET_COUNT;++s)if(!sets[s])e->bound_sets[s]=VK_NULL_HANDLE;e->bound_layout=p->layout;}
    return true;
}

/* ---------------------------------------------------------------- draw preparation */
static VkPrimitiveTopology topology_of(uint32_t mode,bool *ok){
    *ok=true;
    switch(mode){case GL_POINTS:return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;case GL_LINES:return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;case GL_LINE_STRIP:return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
        case GL_TRIANGLES:return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;case GL_TRIANGLE_STRIP:return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;case GL_TRIANGLE_FAN:return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
        case GL_LINES_ADJACENCY:return VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY;case GL_LINE_STRIP_ADJACENCY:return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY;
        case GL_TRIANGLES_ADJACENCY:return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST_WITH_ADJACENCY;case GL_TRIANGLE_STRIP_ADJACENCY:return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY;
        case GL_PATCHES:return VK_PRIMITIVE_TOPOLOGY_PATCH_LIST;default:*ok=false;return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;}
}
static uint32_t topology_class(VkPrimitiveTopology t){
    switch(t){case VK_PRIMITIVE_TOPOLOGY_POINT_LIST:return 0;case VK_PRIMITIVE_TOPOLOGY_LINE_LIST:case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP:case VK_PRIMITIVE_TOPOLOGY_LINE_LIST_WITH_ADJACENCY:
        case VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY:return 1;case VK_PRIMITIVE_TOPOLOGY_PATCH_LIST:return 3;default:return 2;}
}
static VkFormat vertex_format(const VertexAttrib &a){
    const uint32_t n=a.size>=1&&a.size<=4?a.size:4;
    static const VkFormat f32[4]={VK_FORMAT_R32_SFLOAT,VK_FORMAT_R32G32_SFLOAT,VK_FORMAT_R32G32B32_SFLOAT,VK_FORMAT_R32G32B32A32_SFLOAT};
    static const VkFormat f16[4]={VK_FORMAT_R16_SFLOAT,VK_FORMAT_R16G16_SFLOAT,VK_FORMAT_R16G16B16_SFLOAT,VK_FORMAT_R16G16B16A16_SFLOAT};
    static const VkFormat ub[3][4]={{VK_FORMAT_R8_UNORM,VK_FORMAT_R8G8_UNORM,VK_FORMAT_R8G8B8_UNORM,VK_FORMAT_R8G8B8A8_UNORM},{VK_FORMAT_R8_USCALED,VK_FORMAT_R8G8_USCALED,VK_FORMAT_R8G8B8_USCALED,VK_FORMAT_R8G8B8A8_USCALED},{VK_FORMAT_R8_UINT,VK_FORMAT_R8G8_UINT,VK_FORMAT_R8G8B8_UINT,VK_FORMAT_R8G8B8A8_UINT}};
    static const VkFormat sb[3][4]={{VK_FORMAT_R8_SNORM,VK_FORMAT_R8G8_SNORM,VK_FORMAT_R8G8B8_SNORM,VK_FORMAT_R8G8B8A8_SNORM},{VK_FORMAT_R8_SSCALED,VK_FORMAT_R8G8_SSCALED,VK_FORMAT_R8G8B8_SSCALED,VK_FORMAT_R8G8B8A8_SSCALED},{VK_FORMAT_R8_SINT,VK_FORMAT_R8G8_SINT,VK_FORMAT_R8G8B8_SINT,VK_FORMAT_R8G8B8A8_SINT}};
    static const VkFormat us[3][4]={{VK_FORMAT_R16_UNORM,VK_FORMAT_R16G16_UNORM,VK_FORMAT_R16G16B16_UNORM,VK_FORMAT_R16G16B16A16_UNORM},{VK_FORMAT_R16_USCALED,VK_FORMAT_R16G16_USCALED,VK_FORMAT_R16G16B16_USCALED,VK_FORMAT_R16G16B16A16_USCALED},{VK_FORMAT_R16_UINT,VK_FORMAT_R16G16_UINT,VK_FORMAT_R16G16B16_UINT,VK_FORMAT_R16G16B16A16_UINT}};
    static const VkFormat ss[3][4]={{VK_FORMAT_R16_SNORM,VK_FORMAT_R16G16_SNORM,VK_FORMAT_R16G16B16_SNORM,VK_FORMAT_R16G16B16A16_SNORM},{VK_FORMAT_R16_SSCALED,VK_FORMAT_R16G16_SSCALED,VK_FORMAT_R16G16B16_SSCALED,VK_FORMAT_R16G16B16A16_SSCALED},{VK_FORMAT_R16_SINT,VK_FORMAT_R16G16_SINT,VK_FORMAT_R16G16B16_SINT,VK_FORMAT_R16G16B16A16_SINT}};
    static const VkFormat ui[4]={VK_FORMAT_R32_UINT,VK_FORMAT_R32G32_UINT,VK_FORMAT_R32G32B32_UINT,VK_FORMAT_R32G32B32A32_UINT};
    static const VkFormat si[4]={VK_FORMAT_R32_SINT,VK_FORMAT_R32G32_SINT,VK_FORMAT_R32G32B32_SINT,VK_FORMAT_R32G32B32A32_SINT};
    const int mode=a.integer?2:a.normalized?0:1;
    switch(a.type){case GL_FLOAT:return f32[n-1];case GL_HALF_FLOAT:return f16[n-1];case GL_UNSIGNED_BYTE:return ub[mode][n-1];case GL_BYTE:return sb[mode][n-1];
        case GL_UNSIGNED_SHORT:return us[mode][n-1];case GL_SHORT:return ss[mode][n-1];case GL_UNSIGNED_INT:return a.integer?ui[n-1]:VK_FORMAT_UNDEFINED;case GL_INT:return a.integer?si[n-1]:VK_FORMAT_UNDEFINED;
        case GL_INT_2_10_10_10_REV:return a.normalized?VK_FORMAT_A2B10G10R10_SNORM_PACK32:VK_FORMAT_A2B10G10R10_SSCALED_PACK32;
        case GL_UNSIGNED_INT_2_10_10_10_REV:return a.normalized?VK_FORMAT_A2B10G10R10_UNORM_PACK32:VK_FORMAT_A2B10G10R10_USCALED_PACK32;
        case GL_UNSIGNED_INT_10F_11F_11F_REV:return VK_FORMAT_B10G11R11_UFLOAT_PACK32;default:return VK_FORMAT_UNDEFINED;}
}
/* the *_UINT / *_SINT format with the same layout as a *_USCALED / *_SSCALED one (UNDEFINED for any other format) */
static VkFormat scaled_as_integer(VkFormat f,bool *is_signed){
    switch(f){
    case VK_FORMAT_R8_USCALED:*is_signed=false;return VK_FORMAT_R8_UINT;case VK_FORMAT_R8G8_USCALED:*is_signed=false;return VK_FORMAT_R8G8_UINT;
    case VK_FORMAT_R8G8B8_USCALED:*is_signed=false;return VK_FORMAT_R8G8B8_UINT;case VK_FORMAT_R8G8B8A8_USCALED:*is_signed=false;return VK_FORMAT_R8G8B8A8_UINT;
    case VK_FORMAT_R16_USCALED:*is_signed=false;return VK_FORMAT_R16_UINT;case VK_FORMAT_R16G16_USCALED:*is_signed=false;return VK_FORMAT_R16G16_UINT;
    case VK_FORMAT_R16G16B16_USCALED:*is_signed=false;return VK_FORMAT_R16G16B16_UINT;case VK_FORMAT_R16G16B16A16_USCALED:*is_signed=false;return VK_FORMAT_R16G16B16A16_UINT;
    case VK_FORMAT_R8_SSCALED:*is_signed=true;return VK_FORMAT_R8_SINT;case VK_FORMAT_R8G8_SSCALED:*is_signed=true;return VK_FORMAT_R8G8_SINT;
    case VK_FORMAT_R8G8B8_SSCALED:*is_signed=true;return VK_FORMAT_R8G8B8_SINT;case VK_FORMAT_R8G8B8A8_SSCALED:*is_signed=true;return VK_FORMAT_R8G8B8A8_SINT;
    case VK_FORMAT_R16_SSCALED:*is_signed=true;return VK_FORMAT_R16_SINT;case VK_FORMAT_R16G16_SSCALED:*is_signed=true;return VK_FORMAT_R16G16_SINT;
    case VK_FORMAT_R16G16B16_SSCALED:*is_signed=true;return VK_FORMAT_R16G16B16_SINT;case VK_FORMAT_R16G16B16A16_SSCALED:*is_signed=true;return VK_FORMAT_R16G16B16A16_SINT;
    case VK_FORMAT_A2B10G10R10_USCALED_PACK32:*is_signed=false;return VK_FORMAT_A2B10G10R10_UINT_PACK32;
    case VK_FORMAT_A2B10G10R10_SSCALED_PACK32:*is_signed=true;return VK_FORMAT_A2B10G10R10_SINT_PACK32;
    default:return VK_FORMAT_UNDEFINED;}
}
static bool vertex_format_supported(GLExec *e,VkFormat f){
    auto &known=kept_by(e).vertex_formats;auto k=known.find((int)f);if(k!=known.end())return k->second;
    VkFormatProperties fp;e->d->fn.GetPhysicalDeviceFormatProperties(e->d->physical,f,&fp);bool ok=(fp.bufferFeatures&VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT)!=0;
    /* FGO_VK_DISABLE=scaled (diagnostics): the *SCALED vertex formats are treated as absent, as on the Adreno 740, so the
       integer fetch + shader conversion path runs on any device */
    {bool sg;const char *dis=getenv("FGO_VK_DISABLE");if(ok&&dis&&strstr(dis,"scaled")&&scaled_as_integer(f,&sg)!=VK_FORMAT_UNDEFINED)ok=false;}
    known[(int)f]=ok;char b[120];snprintf(b,sizeof b,"vulkan executor: vertex format %d %s",(int)f,ok?"supported":"NOT supported");fgo_log(e->log,ok?0:1,b);return ok;
}
static VkCompareOp cmp_op(uint32_t f){switch(f){case GL_NEVER:return VK_COMPARE_OP_NEVER;case GL_LESS:return VK_COMPARE_OP_LESS;case GL_EQUAL:return VK_COMPARE_OP_EQUAL;case GL_LEQUAL:return VK_COMPARE_OP_LESS_OR_EQUAL;
    case GL_GREATER:return VK_COMPARE_OP_GREATER;case GL_NOTEQUAL:return VK_COMPARE_OP_NOT_EQUAL;case GL_GEQUAL:return VK_COMPARE_OP_GREATER_OR_EQUAL;default:return VK_COMPARE_OP_ALWAYS;}}
static VkStencilOp st_op(uint32_t o){switch(o){case GL_ZERO:return VK_STENCIL_OP_ZERO;case GL_REPLACE:return VK_STENCIL_OP_REPLACE;case GL_INCR:return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
    case GL_DECR:return VK_STENCIL_OP_DECREMENT_AND_CLAMP;case GL_INVERT:return VK_STENCIL_OP_INVERT;case GL_INCR_WRAP:return VK_STENCIL_OP_INCREMENT_AND_WRAP;case GL_DECR_WRAP:return VK_STENCIL_OP_DECREMENT_AND_WRAP;default:return VK_STENCIL_OP_KEEP;}}

struct DrawSetup { Program *p=nullptr; BindingList vertex_bindings; /* GL binding index per Vulkan binding (15: defaults) */ };
/* pipeline, dynamic state, descriptors and vertex buffers for a draw of `mode` with the current state */
/* FGO_VK_CALL_TIMING window: rdtsc time of the stages of an indexed draw (measurement only) */
uint64_t vk_draw_stage_ticks[6]={};
static bool prepare_draw_once(GLExec *e,uint32_t mode,DrawSetup &ds){
    Device *d=e->d;
    Draws &k_=kept_by(e);const bool st=draw_watch(e)&WATCH_TIMES;uint64_t ts=st?__rdtsc():0;
#define FGO_STAGE(k) if(st){uint64_t now_=__rdtsc();vk_draw_stage_ticks[k]+=now_-ts;ts=now_;}
    Program *p=nullptr;
    if(e->active_program&&e->active_program_name==e->s.program){
        p=e->active_program;
    }else{
        p=program_get(e,e->s.program);
        if(p){e->active_program=p;e->active_program_name=e->s.program;}
    }
    e->prep_gl_error=false;e->prep_driver_refused=false;
    if(!p||!p->linked||p->compute){gl_fail(e,"draw without a linked graphics program");e->prep_gl_error=true;return false;}
    ds.p=p;
    bool tok;VkPrimitiveTopology topo=topology_of(mode,&tok);if(!tok){gl_note(e,"mode","draw mode 0x%x has no Vulkan topology",mode);return false;}
    if(!begin_rendering(e))return false;
    VkCommandBuffer cmd=e->bound_cmd;const uint32_t watch=draw_watch(e); /* of this pass */
    if(e->s.clip_depth==GL_NEGATIVE_ONE_TO_ONE)e->neg_one_depth_draws++;
    /* pipeline description and key */
    /* pipeline: the previous draw's pipeline is reused when everything its key is made of is unchanged (same program and
       generation, topology class, vertex attributes, attachment formats, blend when it is not dynamic, flags); otherwise
       the key is built and looked up. the memo is cleared whenever a program releases its Vulkan objects. */
    static GraphicsDesc g;g.topology=topo;
    const uint32_t cls=topology_class(topo);
    g.color_count=e->render_color_count;memcpy(g.colors,e->render_colors,sizeof g.colors);g.depth=e->render_depth;g.stencil=e->render_stencil;
    for(uint32_t k=0;k<g.color_count;++k){g.blend[k]=e->s.blend[k];if(g.colors[k]==VK_FORMAT_UNDEFINED)g.blend[k].enable=false;}
    g.alpha_to_coverage=e->s.alpha_to_coverage;g.depth_clamp=e->s.depth_clamp;g.polygon_mode=e->s.polygon_mode;g.clip_mask=p->writes_clip?e->s.clip_mask:0xFF;
    g.diag_trivial_fs=watch>>8==2;
    const uint32_t flags=(g.alpha_to_coverage?1:0)|(g.depth_clamp?2:0)|(g.polygon_mode<<4)|(g.clip_mask<<20)|(g.diag_trivial_fs?0x80000000u:0);
    Draws::PipeMemo &memo=k_.pipe_memo;
    bool hit=memo.valid&&memo.p==p&&memo.gen==p->generation&&memo.cls==cls&&memo.flags==flags&&memo.color_count==g.color_count&&
             !memcmp(memo.colors,g.colors,sizeof g.colors)&&memo.depth==g.depth&&memo.stencil==g.stencil&&!memcmp(memo.attrib,e->s.attrib.data(),sizeof memo.attrib);
    if(hit)for(uint32_t b=0;b<16&&hit;++b)hit=memo.divisor[b]==e->s.binding[b].divisor;
    if(hit&&!d->has_eds3)for(uint32_t k=0;k<g.color_count&&hit;++k){const BlendState &a=memo.blend[k],&c=g.blend[k];
        hit=a.enable==c.enable&&a.src_rgb==c.src_rgb&&a.dst_rgb==c.dst_rgb&&a.src_a==c.src_a&&a.dst_a==c.dst_a&&a.eq_rgb==c.eq_rgb&&a.eq_a==c.eq_a&&a.mask==c.mask;}
    VkPipeline pl=VK_NULL_HANDLE;
    if(!hit){
        for(uint32_t i=0;i<kept_of(p).pipe_cache_count;++i){
            const auto &c=kept_of(p).pipe_cache[i];
            if(c.gen==p->generation&&c.cls==cls&&c.flags==flags&&c.color_count==g.color_count&&
               !memcmp(c.colors,g.colors,sizeof g.colors)&&c.depth==g.depth&&c.stencil==g.stencil&&
               !memcmp(c.attrib,e->s.attrib.data(),sizeof c.attrib)){
                bool bmatch=true;
                for(uint32_t b=0;b<16&&bmatch;++b)bmatch=(c.divisor[b]==e->s.binding[b].divisor);
                if(bmatch&&!d->has_eds3)for(uint32_t k=0;k<g.color_count&&bmatch;++k){
                    const BlendState &ba=c.blend[k],&bc=g.blend[k];
                    bmatch=(ba.enable==bc.enable&&ba.src_rgb==bc.src_rgb&&ba.dst_rgb==bc.dst_rgb&&
                            ba.src_a==bc.src_a&&ba.dst_a==bc.dst_a&&ba.eq_rgb==bc.eq_rgb&&ba.eq_a==bc.eq_a&&ba.mask==bc.mask);
                }
                if(bmatch){
                    hit=true;pl=c.pl;ds.vertex_bindings=c.vb;
                    memo.valid=true;memo.p=p;memo.gen=p->generation;memo.cls=cls;memo.flags=flags;memo.color_count=g.color_count;
                    memcpy(memo.colors,g.colors,sizeof g.colors);memo.depth=g.depth;memo.stencil=g.stencil;
                    memcpy(memo.attrib,e->s.attrib.data(),sizeof memo.attrib);
                    for(uint32_t b=0;b<16;++b)memo.divisor[b]=e->s.binding[b].divisor;
                    for(uint32_t k=0;k<8;++k)memo.blend[k]=g.blend[k];
                    memo.pl=pl;memo.vb=ds.vertex_bindings;
                    break;
                }
            }
        }
    }
    if(hit){if(!pl)pl=memo.pl;if(ds.vertex_bindings.empty())ds.vertex_bindings=memo.vb;FGO_STAGE(0)FGO_STAGE(1)}
    else{
    g.bindings.clear();g.attributes.clear();g.int_inputs_unsigned=g.int_inputs_signed=0;
    static std::string key;key.clear();
    auto kput=[&](const void *v,size_t n){key.append((const char*)v,n);};
    {const Program *pp=p;kput(&pp,sizeof pp);kput(&p->generation,sizeof p->generation);}
    kput(&cls,4);
    uint32_t used_bindings=0;
    for(uint32_t loc=0;loc<16;++loc){
        if(!(p->vertex_inputs&(1u<<loc)))continue;
        const VertexAttrib &a=e->s.attrib[loc];VkVertexInputAttributeDescription ad{};ad.location=loc;
        if(a.enabled){VkFormat f=vertex_format(a);if(f==VK_FORMAT_UNDEFINED){gl_note(e,"vformat","vertex attribute type 0x%x size %u has no Vulkan format",a.type,a.size);return false;}
            if(!vertex_format_supported(e,f)){
                /* an unnormalised integer read as float (*SCALED, optional for vertex buffers): the same bytes as integers,
                   converted by the vertex stage (pipeline_get, vk_spirv_inputs.h) */
                bool sg=false;const VkFormat fi=scaled_as_integer(f,&sg);
                if(fi!=VK_FORMAT_UNDEFINED&&p->input_base[loc]==BT_FLOAT&&vertex_format_supported(e,fi)){f=fi;(sg?g.int_inputs_signed:g.int_inputs_unsigned)|=1u<<loc;}
                else{gl_note(e,"vformat-support","vertex format %d (GL type 0x%x size %u%s) is not a vertex buffer format on this device",(int)f,a.type,a.size,a.normalized?" normalized":"");return false;}}
            ad.binding=a.binding&15;ad.format=f;ad.offset=a.relative;used_bindings|=1u<<ad.binding;}
        else{uint32_t base=p->input_base[loc];ad.binding=15;ad.format=base==BT_INT?VK_FORMAT_R32G32B32A32_SINT:base==BT_UINT?VK_FORMAT_R32G32B32A32_UINT:VK_FORMAT_R32G32B32A32_SFLOAT;
            ad.offset=base==BT_INT?16:base==BT_UINT?32:0;used_bindings|=1u<<15;}
        g.attributes.push_back(ad);
    }
    /* an input array is one shader variable: when one element is fetched as integers, all of them are (an enabled element with
       a *SCALED format takes its integer twin; a disabled one the integer default binding, whose 0,0,0,1 convert to 0,0,0,1) */
    for(int pass=0;pass<2&&(g.int_inputs_unsigned|g.int_inputs_signed);++pass)for(auto &ad:g.attributes){
        const uint32_t loc=ad.location,mask=g.int_inputs_unsigned|g.int_inputs_signed;
        if(p->input_span[loc]<=1||(mask>>loc&1))continue;
        bool group=false,sg=false;for(uint32_t k=p->input_head[loc];k<p->input_head[loc]+p->input_span[loc]&&k<32;++k)if(mask>>k&1){group=true;sg=(g.int_inputs_signed>>k&1)!=0;}
        if(!group)continue;
        if(ad.binding==15){ad.format=sg?VK_FORMAT_R32G32B32A32_SINT:VK_FORMAT_R32G32B32A32_UINT;ad.offset=sg?16:32;}
        else{bool s2=false;const VkFormat fi=scaled_as_integer(ad.format,&s2);
            if(fi==VK_FORMAT_UNDEFINED||s2!=sg||!vertex_format_supported(e,fi)){gl_note(e,"vformat-support","vertex input array element at location %u (format %d) cannot be fetched as integers with the rest of its array",loc,(int)ad.format);return false;}
            ad.format=fi;}
        (sg?g.int_inputs_signed:g.int_inputs_unsigned)|=1u<<loc;
    }
    for(auto &ad:g.attributes)kput(&ad,sizeof ad);
    for(uint32_t b=0;b<16;++b)if(used_bindings&(1u<<b)){VkVertexInputBindingDescription bd{b,0,b!=15&&e->s.binding[b].divisor?VK_VERTEX_INPUT_RATE_INSTANCE:VK_VERTEX_INPUT_RATE_VERTEX};
        g.bindings.push_back(bd);ds.vertex_bindings.push_back(b);kput(&bd,sizeof bd);}
    kput(&g.color_count,4);kput(g.colors,4*g.color_count);kput(&g.depth,4);kput(&g.stencil,4);
    if(!d->has_eds3)for(uint32_t k=0;k<g.color_count;++k)kput(&g.blend[k],sizeof(BlendState));
    kput(&flags,4);
    FGO_STAGE(0)
    pl=pipeline_get(e,p,key,g);if(!pl)return false;
    FGO_STAGE(1)
    memo.valid=true;memo.p=p;memo.gen=p->generation;memo.cls=cls;memo.flags=flags;memo.color_count=g.color_count;memcpy(memo.colors,g.colors,sizeof g.colors);
    memo.depth=g.depth;memo.stencil=g.stencil;memcpy(memo.attrib,e->s.attrib.data(),sizeof memo.attrib);for(uint32_t b=0;b<16;++b)memo.divisor[b]=e->s.binding[b].divisor;
    for(uint32_t k=0;k<8;++k)memo.blend[k]=g.blend[k];memo.pl=pl;memo.vb=ds.vertex_bindings;
    uint32_t slot=kept_of(p).pipe_cache_count<ProgramDraws::PIPE_CACHE_MAX?kept_of(p).pipe_cache_count++:(ProgramDraws::PIPE_CACHE_MAX-1);
    for(uint32_t s=slot;s>0;--s)kept_of(p).pipe_cache[s]=kept_of(p).pipe_cache[s-1];
    auto &c=kept_of(p).pipe_cache[0];
    c.gen=p->generation;c.cls=cls;c.flags=flags;c.color_count=g.color_count;memcpy(c.colors,g.colors,sizeof g.colors);
    c.depth=g.depth;c.stencil=g.stencil;memcpy(c.attrib,e->s.attrib.data(),sizeof c.attrib);for(uint32_t b=0;b<16;++b)c.divisor[b]=e->s.binding[b].divisor;
    for(uint32_t k=0;k<8;++k)c.blend[k]=g.blend[k];c.pl=pl;c.vb=ds.vertex_bindings;
    }
    if(pl!=e->bound_pipeline){d->fn.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pl);e->bound_pipeline=pl;
        /* a pipeline without vertex bindings has no dynamic stride: binding it invalidates the strides, so the next
           pipeline that reads vertex buffers binds them again (vb_last is dropped) */
        if(ds.vertex_bindings.empty())k_.vb_serial=0;}
    /* dynamic state: grouped, and a group is recorded only when it differs from what this command buffer recording last
       received (the cache belongs to one recording; the blend group also lapses when a pipeline without dynamic blend
       state is bound, because that pipeline's static values replace it) */
    const State &s=e->s;
    DynGroups n;memset(&n,0,sizeof n);
    n.vp={(float)s.viewport[0],(float)s.viewport[1],(float)s.viewport[2],(float)s.viewport[3],s.depth_range[0],s.depth_range[1]};
    if(n.vp.width<=0)n.vp.width=1;if(n.vp.height<=0)n.vp.height=1;
    n.sc={{0,0},{e->render_width,e->render_height}};
    if(s.scissor_test){int32_t x0=std::max(0,s.scissor[0]),y0=std::max(0,s.scissor[1]);int32_t x1=std::min((int32_t)e->render_width,s.scissor[0]+s.scissor[2]),y1=std::min((int32_t)e->render_height,s.scissor[1]+s.scissor[3]);
        n.sc.offset={x0,y0};n.sc.extent={(uint32_t)std::max(0,x1-x0),(uint32_t)std::max(0,y1-y0)};}
    n.raster.cull=!s.cull?VK_CULL_MODE_NONE:s.cull_mode==GL_FRONT?VK_CULL_MODE_FRONT_BIT:s.cull_mode==GL_FRONT_AND_BACK?VK_CULL_MODE_FRONT_AND_BACK:VK_CULL_MODE_BACK_BIT;
    /* Facing: Vulkan's polygon area carries the opposite sign to OpenGL's (its framebuffer y axis points down), and the
       images keep the guest's row order with a positive viewport, so GL's counter-clockwise is Vulkan's clockwise. This
       also keeps gl_FrontFacing and the front / back stencil state on the faces the guest means. */
    n.raster.front=s.front_face==GL_CW?VK_FRONT_FACE_COUNTER_CLOCKWISE:VK_FRONT_FACE_CLOCKWISE;
    n.raster.topo=topo;
    const bool strip=topo==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP||topo==VK_PRIMITIVE_TOPOLOGY_LINE_STRIP||topo==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN||
                     topo==VK_PRIMITIVE_TOPOLOGY_LINE_STRIP_WITH_ADJACENCY||topo==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP_WITH_ADJACENCY;
    n.raster.restart=(s.restart_fixed||s.restart)&&strip;n.raster.discard=s.discard;n.raster.line=d->f10.wideLines?s.line_width:1.0f;
    const bool has_depth=e->render_depth!=VK_FORMAT_UNDEFINED,has_stencil=e->render_stencil!=VK_FORMAT_UNDEFINED;
    n.depth.test=s.depth_test&&has_depth;n.depth.write=s.depth_test&&s.depth_write&&has_depth;n.depth.cmp=cmp_op(s.depth_func);
    n.depth.bounds_test=s.depth_bounds_test&&has_depth;n.depth.bmin=s.depth_bounds[0];n.depth.bmax=s.depth_bounds[1];
    n.stencil.test=s.stencil_test&&has_stencil;
    for(int f=0;f<2;++f){const auto &st=s.stencil[f];n.stencil.op[f][0]=st_op(st.fail);n.stencil.op[f][1]=st_op(st.zpass);n.stencil.op[f][2]=st_op(st.zfail);n.stencil.op[f][3]=cmp_op(st.func);
        n.stencil.cmask[f]=st.mask&0xFF;n.stencil.wmask[f]=st.write&0xFF;n.stencil.ref[f]=st.ref&0xFF;}
    memcpy(n.blend_const,s.blend_color,sizeof n.blend_const);
    const bool dyn_blend=d->has_eds3&&g.color_count;
    if(dyn_blend){n.blend.count=g.color_count;for(uint32_t k=0;k<g.color_count;++k){n.blend.en[k]=g.blend[k].enable;n.blend.eq[k]=blend_equation(g.blend[k]);n.blend.wm[k]=g.blend[k].mask;}}
    {const uint32_t m=watch>>8;if(m==1){n.sc.offset={0,0};n.sc.extent={1,1};}else if(m==3)n.raster.discard=true;}
    const uint64_t rec=vk_recording_serial(d);
    DynGroups &o=k_.dyn_last;const bool fresh=k_.dyn_serial!=rec;
    if(fresh){k_.dyn_serial=rec;k_.dyn_blend_valid=false;}
    const bool all_match = !fresh && (!dyn_blend || k_.dyn_blend_valid) && !memcmp(&n, &o, sizeof n);
    if(!all_match){
        if(fresh||memcmp(&n.vp,&o.vp,sizeof n.vp))d->fn.CmdSetViewport(cmd,0,1,&n.vp);
        if(fresh||memcmp(&n.sc,&o.sc,sizeof n.sc))d->fn.CmdSetScissor(cmd,0,1,&n.sc);
        if(fresh||memcmp(&n.raster,&o.raster,sizeof n.raster)){
            d->fn.CmdSetCullMode(cmd,n.raster.cull);d->fn.CmdSetFrontFace(cmd,(VkFrontFace)n.raster.front);d->fn.CmdSetPrimitiveTopology(cmd,(VkPrimitiveTopology)n.raster.topo);
            d->fn.CmdSetPrimitiveRestartEnable(cmd,n.raster.restart);d->fn.CmdSetRasterizerDiscardEnable(cmd,n.raster.discard);d->fn.CmdSetLineWidth(cmd,n.raster.line);
            d->fn.CmdSetDepthBiasEnable(cmd,VK_FALSE);}
        if(fresh||memcmp(&n.depth,&o.depth,sizeof n.depth)){
            d->fn.CmdSetDepthTestEnable(cmd,n.depth.test);d->fn.CmdSetDepthWriteEnable(cmd,n.depth.write);d->fn.CmdSetDepthCompareOp(cmd,(VkCompareOp)n.depth.cmp);
            if(d->f10.depthBounds){d->fn.CmdSetDepthBoundsTestEnable(cmd,n.depth.bounds_test);d->fn.CmdSetDepthBounds(cmd,n.depth.bmin,n.depth.bmax);}}
        if(fresh||memcmp(&n.stencil,&o.stencil,sizeof n.stencil)){
            d->fn.CmdSetStencilTestEnable(cmd,n.stencil.test);
            if(n.stencil.test){
                for(int f=0;f<2;++f){VkStencilFaceFlags face=f?VK_STENCIL_FACE_BACK_BIT:VK_STENCIL_FACE_FRONT_BIT;
                    d->fn.CmdSetStencilOp(cmd,face,(VkStencilOp)n.stencil.op[f][0],(VkStencilOp)n.stencil.op[f][1],(VkStencilOp)n.stencil.op[f][2],(VkCompareOp)n.stencil.op[f][3]);
                    d->fn.CmdSetStencilCompareMask(cmd,face,n.stencil.cmask[f]);d->fn.CmdSetStencilWriteMask(cmd,face,n.stencil.wmask[f]);d->fn.CmdSetStencilReference(cmd,face,n.stencil.ref[f]);}}}
        if(fresh||memcmp(n.blend_const,o.blend_const,sizeof n.blend_const))d->fn.CmdSetBlendConstants(cmd,n.blend_const);
        if(dyn_blend){
            if(!k_.dyn_blend_valid||memcmp(&n.blend,&o.blend,sizeof n.blend)){
                d->fn.CmdSetColorBlendEnableEXT(cmd,0,n.blend.count,n.blend.en);d->fn.CmdSetColorBlendEquationEXT(cmd,0,n.blend.count,n.blend.eq);d->fn.CmdSetColorWriteMaskEXT(cmd,0,n.blend.count,n.blend.wm);}
            k_.dyn_blend_valid=true;}
        else k_.dyn_blend_valid=false; /* this pipeline's static blend state replaced the dynamic values */
        o=n;
    }
    FGO_STAGE(2)
    if(!bind_descriptors(e,p,VK_PIPELINE_BIND_POINT_GRAPHICS))return false;
    FGO_STAGE(3)
#undef FGO_STAGE
    if(p->uses_draw_id){PushConstants pc{};d->fn.CmdPushConstants(cmd,p->layout,p->push_stages,0,sizeof pc,&pc);}
    if(watch&WATCH_DRAWS)draw_prepared(e,p);
    return true;
}
/* A step of the preparation can end the dynamic rendering (a texture's first layout transition, a staged buffer write):
   the draw then needs it again. In the same command buffer the bound pipeline, descriptors and dynamic state persist
   across render pass instances, so beginning it again is enough; in a new command buffer the preparation is repeated. */
static bool prepare_draw(GLExec *e,uint32_t mode,DrawSetup &ds){
    for(int attempt=0;attempt<2;++attempt){
        if(!prepare_draw_once(e,mode,ds))return false;
        const VkCommandBuffer cmd=e->bound_cmd;
        if(e->rendering&&cmd==vk_cmd(e->d))return true;
        gl_note(e,"rendering-restarted","the rendering ended while a draw was prepared (%s)",cmd==vk_cmd(e->d)?"same command buffer":"new command buffer");
        if(cmd==vk_cmd(e->d))return begin_rendering(e);
    }
    return false;
}
/* vertex buffers of the GL bindings (addresses when unified vertex memory is on) */
static bool bind_vertex_buffers(GLExec *e,const DrawSetup &ds){
    if(ds.vertex_bindings.empty())return true;
    Device *d=e->d;Draws &k_=kept_by(e);
    for(uint32_t b:ds.vertex_bindings){
        VkBuffer buf;VkDeviceSize off,stride;
        if(b==15){buf=e->defaults;off=0;stride=0;}
        else{const VertexBinding &vb=e->s.binding[b];BufRef r;bool ok=e->s.attrib_unified?by_address(e,vb.address,vb.length,&r):by_name(e,vb.buffer,vb.offset,&r);
            if(!ok){gl_note(e,"vbuf","vertex binding %u has no buffer (unified %d)",b,(int)e->s.attrib_unified);return false;}
            buf=r.buffer;off=r.offset;stride=vb.stride;}
        /* skipped when this recording already has exactly that binding (the bindless draws bind directly and clear this) */
        const uint64_t rec=vk_recording_serial(d);if(k_.vb_serial!=rec){k_.vb_serial=rec;for(auto &x:k_.vb_last)x={};}
        Draws::VertexBufferBinding want{buf,off,stride};
        if(memcmp(&k_.vb_last[b],&want,sizeof want)){d->fn.CmdBindVertexBuffers2(e->bound_cmd,b,1,&buf,&off,nullptr,&stride);k_.vb_last[b]=want;}
    }
    return true;
}
static bool index_type(GLExec *e,uint32_t type,VkIndexType *t,uint32_t *size){
    switch(type){case GL_UNSIGNED_SHORT:*t=VK_INDEX_TYPE_UINT16;*size=2;return true;case GL_UNSIGNED_INT:*t=VK_INDEX_TYPE_UINT32;*size=4;return true;
        case GL_UNSIGNED_BYTE:if(e->d->has_index_uint8){*t=VK_INDEX_TYPE_UINT8_EXT;*size=1;return true;}gl_note(e,"index8","8-bit indices without VK_EXT_index_type_uint8");return false;
        default:gl_note(e,"itype","index type 0x%x",type);return false;}
}
/* the element buffer of the draw (VAO 0's binding, or the element address range) */
static bool element_buffer(GLExec *e,BufRef *r){
    if(e->s.element_unified)return by_address(e,e->s.element_address.address,e->s.element_address.length,r);
    return by_name(e,e->s.element_buffer,0,r);
}
static uint32_t counting(GLExec *e){return draw_watch(e)&WATCH_COUNTS;}
static void count_draw(GLExec *e){e->stats.draws++;e->draws_frame++;if(counting(e))draw_done(e);}
/* a draw that did not happen: a GL error (no effect, as GL defines) or a form this executor does not perform (explicit stop) */
fgo_status draw_failure(GLExec *e){
    if(e->prep_driver_refused){ /* the driver refused this draw's pipeline: the draw is skipped, the game continues */
        const uint64_t before=e->draws_skipped_refused++;
        if(!(before&(before+1<64?7:1023)))
            gl_note(e,"pipeline-skip","%llu draw(s) skipped so far: their pipeline was refused by the driver",(unsigned long long)e->draws_skipped_refused);
        return FGO_OK;}
    return e->prep_gl_error?FGO_OK:FGO_UNAVAILABLE;}
fgo_status draw_arrays(GLExec *e,uint32_t mode,int32_t first,uint32_t count,uint32_t instances){
    DrawSetup ds;if(!prepare_draw(e,mode,ds)||!bind_vertex_buffers(e,ds))return draw_failure(e);
    e->d->fn.CmdDraw(e->bound_cmd,count,instances,(uint32_t)first,0);
    if(counting(e))draw_counted(e,{(uint64_t)count*instances,true,false,instances,0,(uint64_t)first,count,0,bound_vertex_hash(e,ds.vertex_bindings)});
    count_draw(e);return FGO_OK;
}
static fgo_status draw_elements(GLExec *e,uint32_t mode,uint32_t count,uint32_t type,uint64_t offset,uint32_t instances,int32_t basevertex){
    if(!count||!instances)return FGO_OK;
    DrawSetup ds;if(!prepare_draw(e,mode,ds))return draw_failure(e);
    const bool st=draw_watch(e)&WATCH_TIMES;uint64_t ts=st?__rdtsc():0;
    if(!bind_vertex_buffers(e,ds))return draw_failure(e);
    if(st){uint64_t now_=__rdtsc();vk_draw_stage_ticks[4]+=now_-ts;ts=now_;}
    VkIndexType it;uint32_t isz;if(!index_type(e,type,&it,&isz))return FGO_UNAVAILABLE;
    BufRef r;if(!element_buffer(e,&r)){gl_note(e,"ibuf","indexed draw without an element buffer");return FGO_UNAVAILABLE;}
    if(st){vk_draw_stage_ticks[5]+=__rdtsc()-ts;}
    uint64_t at=r.offset+offset;uint64_t first=0;
    if(at%isz){gl_note(e,"ialign","misaligned index offset");return FGO_UNAVAILABLE;}
    e->d->fn.CmdBindIndexBuffer(e->bound_cmd,r.buffer,at,it);
    e->d->fn.CmdDrawIndexed(e->bound_cmd,count,instances,(uint32_t)first,basevertex,0);
    if(counting(e))draw_counted(e,{(uint64_t)count*instances,true,true,instances,(uint64_t)r.buffer,at,count,basevertex,bound_vertex_hash(e,ds.vertex_bindings)});
    count_draw(e);return FGO_OK;
}
static void push_draw_id(GLExec *e,Program *p,int32_t id){if(p->uses_draw_id){PushConstants pc{};pc.draw_id=id;e->d->fn.CmdPushConstants(e->bound_cmd,p->layout,p->push_stages,0,sizeof pc,&pc);}}
static fgo_status multi_draw_elements(GLExec *e,uint32_t mode,const int32_t *counts,uint32_t type,const uint64_t *indices,int32_t drawcount,const int32_t *basevertex){
    if(drawcount<=0)return FGO_OK;if(!counts||!indices)return gl_fail(e,"multi-draw without arrays");
    DrawSetup ds;if(!prepare_draw(e,mode,ds)||!bind_vertex_buffers(e,ds))return draw_failure(e);
    VkIndexType it;uint32_t isz;if(!index_type(e,type,&it,&isz))return FGO_UNAVAILABLE;
    BufRef r;if(!element_buffer(e,&r)){gl_note(e,"ibuf","indexed draw without an element buffer");return FGO_UNAVAILABLE;}
    if(r.offset%isz)return FGO_UNAVAILABLE;
    e->d->fn.CmdBindIndexBuffer(e->bound_cmd,r.buffer,r.offset,it);
    for(int32_t i=0;i<drawcount;++i){if(counts[i]<=0)continue;if(indices[i]%isz){gl_note(e,"ialign","misaligned multi-draw index offset");return FGO_UNAVAILABLE;}
        push_draw_id(e,ds.p,i);e->d->fn.CmdDrawIndexed(e->bound_cmd,(uint32_t)counts[i],1,(uint32_t)(indices[i]/isz),basevertex?basevertex[i]:0,0);
        if(counting(e))draw_counted(e,{(uint64_t)counts[i],true,true,1,(uint64_t)r.buffer,r.offset+indices[i],(uint64_t)counts[i],basevertex?basevertex[i]:0,bound_vertex_hash(e,ds.vertex_bindings)});}
    count_draw(e);return FGO_OK;
}
/* NV_bindless_multi_draw_indirect with the commands in client memory: each command names its index and vertex buffers by
   GPU address; they are resolved here and each command is one draw (gl_DrawIDARB = its position). */
struct BindlessPtr { uint32_t index,reserved; uint64_t address,length; };
static fgo_status multi_draw_elements_bindless(GLExec *e,uint32_t mode,uint32_t type,const uint8_t *cmds,int32_t drawcount,int32_t stride,int32_t vbcount){
    kept_by(e).vb_serial=0; /* binds vertex buffers itself */
    if(drawcount<=0)return FGO_OK;
    if(e->s.indirect_buffer){gl_note(e,"mdi-buffer","bindless multi-draw from an indirect buffer object");return FGO_UNAVAILABLE;}
    if(!cmds)return gl_fail(e,"bindless multi-draw without commands");
    if(!stride)stride=(int32_t)(24+sizeof(BindlessPtr)*(1+(uint32_t)vbcount));
    DrawSetup ds;if(!prepare_draw(e,mode,ds))return draw_failure(e);
    VkIndexType it;uint32_t isz;if(!index_type(e,type,&it,&isz))return FGO_UNAVAILABLE;
    Device *d=e->d;
    /* bindings not named by the commands (defaults, or GL bindings) */
    for(int32_t i=0;i<drawcount;++i){
        const uint8_t *c=cmds+(size_t)i*(size_t)stride;
        uint32_t count,instances,first_index,base_instance;int32_t base_vertex;memcpy(&count,c,4);memcpy(&instances,c+4,4);memcpy(&first_index,c+8,4);memcpy(&base_vertex,c+12,4);memcpy(&base_instance,c+16,4);
        BindlessPtr ib;memcpy(&ib,c+24,sizeof ib);
        BufRef ir;if(!by_address(e,ib.address,ib.length,&ir)){gl_note(e,"mdi-index","bindless index address not resolvable");return FGO_UNAVAILABLE;}
        if(ir.offset%isz)return FGO_UNAVAILABLE;
        d->fn.CmdBindIndexBuffer(e->bound_cmd,ir.buffer,ir.offset,it);
        uint32_t named=0;uint64_t vhash=0x84222325cbf29ce4ULL;
        for(int32_t v=0;v<vbcount;++v){BindlessPtr vb;memcpy(&vb,c+24+sizeof(BindlessPtr)*(1+(uint32_t)v),sizeof vb);
            BufRef vr;if(!by_address(e,vb.address,vb.length,&vr)){gl_note(e,"mdi-vertex","bindless vertex address not resolvable");return FGO_UNAVAILABLE;}
            uint32_t b=vb.index&15;VkDeviceSize off=vr.offset,st=e->s.binding[b].stride;
            if(std::find(ds.vertex_bindings.begin(),ds.vertex_bindings.end(),b)!=ds.vertex_bindings.end()){d->fn.CmdBindVertexBuffers2(e->bound_cmd,b,1,&vr.buffer,&off,nullptr,&st);named|=1u<<b;
                vhash=(vhash^(uint64_t)vr.buffer)*0x100000001b3ULL;vhash=(vhash^off)*0x100000001b3ULL;vhash=(vhash^b)*0x100000001b3ULL;}}
        for(uint32_t b:ds.vertex_bindings)if(!(named&(1u<<b))){
            if(b==15){VkDeviceSize off=0,st=0;d->fn.CmdBindVertexBuffers2(e->bound_cmd,15,1,&e->defaults,&off,nullptr,&st);}
            else{const VertexBinding &vb=e->s.binding[b];BufRef r;bool ok=e->s.attrib_unified?by_address(e,vb.address,vb.length,&r):by_name(e,vb.buffer,vb.offset,&r);
                if(!ok){gl_note(e,"mdi-binding","vertex binding %u named neither by the command nor by the state",b);return FGO_UNAVAILABLE;}
                VkDeviceSize off=r.offset,st=vb.stride;d->fn.CmdBindVertexBuffers2(e->bound_cmd,b,1,&r.buffer,&off,nullptr,&st);}}
        if(!count||!instances)continue;
        push_draw_id(e,ds.p,i);
        d->fn.CmdDrawIndexed(e->bound_cmd,count,instances,first_index,base_vertex,base_instance);
        if(counting(e))draw_counted(e,{(uint64_t)count*instances,true,true,instances,(uint64_t)ir.buffer,ir.offset+(uint64_t)first_index*isz,count,base_vertex,vhash});
    }
    count_draw(e);return FGO_OK;
}
static fgo_status multi_draw_arrays_bindless(GLExec *e,uint32_t mode,const uint8_t *cmds,int32_t drawcount,int32_t stride,int32_t vbcount){
    kept_by(e).vb_serial=0; /* binds vertex buffers itself */
    if(drawcount<=0)return FGO_OK;if(!cmds||e->s.indirect_buffer){gl_note(e,"mdai","bindless array multi-draw form");return FGO_UNAVAILABLE;}
    if(!stride)stride=(int32_t)(16+sizeof(BindlessPtr)*(uint32_t)vbcount);
    DrawSetup ds;if(!prepare_draw(e,mode,ds)||!bind_vertex_buffers(e,ds))return draw_failure(e);
    Device *d=e->d;
    for(int32_t i=0;i<drawcount;++i){const uint8_t *c=cmds+(size_t)i*(size_t)stride;uint32_t count,instances,first,base_instance;memcpy(&count,c,4);memcpy(&instances,c+4,4);memcpy(&first,c+8,4);memcpy(&base_instance,c+12,4);
        for(int32_t v=0;v<vbcount;++v){BindlessPtr vb;memcpy(&vb,c+16+sizeof(BindlessPtr)*(uint32_t)v,sizeof vb);BufRef vr;if(!by_address(e,vb.address,vb.length,&vr))return FGO_UNAVAILABLE;
            uint32_t b=vb.index&15;VkDeviceSize off=vr.offset,st=e->s.binding[b].stride;d->fn.CmdBindVertexBuffers2(e->bound_cmd,b,1,&vr.buffer,&off,nullptr,&st);}
        if(!count||!instances)continue;push_draw_id(e,ds.p,i);d->fn.CmdDraw(e->bound_cmd,count,instances,first,base_instance);if(counting(e))draw_counted(e,{(uint64_t)count*instances,false});}
    count_draw(e);return FGO_OK;
}
static fgo_status dispatch(GLExec *e,uint32_t x,uint32_t y,uint32_t z){
    Program *p=program_get(e,e->s.program);if(!p||!p->linked||!p->compute)return gl_fail(e,"dispatch without a linked compute program");
    Device *d=e->d;VkCommandBuffer cmd=cmd_of(e);end_pass(e,"dispatch");
    VkPipeline pl=compute_pipeline_get(e,p);if(!pl)return FGO_UNAVAILABLE;
    if(pl!=e->bound_pipeline){d->fn.CmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pl);e->bound_pipeline=pl;}
    /* compute and graphics bind points keep separate sets: rebind everything for this dispatch */
    VkPipelineLayout saved=e->bound_layout;e->bound_layout=VK_NULL_HANDLE;
    bool ok=bind_descriptors(e,p,VK_PIPELINE_BIND_POINT_COMPUTE);
    e->bound_layout=VK_NULL_HANDLE;for(auto &s:e->bound_sets)s=VK_NULL_HANDLE;(void)saved;
    if(!ok)return FGO_UNAVAILABLE;
    d->fn.CmdDispatch(cmd,x,y,z);e->stats.draws++;
    if(draw_watch(e)&WATCH_TEXT){char b[96];snprintf(b,sizeof b,"dispatch program %u (%u, %u, %u)",p->name,x,y,z);draw_text(e,b);}
    return FGO_OK;
}

/* ---------------------------------------------------------------- commands */
H(glDrawElements){UNUSED;return draw_elements(e,U(0),U(1),U(2),a->i[3],1,0);}
H(glDrawElementsInstanced){UNUSED;return draw_elements(e,U(0),U(1),U(2),a->i[3],U(4),0);}
H(glDrawElementsBaseVertex){UNUSED;return draw_elements(e,U(0),U(1),U(2),a->i[3],1,I(4));}
H(glDrawElementsInstancedBaseVertex){UNUSED;return draw_elements(e,U(0),U(1),U(2),a->i[3],U(4),I(5));}
H(glDrawRangeElements){UNUSED;return draw_elements(e,U(0),U(3),U(4),a->i[5],1,0);}
H(glMultiDrawElementsBaseVertex){UNUSED;return multi_draw_elements(e,U(0),(const int32_t*)P(1),U(2),(const uint64_t*)P(3),I(4),(const int32_t*)P(5));}
H(glMultiDrawElements){UNUSED;return multi_draw_elements(e,U(0),(const int32_t*)P(1),U(2),(const uint64_t*)P(3),I(4),nullptr);}
H(glMultiDrawArrays){UNUSED;const int32_t *first=(const int32_t*)P(1),*count=(const int32_t*)P(2);int32_t n=I(3);if(n<=0)return FGO_OK;if(!first||!count)return gl_fail(e,"glMultiDrawArrays arrays");
    DrawSetup ds;if(!prepare_draw(e,U(0),ds)||!bind_vertex_buffers(e,ds))return draw_failure(e);
    for(int32_t i=0;i<n;++i){if(count[i]<=0)continue;push_draw_id(e,ds.p,i);e->d->fn.CmdDraw(e->bound_cmd,(uint32_t)count[i],1,(uint32_t)first[i],0);}count_draw(e);return FGO_OK;}
H(glMultiDrawElementsIndirectBindlessNV){UNUSED;return multi_draw_elements_bindless(e,U(0),U(1),(const uint8_t*)P(2),I(3),I(4),I(5));}
H(glMultiDrawArraysIndirectBindlessNV){UNUSED;return multi_draw_arrays_bindless(e,U(0),(const uint8_t*)P(1),I(2),I(3),I(4));}
H(glDispatchCompute){UNUSED;return dispatch(e,U(0),U(1),U(2));}
Handler draw_command(const char *name){
    static const struct { const char *name; Handler h; } all[]={
#define E(n) {#n,h_##n},
        E(glDrawElements)E(glDrawElementsInstanced)E(glDrawElementsBaseVertex)E(glDrawElementsInstancedBaseVertex)E(glDrawRangeElements)E(glMultiDrawElementsBaseVertex)
        E(glMultiDrawElements)E(glMultiDrawArrays)E(glMultiDrawElementsIndirectBindlessNV)E(glMultiDrawArraysIndirectBindlessNV)E(glDispatchCompute)
#undef E
    };
    for(auto &x:all)if(!strcmp(name,x.name))return x.h;
    return nullptr;
}
}
