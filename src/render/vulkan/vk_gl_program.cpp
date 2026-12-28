/* Vulkan renderer, guest executor: shaders, programs, uniforms, pipeline layouts and pipelines.
 * With cargo, src/runtime-rs/src/vulkan/programs.rs is used instead: this file is the reference it is compared with. */
#include "vk_gl.h"
#include "vk_spirv_int64.h"
#include "vk_spirv_inputs.h"
#include <stdio.h>
#include <stdlib.h>
#include <algorithm>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

namespace fgovk {
namespace {
struct OwnedShader : Shader { std::string text,said;std::shared_ptr<StageModule> module; };
struct Uniform { std::string name;uint32_t location=0,count=1,base=0,components=1,columns=1;std::vector<UniformDest> dest; };
struct OwnedProgram : Program {
    std::vector<std::shared_ptr<OwnedShader>> shaders;std::vector<const Shader*> shown;std::string said;
    std::array<std::shared_ptr<StageModule>,ST_COUNT> stages{};std::array<VkShaderModule,ST_COUNT> modules{};
    std::vector<Uniform> uniforms;std::vector<int32_t> location_index; /* location -> uniform index (element = location - base), -1 = none */
    std::array<std::vector<uint8_t>,ST_COUNT> bytes;
    std::vector<uint32_t> ubo,defaults,ssbo;std::vector<ProgramUnit> bound;
    std::map<uint64_t,VkShaderModule> vertex_variants; /* vertex stage with integer-fetched inputs: (unsigned mask << 32 | signed mask) */
    VkPipeline compute_pipeline=VK_NULL_HANDLE;
};
struct Programs {
    std::unordered_map<uint32_t,std::shared_ptr<OwnedShader>> shaders;std::unordered_map<uint32_t,std::unique_ptr<OwnedProgram>> programs;
    std::unordered_map<std::string,VkPipeline> pipelines;std::unordered_map<uint32_t,VkShaderModule> diag_fs;
    std::vector<uint32_t> dumped; /* programs whose failed pipeline is written down */
    uint32_t shader_opt=0; /* programs linked with FGO_SHADER_OPT interface rewrites */ uint32_t converted=0;
    int trace=-1; /* FGO_VK_TRACE_PIPELINES, read once */
};
Programs &all(GLExec *e){return *static_cast<Programs*>(e->programs);}
OwnedProgram *own(Program *p){return static_cast<OwnedProgram*>(p);}
const OwnedProgram *own(const Program *p){return static_cast<const OwnedProgram*>(p);}
Span<char> span(const std::string &s){return {s.data(),s.size()};}
template <typename T> Span<T> span(const std::vector<T> &v){return {v.data(),v.size()};}
}
static Stage stage_of(uint32_t type){
    switch(type){case GL_VERTEX_SHADER:return ST_VERTEX;case GL_FRAGMENT_SHADER:return ST_FRAGMENT;case GL_GEOMETRY_SHADER:return ST_GEOMETRY;
        case GL_TESS_CONTROL_SHADER:return ST_TESS_CONTROL;case GL_TESS_EVALUATION_SHADER:return ST_TESS_EVAL;default:return ST_COMPUTE;}
}
Shader *shader_get(GLExec *e,uint32_t name){auto &m=all(e).shaders;auto f=m.find(name);return f==m.end()?nullptr:f->second.get();}
Shader *shader_create(GLExec *e,uint32_t name,uint32_t type){auto s=std::make_shared<OwnedShader>();s->name=name;s->type=type;all(e).shaders[name]=s;return s.get();}
void shader_source(GLExec *,Shader *shader,const std::string &text){auto *s=static_cast<OwnedShader*>(shader);s->text=text;s->source=span(s->text);}
bool shader_delete(GLExec *e,uint32_t name){return all(e).shaders.erase(name)!=0;} /* programs keep attached shaders alive */
Program *program_get(GLExec *e,uint32_t name){auto &m=all(e).programs;auto f=m.find(name);return f==m.end()?nullptr:f->second.get();}
Program *program_create(GLExec *e,uint32_t name){auto p=std::make_unique<OwnedProgram>();p->name=name;Program *r=p.get();all(e).programs[name]=std::move(p);return r;}
std::vector<Program*> program_list(GLExec *e){std::vector<Program*> r;for(auto &x:all(e).programs)r.push_back(x.second.get());std::sort(r.begin(),r.end(),[](Program *a,Program *b){return a->name<b->name;});return r;}
static void show_attached(OwnedProgram *p){p->shown.clear();for(auto &s:p->shaders)p->shown.push_back(s.get());p->attached={p->shown.data(),p->shown.size()};}
bool program_attach(GLExec *e,Program *program,Shader *shader){OwnedProgram *p=own(program);for(auto &x:p->shaders)if(x.get()==shader)return false;p->shaders.push_back(all(e).shaders.at(shader->name));show_attached(p);return true;}
void program_detach(GLExec *,Program *program,uint32_t name){OwnedProgram *p=own(program);auto &v=p->shaders;v.erase(std::remove_if(v.begin(),v.end(),[&](const std::shared_ptr<OwnedShader> &s){return s->name==name;}),v.end());show_attached(p);}

fgo_status shader_compile(GLExec *e,Shader *shader){
    auto *s=static_cast<OwnedShader*>(shader);
    s->module=std::make_shared<StageModule>();
    const uint64_t a=fgo_host_ticks();
    s->compiled=glsl_compile(stage_of(s->type),s->text,*s->module);
    const double compile_s=fgo_host_seconds(a,fgo_host_ticks());
    s->said=s->module->log;s->log=span(s->said);
    e->stats.stages_submitted++;e->stats.shader_translations++;
    if(s->compiled)e->stats.stages_compiled++;
    else{e->stats.stages_failed++;gl_note(e,"compile","shader %u (type 0x%x) failed to translate: %.300s",s->name,s->type,s->said.c_str());}
    e->compile_ms+=compile_s*1000.0;
    {   /* the translation cache (the writable cache, then the package's seed): reported at the first stage, then every 100 */
        const uint64_t n=e->stats.shader_translations;
        if(n==1||n%100==0){uint64_t hits=0,misses=0;glsl_cache_stats(&hits,&misses);
            fprintf(stderr,"[shader-cache] %llu stages translated in %.0f ms: %llu cache hits, %llu misses (compiled, then stored)\n",(unsigned long long)n,e->compile_ms,(unsigned long long)hits,(unsigned long long)misses);}
    }
    return FGO_OK;
}

static VkDescriptorType desc_type(uint32_t kind){
    switch(kind){case DK_SAMPLED:return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;case DK_TEXEL_BUFFER:return VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;
        case DK_STORAGE_IMAGE:return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;case DK_STORAGE_TEXEL_BUFFER:return VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER;
        case DK_SSBO:return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC;default:return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;}
}
static void release_vk(GLExec *e,OwnedProgram *p){
    Device *d=e->d;auto &pipelines=all(e).pipelines;
    std::vector<VkShaderModule> mods;for(auto m:p->modules)if(m)mods.push_back(m);
    for(auto &v:p->vertex_variants)if(v.second)mods.push_back(v.second);p->vertex_variants.clear();
    std::vector<VkDescriptorSetLayout> sets;for(int i=0;i<SET_COUNT;++i)if(p->set_layout[i]&&p->set_layout[i]!=e->bindless_layout&&p->set_layout[i]!=e->empty_layout)sets.push_back(p->set_layout[i]);
    VkPipelineLayout layout=p->layout;VkPipeline cp=p->compute_pipeline;
    /* graphics pipelines of this program are keyed by program pointer and generation; they are retired with it */
    /* the key starts with the program pointer and generation as raw bytes (prepare_draw) */
    std::vector<VkPipeline> pl;std::string prefix;{const Program *pp=p;prefix.append((const char*)&pp,sizeof pp);prefix.append((const char*)&p->generation,sizeof p->generation);}
    for(auto it=pipelines.begin();it!=pipelines.end();){if(!it->first.compare(0,prefix.size(),prefix)){pl.push_back(it->second);it=pipelines.erase(it);}else ++it;}
    vk_defer(d,[d,mods,sets,layout,cp,pl](){for(auto m:mods)d->fn.DestroyShaderModule(d->device,m,nullptr);for(auto x:pl)d->fn.DestroyPipeline(d->device,x,nullptr);
        if(cp)d->fn.DestroyPipeline(d->device,cp,nullptr);if(layout)d->fn.DestroyPipelineLayout(d->device,layout,nullptr);for(auto s:sets)d->fn.DestroyDescriptorSetLayout(d->device,s,nullptr);});
    p->modules={};for(auto &l:p->set_layout)l=VK_NULL_HANDLE;p->layout=VK_NULL_HANDLE;p->compute_pipeline=VK_NULL_HANDLE;
}
bool program_delete(GLExec *e,uint32_t name){auto &m=all(e).programs;auto f=m.find(name);if(f==m.end())return false;release_vk(e,f->second.get());m.erase(f);return true;}
void programs_init(GLExec *e){e->programs=new Programs();}
void programs_shutdown(GLExec *e){
    if(!e->programs)return;Device *d=e->d;
    for(auto &p:all(e).programs)release_vk(e,p.second.get());
    for(auto &m:all(e).diag_fs)if(VkShaderModule fs=m.second)vk_defer(d,[d,fs](){d->fn.DestroyShaderModule(d->device,fs,nullptr);});
    delete &all(e);e->programs=nullptr;
}

fgo_status program_link(GLExec *e,Program *program){
    Device *d=e->d;OwnedProgram *p=own(program);
    if(p->linked)release_vk(e,p);
    p->linked=false;p->said.clear();p->log=span(p->said);p->generation++;e->stats.programs_submitted++;
    /* nothing of what a link found out stays */
    auto forget=[&]{
        p->stages={};p->uniforms.clear();p->uniform_count=0;p->location_index.clear();p->ubo.clear();p->defaults.clear();p->bound.clear();p->ssbo.clear();
        p->ubo_bindings=p->default_stages=p->ssbo_bindings={};p->units={};
        for(int st=0;st<ST_COUNT;++st){p->bytes[st].clear();p->block[st]=nullptr;p->block_size[st]=0;p->block_dirty[st]=false;}
        memset(p->ubo_size,0,sizeof p->ubo_size);memset(p->input_base,0,sizeof p->input_base);memset(p->input_head,0,sizeof p->input_head);memset(p->input_span,0,sizeof p->input_span);
        p->uses_bindless=p->uses_draw_id=p->writes_clip=false;p->vertex_inputs=0;p->push_stages=0;p->compute=false;};
    forget();
    /* nothing has used what a failed link made */
    auto fail=[&](const std::string &why){
        for(auto &l:p->set_layout){if(l&&l!=e->bindless_layout&&l!=e->empty_layout)d->fn.DestroyDescriptorSetLayout(d->device,l,nullptr);l=VK_NULL_HANDLE;}
        p->layout=VK_NULL_HANDLE;forget();p->said=why;p->log=span(p->said);e->stats.programs_failed++;gl_note(e,"link","program %u failed to link: %.300s",p->name,why.c_str());return FGO_OK;};
    for(auto &s:p->shaders){
        if(!s->compiled||!s->module)return fail("an attached shader is not compiled");
        Stage st=stage_of(s->type);if(p->stages[st])return fail("two shaders of one stage (multiple shader objects per stage are not used by the image)");
        p->stages[st]=std::make_shared<StageModule>(*s->module);
    }
    p->compute=(bool)p->stages[ST_COMPUTE];
    if(p->compute){for(int i=0;i<ST_COMPUTE;++i)if(p->stages[i])return fail("compute and graphics stages in one program");}
    else if(!p->stages[ST_VERTEX])return fail("no vertex shader");
    /* FGO_SHADER_OPT: a stage-interface rewrite is used only when the vertex and the fragment stage (and no other stage) took
       the same ones; a stage that differs is translated again with the common set, finally with none */
    if(!p->compute){
        auto imask=[&](int st)->uint32_t{return p->stages[st]?(p->stages[st]->shader_opt&SHADER_OPT_INTERFACE):0u;};
        const bool vf=p->stages[ST_VERTEX]&&p->stages[ST_FRAGMENT]&&!p->stages[ST_TESS_CONTROL]&&!p->stages[ST_TESS_EVAL]&&!p->stages[ST_GEOMETRY];
        for(int round=0;round<3;++round){
            bool same=true;for(int i=ST_VERTEX+1;i<=ST_FRAGMENT;++i)if(p->stages[i]&&imask(i)!=imask(ST_VERTEX))same=false;
            if(same&&(vf||!imask(ST_VERTEX)))break;
            if(round==2)return fail("stage-interface rewrites differ between the stages");
            const uint32_t want=vf&&round==0?(imask(ST_VERTEX)&imask(ST_FRAGMENT)):0;
            for(auto &s:p->shaders){const Stage st=stage_of(s->type);if(imask(st)==want)continue;
                auto m=std::make_shared<StageModule>();
                if(!glsl_compile_opt(st,s->text,*m,(glsl_shader_opt_mask()&~(uint32_t)SHADER_OPT_INTERFACE)|want))return fail("a stage translated again without its interface rewrite failed: "+m->log);
                p->stages[st]=m;}
        }
        if(imask(ST_VERTEX)&&(++all(e).shader_opt<=3||all(e).shader_opt%25==0)){char m[160];
            snprintf(m,sizeof m,"vulkan executor: program %u uses the stage-interface rewrites 0x%x (FGO_SHADER_OPT; %u programs so far)",p->name,imask(ST_VERTEX),all(e).shader_opt);fgo_log(e->log,1,m);}
    }
    /* GL matches stage interfaces by name; Vulkan by location */
    if(!p->compute){std::vector<StageModule*> chain;for(int i=ST_VERTEX;i<=ST_FRAGMENT;++i)if(p->stages[i])chain.push_back(p->stages[i].get());
        std::string log;if(!glsl_link(chain,log))return fail("interface: "+log);}
    /* modules */
    for(int i=0;i<ST_COUNT;++i){if(!p->stages[i])continue;
        /* Guest float32 atomic adds target buffers, which need shaderBufferFloat32AtomicAdd independently of shared
           float atomics. Keep unsupported native float32 adds out of the driver, including stages loaded from cache.
           The existing extension guard also covers AtomicFloat64AddEXT 6034 and AtomicFloat16AddEXT 6095. */
        {const auto &w=p->stages[i]->spirv;
         for(size_t k=5;k+1<w.size();){const uint32_t op=w[k]&0xFFFF,len=w[k]>>16;if(!len)break;
            if(op==17&&len==2&&w[k+1]==6033&&!d->float_atomic_add)return fail("the shader adds to float32 buffers atomically and this device has no shaderBufferFloat32AtomicAdd");
            if(op==17&&len==2&&(w[k+1]==6034||w[k+1]==6095)&&!d->has_atomic_float)return fail("the shader adds to floats atomically and this device has no VK_EXT_shader_atomic_float");
            if(op==54)break; /* OpFunction: capabilities come first */
            k+=len;}}
        /* the VkShaderModule itself is created with the program's first pipeline (ensure_modules): the game links several
           hundred programs at start-up and draws with few of them */
        p->uses_bindless|=p->stages[i]->uses_bindless;p->uses_draw_id|=p->stages[i]->uses_draw_id;p->writes_clip|=p->stages[i]->writes_clip_distance;}
    /* vertex inputs */
    if(p->stages[ST_VERTEX])for(auto &in:p->stages[ST_VERTEX]->inputs){if(!in.has_location)continue;
        for(uint32_t k=0;k<in.locations&&in.location+k<32;++k){p->vertex_inputs|=1u<<(in.location+k);p->input_base[in.location+k]=in.base;
            p->input_head[in.location+k]=(uint8_t)in.location;p->input_span[in.location+k]=(uint8_t)(in.locations?in.locations:1);}}
    /* uniforms: one GL uniform per name across stages; explicit locations first, the others after them */
    for(int st=0;st<ST_COUNT;++st){if(!p->stages[st])continue;auto &m=*p->stages[st];
        if(m.default_block_size){p->defaults.push_back((uint32_t)st);p->block_size[st]=m.default_block_size;p->bytes[st].assign(m.default_block_size,0);p->block[st]=p->bytes[st].data();p->block_dirty[st]=true;}
        for(auto &u:m.uniforms){
            if(u.base==BT_OTHER)continue;
            Uniform *g=nullptr;for(auto &x:p->uniforms)if(x.name==u.name)g=&x;
            if(!g){p->uniforms.push_back({});g=&p->uniforms.back();g->name=u.name;g->count=u.array?u.array:1;g->base=u.base;g->components=u.components;g->columns=u.columns;g->location=u.explicit_location>=0?(uint32_t)u.explicit_location:0xFFFFFFFFu;}
            else if(u.explicit_location>=0)g->location=(uint32_t)u.explicit_location;
            g->dest.push_back({(uint32_t)st,u.offset,u.base,u.components,u.columns,u.array_stride,u.matrix_stride});}}
    std::vector<bool> used(65536,false); /* as many locations as a driver gives */
    for(auto &u:p->uniforms)if(u.location!=0xFFFFFFFFu&&(u.location>=used.size()||u.count>used.size()-u.location))return fail("a uniform location above 65535");
    for(auto &u:p->uniforms)if(u.location!=0xFFFFFFFFu)for(uint32_t k=0;k<u.count&&u.location+k<used.size();++k)used[u.location+k]=true;
    uint32_t next=0;
    for(auto &u:p->uniforms)if(u.location==0xFFFFFFFFu){
        for(;;){if(u.count>used.size()-next)return fail("no room for the uniforms");bool free=true;for(uint32_t k=0;k<u.count;++k)if(used[next+k]){free=false;break;}if(free)break;++next;}
        u.location=next;for(uint32_t k=0;k<u.count;++k)used[next+k]=true;next+=u.count;}
    {uint32_t top=0;for(auto &u:p->uniforms)top=std::max(top,u.location+u.count);p->location_index.assign(top,-1);
     for(uint32_t i=0;i<p->uniforms.size();++i)for(uint32_t k=0;k<p->uniforms[i].count;++k)p->location_index[p->uniforms[i].location+k]=(int32_t)i;}
    /* descriptors */
    std::vector<VkDescriptorSetLayoutBinding> sets[SET_COUNT];
    const VkShaderStageFlags stages=p->compute?VK_SHADER_STAGE_COMPUTE_BIT:VK_SHADER_STAGE_ALL_GRAPHICS;
    for(int st=0;st<ST_COUNT;++st){if(!p->stages[st])continue;
        for(auto &di:p->stages[st]->descriptors){
            switch(di.set){
            case SET_UBO:
                if(di.binding>=DEFAULT_BLOCK_BINDING)break;
                if(di.count!=1)return fail("an array of uniform blocks");
                if(std::find(p->ubo.begin(),p->ubo.end(),di.binding)==p->ubo.end())p->ubo.push_back(di.binding);
                p->ubo_size[di.binding]=std::max(p->ubo_size[di.binding],di.size);break;
            case SET_SSBO:if(di.count!=1)return fail("an array of storage blocks");if(di.binding>=16)return fail("a storage block above the 16 bindings");if(std::find(p->ssbo.begin(),p->ssbo.end(),di.binding)==p->ssbo.end())p->ssbo.push_back(di.binding);break;
            case SET_UNITS:{bool have=false;for(auto &u:p->bound)if(u.binding==di.binding){have=true;if(u.kind!=di.kind||u.dim!=di.dim||u.arrayed!=di.arrayed)return fail("one texture unit used with two sampler types");}
                if(!have){if(!di.count)return fail("a runtime-sized sampler array");p->bound.push_back({di.binding,di.kind,di.dim,di.arrayed,di.shadow,di.base,di.count});}break;}
            default:break;}
        }}
    std::sort(p->ubo.begin(),p->ubo.end());std::sort(p->ssbo.begin(),p->ssbo.end());
    for(uint32_t b:p->ubo)sets[SET_UBO].push_back({b,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,1,stages,nullptr});
    for(uint32_t st:p->defaults)sets[SET_UBO].push_back({DEFAULT_BLOCK_BINDING+st,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,1,stages,nullptr});
    for(auto &u:p->bound)sets[SET_UNITS].push_back({u.binding,desc_type(u.kind),u.count,stages,nullptr});
    for(uint32_t b:p->ssbo)sets[SET_SSBO].push_back({b,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC,1,stages,nullptr});
    if(sets[SET_UBO].size()>d->props.limits.maxDescriptorSetUniformBuffersDynamic)return fail("more uniform blocks than the device's dynamic uniform buffer limit");
    if(sets[SET_SSBO].size()>d->props.limits.maxDescriptorSetStorageBuffersDynamic)return fail("more storage blocks than the device's dynamic storage buffer limit");
    for(int s=0;s<SET_COUNT;++s){
        if(s==SET_BINDLESS){p->set_layout[s]=p->uses_bindless?e->bindless_layout:e->empty_layout;continue;}
        if(sets[s].empty()){p->set_layout[s]=e->empty_layout;continue;}
        VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};li.bindingCount=(uint32_t)sets[s].size();li.pBindings=sets[s].data();
        if(d->fn.CreateDescriptorSetLayout(d->device,&li,nullptr,&p->set_layout[s])!=VK_SUCCESS)return fail("descriptor set layout refused");}
    VkPushConstantRange pr{stages,0,(uint32_t)sizeof(PushConstants)};p->push_stages=stages;
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};pli.setLayoutCount=SET_COUNT;pli.pSetLayouts=p->set_layout;pli.pushConstantRangeCount=1;pli.pPushConstantRanges=&pr;
    if(d->fn.CreatePipelineLayout(d->device,&pli,nullptr,&p->layout)!=VK_SUCCESS)return fail("pipeline layout refused");
    p->ubo_bindings=span(p->ubo);p->default_stages=span(p->defaults);p->ssbo_bindings=span(p->ssbo);p->units=span(p->bound);p->uniform_count=(uint32_t)p->uniforms.size();
    p->linked=true;e->stats.programs_linked++;
    return FGO_OK;
}

