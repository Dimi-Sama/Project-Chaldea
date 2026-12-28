/* Vulkan renderer, guest executor: the open command buffer, the passes, framebuffers, clears, copies between images, barriers, queries and
 * syncs. The diagnostics of the passes are in vk_gl.cpp (pass_step and what follows it in vk_gl.h). */
#include "vk_gl.h"
#include "vk_gl_command.h"
#include <stdio.h>
#include <algorithm>

namespace fgovk {
struct Query { uint32_t name=0,target=0;bool active=false,ended=false;std::vector<uint32_t> slots;uint64_t result=0;bool have_result=false;uint64_t serial=0; };
struct QueryPool { VkQueryPool pool=VK_NULL_HANDLE; std::vector<uint32_t> free; std::vector<uint64_t> busy_until;
                   std::vector<uint8_t> state; /* per slot: 0 free, 1 held by a query, 2 released, waiting for the GPU */ };
struct Framebuffer { Attachment color[8],depth,stencil;uint32_t draw_buffers[8]={GL_COLOR_ATTACHMENT0,0,0,0,0,0,0,0};uint32_t draw_buffer_count=1;uint32_t read_buffer=GL_COLOR_ATTACHMENT0; };
struct Passes {
    std::unordered_map<uint32_t,Framebuffer> framebuffers; std::unordered_map<uint32_t,Query> queries;
    std::unordered_map<uint64_t,uint64_t> syncs; uint64_t next_sync=0x5100; /* serials */
    uint64_t key[13]={}; uint32_t key_words=0; /* the open pass's attachments; 0: another one is to begin */
    QueryPool ts_queries, occ_queries; uint32_t active_occlusion=0; uint64_t timestamps_asked=0,timestamps_pending=0;
};
static Passes &own(GLExec *e){return *(Passes*)e->passes;}
static Framebuffer *fb_get(GLExec *e,uint32_t name){auto &all=own(e).framebuffers;auto f=all.find(name);return f==all.end()?nullptr:&f->second;}
static Query *query_get(GLExec *e,uint32_t name){auto &all=own(e).queries;auto f=all.find(name);return f==all.end()?nullptr:&f->second;}

/* ---------------------------------------------------------------- command buffer and rendering */
VkCommandBuffer cmd_of(GLExec *e){
    VkCommandBuffer c=vk_cmd(e->d);
    if(c!=e->bound_cmd){e->bound_cmd=c;e->bound_pipeline=VK_NULL_HANDLE;e->bound_layout=VK_NULL_HANDLE;for(auto &s:e->bound_sets)s=VK_NULL_HANDLE;e->rendering=false;
        if(c&&!e->frame_ts_open&&e->frame_ts_pool){ /* the frame's first GPU work: start timestamp (slot pair 2k, 2k+1) */
            const uint32_t k=e->frame_ts_slot;e->d->fn.ResetQueryPool(e->d->device,e->frame_ts_pool,2*k,2);
            e->d->fn.CmdWriteTimestamp2(c,VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT,e->frame_ts_pool,2*k);e->frame_ts_open=true;}}
    return c;
}
static uint32_t alloc_query(GLExec *e,QueryPool &q){
    vk_poll(e->d);
    if(q.free.empty()){gl_note(e,"queries","query pool exhausted");return UINT32_MAX;}
    uint32_t s=q.free.back();q.free.pop_back();
    /* a slot is reset from the host only once the command buffer that last used it has completed (busy_until: its serial) */
    if(q.busy_until[s]>e->d->completed)gl_note(e,"queries","query slot %u reset before serial %llu completed (completed %llu)",s,(unsigned long long)q.busy_until[s],(unsigned long long)e->d->completed);
    if(q.state[s]!=0)gl_note(e,"queries","query slot %u allocated in state %u",s,(unsigned)q.state[s]);q.state[s]=1;
    e->d->fn.ResetQueryPool(e->d->device,q.pool,s,1);q.busy_until[s]=vk_recording_serial(e->d);return s;
}
static void free_query_slots(GLExec *e,QueryPool *q,std::vector<uint32_t> slots){
    if(slots.empty())return;
    for(uint32_t s:slots){if(q->state[s]!=1)gl_note(e,"queries","query slot %u released in state %u",s,(unsigned)q->state[s]);q->state[s]=2;}
    vk_defer(e->d,[e,q,slots](){for(uint32_t s:slots){if(q->state[s]!=2)gl_note(e,"queries","query slot %u freed in state %u",s,(unsigned)q->state[s]);q->state[s]=0;q->free.push_back(s);}});
}
bool passes_open(GLExec *e){
    e->passes=new Passes();QueryPool &ts=own(e).ts_queries,&occ=own(e).occ_queries;
    Device *d=e->d;
    auto make_pool=[&](QueryPool &q,VkQueryType type,uint32_t n)->bool{VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};qi.queryType=type;qi.queryCount=n;
        if(d->fn.CreateQueryPool(d->device,&qi,nullptr,&q.pool)!=VK_SUCCESS)return false;d->fn.ResetQueryPool(d->device,q.pool,0,n);
        for(uint32_t k=n;k>0;--k)q.free.push_back(k-1);q.busy_until.assign(n,0);q.state.assign(n,0);return true;};
    if(!make_pool(ts,VK_QUERY_TYPE_TIMESTAMP,4096)||!make_pool(occ,VK_QUERY_TYPE_OCCLUSION,4096))return false;
    vk_name(d,VK_OBJECT_TYPE_QUERY_POOL,(uint64_t)ts.pool,"guest GL timestamp queries");vk_name(d,VK_OBJECT_TYPE_QUERY_POOL,(uint64_t)occ.pool,"guest GL occlusion queries");
    {VkQueryPoolCreateInfo fi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};fi.queryType=VK_QUERY_TYPE_TIMESTAMP;fi.queryCount=2*FRAME_TS_SLOTS;
     if(d->fn.CreateQueryPool(d->device,&fi,nullptr,&e->frame_ts_pool)!=VK_SUCCESS)e->frame_ts_pool=VK_NULL_HANDLE;
     vk_name(d,VK_OBJECT_TYPE_QUERY_POOL,(uint64_t)e->frame_ts_pool,"renderer frame timestamps");}
    return true;
}
void passes_close(GLExec *e){
    if(!e->passes)return;for(VkQueryPool p:{own(e).ts_queries.pool,e->frame_ts_pool,own(e).occ_queries.pool})if(p)e->d->fn.DestroyQueryPool(e->d->device,p,nullptr);
    delete &own(e);e->passes=nullptr;e->frame_ts_pool=VK_NULL_HANDLE;
}
/* the open pass, if there is one, ends for this reason unless it has one */
static void because(GLExec *e,const char *reason,uint32_t detail=0){if(e->rendering&&!e->end_reason){e->end_reason=reason;e->end_detail=detail;}}
static bool watched(GLExec *e){return (draw_watch(e)&WATCH_PASSES)!=0;}
static VkQueryControlFlags precise(GLExec *e){return e->d->f10.occlusionQueryPrecise?VK_QUERY_CONTROL_PRECISE_BIT:0;}
void end_pass(GLExec *e,const char *reason){
    if(!e->rendering)return;
    Device *d=e->d;because(e,reason);const bool told=watched(e);
    if(Query *q=query_get(e,own(e).active_occlusion))if(!q->slots.empty())d->fn.CmdEndQuery(e->bound_cmd,own(e).occ_queries.pool,q->slots.back());
    if(told)pass_step(e,PASS_ENDING,nullptr);
    d->fn.CmdEndRendering(e->bound_cmd);e->rendering=false;
    if(told)pass_step(e,PASS_ENDED,nullptr);
    e->end_reason=nullptr;e->end_detail=0;
    /* what the pass wrote is visible to everything after it (sampling, copies, the next pass, presentation) */
    VkMemoryBarrier2 mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
    mb.srcStageMask=VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    mb.srcAccessMask=VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT|VK_ACCESS_2_SHADER_WRITE_BIT;
    mb.dstStageMask=VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT|VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT|
                    VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT|
                    VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
    mb.dstAccessMask=VK_ACCESS_2_SHADER_READ_BIT|VK_ACCESS_2_SHADER_WRITE_BIT|VK_ACCESS_2_UNIFORM_READ_BIT|
                     VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT|
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT|
                     VK_ACCESS_2_TRANSFER_READ_BIT|VK_ACCESS_2_TRANSFER_WRITE_BIT;
    VkDependencyInfo di{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};di.memoryBarrierCount=1;di.pMemoryBarriers=&mb;d->fn.CmdPipelineBarrier2(e->bound_cmd,&di);d->barriers++;
    if(told)pass_step(e,PASS_VISIBLE,nullptr);
}
/* everything so far goes to the GPU; the commands after it need another command buffer */
static fgo_status submit(GLExec *e,const char *reason){
    cmd_of(e);because(e,reason);const fgo_status s=vk_submit(e->d,VK_NULL_HANDLE,VK_NULL_HANDLE);if(s)return s;e->bound_cmd=VK_NULL_HANDLE;e->rendering=false;return FGO_OK;
}
static bool attachment_view(GLExec *e,const AttachmentRef &a,VkImageAspectFlags aspect,VkImageView *view,uint32_t *w,uint32_t *h,uint32_t *layers){
    Texture *t=a.t;if(!t||!t->allocated)return false;
    *w=std::max(1u,t->width>>a.level);*h=std::max(1u,t->height>>a.level);
    if(t->target==GL_TEXTURE_3D){gl_note(e,"attach-3d","rendering into a 3D texture");return false;}
    const bool whole=a.layer<0&&t->layers>1;*layers=whole?t->layers:1;
    *view=tex_view(e,t,a.level,1,a.layer<0?0:(uint32_t)a.layer,whole?t->layers:1,whole?VK_IMAGE_VIEW_TYPE_2D_ARRAY:VK_IMAGE_VIEW_TYPE_2D,aspect,t->format);
    return *view!=VK_NULL_HANDLE;
}
static AttachmentRef attachment_of(GLExec *e,const Attachment &a){AttachmentRef r;r.t=a.texture?tex_get(e,a.texture):nullptr;r.level=a.level;r.layer=a.layer;return r;}
/* The attachments of the draw framebuffer; dynamic rendering begins (or continues) on them. */
bool begin_rendering(GLExec *e){
    Device *d=e->d;VkCommandBuffer cmd=cmd_of(e);if(!cmd)return false;
    AttachmentRef colors[8];uint32_t count=0;AttachmentRef depth,stencil;
    if(e->s.draw_fb==0){colors[0].t=e->fb0_color;count=1;depth.t=e->fb0_depth;stencil.t=e->fb0_depth;}
    else{Framebuffer *f=fb_get(e,e->s.draw_fb);if(!f){gl_fail(e,"draw framebuffer does not exist");e->prep_gl_error=true;return false;}
        Framebuffer &fb=*f;
        for(uint32_t k=0;k<fb.draw_buffer_count&&k<8;++k){uint32_t db=fb.draw_buffers[k];
            if(db>=GL_COLOR_ATTACHMENT0&&db<GL_COLOR_ATTACHMENT0+8)colors[k]=attachment_of(e,fb.color[db-GL_COLOR_ATTACHMENT0]);count=k+1;}
        depth=attachment_of(e,fb.depth);stencil=attachment_of(e,fb.stencil);}
    VkRenderingAttachmentInfo ca[8];VkFormat cf[8];uint32_t w=UINT32_MAX,h=UINT32_MAX,layers=UINT32_MAX;
    uint64_t key[13];uint32_t words=0;auto add_key=[&](uint64_t v){key[words++]=v;}; /* 8 colours, depth, stencil, size, layers, count */
    for(uint32_t k=0;k<count;++k){ca[k]={VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};cf[k]=VK_FORMAT_UNDEFINED;
        VkImageView v=VK_NULL_HANDLE;uint32_t aw,ah,al;
        if(colors[k].t&&attachment_view(e,colors[k],VK_IMAGE_ASPECT_COLOR_BIT,&v,&aw,&ah,&al)){w=std::min(w,aw);h=std::min(h,ah);layers=std::min(layers,al);cf[k]=colors[k].t->format;
            ca[k].imageView=v;ca[k].imageLayout=VK_IMAGE_LAYOUT_GENERAL;ca[k].loadOp=VK_ATTACHMENT_LOAD_OP_LOAD;ca[k].storeOp=VK_ATTACHMENT_STORE_OP_STORE;}
        add_key((uint64_t)v);}
    VkRenderingAttachmentInfo da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO},sa{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};VkFormat df=VK_FORMAT_UNDEFINED,sf=VK_FORMAT_UNDEFINED;
    bool has_depth=false,has_stencil=false;
    if(depth.t&&depth.t->depth_format){VkImageView v;uint32_t aw,ah,al;if(attachment_view(e,depth,depth.t->aspect,&v,&aw,&ah,&al)){w=std::min(w,aw);h=std::min(h,ah);layers=std::min(layers,al);
        da.imageView=v;da.imageLayout=VK_IMAGE_LAYOUT_GENERAL;da.loadOp=VK_ATTACHMENT_LOAD_OP_LOAD;da.storeOp=VK_ATTACHMENT_STORE_OP_STORE;df=depth.t->format;has_depth=true;add_key((uint64_t)v);}}
    if(stencil.t&&stencil.t->stencil_format){VkImageView v;uint32_t aw,ah,al;if(attachment_view(e,stencil,stencil.t->aspect,&v,&aw,&ah,&al)){w=std::min(w,aw);h=std::min(h,ah);layers=std::min(layers,al);
        sa.imageView=v;sa.imageLayout=VK_IMAGE_LAYOUT_GENERAL;sa.loadOp=VK_ATTACHMENT_LOAD_OP_LOAD;sa.storeOp=VK_ATTACHMENT_STORE_OP_STORE;sf=stencil.t->format;has_stencil=true;add_key((uint64_t)v^0x5);}}
    if(w==UINT32_MAX){gl_note(e,"no-attachments","a framebuffer without attachments");return false;}
    add_key(((uint64_t)w<<32)|h);add_key(layers);add_key(count);
    Passes &p=own(e);if(e->rendering&&words==p.key_words&&!memcmp(key,p.key,words*8))return true;
    end_pass(e,"attachments-changed");
    VkRenderingInfo ri{VK_STRUCTURE_TYPE_RENDERING_INFO};ri.renderArea={{0,0},{w,h}};ri.layerCount=layers;ri.colorAttachmentCount=count;ri.pColorAttachments=count?ca:nullptr;
    ri.pDepthAttachment=has_depth?&da:nullptr;ri.pStencilAttachment=has_stencil?&sa:nullptr;
    const PassBegin what{&ri,colors,count,has_depth?depth:AttachmentRef(),key,words};const bool told=watched(e);
    if(told)pass_step(e,PASS_OPENING,&what);
    d->fn.CmdBeginRendering(cmd,&ri);e->cur_pass=e->frame_pass++;
    e->rendering=true;p.key_words=words;memcpy(p.key,key,sizeof key);e->render_width=w;e->render_height=h;e->render_layers=layers;e->render_color_count=count;
    for(uint32_t k=0;k<8;++k)e->render_colors[k]=k<count?cf[k]:VK_FORMAT_UNDEFINED;
    e->render_depth=has_depth?df:VK_FORMAT_UNDEFINED;e->render_stencil=has_stencil?sf:VK_FORMAT_UNDEFINED;
    if(told)pass_step(e,PASS_OPENED,&what);
    if(Query *q=query_get(e,p.active_occlusion)){const uint32_t s=alloc_query(e,p.occ_queries);if(s!=UINT32_MAX){q->slots.push_back(s);d->fn.CmdBeginQuery(cmd,p.occ_queries.pool,s,precise(e));}}
    return true;
}
/* ---------------------------------------------------------------- clears */
static bool full_mask(uint8_t m){return m==0xF;}
static fgo_status clear_buffers(GLExec *e,bool color,int32_t only_buffer,const float *rgba,const uint32_t *irgba,bool depth,float zv,bool stencil,int32_t sv){
    if(!begin_rendering(e))return draw_failure(e);
    Device *d=e->d;std::vector<VkClearAttachment> atts;
    if(color)for(uint32_t k=0;k<e->render_color_count;++k){
        if(only_buffer>=0&&(uint32_t)only_buffer!=k)continue;
        if(e->render_colors[k]==VK_FORMAT_UNDEFINED)continue;
        uint8_t m=e->s.blend[k].mask;if(!m)continue;
        if(!full_mask(m)){e->masked_clears++;gl_note(e,"masked-clear","a colour clear with a partial colour mask (0x%x): not supported by this executor",m);return FGO_UNAVAILABLE;}
        VkClearAttachment a{VK_IMAGE_ASPECT_COLOR_BIT,k,{}};if(irgba)memcpy(a.clearValue.color.uint32,irgba,16);else memcpy(a.clearValue.color.float32,rgba,16);atts.push_back(a);}
    VkImageAspectFlags ds=0;VkClearValue dv{};
    if(depth&&e->render_depth!=VK_FORMAT_UNDEFINED&&e->s.depth_write){ds|=VK_IMAGE_ASPECT_DEPTH_BIT;dv.depthStencil.depth=std::min(1.0f,std::max(0.0f,zv));}
    if(stencil&&e->render_stencil!=VK_FORMAT_UNDEFINED&&(e->s.stencil[0].write&0xFF)){
        if((e->s.stencil[0].write&0xFF)!=0xFF){gl_note(e,"masked-stencil","stencil clear with a partial write mask");return FGO_UNAVAILABLE;}
        ds|=VK_IMAGE_ASPECT_STENCIL_BIT;dv.depthStencil.stencil=(uint32_t)sv&0xFF;}
    if(ds){VkClearAttachment a{ds,0,dv};atts.push_back(a);}
    if(atts.empty())return FGO_OK;
    VkClearRect r{{{0,0},{e->render_width,e->render_height}},0,e->render_layers};
    if(e->s.scissor_test){int32_t x0=std::max(0,e->s.scissor[0]),y0=std::max(0,e->s.scissor[1]),x1=std::min((int32_t)e->render_width,e->s.scissor[0]+e->s.scissor[2]),y1=std::min((int32_t)e->render_height,e->s.scissor[1]+e->s.scissor[3]);
        if(x1<=x0||y1<=y0)return FGO_OK;r.rect={{x0,y0},{(uint32_t)(x1-x0),(uint32_t)(y1-y0)}};}
    if(watched(e)){uint32_t defined=0,cleared=0;for(uint32_t k=0;k<e->render_color_count;++k)if(e->render_colors[k]!=VK_FORMAT_UNDEFINED)++defined;
        for(const VkClearAttachment &a:atts)if(a.aspectMask&VK_IMAGE_ASPECT_COLOR_BIT)++cleared;
        pass_cleared(e,defined&&cleared==defined,(ds&VK_IMAGE_ASPECT_DEPTH_BIT)!=0,r.rect);}
    d->fn.CmdClearAttachments(e->bound_cmd,(uint32_t)atts.size(),atts.data(),1,&r);
    return FGO_OK;
}

