/* Offline census of the Vulkan GLSL translation over the stages a GL run recorded.
 *
 *   vk_glsl_census <run>/shaders <out-dir> [--keep]
 *
 * Every <stage>_<fnv>.glsl file of the directory is translated and compiled in process. The summary line counts
 * compiled / failed stages; failures are listed with the first error line. With --keep the translated source and the
 * compile log of each failure are written to <out-dir> (private: derived from game shaders, stays in build/). */
#include "../src/render/vulkan/vk_glsl.h"
#include <windows.h>
#include <stdio.h>
#include <map>
#include <string>
#include <vector>
using namespace fgovk;
#include <sstream>
#include <ostream>
/* glslang's SPIRV-Tools disassembler (SPIRV/SpvTools.h, built with ENABLE_OPT in the Windows package) */
namespace glslang { void SpirvToolsDisassemble(std::ostream &, const std::vector<unsigned int> &); }
static bool stage_of(const std::string &file,Stage *s){
    if(!file.compare(0,4,"8b31")){*s=ST_VERTEX;return true;} if(!file.compare(0,4,"8b30")){*s=ST_FRAGMENT;return true;}
    if(!file.compare(0,4,"8dd9")){*s=ST_GEOMETRY;return true;} if(!file.compare(0,4,"8e88")){*s=ST_TESS_CONTROL;return true;}
    if(!file.compare(0,4,"8e87")){*s=ST_TESS_EVAL;return true;} if(!file.compare(0,4,"91b9")){*s=ST_COMPUTE;return true;}
    return false;
}
int main(int argc,char **argv){
    if(argc<3){fprintf(stderr,"usage: vk_glsl_census <shader-dir> <out-dir> [--keep]\n       vk_glsl_census --link <stage.glsl>... (interfaces before / after linking)\n");return 2;}
    if(!strcmp(argv[1],"--dis")){ /* vk_glsl_census --dis <module.spv> <out.spvasm>: SPIRV-Tools disassembly of a module file */
        FILE *in=fopen(argv[2],"rb");if(!in)return 2;std::vector<unsigned int> w;unsigned int x;while(fread(&x,4,1,in)==1)w.push_back(x);fclose(in);
        std::ostringstream ds;glslang::SpirvToolsDisassemble(ds,w);FILE *o=fopen(argv[3],"wb");if(!o)return 2;fputs(ds.str().c_str(),o);fclose(o);return 0;}
    if(!strcmp(argv[1],"--link")){
        std::vector<StageModule> mods(argc-2);std::vector<StageModule*> ptrs;
        for(int a=2;a<argc;++a){std::string path=argv[a];size_t sl=path.find_last_of("\\/");Stage st;if(!stage_of(path.substr(sl==std::string::npos?0:sl+1),&st)){fprintf(stderr,"stage of %s?\n",argv[a]);return 2;}
            FILE *in=fopen(argv[a],"rb");if(!in)return 2;std::string src;char buf[65536];size_t r;while((r=fread(buf,1,sizeof buf,in))>0)src.append(buf,r);fclose(in);
            if(!glsl_compile(st,src,mods[a-2])){fprintf(stderr,"%s: %s\n",argv[a],mods[a-2].log.c_str());return 1;}ptrs.push_back(&mods[a-2]);}
        auto show=[&](const char *when){for(size_t k=0;k<mods.size();++k){printf("%s stage %zu:\n",when,k);
            for(auto &v:mods[k].inputs)printf("   in  %-28s loc %u%s locs %u\n",v.name.c_str(),v.location,v.has_location?"":" (none)",v.locations);
            for(auto &v:mods[k].outputs)printf("   out %-28s loc %u%s locs %u\n",v.name.c_str(),v.location,v.has_location?"":" (none)",v.locations);
            for(auto &u:mods[k].uniforms)printf("   uniform %-24s offset %u array %u explicit %d\n",u.name.c_str(),u.offset,u.array,u.explicit_location);
            for(auto &x:mods[k].explicit_locations)printf("   source location %s = %d\n",x.first.c_str(),x.second);}};
        show("before");std::string log;bool ok=glsl_link(ptrs,log);show(ok?"after":"failed");printf("%s",log.c_str());return ok?0:1;}
    std::string dir=argv[1],out=argv[2];bool keep=false,all=false;
    for(int a=3;a<argc;++a){if(!strcmp(argv[a],"--keep"))keep=true;else if(!strcmp(argv[a],"--all"))keep=all=true;else if(!strcmp(argv[a],"--validate"))glsl_validation=true;else if(!strcmp(argv[a],"--emulate-float-atomics"))glsl_emulate_float_atomics=true;else if(!strcmp(argv[a],"--no-int64"))glsl_lower_int64=true;}
    CreateDirectoryA(out.c_str(),nullptr);
    WIN32_FIND_DATAA fd;HANDLE h=FindFirstFileA((dir+"\\*.glsl").c_str(),&fd);if(h==INVALID_HANDLE_VALUE){fprintf(stderr,"no shaders in %s\n",dir.c_str());return 2;}
    std::vector<std::string> files;do files.push_back(fd.cFileName);while(FindNextFileA(h,&fd));FindClose(h);
    unsigned ok=0,bad=0,ptr=0,bindless=0,drawid=0,clip=0;std::map<std::string,unsigned> reasons;
    LARGE_INTEGER f,t0,t1;QueryPerformanceFrequency(&f);QueryPerformanceCounter(&t0);
    for(auto &name:files){
        Stage st;if(!stage_of(name,&st))continue;
        FILE *in=fopen((dir+"\\"+name).c_str(),"rb");if(!in)continue;std::string src;char buf[65536];size_t r;while((r=fread(buf,1,sizeof buf,in))>0)src.append(buf,r);fclose(in);
        StageModule m;bool good=glsl_compile(st,src,m);
        if(good&&glsl_lower_int64){size_t q=0;while((q=m.log.find("int64-op ",q))!=std::string::npos){unsigned op=0,c=0;sscanf(m.log.c_str()+q+9,"%u x%u",&op,&c);
                printf("I64 %s %u %u\n",name.c_str(),op,c);q+=9;}}
        if(good){++ok;ptr+=m.uses_pointers;bindless+=m.uses_bindless;drawid+=m.uses_draw_id;clip+=m.writes_clip_distance;
            if(all){{FILE *r=fopen((out+"\\"+name+".refl").c_str(),"wb");if(r){
                    fprintf(r,"default_block_size %u\n",m.default_block_size);
                    for(auto &u:m.uniforms)fprintf(r,"uniform %s offset %u base %u comps %u cols %u array %u stride %u mstride %u\n",u.name.c_str(),u.offset,u.base,u.components,u.columns,u.array,u.array_stride,u.matrix_stride);
                    for(auto &d:m.descriptors)fprintf(r,"desc %s set %u binding %u kind %u count %u size %u dim %u base %u\n",d.name.c_str(),d.set,d.binding,d.kind,d.count,d.size,d.dim,d.base);
                    for(auto &v:m.inputs)fprintf(r,"in %s loc %u base %u comps %u locs %u\n",v.name.c_str(),v.location,v.base,v.components,v.locations);
                    for(auto &v:m.outputs)fprintf(r,"out %s loc %u base %u comps %u locs %u\n",v.name.c_str(),v.location,v.base,v.components,v.locations);
                    fclose(r);}}
                {std::ostringstream ds;glslang::SpirvToolsDisassemble(ds,m.spirv);FILE *d=fopen((out+"\\"+name+".spvasm").c_str(),"wb");if(d){fputs(ds.str().c_str(),d);fclose(d);}}
                FILE *o=fopen((out+"\\"+name+".vk.glsl").c_str(),"wb");if(o){fwrite(m.vulkan_source.data(),1,m.vulkan_source.size(),o);fclose(o);}
                o=fopen((out+"\\"+name+".spv").c_str(),"wb");if(o){fwrite(m.spirv.data(),4,m.spirv.size(),o);fclose(o);}
                if(m.shader_opt)printf("shader-opt %s: 0x%x\n",name.c_str(),m.shader_opt);}
            continue;}
        ++bad;
        std::string first;size_t p=m.log.find("ERROR:");first=p==std::string::npos?m.log.substr(0,200):m.log.substr(p,m.log.find('\n',p)-p);
        std::string key=first;size_t q=key.find("ERROR: 0:");if(q!=std::string::npos){size_t c=key.find(':',q+9);if(c!=std::string::npos)key="ERROR:"+key.substr(c+1);}
        if(key.size()>160)key.resize(160);
        reasons[key]++;
        printf("FAIL %s: %s\n",name.c_str(),first.c_str());
        if(keep){FILE *o=fopen((out+"\\"+name+".vk.glsl").c_str(),"wb");if(o){fwrite(m.vulkan_source.data(),1,m.vulkan_source.size(),o);fclose(o);}
            o=fopen((out+"\\"+name+".log").c_str(),"wb");if(o){fwrite(m.log.data(),1,m.log.size(),o);fclose(o);}}
    }
    QueryPerformanceCounter(&t1);
    printf("\nreasons:\n");for(auto &k:reasons)printf("%5u %s\n",k.second,k.first.c_str());
    printf("\nstages %u compiled %u failed %u (pointers %u, bindless %u, draw id %u, clip distance %u) in %.1f s\n",ok+bad,ok,bad,ptr,bindless,drawid,clip,(double)(t1.QuadPart-t0.QuadPart)/f.QuadPart);
    return bad?1:0;
}