int32_t program_uniform_location(const Program *program,const char *name){
    const OwnedProgram *p=own(program);
    if(!p||!p->linked||!name)return -1;
    std::string n=name;uint32_t index=0;
    size_t br=n.find('[');
    if(br!=std::string::npos){if(n.back()!=']')return -1;index=(uint32_t)strtoul(n.c_str()+br+1,nullptr,10);n=n.substr(0,br);}
    for(auto &u:p->uniforms)if(u.name==n){if(index>=u.count)return -1;return (int32_t)(u.location+index);}
    return -1;
}
bool program_uniform_place(const Program *program,const char *name,UniformDest *out,uint32_t *count){
    for(auto &u:own(program)->uniforms)if(u.name==name){*out=u.dest.front();*count=u.count;return true;}
    return false;
}
void program_set_uniform(GLExec *e,Program *program,int32_t location,uint32_t count,uint32_t components,uint32_t base,const void *data){
    OwnedProgram *p=own(program);if(!p||location<0||!data)return;
    const int32_t ui=(uint32_t)location<p->location_index.size()?p->location_index[(uint32_t)location]:-1;
    if(ui<0){ /* GL ignores a location of no active uniform; noted with the program's sources by name */
        std::string names;for(auto &s:p->shaders){uint64_t h=0xcbf29ce484222325ULL;for(unsigned char c:s->text){h^=c;h*=0x100000001b3ULL;}char b[40];snprintf(b,sizeof b," %04x_%016llx",s->type,(unsigned long long)h);names+=b;}
        gl_note(e,"uniform-loc","glUniform at location %d not in program %u (%s)",location,p->name,names.c_str());return;}
    Uniform &u=p->uniforms[(uint32_t)ui];uint32_t element=(uint32_t)location-u.location;
    if(element+count>u.count)count=u.count-element;
    const uint8_t *src=(const uint8_t*)data;
    for(auto &dst:u.dest){
        uint8_t *block=p->bytes[dst.stage].data();uint32_t size=p->block_size[dst.stage];
        const uint32_t comps=std::min(components,dst.components);
        /* same type and width, elements packed in the block as in the source (vec4 arrays): one compare and copy; the
           block is marked dirty (re-uploaded at the next draw) only when its bytes change */
        if(dst.base==base&&comps==components&&(count==1||dst.array_stride==components*4)){
            const uint32_t off=dst.offset+element*(dst.array_stride?dst.array_stride:0),bytes=count*components*4;
            if(off+bytes<=size){if(memcmp(block+off,src,bytes)){memcpy(block+off,src,bytes);p->block_dirty[dst.stage]=true;}continue;}}
        bool changed=false;
        for(uint32_t i=0;i<count;++i){
            uint32_t off=dst.offset+(element+i)*(dst.array_stride?dst.array_stride:0);
            if(off+comps*4>size)break;
            for(uint32_t c=0;c<comps;++c){
                const uint8_t *v=src+((size_t)i*components+c)*4;uint32_t out;
                if(dst.base==base||(dst.base!=BT_BOOL&&base!=BT_FLOAT&&dst.base!=BT_FLOAT))memcpy(&out,v,4);
                else if(dst.base==BT_BOOL){uint32_t x;memcpy(&x,v,4);float fv;memcpy(&fv,v,4);out=base==BT_FLOAT?(fv!=0.0f):(x!=0);}
                else if(dst.base==BT_FLOAT){int32_t x;memcpy(&x,v,4);float fv=base==BT_UINT?(float)(uint32_t)x:(float)x;memcpy(&out,&fv,4);}
                else{float fv;memcpy(&fv,v,4);int32_t x=(int32_t)fv;memcpy(&out,&x,4);}
                if(memcmp(block+off+c*4,&out,4)){memcpy(block+off+c*4,&out,4);changed=true;}}
        }
        if(changed)p->block_dirty[dst.stage]=true;
    }
}