/* ---------------------------------------------------------------- blits and copies */
static bool fb_color_attachment(GLExec *e,uint32_t fbname,uint32_t which,AttachmentRef *r,bool read){
    if(fbname==0){r->t=e->fb0_color;r->level=0;r->layer=-1;return true;}
    Framebuffer *f=fb_get(e,fbname);if(!f)return false;
    uint32_t att=read?f->read_buffer:f->draw_buffers[which];
    if(att<GL_COLOR_ATTACHMENT0||att>=GL_COLOR_ATTACHMENT0+8)return false;
    *r=attachment_of(e,f->color[att-GL_COLOR_ATTACHMENT0]);return r->t&&r->t->allocated;
}
static bool fb_depth_attachment(GLExec *e,uint32_t fbname,AttachmentRef *r){
    if(fbname==0){r->t=e->fb0_depth;r->level=0;r->layer=-1;return true;}
    Framebuffer *f=fb_get(e,fbname);if(!f)return false;
    *r=attachment_of(e,f->depth.texture?f->depth:f->stencil);return r->t&&r->t->allocated;
}
/* Depth between two different depth formats (D32_SFLOAT_S8_UINT and D32_SFLOAT): vkCmdCopyImage requires identical
   depth/stencil formats, so the depth aspect goes through a buffer, which accepts any two depth formats whose depth texels
   have the same size. False (with a note) when the sizes differ or there is no staging space. */
