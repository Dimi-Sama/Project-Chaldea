/* Contract of the Vulkan GLSL translation, on owned shader text only.
 * Each case is one rule of src/render/vulkan/vk_glsl.h; the check is on the translated source and on the reflection of
 * the SPIR-V module, which is also validated (SPIRV-Tools, Vulkan 1.2 rules). */
#include "../src/render/vulkan/vk_glsl.h"
#include <stdio.h>
#include <string.h>
#include <chrono>
#include <filesystem>
#include <string>
using namespace fgovk;
static unsigned checks,failures;
static void check(bool ok,const char *what){++checks;if(!ok){++failures;printf("FAIL %s\n",what);}}
static bool has(const std::string &s,const char *needle){return s.find(needle)!=std::string::npos;}
static bool compile(Stage st,const char *src,StageModule &m,const char *what){
    bool ok=glsl_compile(st,src,m);if(!ok)printf("compile log (%s):\n%s\n",what,m.log.c_str());check(ok,what);return ok;}
struct AtomicInstructions { bool valid=false;unsigned float_add=0,compare_exchange=0,float_add_capability=0; };
static AtomicInstructions atomics(const StageModule &m){
    AtomicInstructions result;
    if(m.spirv.size()<5||m.spirv[0]!=0x07230203u)return result;
    for(size_t i=5;i<m.spirv.size();){
        const uint32_t word=m.spirv[i],length=word>>16,opcode=word&0xffffu;
        if(!length||length>m.spirv.size()-i)return result;
        if(opcode==17){if(length!=2)return result;if(m.spirv[i+1]==6033)++result.float_add_capability;}
        if(opcode==6035){if(length!=7)return result;++result.float_add;} // OpAtomicFAddEXT
        if(opcode==230){if(length!=9)return result;++result.compare_exchange;} // OpAtomicCompareExchange
        i+=length;
    }
    result.valid=true;return result;
}
static void check_atomic_path(const StageModule &m,bool emulated,const char *what){
    const AtomicInstructions a=atomics(m);check(a.valid,"atomic SPIR-V instruction lengths are valid");
    check(a.valid&&(emulated?(a.float_add==0&&a.compare_exchange>0&&a.float_add_capability==0):
        (a.float_add>0&&a.compare_exchange==0&&a.float_add_capability>0)),what);
}
int main(){
    glsl_validation=true;
    {   /* GPU pointers: declarations, arithmetic scaled by the pointee size, indexing, increments, casts, packPtr, atomics */
        const char *src=
            "#version 450\n#extension GL_NV_gpu_shader5 : enable\n#extension GL_NV_shader_buffer_load : enable\n"
            "struct Rec { vec4 a; vec4 b; };\n"
            "layout(std140, binding = 1) uniform U { Rec* recs; int* counter; vec4 addr; };\n"
            "layout(location = 0) out vec4 result;\n"
            "float sum3(const float* p){ float s = p[0]; p += 1; s += p[0]; ++p; return s + *p; }\n"
            "void main(){\n"
            " const float* f = (const float*)packPtr(floatBitsToUint(addr.xy));\n"
            " const float* g = f + 2 * 3;\n"
            " int c = atomicAdd(counter, 1);\n"
            " int* h = (int*)((uint64_t*)(recs) - 1);\n"
            " result = recs[c].b + vec4(sum3(g), float(*h), 0.0, 0.0);\n"
            "}\n";
        StageModule m;if(compile(ST_FRAGMENT,src,m,"pointer shader compiles")){
            check(m.uses_pointers,"pointer use reported");
            check(has(m.vulkan_source,"buffer fgo_ref_Rec { Rec v; }"),"struct pointee has a buffer reference type");
            check(has(m.vulkan_source,"fgo_ref_Rec( recs + uint64_t(c) * 32ul).v.b"),"struct indexing scaled by the std430 size (32)");
            check(has(m.vulkan_source,"( f + uint64_t( 2 * 3) * 4ul)"),"float arithmetic scaled by 4, right operand complete");
            check(has(m.vulkan_source,"p += uint64_t( 1) * 4ul"),"compound assignment scaled");
            check(has(m.vulkan_source,"( p += 4ul)"),"prefix increment scaled");
            check(has(m.vulkan_source,"fgo_ref_float( p).v")&&has(m.vulkan_source,"float(fgo_ref_int( h).v)"),"dereference");
            check(has(m.vulkan_source,"atomicAdd(fgo_ref_int(counter).v, 1)"),"atomic on a pointer argument");
            check(has(m.vulkan_source,"uint64_t( (recs)) - uint64_t( 1) * 8ul"),"cast pointer arithmetic uses the cast type");
            check(has(m.vulkan_source,"packUint2x32"),"packPtr");
            check(has(m.vulkan_source,"layout(std140, binding = 1) uniform U"),"a std140 block keeps std140");
        }
    }
    {   /* FGO_GLSL_UNIFORM_HANDLES: a handle read only from uniforms is indexed without nonuniformEXT; every other source keeps it */
        const char *src=
            "#version 450\n#extension GL_NV_gpu_shader5 : enable\n#extension GL_NV_shader_buffer_load : enable\n"
            "#define MAP (2)\n"
            "layout(std140, binding = 3) uniform M { uint64_t handles[4]; uint64_t single; uvec2 packed_handle; };\n"
            "layout(std140, binding = 4) uniform N { uint64_t h; } inst;\n"
            "uniform uint64_t loose;\n"
            "struct S { uint64_t h; };\n"
            "layout(std140, binding = 5) uniform P { S* list; uint64_t shadowed; };\n"
            "flat in int which;\n"
            "layout(location = 0) out vec4 result;\n"
            "vec4 f(uint64_t param){ return texture(sampler2D(param), vec2(0.1)); }\n"
            "void main(){ uint64_t local = handles[0]; uint64_t shadowed = handles[3];\n"
            " result = texture(sampler2D(handles[MAP]), vec2(0.5)) + texture(sampler2D(single), vec2(0.5)) + texture(sampler2D(inst.h), vec2(0.5))\n"
            "   + texture(sampler2D(loose), vec2(0.5)) + texture(sampler2D(handles[1 + 1]), vec2(0.5))\n"
            "   + texture(sampler2D(handles[which]), vec2(0.2)) + texture(sampler2D(local), vec2(0.3)) + f(single)\n"
            "   + texture(sampler2D(list[which].h), vec2(0.4)) + texture(sampler2D(shadowed), vec2(0.6)); }\n";
        glsl_uniform_handles=1;
        StageModule m;if(compile(ST_FRAGMENT,src,m,"uniform-handle shader compiles")){
            const std::string &v=m.vulkan_source;
            check(has(v,"fgo_tex_2D[fgo_hidx(handles[ (2)])]")||has(v,"fgo_tex_2D[fgo_hidx(handles[(2)])]"),"uniform block member with a constant index: no nonuniformEXT");
            check(has(v,"fgo_tex_2D[fgo_hidx(single)]"),"uniform block member: no nonuniformEXT");
            check(has(v,"fgo_tex_2D[fgo_hidx(inst.h)]"),"member of a uniform block instance: no nonuniformEXT");
            check(has(v,"fgo_tex_2D[fgo_hidx(loose)]"),"default-block uniform: no nonuniformEXT");
            check(has(v,"fgo_tex_2D[fgo_hidx(handles[1 + 1])]"),"constant index expression: no nonuniformEXT");
            check(has(v,"nonuniformEXT(fgo_hidx(handles[which]))"),"index from a varying keeps nonuniformEXT");
            check(has(v,"nonuniformEXT(fgo_hidx(local))"),"local variable keeps nonuniformEXT");
            check(has(v,"nonuniformEXT(fgo_hidx(param))"),"function parameter keeps nonuniformEXT");
            check(has(v,"nonuniformEXT(fgo_hidx(shadowed))"),"uniform name shadowed by a local keeps nonuniformEXT");
            check(v.find("nonuniformEXT(fgo_hidx(fgo_ref")!=std::string::npos,"handle loaded through a pointer keeps nonuniformEXT");}
        glsl_uniform_handles=0;
        StageModule off;if(compile(ST_FRAGMENT,src,off,"uniform-handle shader compiles with the switch off"))
            check(off.vulkan_source.find("[fgo_hidx(")==std::string::npos,"switch off: every handle keeps nonuniformEXT");
    }
    {   /* bindless handles, units, default uniforms with explicit and implicit locations, "#if VULKAN" read as GL */
        const char *src=
            "#version 450\n#extension GL_NV_gpu_shader5 : enable\n"
            "layout(std140, binding = 3) uniform M { uint64_t handles[4]; };\n"
            "layout(binding = 5) uniform sampler2D unit5;\n"
            "layout(location = 2) uniform vec4 g_consts[3];\n"
            "uniform float g_scale;\n"
            "#define UniformIndex_Blur (5)\nlayout(location = UniformIndex_Blur) uniform vec4 g_blur;\n"
            "#if VULKAN\nlayout(push_constant) uniform P { vec4 vk_only; };\n#endif\n"
            "layout(location = 0) out vec4 result;\n"
            "void main(){ result = texture(sampler2D(handles[1]), vec2(0.5)) * texture(unit5, vec2(0.25)) * g_consts[1] * g_scale * g_blur.x"
            "\n#if VULKAN\n * vk_only\n#endif\n; }\n";
        glsl_uniform_handles=0;
        StageModule m;if(compile(ST_FRAGMENT,src,m,"bindless shader compiles")){
            check(m.uses_bindless&&has(m.vulkan_source,"fgo_tex_2D[nonuniformEXT(fgo_hidx(handles[1]))]"),"handle constructor becomes a bindless index");
            check(!has(m.vulkan_source,"vk_only"),"the image's own VULKAN branch is not compiled");
            bool bindless=false,unit=false,ubo=false,def=false;
            for(auto &d:m.descriptors){
                if(d.kind==DK_BINDLESS&&d.set==SET_BINDLESS&&d.binding==0)bindless=true;
                if(d.kind==DK_SAMPLED&&d.set==SET_UNITS&&d.binding==5)unit=true;
                if(d.kind==DK_UBO&&d.set==SET_UBO&&d.binding==3)ubo=true;
                if(d.kind==DK_UBO&&d.set==SET_UBO&&d.binding==DEFAULT_BLOCK_BINDING+ST_FRAGMENT)def=true;}
            check(bindless&&unit&&ubo&&def,"descriptor sets and bindings");
            const UniformInfo *c=nullptr,*s=nullptr;for(auto &u:m.uniforms){if(u.name=="g_consts")c=&u;if(u.name=="g_scale")s=&u;}
            check(c&&c->explicit_location==2&&c->array==3&&c->array_stride==16&&c->components==4,"explicit location and array layout reflected");
            check(s&&s->explicit_location<0&&s->components==1&&s->base==BT_FLOAT,"implicit uniform reflected");
            const UniformInfo *bl=nullptr;for(auto &u:m.uniforms)if(u.name=="g_blur")bl=&u;
            check(bl&&bl->explicit_location==5,"explicit location written through a macro (a parenthesised number)");
        }
    }
    {   /* NVIDIA leniencies: C casts, keyword identifiers, const/precision differences, nested structs, duplicate #else */
        const char *src=
            "#version 450\n"
            "float f(float a);\n"
            "float f(const highp float a){ return a * 2.0; }\n"
            "layout(std140, binding = 0) uniform B { struct { vec4 x; } items[2]; };\n"
            "uniform Unq { uint64_t h[4]; float g[3]; };\n"
            "in VertexData { flat uint sampler; } frg;\n"
            "layout(location = 0) out vec4 result;\n"
            "void main(){ int i = (int) items[1].x.y;\n"
            "#if 0\n result = vec4(0.0);\n#elif 1\n result = vec4(f(float(i)), float(frg.sampler), float(h[1]) + g[2], 1.0);\n#else\n result = vec4(1.0);\n#else\n result = vec4(2.0);\n#endif\n}\n";
        StageModule m;if(compile(ST_FRAGMENT,src,m,"lenient shader compiles")){
            check(has(m.vulkan_source,"int(  items[1].x.y)")||has(m.vulkan_source,"int( items[1].x.y)"),"C cast becomes a constructor");
            check(has(m.vulkan_source,"fgo_kw_sampler"),"Vulkan keyword identifier renamed");
            check(has(m.vulkan_source,"struct fgo_nested_0"),"nested struct hoisted");
            check(has(m.vulkan_source,"layout(std430) uniform"),"an unqualified block gets the measured std430 layout");
        }
        const char *bad="#version 450\nlayout(location=0) out vec4 r;\nvoid main(){\n#if 0\n r=vec4(0.0);\n#else\n r=vec4(1.0);\n#else\n r=vec4(2.0);\n#endif\n}\n";
        StageModule b;check(!glsl_compile(ST_FRAGMENT,bad,b),"two #else groups without a taken branch fail, as on the OpenGL compiler");
    }
    {   /* built-ins: gl_VertexID, gl_InstanceID, gl_DrawIDARB, guarded clip distance */
        const char *src=
            "#version 450\n#extension GL_ARB_shader_draw_parameters : enable\n"
            "out VertexData { vec4 color; vec2 uv; } vtx;\n"
            "void main(){ gl_Position = vec4(float(gl_VertexID), float(gl_InstanceID), float(gl_DrawIDARB), 1.0);\n"
            " gl_ClipDistance[0] = gl_Position.x - 1.0; vtx.color = vec4(1.0); vtx.uv = vec2(0.0); }\n";
        StageModule v;if(compile(ST_VERTEX,src,v,"built-in shader compiles")){
            check(has(v.vulkan_source,"gl_VertexIndex")&&has(v.vulkan_source,"(gl_InstanceIndex - gl_BaseInstanceARB)"),"vertex and instance ids");
            check(v.uses_draw_id&&has(v.vulkan_source,"fgo_pc.draw_id"),"draw id from the push constant");
            check(v.writes_clip_distance&&has(v.vulkan_source,"fgo_clip_mask & (1u << uint(0))"),"clip distance guarded by the plane mask");
        }
        /* link: the consumer declares its varyings in another order; GL matches by name */
        const char *fs=
            "#version 450\nin vec4 lonely;\nin VertexData { vec4 color; vec2 uv; } frg;\nlayout(location = 0) out vec4 r;\nvoid main(){ r = frg.color + lonely; }\n";
        StageModule f;if(compile(ST_FRAGMENT,fs,f,"consumer compiles")){
            std::vector<StageModule*> chain={&v,&f};std::string log;check(glsl_link(chain,log),"link");
            uint32_t produced=99,consumed=98;for(auto &o:v.outputs)if(o.name=="VertexData")produced=o.location;for(auto &i:f.inputs)if(i.name=="VertexData")consumed=i.location;
            check(produced==consumed,"block matched by name across stages");
            uint32_t lonely=0;for(auto &i:f.inputs)if(i.name=="lonely")lonely=i.location;
            check(lonely!=consumed,"unmatched input placed apart");
        }
    }
    {   /* float atomic add through a pointer: native capability, or a compare-and-swap loop for devices without it */
        const char *src=
            "#version 450\n#extension GL_NV_shader_buffer_load : enable\n#extension GL_NV_gpu_shader5 : enable\n#extension GL_NV_shader_atomic_float : enable\n"
            "uniform uvec2 addr;\nlayout(location = 0) out vec4 r;\n"
            "void main(){ float* p = (float*)packPtr(addr); float before = atomicAdd(p + 1, 2.5); r = vec4(before); }\n";
        glsl_emulate_float_atomics=false;
        StageModule nat;if(compile(ST_FRAGMENT,src,nat,"float atomic add compiles")){
            check_atomic_path(nat,false,"native float pointer add emits OpAtomicFAddEXT, no CAS");
            check(!has(nat.vulkan_source,"fgo_atomic_add_f32"),"native source has no CAS helper");}
        glsl_emulate_float_atomics=true;
        StageModule emu;if(compile(ST_FRAGMENT,src,emu,"emulated float atomic add compiles")){
            check_atomic_path(emu,true,"buffer float atomics absent: pointer add emits CAS and no OpAtomicFAddEXT");
            check(has(emu.vulkan_source,"fgo_atomic_add_f32")&&has(emu.vulkan_source,"atomicCompSwap"),"emulated source contains the CAS helper");}
        /* An ordinary storage-block lvalue is not the NV pointer form above. A missing lowering must reject
           explicitly; a successful module must never silently require unsupported native float atomics. */
        const char *ssbo="#version 450\n#extension GL_NV_shader_atomic_float : enable\n"
            "layout(local_size_x=1) in;\nlayout(std430,binding=0) buffer B { float sum; float previous; } b;\n"
            "void main(){ b.previous=atomicAdd(b.sum,2.5); }\n";
        StageModule storage;const bool storage_ok=glsl_compile(ST_COMPUTE,ssbo,storage);
        if(storage_ok)check_atomic_path(storage,true,"emulated SSBO float add must emit CAS, never native float add");
        else check(has(storage.log,"float32 atomic add is not lowered for buffer CAS emulation"),
            "unsupported emulated SSBO float add fails at the capability guard");

        /* Validation normally bypasses the cache. Isolate this sequence, then prove both capability modes
           survive warm loads: checking translated source alone would miss a wrong cached SPIR-V module. */
        namespace fs=std::filesystem;std::error_code error;
        const fs::path base=fs::current_path(error);
        check(!error,"cache fixture obtains its working directory");
        const fs::path scratch=base/("vk-glsl-contract-cache-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        const bool owned=!error&&fs::create_directory(scratch,error);
        check(owned&&!error,"unique owned cache fixture directory created");
        if(owned&&!error){
            glsl_set_cache_dir((scratch/"spirv").string());glsl_validation=false;
            uint64_t hits_before=0,misses_before=0,hits_after=0,misses_after=0;
            glsl_cache_stats(&hits_before,&misses_before);
            const bool modes[]={false,true,true,false};
            for(unsigned i=0;i<4;++i){
                glsl_emulate_float_atomics=modes[i];StageModule cached;
                if(compile(ST_FRAGMENT,src,cached,"capability-partitioned cache shader compiles"))
                    check_atomic_path(cached,modes[i],"cache preserves native/CAS opcodes for the selected capability mode");
            }
            glsl_cache_stats(&hits_after,&misses_after);
            check(hits_after-hits_before==2&&misses_after-misses_before==2,"native and emulated caches each miss once and hit once");
            glsl_set_cache_dir("");glsl_validation=true;
            // Only remove the newly created, explicitly named child of this fixture's working directory.
            check(scratch.parent_path()==base,"cache cleanup stays in the fixture directory");
            if(scratch.parent_path()==base){fs::remove_all(scratch,error);check(!error,"owned cache fixture removed");}
        }
        glsl_emulate_float_atomics=false;
    }
    {   /* a 64-bit bindless handle passed between stages (the game's foliage shadow pass, program 663 on the Odin 3) travels
           as uvec2: written with unpackUint2x32, read with packUint2x32; the stages still link */
        const char *vs=
            "#version 430\n#extension GL_NV_gpu_shader5 : enable\n"
            "layout(std140, binding = 0) uniform PerDraw{ uint64_t m_opacity_map; vec4 m_t; };\n"
            "layout(location = 0) in vec4 a_position;\n"
            "out VertexData{ vec3 texcoord; flat uint64_t sampler; }result;\n"
            "flat out uint64_t g_handle;\n"
            "void main(){ gl_Position = a_position; result.texcoord = m_t.xyz; result.sampler = m_opacity_map; g_handle = m_opacity_map + uint64_t(1); }\n";
        const char *fs=
            "#version 430\n#extension GL_NV_gpu_shader5 : enable\n"
            "in VertexData{ vec3 texcoord; flat uint64_t sampler; }frg;\n"
            "flat in uint64_t g_handle;\n"
            "layout(location = 0) out vec4 result;\n"
            "void main(){ float o = texture(sampler2D(frg.sampler), frg.texcoord.xy).r; if(o < frg.texcoord.z) discard;\n"
            " result = vec4(float(g_handle & uint64_t(1))); }\n";
        StageModule v,f;
        if(compile(ST_VERTEX,vs,v,"64-bit varying vertex shader compiles")&&compile(ST_FRAGMENT,fs,f,"64-bit varying fragment shader compiles")){
            check(has(v.vulkan_source,"uvec2 fgo_kw_sampler")&&has(v.vulkan_source,"result.fgo_kw_sampler = unpackUint2x32(uint64_t( m_opacity_map))"),"block member written as uvec2");
            check(has(v.vulkan_source,"uvec2 g_handle")&&has(v.vulkan_source,"g_handle = unpackUint2x32(uint64_t( m_opacity_map + uint64_t(1)))"),"global output written as uvec2");
            check(has(f.vulkan_source,"uint64_t(packUint2x32(frg.fgo_kw_sampler))")&&has(f.vulkan_source,"uint64_t(packUint2x32(g_handle))"),"inputs read back as 64-bit values");
            check(!has(v.vulkan_source,"flat uint64_t")&&!has(f.vulkan_source,"flat uint64_t")&&!has(f.vulkan_source,"in uint64_t"),"no 64-bit interface variable remains");
            if(failures)printf("--- vertex\n%s\n--- fragment\n%s\n",v.vulkan_source.c_str(),f.vulkan_source.c_str());
            std::vector<StageModule*> chain={&v,&f};std::string log;check(glsl_link(chain,log),"64-bit varying stages link");
        }
    }
    {   /* FGO_SHADER_OPT stage-interface rewrites (vk_glsl_opt.inc) on an owned pair with the lit stage shaders' structure */
        const char *vs=
            "#version 450\n#define SHADOW_MAP_COUNT (3)\n"
            "layout(location = 0) uniform vec4 g_transforms[6 + 4];\n"
            "layout(std140, binding = 3) uniform PerMaterial{ vec4 g_tangent_transforms[4]; };\n"
            "layout(std140, binding = 2) uniform PerShadow{ vec4 g_shadow_fetches[3 * SHADOW_MAP_COUNT]; };\n"
            "layout(std140, binding = 4) uniform PerBatch{ ivec4 g_texcoord_indices[2]; };\n"
            "layout(location = 0) in vec4 a_position;\nlayout(location = 1) in vec3 a_normal;\nlayout(location = 2) in vec4 a_tangent;\n"
            "layout(location = 3) in vec2 a_texcoords[4];\n"
            "out VertexData{ vec4 position; vec4 uv; vec3 tangents[4]; vec3 binormals[4]; vec3 normal; vec4 shadow_texcoords[SHADOW_MAP_COUNT]; float view_distance; float fog; }result;\n"
            "void main(){\n vec3 w;\n w.x = dot(g_transforms[0], a_position);\n w.y = dot(g_transforms[1], a_position);\n w.z = dot(g_transforms[2], a_position);\n"
            " result.position.xyz = w;\n vec4 p = vec4(w, 1.f);\n"
            " gl_Position.x = dot(g_transforms[6 + 0], a_position);\n gl_Position.y = dot(g_transforms[6 + 1], a_position);\n"
            " gl_Position.z = dot(g_transforms[6 + 2], a_position);\n gl_Position.w = dot(g_transforms[6 + 3], a_position);\n"
            " result.uv = vec4(a_texcoords[g_texcoord_indices[0].x], a_texcoords[0]);\n"
            " result.normal = normalize(a_normal);\n vec3 tangent = normalize(a_tangent.xyz);\n vec3 binormal = normalize(cross(result.normal, tangent) * a_tangent.w);\n"
            " vec3 tangents[4];\n vec3 binormals[4];\n"
            " for(int i = 0; i < 4; ++ i){\n  vec4 t = g_tangent_transforms[i];\n  tangents[i] = t.x * tangent + t.y * binormal;\n  binormals[i] = t.z * tangent + t.w * binormal;\n }\n"
            " result.tangents[0] = tangents[0];\n result.tangents[1] = tangents[1];\n result.tangents[2] = tangents[2];\n result.tangents[3] = tangents[3];\n"
            " result.binormals[0] = binormals[0];\n result.binormals[1] = binormals[1];\n result.binormals[2] = binormals[2];\n result.binormals[3] = binormals[3];\n"
            " for(int i = 0; i < SHADOW_MAP_COUNT; ++ i){\n  result.shadow_texcoords[i].x = dot(g_shadow_fetches[i * 3 + 0], p);\n"
            "  result.shadow_texcoords[i].y = dot(g_shadow_fetches[i * 3 + 1], p);\n  result.shadow_texcoords[i].z = dot(g_shadow_fetches[i * 3 + 2], p);\n"
            "  result.shadow_texcoords[i].w = 1.f;\n }\n result.view_distance = gl_Position.w;\n result.fog = 0.5f;\n result.position.w = gl_Position.w;\n}\n";
        const char *fs=
            "#version 450\n#define SHADOW_MAP_COUNT (3)\n"
            "layout(std140, binding = 1) uniform PerCamera{ vec4 g_projection_view[4]; };\n"
            "layout(std140, binding = 2) uniform PerShadow{ vec4 g_shadow_fetches[3 * SHADOW_MAP_COUNT]; };\n"
            "layout(std140, binding = 3) uniform PerMaterial{ vec4 g_tangent_transforms[4]; };\n"
            "layout(binding = 0) uniform sampler2D g_map;\n"
            "in VertexData{ vec4 position; vec4 uv; vec3 tangents[4]; vec3 binormals[4]; vec3 normal; vec4 shadow_texcoords[SHADOW_MAP_COUNT]; float view_distance; float fog; }frg;\n"
            "layout(location = 0) out vec4 result;\n"
            "vec3 normal_from(in const int idx, in const vec2 uv){ vec3 nm; nm.xy = texture(g_map, uv).rg; nm.z = 1.f; vec3 n;\n"
            " n = frg.normal * nm.z;\n n += frg.tangents[idx] * nm.x;\n n += frg.binormals[idx] * nm.y;\n return n; }\n"
            "float pick(const float vd, const vec4 s0, const vec4 s1, const vec4 s2){ return vd < 10.f ? s0.z : vd < 20.f ? s1.z : s2.z; }\n"
            "void main(){ vec3 n = normal_from(0, frg.uv.xy) + normal_from(3, frg.uv.zw) + frg.tangents[1] + frg.binormals[2];\n"
            " result = vec4(n, pick(frg.view_distance, frg.shadow_texcoords[0], frg.shadow_texcoords[1], frg.shadow_texcoords[2]) + frg.fog + frg.position.y); }\n";
        auto opt=[&](Stage st,const char *src,StageModule &m,uint32_t allowed,const char *what){
            bool ok=glsl_compile_opt(st,src,m,allowed);if(!ok)printf("compile log (%s):\n%s\n%s\n",what,m.log.c_str(),m.vulkan_source.c_str());check(ok,what);return ok;};
        const uint32_t ALL=SHADER_OPT_TANGENT_FRAME|SHADER_OPT_SHADOW_POSITION|SHADER_OPT_ATTR_SELECT;
        StageModule v0,f0,v,f,vv,fv;
        if(opt(ST_VERTEX,vs,v0,0,"lit pair: vertex stage without rewrites")&&opt(ST_FRAGMENT,fs,f0,0,"lit pair: fragment stage without rewrites")){
            check(v0.shader_opt==0&&f0.shader_opt==0,"no rewrite unless allowed");
            check(has(v0.vulkan_source,"result.tangents[0] = tangents[0]")&&has(f0.vulkan_source,"frg.shadow_texcoords[0]"),"the default translation keeps the original interface");}
        if(opt(ST_VERTEX,vs,v,ALL,"lit pair: vertex stage with all rewrites compiles")&&opt(ST_FRAGMENT,fs,f,ALL,"lit pair: fragment stage with all rewrites compiles")){
            check(v.shader_opt==ALL,"vertex stage took tangent-frame, shadow-from-position and attr-select");
            check(f.shader_opt==(SHADER_OPT_TANGENT_FRAME|SHADER_OPT_SHADOW_POSITION),"fragment stage took tangent-frame and shadow-from-position");
            check(has(v.vulkan_source,"result.fgo_tangent = tangent; result.fgo_binormal = binormal;")&&!has(v.vulkan_source,"result.tangents[")&&!has(v.vulkan_source,"result.binormals["),
                  "vertex stage writes the tangent frame once");
            check(!has(v.vulkan_source,"shadow_texcoords")&&!has(v.vulkan_source,"view_distance"),"vertex stage no longer writes shadow coordinates or the view distance");
            check(has(v.vulkan_source,"fgo_attr_a_texcoords(int(g_texcoord_indices[0].x))")&&has(v.vulkan_source,"a_texcoords[0])"),"dynamic attribute index becomes a select, constant index kept");
            check(has(f.vulkan_source,"n += frg.fgo_tangent * (g_tangent_transforms[idx].x * nm.x + g_tangent_transforms[idx].z * nm.y)")&&
                  has(f.vulkan_source,"n += frg.fgo_binormal * (g_tangent_transforms[idx].y * nm.x + g_tangent_transforms[idx].w * nm.y)"),"normal-map pair regrouped");
            check(has(f.vulkan_source,"(g_tangent_transforms[1].x * frg.fgo_tangent + g_tangent_transforms[1].y * frg.fgo_binormal)")&&
                  has(f.vulkan_source,"(g_tangent_transforms[2].z * frg.fgo_tangent + g_tangent_transforms[2].w * frg.fgo_binormal)"),"other tangent uses formed from the frame");
            check(has(f.vulkan_source,"dot(g_projection_view[3], vec4(frg.position.xyz, 1.f))")&&has(f.vulkan_source,"dot(g_shadow_fetches[(2) * 3 + 1], vec4(frg.position.xyz, 1.f))")&&
                  !has(f.vulkan_source,"frg.shadow_texcoords")&&!has(f.vulkan_source,"frg.view_distance"),"shadow coordinates and view distance formed from the world position");
            std::vector<StageModule*> chain={&v,&f};std::string log;check(glsl_link(chain,log),"rewritten lit pair links");
            check((v.shader_opt&SHADER_OPT_INTERFACE)==(f.shader_opt&SHADER_OPT_INTERFACE),"both stages report the same interface rewrites (program_link's rule)");
            check((v0.shader_opt&SHADER_OPT_INTERFACE)!=(f.shader_opt&SHADER_OPT_INTERFACE),"an unrewritten vertex stage differs from a rewritten fragment stage (program_link falls back)");
            }
        /* a use outside the recognised form leaves the stage as it was */
        std::string vs_other=vs;vs_other.replace(vs_other.find(" result.fog = 0.5f;"),19," result.fog = result.tangents[0].x;");
        StageModule vo;if(opt(ST_VERTEX,vs_other.c_str(),vo,ALL,"lit pair: vertex stage with an extra tangent use compiles"))
            check(!(vo.shader_opt&SHADER_OPT_TANGENT_FRAME)&&has(vo.vulkan_source,"result.tangents[0] = tangents[0]"),"an extra use of the output keeps the tangent arrays");
        {   /* texcoord-in-fragment: the ten per-batch maps of the four raw coordinate sets */
            std::string tvs="#version 450\n"
                "layout(std140, binding = 4) uniform PerBatch{ ivec4 g_texcoord_indices[2]; vec4 g_texcoord_transforms[10 * 2]; };\n"
                "layout(location = 0) in vec4 a_position;\nlayout(location = 3) in vec2 a_texcoords[4];\n"
                "out VertexData{ vec4 position; vec4 opacity_texcoord; vec4 texcoords0; vec4 texcoords1; vec4 texcoords2; vec4 texcoords3; float fog; }result;\n"
                "void main(){ gl_Position = a_position; result.position = a_position; vec3 uv;\n uv.z = float(1.f);\n vec4 opacity_texcoord;\n";
            auto dot=[](int k){char b[64];snprintf(b,sizeof b,"dot(vec3(g_texcoord_transforms[%d].xyz), uv)",k);return std::string(b);};
            tvs+=" uv.xy = vec2(a_texcoords[g_texcoord_indices[1].x]);\n opacity_texcoord.x = "+dot(14)+";\n opacity_texcoord.y = "+dot(15)+";\n"
                 " uv.xy = vec2(a_texcoords[g_texcoord_indices[1].y]);\n opacity_texcoord.z = "+dot(16)+";\n opacity_texcoord.w = "+dot(17)+";\n"
                 " result.opacity_texcoord = opacity_texcoord;\n uv.xy = vec2(a_texcoords[0]);\n"
                 " vec4 texcoords0 = vec4("+dot(0)+", "+dot(1)+", "+dot(2)+", "+dot(3)+");\n vec4 texcoords1 = vec4("+dot(4)+", "+dot(5)+", "+dot(6)+", "+dot(7)+");\n"
                 " uv.xy = vec2(a_texcoords[g_texcoord_indices[0].y]);\n vec4 texcoords2;\n texcoords2.x = "+dot(8)+";\n texcoords2.y = "+dot(9)+";\n"
                 " uv.xy = vec2(a_texcoords[g_texcoord_indices[0].z]);\n texcoords2.z = "+dot(10)+";\n texcoords2.w = "+dot(11)+";\n"
                 " uv.xy = vec2(a_texcoords[g_texcoord_indices[0].w]);\n vec4 texcoords3;\n texcoords3.x = "+dot(12)+";\n texcoords3.y = "+dot(13)+";\n"
                 " uv.xy = vec2(a_texcoords[g_texcoord_indices[1].z]);\n texcoords3.z = "+dot(18)+";\n texcoords3.w = "+dot(19)+";\n"
                 " result.texcoords0 = texcoords0;\n result.texcoords1 = texcoords1;\n result.texcoords2 = texcoords2;\n result.texcoords3 = texcoords3;\n result.fog = 0.f; }\n";
            const char *tfs="#version 450\n"
                "layout(std140, binding = 4) uniform PerBatch{ ivec4 g_texcoord_indices[2]; vec4 g_texcoord_transforms[10 * 2]; };\n"
                "layout(binding = 0) uniform sampler2D g_map;\n"
                "in VertexData{ vec4 position; vec4 opacity_texcoord; vec4 texcoords0; vec4 texcoords1; vec4 texcoords2; vec4 texcoords3; float fog; }frg;\n"
                "layout(location = 0) out vec4 result;\n"
                "void main(){ result = texture(g_map, frg.texcoords0.xy) + texture(g_map, frg.opacity_texcoord.zw) + frg.texcoords1 + frg.texcoords2 + frg.texcoords3 + vec4(frg.fog); }\n";
            StageModule tv,tf;
            if(opt(ST_VERTEX,tvs.c_str(),tv,SHADER_OPT_TEXCOORD,"texcoord pair: vertex stage compiles")&&opt(ST_FRAGMENT,tfs,tf,SHADER_OPT_TEXCOORD,"texcoord pair: fragment stage compiles")){
                check(tv.shader_opt==SHADER_OPT_TEXCOORD&&tf.shader_opt==SHADER_OPT_TEXCOORD,"both stages took texcoord-in-fragment");
                check(has(tv.vulkan_source,"result.fgo_uv01 = vec4(a_texcoords[0], a_texcoords[1]); result.fgo_uv23 = vec4(a_texcoords[2], a_texcoords[3]);")&&
                      !has(tv.vulkan_source,"result.texcoords0")&&!has(tv.vulkan_source,"vec4 opacity_texcoord;\n vec4 texcoords0"),"vertex stage passes the raw coordinate sets");
                check(has(tf.vulkan_source,"texture(g_map, fgo_tc0().xy)")&&has(tf.vulkan_source,"fgo_tc_opacity().zw")&&!has(tf.vulkan_source,"frg.texcoords"),"fragment stage applies the maps");
                check(has(tf.vulkan_source,"fgo_uv(g_texcoord_indices[1].y)")&&has(tf.vulkan_source,"fgo_tcx(19, b)"),"fragment maps use the same set indices and transforms");
                std::vector<StageModule*> chain={&tv,&tf};std::string log;check(glsl_link(chain,log),"texcoord pair links");}
            std::string broken=tvs;const std::string needle=dot(19);broken.replace(broken.find(needle),needle.size(),needle+" * 2.f");
            StageModule tb;if(opt(ST_VERTEX,broken.c_str(),tb,SHADER_OPT_TEXCOORD,"texcoord pair: altered vertex stage compiles"))
                check(!(tb.shader_opt&SHADER_OPT_TEXCOORD)&&has(tb.vulkan_source,"result.texcoords3 = texcoords3"),"an altered map keeps the original coordinates");
        }
        if(opt(ST_VERTEX,vs,vv,ALL|SHADER_OPT_VERIFY,"lit pair: verify vertex stage compiles")&&opt(ST_FRAGMENT,fs,fv,ALL|SHADER_OPT_VERIFY,"lit pair: verify fragment stage compiles")){
            check(has(vv.vulkan_source,"result.tangents[0] = tangents[0]")&&has(vv.vulkan_source,"result.fgo_tangent = tangent")&&has(vv.vulkan_source,"result.view_distance = gl_Position.w"),
                  "verify keeps the original outputs and adds the frame");
            check(has(fv.vulkan_source,"result = vec4(fgo_e0, fgo_e1, fgo_e2, -1.f);")&&has(fv.vulkan_source,"frg.tangents[idx] * nm.x"),"verify reports differences and keeps the original shading");
            check((vv.shader_opt&SHADER_OPT_INTERFACE)==(fv.shader_opt&SHADER_OPT_INTERFACE)&&(vv.shader_opt&SHADER_OPT_VERIFY),"verify stages agree");
            std::vector<StageModule*> chain={&vv,&fv};std::string log;check(glsl_link(chain,log),"verify pair links");}
    }
    printf("vk_glsl_contract: %u checks, %u failures\n",checks,failures);
    return failures?1:0;
}