/* ---------------------------------------------------------------- pipelines */
static VkBlendFactor bf(uint32_t f){
    switch(f){case GL_ZERO:return VK_BLEND_FACTOR_ZERO;case GL_ONE:return VK_BLEND_FACTOR_ONE;case GL_SRC_COLOR:return VK_BLEND_FACTOR_SRC_COLOR;case GL_ONE_MINUS_SRC_COLOR:return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
        case GL_SRC_ALPHA:return VK_BLEND_FACTOR_SRC_ALPHA;case GL_ONE_MINUS_SRC_ALPHA:return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;case GL_DST_ALPHA:return VK_BLEND_FACTOR_DST_ALPHA;
        case GL_ONE_MINUS_DST_ALPHA:return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;case GL_DST_COLOR:return VK_BLEND_FACTOR_DST_COLOR;case GL_ONE_MINUS_DST_COLOR:return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
        case GL_SRC_ALPHA_SATURATE:return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;case GL_CONSTANT_COLOR:return VK_BLEND_FACTOR_CONSTANT_COLOR;case GL_ONE_MINUS_CONSTANT_COLOR:return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
        case GL_CONSTANT_ALPHA:return VK_BLEND_FACTOR_CONSTANT_ALPHA;case GL_ONE_MINUS_CONSTANT_ALPHA:return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;case GL_SRC1_COLOR:return VK_BLEND_FACTOR_SRC1_COLOR;
        case GL_ONE_MINUS_SRC1_COLOR:return VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR;case GL_SRC1_ALPHA:return VK_BLEND_FACTOR_SRC1_ALPHA;case GL_ONE_MINUS_SRC1_ALPHA:return VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA;
        default:return VK_BLEND_FACTOR_ONE;}
}
static VkBlendOp bo(uint32_t e){switch(e){case GL_FUNC_SUBTRACT:return VK_BLEND_OP_SUBTRACT;case GL_FUNC_REVERSE_SUBTRACT:return VK_BLEND_OP_REVERSE_SUBTRACT;case GL_MIN:return VK_BLEND_OP_MIN;case GL_MAX:return VK_BLEND_OP_MAX;default:return VK_BLEND_OP_ADD;}}
VkColorBlendEquationEXT blend_equation(const BlendState &b){VkColorBlendEquationEXT q;q.srcColorBlendFactor=bf(b.src_rgb);q.dstColorBlendFactor=bf(b.dst_rgb);q.colorBlendOp=bo(b.eq_rgb);
    q.srcAlphaBlendFactor=bf(b.src_a);q.dstAlphaBlendFactor=bf(b.dst_a);q.alphaBlendOp=bo(b.eq_a);return q;}