static bool copy_depth_via_buffer(GLExec *e,VkCommandBuffer cmd,VkImage src,VkFormat sf,const VkImageSubresourceLayers &ss,VkOffset3D so,
                           VkImage dst,VkFormat df,const VkImageSubresourceLayers &dsub,VkOffset3D dof,VkExtent3D ext){
    Device *d=e->d;
    auto texel=[](VkFormat f)->uint32_t{return f==VK_FORMAT_D16_UNORM||f==VK_FORMAT_D16_UNORM_S8_UINT?2u:4u;};
    if(texel(sf)!=texel(df)){gl_note(e,"copy-depth","depth copy between formats %d and %d (different texel sizes)",(int)sf,(int)df);return false;}
    const uint64_t bytes=(uint64_t)ext.width*ext.height*ext.depth*ss.layerCount*texel(sf);
    VkBuffer buf;uint64_t off;void *mapped;if(!vk_ring_alloc(d,bytes,16,&buf,&off,&mapped)){gl_note(e,"copy-depth","no staging space for a depth copy");return false;}
    VkBufferImageCopy a{};a.bufferOffset=off;a.imageSubresource=ss;a.imageSubresource.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;a.imageOffset=so;a.imageExtent=ext;
    d->fn.CmdCopyImageToBuffer(cmd,src,VK_IMAGE_LAYOUT_GENERAL,buf,1,&a);
    vk_barrier(d,VK_PIPELINE_STAGE_2_COPY_BIT,VK_ACCESS_2_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_2_COPY_BIT,VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy b=a;b.imageSubresource=dsub;b.imageSubresource.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;b.imageOffset=dof;
    d->fn.CmdCopyBufferToImage(cmd,buf,dst,VK_IMAGE_LAYOUT_GENERAL,1,&b);
    e->stats.image_copies++;return true;
}
static fgo_status blit(GLExec *e,int32_t s0x,int32_t s0y,int32_t s1x,int32_t s1y,int32_t d0x,int32_t d0y,int32_t d1x,int32_t d1y,uint32_t mask,uint32_t filter){
    Device *d=e->d;VkCommandBuffer cmd=cmd_of(e);end_pass(e,"blit");const uint32_t watch=draw_watch(e);
    if(watch&WATCH_PASSES)pass_counted(e,PASS_COPY);
    if(watch&WATCH_TEXT){char b[128];snprintf(b,sizeof b,"blit read fb %u -> draw fb %u mask 0x%x (%d,%d)-(%d,%d) -> (%d,%d)-(%d,%d)",e->s.read_fb,e->s.draw_fb,mask,s0x,s0y,s1x,s1y,d0x,d0y,d1x,d1y);draw_text(e,b);}
    if(e->s.scissor_test)gl_note(e,"blit-scissor","glBlitFramebuffer with the scissor test enabled (scissor not applied to the blit)");
    tex_barrier_before_transfer(e);
    auto one=[&](AttachmentRef &src,AttachmentRef &dst,VkImageAspectFlags aspect,VkFilter f)->bool{
        VkImageBlit b{};b.srcSubresource={aspect,src.t->view_min_level+src.level,src.t->view_min_layer+(uint32_t)std::max(0,src.layer),1};b.dstSubresource={aspect,dst.t->view_min_level+dst.level,dst.t->view_min_layer+(uint32_t)std::max(0,dst.layer),1};
        b.srcOffsets[0]={s0x,s0y,0};b.srcOffsets[1]={s1x,s1y,1};b.dstOffsets[0]={d0x,d0y,0};b.dstOffsets[1]={d1x,d1y,1};
        if(s0x==s1x||s0y==s1y||d0x==d1x||d0y==d1y)return true;
        Texture *st=src.t->root?src.t->root:src.t,*dt=dst.t->root?dst.t->root:dst.t;
        d->fn.CmdBlitImage(cmd,st->image,VK_IMAGE_LAYOUT_GENERAL,dt->image,VK_IMAGE_LAYOUT_GENERAL,1,&b,f);return true;};
    if(mask&GL_COLOR_BUFFER_BIT){AttachmentRef src;if(!fb_color_attachment(e,e->s.read_fb,0,&src,true))return gl_fail(e,"blit without a read colour buffer");
        uint32_t n=1;if(e->s.draw_fb){if(Framebuffer *f=fb_get(e,e->s.draw_fb))n=f->draw_buffer_count;}
        for(uint32_t k=0;k<n;++k){AttachmentRef dst;if(!fb_color_attachment(e,e->s.draw_fb,k,&dst,false))continue;one(src,dst,VK_IMAGE_ASPECT_COLOR_BIT,filter==GL_LINEAR?VK_FILTER_LINEAR:VK_FILTER_NEAREST);}}
    if(mask&(GL_DEPTH_BUFFER_BIT|GL_STENCIL_BUFFER_BIT)){AttachmentRef src,dst;
        if(fb_depth_attachment(e,e->s.read_fb,&src)&&fb_depth_attachment(e,e->s.draw_fb,&dst)){
            VkImageAspectFlags a=((mask&GL_DEPTH_BUFFER_BIT)&&src.t->depth_format&&dst.t->depth_format?VK_IMAGE_ASPECT_DEPTH_BIT:0)|((mask&GL_STENCIL_BUFFER_BIT)&&src.t->stencil_format&&dst.t->stencil_format?VK_IMAGE_ASPECT_STENCIL_BIT:0);
            if(a&&src.t->format!=dst.t->format){
                /* Vulkan blits only between identical depth formats: an unscaled, unflipped region is a copy, of the depth
                   aspect through a buffer (copy_depth_via_buffer: copies between different depth formats are not allowed) */
                const bool unscaled=s1x-s0x==d1x-d0x&&s1y-s0y==d1y-d0y&&s1x>s0x&&s1y>s0y;
                if(a==VK_IMAGE_ASPECT_DEPTH_BIT&&unscaled){
                    Texture *st=src.t->root?src.t->root:src.t,*dt=dst.t->root?dst.t->root:dst.t;
                    VkImageCopy c{};c.srcSubresource={VK_IMAGE_ASPECT_DEPTH_BIT,src.t->view_min_level+src.level,src.t->view_min_layer+(uint32_t)std::max(0,src.layer),1};c.srcOffset={s0x,s0y,0};
                    c.dstSubresource={VK_IMAGE_ASPECT_DEPTH_BIT,dst.t->view_min_level+dst.level,dst.t->view_min_layer+(uint32_t)std::max(0,dst.layer),1};c.dstOffset={d0x,d0y,0};
                    c.extent={(uint32_t)(s1x-s0x),(uint32_t)(s1y-s0y),1};
                    if(!copy_depth_via_buffer(e,cmd,st->image,st->format,c.srcSubresource,c.srcOffset,dt->image,dt->format,c.dstSubresource,c.dstOffset,c.extent))return FGO_UNAVAILABLE;}
                else{gl_note(e,"blit-depth","a scaled or stencil blit between different depth formats (0x%x -> 0x%x)",src.t->internal,dst.t->internal);return FGO_UNAVAILABLE;}}
            else if(a)one(src,dst,a,VK_FILTER_NEAREST);}}
    tex_barrier_after_transfer(e);
    return FGO_OK;
}

/* ---------------------------------------------------------------- queries */
static fgo_status query_result(GLExec *e,Query &q,bool wait,bool *available){
    Device *d=e->d;*available=false;
    if(q.have_result){*available=true;return FGO_OK;}
    if(q.active||!q.ended)return FGO_OK;
    vk_poll(d);
    /* diagnostics (bounded): how often a timestamp is still pending when the game asks without waiting */
    if(q.target==GL_TIMESTAMP){uint64_t &asked=own(e).timestamps_asked,&pending=own(e).timestamps_pending;++asked;if(q.serial>d->completed)++pending;
        if(asked==64||asked==4096||!(asked%65536))gl_note(e,"query","timestamp results asked %llu times, %llu still pending (serial %llu, completed %llu, recording %llu)",
            (unsigned long long)asked,(unsigned long long)pending,(unsigned long long)q.serial,(unsigned long long)d->completed,(unsigned long long)d->serial);}
    if(q.serial>d->completed){
        if(!wait)return FGO_OK;
        if(q.serial>d->serial){because(e,"query-wait");fgo_status s=vk_submit(d,VK_NULL_HANDLE,VK_NULL_HANDLE);if(s)return s;}
        fgo_status s=vk_wait(d,q.serial,UINT64_MAX,nullptr);if(s)return s;}
    QueryPool &pool=q.target==GL_TIMESTAMP?own(e).ts_queries:own(e).occ_queries;uint64_t sum=0;
    for(uint32_t slot:q.slots){uint64_t v=0;VkResult r=d->fn.GetQueryPoolResults(d->device,pool.pool,slot,1,8,&v,8,VK_QUERY_RESULT_64_BIT);
        if(r!=VK_SUCCESS){gl_note(e,"query","GetQueryPoolResults %d for a completed %s query (slot %u)",(int)r,q.target==GL_TIMESTAMP?"timestamp":"occlusion",slot);return FGO_OK;}
        sum+=v;}
    if(q.target==GL_TIMESTAMP)sum=(uint64_t)((double)sum*d->props.limits.timestampPeriod);
    if(q.target==GL_ANY_SAMPLES_PASSED||q.target==GL_ANY_SAMPLES_PASSED_CONSERVATIVE)sum=sum?1:0;
    q.result=sum;q.have_result=true;*available=true;return FGO_OK;
}

/* ---------------------------------------------------------------- textures */
static fgo_status storage(GLExec *e,uint32_t name,uint32_t levels,uint32_t internal,uint32_t w,uint32_t h,uint32_t depth){
    Texture *t=tex_get(e,name);if(!t)return gl_fail(e,"storage for an unknown texture");
    if(!t->allocated&&(draw_watch(e)&WATCH_TEXTURES))texture_stored(e,t,levels,internal,w,h,depth);
    return tex_storage(e,t,levels,internal,w,h,depth);
}
H(glTextureStorage2D){UNUSED;return storage(e,U(0),U(1),U(2),U(3),U(4),1);}
H(glTextureStorage3D){UNUSED;return storage(e,U(0),U(1),U(2),U(3),U(4),U(5));}
H(glClearTexImage){UNUSED;Texture *t=tex_get(e,U(0));if(!t||!t->allocated)return gl_fail(e,"clear of a texture without storage");
    Device *d=e->d;VkCommandBuffer cmd=cmd_of(e);end_pass(e,"transfer");tex_barrier_before_transfer(e);
    uint32_t level=U(1),format=U(2),type=U(3);const void *data=P(4);
    Texture *root=t->root?t->root:t;VkImageSubresourceRange rr{t->aspect,t->view_min_level+level,1,t->view_min_layer,t->layers};
    if(t->depth_format||t->stencil_format){VkClearDepthStencilValue v{0,0};if(data){if(type==GL_FLOAT)memcpy(&v.depth,data,4);}d->fn.CmdClearDepthStencilImage(cmd,root->image,VK_IMAGE_LAYOUT_GENERAL,&v,1,&rr);}
    else{VkClearColorValue v{};
        if(data){uint32_t c=format==GL_RED||format==GL_RED_INTEGER?1:format==GL_RG||format==GL_RG_INTEGER?2:format==GL_RGB?3:4;
            for(uint32_t k=0;k<c;++k){if(type==GL_FLOAT)v.float32[k]=((const float*)data)[k];else if(type==GL_UNSIGNED_BYTE)v.float32[k]=((const uint8_t*)data)[k]/255.0f;
                else if(type==GL_INT||type==GL_UNSIGNED_INT)v.uint32[k]=((const uint32_t*)data)[k];else{gl_note(e,"clear-type","glClearTexImage type 0x%x",type);return FGO_UNAVAILABLE;}}
            if(c<4&&type!=GL_INT&&type!=GL_UNSIGNED_INT)v.float32[3]=1.0f;}
        d->fn.CmdClearColorImage(cmd,root->image,VK_IMAGE_LAYOUT_GENERAL,&v,1,&rr);}
    tex_barrier_after_transfer(e);return FGO_OK;}
H(glCopyNamedBufferSubData){UNUSED;return fgo_buffer_copy(e->dev,U(0),a->i[2],U(1),a->i[3],a->i[4])?gl_fail(e,"glCopyNamedBufferSubData"):FGO_OK;}
H(glNamedBufferSubData){UNUSED;return fgo_buffer_write(e->dev,U(0),a->i[1],P(3),a->i[2])?gl_fail(e,"glNamedBufferSubData"):FGO_OK;}
H(glCopyImageSubData){UNUSED;
    Texture *s=tex_get(e,U(0)),*t=tex_get(e,U(6));if(!s||!t||!s->allocated||!t->allocated)return gl_fail(e,"glCopyImageSubData objects");
    Device *d=e->d;VkCommandBuffer cmd=cmd_of(e);end_pass(e,"transfer");tex_barrier_before_transfer(e);if(watched(e))pass_counted(e,PASS_COPY);
    auto layered=[](Texture *x){return x->target!=GL_TEXTURE_3D&&x->layers>1;};
    VkImageCopy c{};uint32_t w=U(12),h=U(13),dd=U(14);
    c.srcSubresource={s->aspect,s->view_min_level+U(2),s->view_min_layer+(layered(s)?U(5):0),layered(s)?dd:1};c.srcOffset={I(3),I(4),layered(s)?0:I(5)};
    c.dstSubresource={t->aspect,t->view_min_level+U(8),t->view_min_layer+(layered(t)?U(11):0),layered(t)?dd:1};c.dstOffset={I(9),I(10),layered(t)?0:I(11)};
    c.extent={w,h,layered(s)?1:dd};
    Texture *sr=s->root?s->root:s,*tr=t->root?t->root:t;
    /* depth between two different depth formats (e.g. D32_SFLOAT_S8_UINT to D32_SFLOAT): vkCmdCopyImage needs identical
       depth/stencil formats, so the depth aspect goes through a buffer, which accepts any two depth formats whose depth
       texels have the same size */
    if(sr->format!=tr->format&&(c.srcSubresource.aspectMask&VK_IMAGE_ASPECT_DEPTH_BIT)&&(c.dstSubresource.aspectMask&VK_IMAGE_ASPECT_DEPTH_BIT)){
        if(!copy_depth_via_buffer(e,cmd,sr->image,sr->format,c.srcSubresource,c.srcOffset,tr->image,tr->format,c.dstSubresource,c.dstOffset,c.extent))return FGO_UNAVAILABLE;
        tex_barrier_after_transfer(e);return FGO_OK;}
    d->fn.CmdCopyImage(cmd,sr->image,VK_IMAGE_LAYOUT_GENERAL,tr->image,VK_IMAGE_LAYOUT_GENERAL,1,&c);
    tex_barrier_after_transfer(e);e->stats.image_copies++;return FGO_OK;}
H(glGenerateTextureMipmap){UNUSED;Texture *t=tex_get(e,U(0));if(!t||!t->allocated||t->root)return gl_fail(e,"mipmap generation target");
    Device *d=e->d;VkCommandBuffer cmd=cmd_of(e);end_pass(e,"transfer");
    for(uint32_t l=t->base_level+1;l<t->levels&&l<=t->max_level;++l){tex_barrier_before_transfer(e);
        VkImageBlit b{};b.srcSubresource={t->aspect,l-1,0,t->layers};b.dstSubresource={t->aspect,l,0,t->layers};
        b.srcOffsets[1]={(int32_t)std::max(1u,t->width>>(l-1)),(int32_t)std::max(1u,t->height>>(l-1)),(int32_t)std::max(1u,t->depth>>(l-1))};
        b.dstOffsets[1]={(int32_t)std::max(1u,t->width>>l),(int32_t)std::max(1u,t->height>>l),(int32_t)std::max(1u,t->depth>>l)};
        d->fn.CmdBlitImage(cmd,t->image,VK_IMAGE_LAYOUT_GENERAL,t->image,VK_IMAGE_LAYOUT_GENERAL,1,&b,VK_FILTER_LINEAR);}
    tex_barrier_after_transfer(e);return FGO_OK;}
/* ---------------------------------------------------------------- framebuffers */
H(glCreateFramebuffers){UNUSED;int32_t n=I(0);uint32_t *out=(uint32_t*)P(1);if(n<0||!out)return gl_fail(e,"glCreateFramebuffers arguments");
    for(int32_t i=0;i<n;++i){uint32_t id=new_name(e);own(e).framebuffers[id];out[i]=id;}e->stats.targets+=(uint32_t)n;return FGO_OK;}
H(glDeleteFramebuffers){UNUSED;int32_t n=I(0);const uint32_t *ids=(const uint32_t*)P(1);if(!ids)return FGO_OK;
    for(int32_t i=0;i<n;++i){if(e->s.draw_fb==ids[i]){end_pass(e,nullptr);e->s.draw_fb=0;}if(e->s.read_fb==ids[i])e->s.read_fb=0;own(e).framebuffers.erase(ids[i]);}return FGO_OK;}
H(glIsFramebuffer){*r=own(e).framebuffers.count(U(0))?1:0;(void)a;return FGO_OK;}
static fgo_status fb_attach(GLExec *e,uint32_t fbname,uint32_t att,uint32_t tex,uint32_t level,int32_t layer){
    Framebuffer *fb=fb_get(e,fbname);if(!fb)return gl_fail(e,"attachment to an unknown framebuffer");
    if(fbname==e->s.draw_fb)end_pass(e,"attachment-changed");
    Attachment a{tex,level,layer};
    if(att>=GL_COLOR_ATTACHMENT0&&att<GL_COLOR_ATTACHMENT0+8)fb->color[att-GL_COLOR_ATTACHMENT0]=a;
    else if(att==GL_DEPTH_ATTACHMENT)fb->depth=a;else if(att==GL_STENCIL_ATTACHMENT)fb->stencil=a;else if(att==GL_DEPTH_STENCIL_ATTACHMENT){fb->depth=a;fb->stencil=a;}
    else return gl_fail(e,"unknown framebuffer attachment point");
    own(e).key_words=0;return FGO_OK;
}
H(glNamedFramebufferTexture){UNUSED;return fb_attach(e,U(0),U(1),U(2),U(3),-1);}
H(glNamedFramebufferTextureLayer){UNUSED;return fb_attach(e,U(0),U(1),U(2),U(3),I(4));}
H(glNamedFramebufferDrawBuffers){UNUSED;Framebuffer *fb=fb_get(e,U(0));const uint32_t *bufs=(const uint32_t*)P(2);int32_t n=I(1);if(!fb||n<0||n>8||(n&&!bufs))return gl_fail(e,"glNamedFramebufferDrawBuffers");
    if(U(0)==e->s.draw_fb)end_pass(e,"draw-buffers");fb->draw_buffer_count=(uint32_t)n;for(int32_t i=0;i<8;++i)fb->draw_buffers[i]=i<n?bufs[i]:GL_NONE;own(e).key_words=0;return FGO_OK;}
H(glCheckNamedFramebufferStatus){UNUSED;Framebuffer *fb=U(0)?fb_get(e,U(0)):nullptr;
    if(U(0)&&!fb){*r=0;return gl_fail(e,"status of an unknown framebuffer");}
    if(!fb){*r=GL_FRAMEBUFFER_COMPLETE;return FGO_OK;}
    /* complete when every attached image exists and has storage, and at least one image is attached */
    bool any=false,ok=true;auto chk=[&](const Attachment &x){if(!x.texture)return;any=true;Texture *t=tex_get(e,x.texture);if(!t||!t->allocated||x.level>=t->levels)ok=false;};
    for(auto &c:fb->color)chk(c);chk(fb->depth);chk(fb->stencil);
    *r=ok&&any?GL_FRAMEBUFFER_COMPLETE:(any?0x8CD6:0x8CD7);return FGO_OK;}
H(glBindFramebuffer){UNUSED;uint32_t target=U(0),name=U(1);if(name&&!fb_get(e,name))return gl_fail(e,"binding of an unknown framebuffer");
    if(target==GL_FRAMEBUFFER||target==GL_DRAW_FRAMEBUFFER){if(e->s.draw_fb!=name){e->s.draw_fb=name;}}
    if(target==GL_FRAMEBUFFER||target==GL_READ_FRAMEBUFFER)e->s.read_fb=name;return FGO_OK;}
H(glDrawBuffers){UNUSED;int32_t n=I(0);const uint32_t *b=(const uint32_t*)P(1);if(e->s.draw_fb==0)return FGO_OK;Framebuffer *fb=fb_get(e,e->s.draw_fb);if(!fb||n<0||n>8)return gl_fail(e,"glDrawBuffers");
    end_pass(e,"draw-buffers");fb->draw_buffer_count=(uint32_t)n;for(int32_t i=0;i<8;++i)fb->draw_buffers[i]=i<n&&b?b[i]:GL_NONE;own(e).key_words=0;return FGO_OK;}
H(glReadBuffer){UNUSED;if(e->s.read_fb){Framebuffer *fb=fb_get(e,e->s.read_fb);if(fb)fb->read_buffer=U(0);}return FGO_OK;}
H(glInvalidateNamedFramebufferData){UNUSED;if(watched(e))pass_counted(e,PASS_INVALIDATION);return FGO_OK;} /* contents may become undefined; keeping them is one valid outcome */
H(glBlitFramebuffer){UNUSED;return blit(e,I(0),I(1),I(2),I(3),I(4),I(5),I(6),I(7),U(8),U(9));}
H(glClear){UNUSED;uint32_t m=U(0);return clear_buffers(e,(m&GL_COLOR_BUFFER_BIT)!=0,-1,e->s.clear_color,nullptr,(m&GL_DEPTH_BUFFER_BIT)!=0,e->s.clear_depth,(m&GL_STENCIL_BUFFER_BIT)!=0,e->s.clear_stencil);}
H(glClearBufferfv){UNUSED;uint32_t buf=U(0);const float *v=(const float*)P(2);if(!v)return gl_fail(e,"glClearBufferfv data");
    if(buf==GL_COLOR)return clear_buffers(e,true,I(1),v,nullptr,false,0,false,0);
    if(buf==GL_DEPTH)return clear_buffers(e,false,-1,nullptr,nullptr,true,v[0],false,0);return gl_fail(e,"glClearBufferfv buffer");}
H(glClearBufferiv){UNUSED;uint32_t buf=U(0);const int32_t *v=(const int32_t*)P(2);if(!v)return gl_fail(e,"glClearBufferiv data");
    if(buf==GL_STENCIL)return clear_buffers(e,false,-1,nullptr,nullptr,false,0,true,v[0]);
    if(buf==GL_COLOR)return clear_buffers(e,true,I(1),nullptr,(const uint32_t*)v,false,0,false,0);return gl_fail(e,"glClearBufferiv buffer");}
H(glClearBufferuiv){UNUSED;const uint32_t *v=(const uint32_t*)P(2);if(!v||U(0)!=GL_COLOR)return gl_fail(e,"glClearBufferuiv");return clear_buffers(e,true,I(1),nullptr,v,false,0,false,0);}
H(glClearBufferfi){UNUSED;if(U(0)!=GL_DEPTH_STENCIL)return gl_fail(e,"glClearBufferfi buffer");return clear_buffers(e,false,-1,nullptr,nullptr,true,F(a,2),true,I(3));}
H(glClearNamedFramebufferfv){UNUSED;uint32_t saved=e->s.draw_fb;e->s.draw_fb=U(0);fgo_stream_args b=*a;b.i[0]=a->i[1];b.i[1]=a->i[2];b.i[2]=a->i[3];
    fgo_status s=h_glClearBufferfv(e,&b,r);e->s.draw_fb=saved;return s;}
H(glClearNamedFramebufferfi){UNUSED;uint32_t saved=e->s.draw_fb;e->s.draw_fb=U(0);fgo_status s=U(1)==GL_DEPTH_STENCIL?clear_buffers(e,false,-1,nullptr,nullptr,true,F(a,3),true,I(4)):gl_fail(e,"glClearNamedFramebufferfi");e->s.draw_fb=saved;return s;}
/* ---------------------------------------------------------------- fixed-function state */
H(glMemoryBarrier){UNUSED;cmd_of(e);because(e,"memory-barrier",U(0));end_pass(e,nullptr);
    vk_barrier(e->d,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,VK_ACCESS_2_MEMORY_WRITE_BIT,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,VK_ACCESS_2_MEMORY_READ_BIT|VK_ACCESS_2_MEMORY_WRITE_BIT);return FGO_OK;}
H(glTextureBarrierNV){UNUSED;because(e,"texture-barrier");return h_glMemoryBarrier(e,a,r);}
/* ---------------------------------------------------------------- queries */
static QueryPool *pool_of(GLExec *e,const Query &q){return q.target==GL_TIMESTAMP?&own(e).ts_queries:&own(e).occ_queries;}
H(glGenQueries){UNUSED;int32_t n=I(0);uint32_t *out=(uint32_t*)P(1);if(n<0||!out)return gl_fail(e,"glGenQueries arguments");for(int32_t i=0;i<n;++i){uint32_t id=new_name(e);own(e).queries[id].name=id;out[i]=id;}return FGO_OK;}
H(glDeleteQueries){UNUSED;int32_t n=I(0);const uint32_t *ids=(const uint32_t*)P(1);if(!ids)return FGO_OK;
    for(int32_t i=0;i<n;++i){Query *q=query_get(e,ids[i]);if(!q)continue;if(q->active)return gl_fail(e,"deleting an active query");
        free_query_slots(e,pool_of(e,*q),q->slots);own(e).queries.erase(ids[i]);}return FGO_OK;}
H(glIsQuery){*r=own(e).queries.count(U(0))?1:0;(void)a;return FGO_OK;}
H(glQueryCounter){UNUSED;if(U(1)!=GL_TIMESTAMP)return gl_fail(e,"glQueryCounter target");Query *f=query_get(e,U(0));if(!f)return gl_fail(e,"glQueryCounter object");
    Query &q=*f;if(q.active)return gl_fail(e,"timestamp into an active query");
    free_query_slots(e,pool_of(e,q),q.slots);q.slots.clear();
    VkCommandBuffer cmd=cmd_of(e);uint32_t s=alloc_query(e,own(e).ts_queries);if(s==UINT32_MAX)return FGO_UNAVAILABLE;
    e->d->fn.CmdWriteTimestamp2(cmd,VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,own(e).ts_queries.pool,s);
    q.target=GL_TIMESTAMP;q.slots.push_back(s);q.ended=true;q.have_result=false;q.serial=vk_recording_serial(e->d);return FGO_OK;}
H(glBeginQuery){UNUSED;uint32_t t=U(0);if(t!=GL_SAMPLES_PASSED&&t!=GL_ANY_SAMPLES_PASSED&&t!=GL_ANY_SAMPLES_PASSED_CONSERVATIVE){gl_note(e,"query-target","query target 0x%x",t);return FGO_UNAVAILABLE;}
    Query *f=query_get(e,U(1));if(!f)return gl_fail(e,"glBeginQuery object");if(own(e).active_occlusion)return gl_fail(e,"two occlusion queries active");
    Query &q=*f;free_query_slots(e,pool_of(e,q),q.slots);q.slots.clear();
    q.target=t;q.active=true;q.ended=false;q.have_result=false;own(e).active_occlusion=q.name;
    if(e->rendering){uint32_t s=alloc_query(e,own(e).occ_queries);if(s==UINT32_MAX)return FGO_UNAVAILABLE;q.slots.push_back(s);
        e->d->fn.CmdBeginQuery(e->bound_cmd,own(e).occ_queries.pool,s,precise(e));}
    return FGO_OK;}
H(glEndQuery){UNUSED;if(!own(e).active_occlusion)return gl_fail(e,"glEndQuery without an active query");Query *f=query_get(e,own(e).active_occlusion);
    if(f){Query &q=*f;if(e->rendering&&!q.slots.empty())e->d->fn.CmdEndQuery(e->bound_cmd,own(e).occ_queries.pool,q.slots.back());
        q.active=false;q.ended=true;q.serial=vk_recording_serial(e->d);}
    own(e).active_occlusion=0;return FGO_OK;}
static fgo_status get_query(GLExec *e,uint32_t id,uint32_t pname,void *out,bool wide){
    Query *f=query_get(e,id);if(!f||!out)return gl_fail(e,"query result of an unknown query");
    Query &q=*f;bool avail=false;
    fgo_status s=query_result(e,q,pname==GL_QUERY_RESULT,&avail);if(s)return s;
    if(pname==GL_QUERY_RESULT_AVAILABLE){if(wide)*(uint64_t*)out=avail;else *(int32_t*)out=avail;return FGO_OK;}
    if(pname==GL_QUERY_RESULT||(pname==GL_QUERY_RESULT_NO_WAIT&&avail)){if(!avail)return FGO_OK;if(wide)*(uint64_t*)out=q.result;else *(uint32_t*)out=(uint32_t)std::min<uint64_t>(q.result,0xFFFFFFFFu);}
    else if(pname!=GL_QUERY_RESULT_NO_WAIT)return gl_fail(e,"query result pname");
    return FGO_OK;
}
H(glGetQueryObjectiv){UNUSED;return get_query(e,U(0),U(1),P(2),false);}
H(glGetQueryObjectuiv){UNUSED;return get_query(e,U(0),U(1),P(2),false);}
H(glGetQueryObjectui64v){UNUSED;return get_query(e,U(0),U(1),P(2),true);}

/* ---------------------------------------------------------------- syncs, finish */
H(glFenceSync){UNUSED;if(U(0)!=GL_SYNC_GPU_COMMANDS_COMPLETE)return gl_fail(e,"glFenceSync condition");
    if(const fgo_status s=submit(e,"fence"))return s;
    uint64_t h=own(e).next_sync++;own(e).syncs[h]=e->d->serial;*r=h;return FGO_OK;}
H(glClientWaitSync){UNUSED;auto &all=own(e).syncs;auto f=all.find(a->i[0]);if(f==all.end()){*r=GL_WAIT_FAILED;return gl_fail(e,"glClientWaitSync on an unknown sync");}
    Device *d=e->d;vk_poll(d);if(f->second<=d->completed){*r=GL_ALREADY_SIGNALED;return FGO_OK;}
    uint64_t timeout=a->i[2];if(!timeout){*r=GL_TIMEOUT_EXPIRED;return FGO_OK;}
    bool timed=false;fgo_status s=vk_wait(d,f->second,timeout,&timed);if(s)return s;*r=timed?GL_TIMEOUT_EXPIRED:GL_CONDITION_SATISFIED;return FGO_OK;}
H(glDeleteSync){UNUSED;own(e).syncs.erase(a->i[0]);return FGO_OK;}
H(glFinish){UNUSED;if(const fgo_status s=submit(e,"finish"))return s;return vk_wait(e->d,e->d->serial,UINT64_MAX,nullptr);}

bool framebuffer_colors(GLExec *e,uint32_t name,uint32_t textures[8],uint32_t *count){
    Framebuffer *f=fb_get(e,name);if(!f)return false;*count=f->draw_buffer_count;
    for(uint32_t k=0;k<8;++k){const uint32_t db=f->draw_buffers[k];textures[k]=db>=GL_COLOR_ATTACHMENT0&&db<GL_COLOR_ATTACHMENT0+8?f->color[db-GL_COLOR_ATTACHMENT0].texture:0;}
    return true;
}
/* ---------------------------------------------------------------- the commands of this file */
static const struct { const char *name; Handler h; } HANDLERS[]={
#define E(n) {#n,h_##n},
    E(glTextureStorage2D)E(glTextureStorage3D)
    E(glClearTexImage)E(glCopyImageSubData)E(glNamedBufferSubData)E(glCopyNamedBufferSubData)E(glGenerateTextureMipmap)
    E(glCreateFramebuffers)E(glDeleteFramebuffers)E(glIsFramebuffer)E(glNamedFramebufferTexture)E(glNamedFramebufferTextureLayer)E(glNamedFramebufferDrawBuffers)
    E(glCheckNamedFramebufferStatus)E(glBindFramebuffer)E(glDrawBuffers)E(glReadBuffer)E(glInvalidateNamedFramebufferData)E(glBlitFramebuffer)E(glClear)E(glClearBufferfv)
    E(glClearBufferiv)E(glClearBufferuiv)E(glClearBufferfi)E(glClearNamedFramebufferfv)E(glClearNamedFramebufferfi)
    E(glMemoryBarrier)E(glTextureBarrierNV)
    E(glGenQueries)E(glDeleteQueries)E(glIsQuery)E(glQueryCounter)E(glBeginQuery)E(glEndQuery)E(glGetQueryObjectiv)E(glGetQueryObjectuiv)E(glGetQueryObjectui64v)
    E(glFenceSync)E(glClientWaitSync)E(glDeleteSync)E(glFinish)
#undef E
};
Handler pass_command(const char *name){for(auto &x:HANDLERS)if(!strcmp(x.name,name))return x.h;return nullptr;}
}