/* the program's shader modules, created on first use from its stages' SPIR-V */
static bool ensure_modules(GLExec *e,OwnedProgram *p){
    Device *d=e->d;
    for(int i=0;i<ST_COUNT;++i){if(!p->stages[i]||p->modules[i])continue;
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};ci.codeSize=p->stages[i]->spirv.size()*4;ci.pCode=p->stages[i]->spirv.data();
        /* a device without shaderInt64 is never handed a module that still declares 64-bit integers (vk_spirv_int64.h) */
        if(glsl_lower_int64&&!spirv_free_of_int64(p->stages[i]->spirv)){gl_note(e,"module","stage %d of program %u still has 64-bit integers on a device without shaderInt64: refused",i,p->name);return false;}
        if(d->fn.CreateShaderModule(d->device,&ci,nullptr,&p->modules[i])!=VK_SUCCESS){p->modules[i]=VK_NULL_HANDLE;gl_note(e,"module","vkCreateShaderModule refused a stage of program %u",p->name);return false;}}
    return true;
}
/* A driver that refuses a pipeline (Adreno: VK_ERROR_UNKNOWN) says nothing about why: the program's original GLSL, the
   translated GLSL, the SPIR-V and the fixed-function state go to <FGO_SHADER_CACHE>/../failed-pipelines/program_<n>_*
   (each program once per run), so the failure can be reproduced and bisected off the device. */
static void pipeline_failure_dump(GLExec *e,OwnedProgram *p,const GraphicsDesc &g,int result){
    std::vector<uint32_t> &dumped=all(e).dumped;
    if(std::find(dumped.begin(),dumped.end(),p->name)!=dumped.end()||dumped.size()>=16)return;
    dumped.push_back(p->name);
    const char *cache=getenv("FGO_SHADER_CACHE");if(!cache||!*cache)return;
    std::string dir=std::string(cache)+"/../failed-pipelines";
#ifdef _WIN32
    _mkdir(dir.c_str());
#else
    mkdir(dir.c_str(),0770);
#endif
    char base[64];snprintf(base,sizeof base,"/program_%u",p->name);
    static const char *stage_names[ST_COUNT]={"vert","tesc","tese","geom","frag","comp"};
    std::string info;char line[512];
    snprintf(line,sizeof line,"program %u VkResult %d topology %u patch_points %u colors %u depth %d stencil %d polygon 0x%x clip_mask 0x%x a2c %u depth_clamp %u\n",
        p->name,result,g.topology,g.patch_points,g.color_count,(int)g.depth,(int)g.stencil,g.polygon_mode,g.clip_mask,(unsigned)g.alpha_to_coverage,(unsigned)g.depth_clamp);info+=line;
    for(uint32_t i=0;i<g.color_count;++i){snprintf(line,sizeof line,"color %u format %d blend %u mask 0x%x\n",i,(int)g.colors[i],(unsigned)g.blend[i].enable,g.blend[i].mask);info+=line;}
    for(auto &b:g.bindings){snprintf(line,sizeof line,"binding %u stride %u rate %u\n",b.binding,b.stride,(unsigned)b.inputRate);info+=line;}
    for(auto &a:g.attributes){snprintf(line,sizeof line,"attribute location %u binding %u format %d offset %u\n",a.location,a.binding,(int)a.format,a.offset);info+=line;}
    for(int i=0;i<ST_COUNT;++i)if(p->stages[i]){snprintf(line,sizeof line,"stage %s spirv_words %zu draw_id %u clip %u pointers %u bindless %u\n",stage_names[i],
        p->stages[i]->spirv.size(),(unsigned)p->stages[i]->uses_draw_id,(unsigned)p->stages[i]->writes_clip_distance,(unsigned)p->stages[i]->uses_pointers,(unsigned)p->stages[i]->uses_bindless);info+=line;}
    auto write=[&](const std::string &name,const void *data,size_t bytes){FILE *f=fopen((dir+base+name).c_str(),"wb");if(f){fwrite(data,1,bytes,f);fclose(f);}};
    write("_state.txt",info.data(),info.size());
    for(auto &s:p->shaders){char n[48];snprintf(n,sizeof n,"_src_%04x.glsl",s->type);write(n,s->text.data(),s->text.size());}
    for(int i=0;i<ST_COUNT;++i)if(p->stages[i]){
        const std::string sp=std::string("_")+stage_names[i];
        write(sp+".spv",p->stages[i]->spirv.data(),p->stages[i]->spirv.size()*4);
        if(!p->stages[i]->vulkan_source.empty())write(sp+"_vulkan.glsl",p->stages[i]->vulkan_source.data(),p->stages[i]->vulkan_source.size());}
    gl_note(e,"pipeline","program %u: sources, SPIR-V and pipeline state written to %s%s_*",p->name,dir.c_str(),base);
}
VkPipeline pipeline_get(GLExec *e,Program *program,const std::string &key,const GraphicsDesc &g){
    OwnedProgram *p=own(program);auto &pipelines=all(e).pipelines;auto &made=all(e).diag_fs;
    auto f=pipelines.find(key);if(f!=pipelines.end()){if(!f->second)e->prep_driver_refused=true;return f->second;}
    Device *d=e->d;
    if(!ensure_modules(e,p))return VK_NULL_HANDLE;
    std::vector<VkPipelineShaderStageCreateInfo> stages;
    static const VkShaderStageFlagBits bits[ST_COUNT]={VK_SHADER_STAGE_VERTEX_BIT,VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT,VK_SHADER_STAGE_GEOMETRY_BIT,VK_SHADER_STAGE_FRAGMENT_BIT,VK_SHADER_STAGE_COMPUTE_BIT};
    VkSpecializationMapEntry me{0,0,4};uint32_t clip=g.clip_mask;VkSpecializationInfo si{1,&me,4,&clip};
    VkShaderModule diag_fs=VK_NULL_HANDLE;
    if(g.diag_trivial_fs&&p->modules[ST_FRAGMENT]){ /* FGO_VK_DIAG nofrag: constant outputs, no texture reads (diagnostic) */
        auto f=made.find(g.color_count);
        if(f!=made.end())diag_fs=f->second;
        else{std::string src="#version 450\n";for(uint32_t k=0;k<g.color_count;++k)src+="layout(location="+std::to_string(k)+") out vec4 o"+std::to_string(k)+";\n";
            src+="void main(){";for(uint32_t k=0;k<g.color_count;++k)src+="o"+std::to_string(k)+"=vec4(0.5);";src+="}\n";
            std::vector<uint32_t> spv;std::string log;
            if(glsl_compile_vulkan_graphics(true,src,spv,log)){VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};mi.codeSize=spv.size()*4;mi.pCode=spv.data();
                if(d->fn.CreateShaderModule(d->device,&mi,nullptr,&diag_fs)!=VK_SUCCESS)diag_fs=VK_NULL_HANDLE;}
            made[g.color_count]=diag_fs;}}
    /* integer-fetched vertex inputs: the vertex stage variant that converts them, made once per program and input masks */
    VkShaderModule vertex_module=p->modules[ST_VERTEX];
    if(vertex_module&&(g.int_inputs_unsigned|g.int_inputs_signed)){
        const uint64_t vkey=((uint64_t)g.int_inputs_unsigned<<32)|g.int_inputs_signed;
        auto v=p->vertex_variants.find(vkey);
        if(v!=p->vertex_variants.end())vertex_module=v->second;
        else{std::vector<uint32_t> spv;std::string log;VkShaderModule m=VK_NULL_HANDLE;
            if(spirv_vertex_inputs_to_int(p->stages[ST_VERTEX]->spirv,g.int_inputs_unsigned,g.int_inputs_signed,spv,log)){
                VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};mi.codeSize=spv.size()*4;mi.pCode=spv.data();
                if(d->fn.CreateShaderModule(d->device,&mi,nullptr,&m)!=VK_SUCCESS)m=VK_NULL_HANDLE;}
            if(!m){gl_note(e,"vformat-convert","program %u: no vertex stage with integer-fetched inputs (unsigned 0x%x, signed 0x%x): %s",p->name,g.int_inputs_unsigned,g.int_inputs_signed,log.c_str());return VK_NULL_HANDLE;}
            {if(all(e).converted++<8){char b[200];snprintf(b,sizeof b,"vulkan executor: program %u vertex inputs fetched as integers and converted in the shader (unsigned 0x%x, signed 0x%x)",p->name,g.int_inputs_unsigned,g.int_inputs_signed);fgo_log(e->log,1,b);}}
            p->vertex_variants[vkey]=m;vertex_module=m;}
    }
    for(int i=0;i<ST_COMPUTE;++i)if(p->modules[i]){VkPipelineShaderStageCreateInfo s{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};s.stage=bits[i];s.module=i==ST_FRAGMENT&&diag_fs?diag_fs:i==ST_VERTEX?vertex_module:p->modules[i];s.pName="main";
        if(p->stages[i]->writes_clip_distance)s.pSpecializationInfo=&si;stages.push_back(s);}
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount=(uint32_t)g.bindings.size();vi.pVertexBindingDescriptions=g.bindings.data();vi.vertexAttributeDescriptionCount=(uint32_t)g.attributes.size();vi.pVertexAttributeDescriptions=g.attributes.data();
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};ia.topology=(VkPrimitiveTopology)g.topology;
    VkPipelineTessellationStateCreateInfo ts{VK_STRUCTURE_TYPE_PIPELINE_TESSELLATION_STATE_CREATE_INFO};ts.patchControlPoints=g.patch_points;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};vp.viewportCount=1;vp.scissorCount=1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};rs.depthClampEnable=g.depth_clamp&&d->f10.depthClamp;
    rs.polygonMode=g.polygon_mode==GL_LINE?VK_POLYGON_MODE_LINE:g.polygon_mode==GL_POINT?VK_POLYGON_MODE_POINT:VK_POLYGON_MODE_FILL;rs.lineWidth=1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;ms.alphaToCoverageEnable=g.alpha_to_coverage;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};ds.minDepthBounds=0;ds.maxDepthBounds=1;
    VkPipelineColorBlendAttachmentState att[8]{};
    for(uint32_t i=0;i<g.color_count;++i){const BlendState &b=g.blend[i];att[i].blendEnable=b.enable;VkColorBlendEquationEXT q=blend_equation(b);
        att[i].srcColorBlendFactor=q.srcColorBlendFactor;att[i].dstColorBlendFactor=q.dstColorBlendFactor;att[i].colorBlendOp=q.colorBlendOp;
        att[i].srcAlphaBlendFactor=q.srcAlphaBlendFactor;att[i].dstAlphaBlendFactor=q.dstAlphaBlendFactor;att[i].alphaBlendOp=q.alphaBlendOp;att[i].colorWriteMask=b.mask;}
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};cb.attachmentCount=g.color_count;cb.pAttachments=att;
    std::vector<VkDynamicState> dyn={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR,VK_DYNAMIC_STATE_CULL_MODE,VK_DYNAMIC_STATE_FRONT_FACE,VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY,
        VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE,VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,VK_DYNAMIC_STATE_DEPTH_COMPARE_OP,VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE,VK_DYNAMIC_STATE_STENCIL_OP,
        VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK,VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,VK_DYNAMIC_STATE_STENCIL_REFERENCE,VK_DYNAMIC_STATE_PRIMITIVE_RESTART_ENABLE,
        VK_DYNAMIC_STATE_RASTERIZER_DISCARD_ENABLE,VK_DYNAMIC_STATE_LINE_WIDTH,VK_DYNAMIC_STATE_BLEND_CONSTANTS,VK_DYNAMIC_STATE_DEPTH_BIAS_ENABLE};
    /* a dynamic stride needs vkCmdBindVertexBuffers2 before the draw: only pipelines that read vertex buffers declare it */
    if(vi.vertexBindingDescriptionCount)dyn.push_back(VK_DYNAMIC_STATE_VERTEX_INPUT_BINDING_STRIDE);
    if(d->f10.depthBounds){dyn.push_back(VK_DYNAMIC_STATE_DEPTH_BOUNDS);dyn.push_back(VK_DYNAMIC_STATE_DEPTH_BOUNDS_TEST_ENABLE);}
    if(d->has_eds3&&g.color_count){dyn.push_back(VK_DYNAMIC_STATE_COLOR_BLEND_ENABLE_EXT);dyn.push_back(VK_DYNAMIC_STATE_COLOR_BLEND_EQUATION_EXT);dyn.push_back(VK_DYNAMIC_STATE_COLOR_WRITE_MASK_EXT);}
    VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};dy.dynamicStateCount=(uint32_t)dyn.size();dy.pDynamicStates=dyn.data();
    VkPipelineRenderingCreateInfo ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};ri.colorAttachmentCount=g.color_count;ri.pColorAttachmentFormats=g.colors;ri.depthAttachmentFormat=g.depth;ri.stencilAttachmentFormat=g.stencil;
    VkGraphicsPipelineCreateInfo ci{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};ci.pNext=&ri;ci.stageCount=(uint32_t)stages.size();ci.pStages=stages.data();
    ci.pVertexInputState=&vi;ci.pInputAssemblyState=&ia;ci.pTessellationState=p->modules[ST_TESS_CONTROL]?&ts:nullptr;ci.pViewportState=&vp;ci.pRasterizationState=&rs;
    ci.pMultisampleState=&ms;ci.pDepthStencilState=&ds;ci.pColorBlendState=&cb;ci.pDynamicState=&dy;ci.layout=p->layout;
    /* FGO_VK_TRACE_PIPELINES=1: the program and its sources are logged before the driver compiles, so a driver that
       terminates the process inside pipeline creation leaves the culprit as the last line */
    {int &trace=all(e).trace;if(trace<0){const char *t=getenv("FGO_VK_TRACE_PIPELINES");trace=t&&*t=='1';}
     if(trace){std::string names;for(auto &s:p->shaders){uint64_t h=0xcbf29ce484222325ULL;for(unsigned char c:s->text){h^=c;h*=0x100000001b3ULL;}char nb[40];snprintf(nb,sizeof nb," %04x_%016llx",s->type,(unsigned long long)h);names+=nb;}
        char m[400];snprintf(m,sizeof m,"vulkan executor: creating a pipeline for program %u (%s)",p->name,names.c_str());fgo_log(e->log,0,m);fflush(stderr);}}
    const uint64_t a=fgo_host_ticks();
    VkPipeline pl=VK_NULL_HANDLE;VkResult r=d->fn.CreateGraphicsPipelines(d->device,e->pipeline_cache,1,&ci,nullptr,&pl);
    /* a refusal that is not "out of memory" is retried once without the pipeline cache (a cache entry the driver cannot
       use is one cause on mobile drivers) */
    if(r!=VK_SUCCESS&&r!=VK_ERROR_OUT_OF_HOST_MEMORY&&r!=VK_ERROR_OUT_OF_DEVICE_MEMORY&&r!=VK_ERROR_DEVICE_LOST&&e->pipeline_cache){
        const VkResult first=r;pl=VK_NULL_HANDLE;r=d->fn.CreateGraphicsPipelines(d->device,VK_NULL_HANDLE,1,&ci,nullptr,&pl);
        gl_note(e,"pipeline","program %u: VkResult %d, retried without the pipeline cache: %d",p->name,(int)first,(int)r);}
    const double pipeline_s=fgo_host_seconds(a,fgo_host_ticks());
    if(r!=VK_SUCCESS){gl_note(e,"pipeline","graphics pipeline creation failed (program %u, VkResult %d)",p->name,(int)r);
        pipeline_failure_dump(e,p,g,(int)r);
        /* a device error stops the stream as before; a refused pipeline only loses its draws */
        if(r!=VK_ERROR_DEVICE_LOST&&r!=VK_ERROR_OUT_OF_HOST_MEMORY&&r!=VK_ERROR_OUT_OF_DEVICE_MEMORY){pipelines[key]=VK_NULL_HANDLE;e->prep_driver_refused=true;}
        return VK_NULL_HANDLE;}
    pipelines[key]=pl;e->pipelines_created++;e->stats.pipelines++;
    double ms_=pipeline_s*1000.0;e->pipeline_ms+=ms_;if(ms_>50.0)gl_note(e,"slow-pipeline","a pipeline took %.1f ms to create (program %u)",ms_,p->name);
    return pl;
}
VkPipeline compute_pipeline_get(GLExec *e,Program *program){
    OwnedProgram *p=own(program);
    if(p->compute_pipeline)return p->compute_pipeline;
    if(!ensure_modules(e,p))return VK_NULL_HANDLE;
    Device *d=e->d;VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    ci.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};ci.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;ci.stage.module=p->modules[ST_COMPUTE];ci.stage.pName="main";ci.layout=p->layout;
    if(d->fn.CreateComputePipelines(d->device,e->pipeline_cache,1,&ci,nullptr,&p->compute_pipeline)!=VK_SUCCESS){gl_note(e,"compute-pipeline","compute pipeline creation failed (program %u)",p->name);return VK_NULL_HANDLE;}
    e->stats.pipelines++;return p->compute_pipeline;
}
}
