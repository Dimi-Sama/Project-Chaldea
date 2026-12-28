/* The guest's commands that only change what later ones find: names, textures, samplers, shaders, uniforms, vertex arrays,
 * bindings and the fixed state. src/runtime-rs/src/vulkan/state.rs is the same in Rust; tests/present_compare.cpp compares. */
#include "vk_gl_command.h"
#include <stdio.h>
#include <stdlib.h>
#include <algorithm>
namespace fgovk {
H(glGenTextures){UNUSED;int32_t n=I(0);uint32_t *out=(uint32_t*)P(1);if(n<0||!out)return gl_fail(e,"glGenTextures arguments");
    for(int32_t i=0;i<n;++i){uint32_t id=new_name(e);tex_create(e,id,0);out[i]=id;}return FGO_OK;}
H(glCreateTextures){UNUSED;uint32_t target=U(0);int32_t n=I(1);uint32_t *out=(uint32_t*)P(2);if(n<0||!out)return gl_fail(e,"glCreateTextures arguments");
    for(int32_t i=0;i<n;++i){uint32_t id=new_name(e);tex_create(e,id,target);out[i]=id;}e->stats.textures+=(uint32_t)n;return FGO_OK;}
H(glDeleteTextures){UNUSED;int32_t n=I(0);const uint32_t *ids=(const uint32_t*)P(1);if(!ids)return FGO_OK;
    for(int32_t i=0;i<n;++i)if(tex_delete(e,ids[i]))for(auto &u:e->s.unit_tex)for(auto &x:u)if(x==ids[i])x=0;
    return FGO_OK;}
H(glIsTexture){*r=tex_get(e,U(0))?1:0;(void)a;return FGO_OK;}
H(glTextureSubImage2D){UNUSED;Texture *t=tex_get(e,U(0));if(!t)return gl_fail(e,"upload to an unknown texture");return image_upload(e,t,U(1),I(2),I(3),0,U(4),U(5),1,U(6),U(7),P(8),0,false);}
H(glTextureSubImage3D){UNUSED;Texture *t=tex_get(e,U(0));if(!t)return gl_fail(e,"upload to an unknown texture");return image_upload(e,t,U(1),I(2),I(3),I(4),U(5),U(6),U(7),U(8),U(9),P(10),0,false);}
H(glCompressedTextureSubImage2D){UNUSED;Texture *t=tex_get(e,U(0));if(!t)return gl_fail(e,"upload to an unknown texture");return image_upload(e,t,U(1),I(2),I(3),0,U(4),U(5),1,U(6),0,P(8),(uint64_t)U(7),true);}
H(glCompressedTextureSubImage3D){UNUSED;Texture *t=tex_get(e,U(0));if(!t)return gl_fail(e,"upload to an unknown texture");return image_upload(e,t,U(1),I(2),I(3),I(4),U(5),U(6),U(7),U(8),0,P(10),(uint64_t)U(9),true);}
/* four: the caller gave a list, which a border colour needs */
static void tex_param(GLExec *e,Texture *t,SamplerState *st,uint32_t pname,const float *fv,const int32_t *iv,bool four=false){
    e->tex_epoch++;
    auto fval=[&](){return fv?fv[0]:(float)iv[0];};auto ival=[&](){return iv?(uint32_t)iv[0]:(uint32_t)fv[0];};
    switch(pname){
    case GL_TEXTURE_MIN_FILTER:st->min_filter=ival();break;case GL_TEXTURE_MAG_FILTER:st->mag_filter=ival();break;
    case GL_TEXTURE_WRAP_S:st->wrap_s=ival();break;case GL_TEXTURE_WRAP_T:st->wrap_t=ival();break;case GL_TEXTURE_WRAP_R:st->wrap_r=ival();break;
    case GL_TEXTURE_MIN_LOD:st->min_lod=fval();break;case GL_TEXTURE_MAX_LOD:st->max_lod=fval();break;case GL_TEXTURE_LOD_BIAS:st->lod_bias=fval();break;
    case GL_TEXTURE_MAX_ANISOTROPY:st->max_aniso=fval();break;case GL_TEXTURE_COMPARE_MODE:st->compare_mode=ival();break;case GL_TEXTURE_COMPARE_FUNC:st->compare_func=ival();break;
    case GL_TEXTURE_BORDER_COLOR:if(!four){gl_note(e,"tex-param","texture/sampler parameter 0x%x ignored",pname);break;}for(int k=0;k<4;++k)st->border[k]=fv[k];break;
    case GL_TEXTURE_BASE_LEVEL:if(t){t->base_level=ival();tex_invalidate_view(e,t);}break;
    case GL_TEXTURE_MAX_LEVEL:if(t){t->max_level=ival();tex_invalidate_view(e,t);}break;
    case GL_TEXTURE_SWIZZLE_R:case GL_TEXTURE_SWIZZLE_G:case GL_TEXTURE_SWIZZLE_B:case GL_TEXTURE_SWIZZLE_A:if(t){t->swizzle[pname-GL_TEXTURE_SWIZZLE_R]=ival();tex_invalidate_view(e,t);}break;
    case GL_DEPTH_STENCIL_TEXTURE_MODE:if(t){t->ds_mode=ival();tex_invalidate_view(e,t);}break;
    default:gl_note(e,"tex-param","texture/sampler parameter 0x%x ignored",pname);break;}
}
H(glTextureParameteri){UNUSED;Texture *t=tex_get(e,U(0));if(!t)return gl_fail(e,"parameter of an unknown texture");int32_t v=I(2);tex_param(e,t,&t->params,U(1),nullptr,&v);return FGO_OK;}
H(glTextureParameterf){UNUSED;Texture *t=tex_get(e,U(0));if(!t)return gl_fail(e,"parameter of an unknown texture");float v=F(a,2);tex_param(e,t,&t->params,U(1),&v,nullptr);return FGO_OK;}
H(glTextureParameterfv){UNUSED;Texture *t=tex_get(e,U(0));if(!t||!P(2))return gl_fail(e,"parameter of an unknown texture");tex_param(e,t,&t->params,U(1),(const float*)P(2),nullptr,true);return FGO_OK;}
H(glTextureView){UNUSED;return tex_show(e,U(0),U(1),U(2),U(3),U(4),U(5),U(6),U(7));}
H(glTextureBuffer){UNUSED;Texture *t=tex_get(e,U(0));if(!t||t->allocated)return gl_fail(e,"glTextureBuffer texture");e->tex_epoch++;if(!t->target)t->target=GL_TEXTURE_BUFFER;
    t->internal=U(1);t->buffer=U(2);t->buffer_offset=0;t->buffer_size=0;t->allocated=false;
    tex_drop_texels(e,t);return FGO_OK;}
H(glGetTextureSamplerHandleNV){UNUSED;*r=handle_get(e,U(0),U(1));if(!*r)gl_note(e,"handle","no handle for texture %u sampler %u",U(0),U(1));return FGO_OK;}
H(glGetTextureHandleNV){UNUSED;*r=handle_get(e,U(0),0);return FGO_OK;}
H(glMakeTextureHandleResidentNV){UNUSED;return handle_resident(e,a->i[0],true);}
H(glMakeTextureHandleNonResidentNV){UNUSED;return handle_resident(e,a->i[0],false);}
H(glIsTextureHandleResidentNV){TextureHandle h;*r=a->i[0]&&handle_at(e,a->i[0],&h)&&h.resident;return FGO_OK;}

H(glGenSamplers){UNUSED;int32_t n=I(0);uint32_t *out=(uint32_t*)P(1);if(n<0||!out)return gl_fail(e,"glGenSamplers arguments");
    for(int32_t i=0;i<n;++i){uint32_t id=new_name(e);sampler_create(e,id);out[i]=id;}return FGO_OK;}
H(glDeleteSamplers){UNUSED;int32_t n=I(0);const uint32_t *ids=(const uint32_t*)P(1);if(!ids)return FGO_OK;
    for(int32_t i=0;i<n;++i){if(!sampler_delete(e,ids[i]))continue;for(auto &u:e->s.unit_sampler)if(u==ids[i])u=0;}return FGO_OK;}
H(glIsSampler){*r=sampler_get(e,U(0))?1:0;(void)a;return FGO_OK;}
H(glSamplerParameteri){UNUSED;SamplerState *f=sampler_get(e,U(0));if(!f)return gl_fail(e,"parameter of an unknown sampler");int32_t v=I(2);tex_param(e,nullptr,f,U(1),nullptr,&v);return FGO_OK;}
H(glSamplerParameterf){UNUSED;SamplerState *f=sampler_get(e,U(0));if(!f)return gl_fail(e,"parameter of an unknown sampler");float v=F(a,2);tex_param(e,nullptr,f,U(1),&v,nullptr);return FGO_OK;}
H(glSamplerParameterfv){UNUSED;SamplerState *f=sampler_get(e,U(0));if(!f||!P(2))return gl_fail(e,"parameter of an unknown sampler");tex_param(e,nullptr,f,U(1),(const float*)P(2),nullptr,true);return FGO_OK;}
H(glBindSampler){UNUSED;if(U(0)>=MAX_UNITS)return gl_fail(e,"sampler unit out of range");e->s.unit_sampler[U(0)]=U(1);return FGO_OK;}
H(glBindSamplers){UNUSED;uint32_t first=U(0);int32_t n=I(1);const uint32_t *ids=(const uint32_t*)P(2);
    for(int32_t i=0;i<n&&first+(uint32_t)i<MAX_UNITS;++i)e->s.unit_sampler[first+(uint32_t)i]=ids?ids[i]:0;return FGO_OK;}
H(glActiveTexture){UNUSED;e->s.active_unit=U(0)-GL_TEXTURE0;return FGO_OK;}
H(glBindMultiTextureEXT){UNUSED;uint32_t unit=U(0)-GL_TEXTURE0,target=U(1),name=U(2);if(unit>=MAX_UNITS)return gl_fail(e,"texture unit out of range");
    if(name){Texture *t=tex_get(e,name);if(!t)return gl_fail(e,"binding of an unknown texture");if(!t->target)t->target=target;}
    e->s.unit_tex[unit][target_slot(target)]=name;return FGO_OK;}
H(glBindTextures){UNUSED;uint32_t first=U(0);int32_t n=I(1);const uint32_t *ids=(const uint32_t*)P(2);
    for(int32_t i=0;i<n&&first+(uint32_t)i<MAX_UNITS;++i){auto &u=e->s.unit_tex[first+(uint32_t)i];
        uint32_t id=ids?ids[i]:0;if(!id){u.fill(0);continue;}Texture *t=tex_get(e,id);if(!t||!t->target)return gl_fail(e,"glBindTextures with an unknown texture");u[target_slot(t->target)]=id;}
    return FGO_OK;}
H(glBindImageTexture){UNUSED;uint32_t unit=U(0);if(unit>=e->s.image_units.size())return gl_fail(e,"image unit out of range");
    auto &im=e->s.image_units[unit];im.texture=U(1);im.level=U(2);im.layered=U(3)!=0;im.layer=I(4);im.access=U(5);im.format=U(6);return FGO_OK;}

H(glClearColor){UNUSED;for(int k=0;k<4;++k)e->s.clear_color[k]=F(a,k);return FGO_OK;}
H(glClearDepthf){UNUSED;e->s.clear_depth=F(a,0);return FGO_OK;}
H(glClearStencil){UNUSED;e->s.clear_stencil=I(0);return FGO_OK;}

H(glCreateShader){UNUSED;uint32_t id=new_name(e);shader_create(e,id,U(0));*r=id;return FGO_OK;}
H(glShaderSource){UNUSED;Shader *s=shader_get(e,U(0));if(!s)return gl_fail(e,"source of an unknown shader");
    int32_t n=I(1);const char *const *strs=(const char *const*)P(2);const int32_t *lens=(const int32_t*)P(3);std::string src;
    for(int32_t i=0;i<n;++i){if(!strs||!strs[i])continue;if(lens&&lens[i]>=0)src.append(strs[i],(size_t)lens[i]);else src.append(strs[i]);}
    /* diagnostics (FGO_SHADER_REPLACE_DIR, both executors): <dir>/<type>_<fnv1a>.glsl replaces the image's source of that
       name, so an intermediate term can be written to an attachment and compared between the backends */
    if(const char *dir=getenv("FGO_SHADER_REPLACE_DIR")){uint64_t h=0xcbf29ce484222325ULL;for(unsigned char c:src){h^=c;h*=0x100000001b3ULL;}
        char path[1200];snprintf(path,sizeof path,"%s/%04x_%016llx.glsl",dir,s->type,(unsigned long long)h);
        if(FILE *rf=fopen(path,"rb")){std::string rep;char b[65536];size_t got;while((got=fread(b,1,sizeof b,rf))>0)rep.append(b,got);fclose(rf);
            gl_note(e,"shader-replaced","shader source %s replaced (diagnostics)",path);src=rep;}}
    shader_source(e,s,src);return FGO_OK;}
H(glCompileShader){UNUSED;Shader *s=shader_get(e,U(0));if(!s)return gl_fail(e,"compile of an unknown shader");return shader_compile(e,s);}
H(glGetShaderiv){UNUSED;Shader *s=shader_get(e,U(0));int32_t *out=(int32_t*)P(2);if(!s||!out)return gl_fail(e,"glGetShaderiv");
    switch(U(1)){case GL_COMPILE_STATUS:*out=s->compiled;break;case GL_INFO_LOG_LENGTH:*out=s->log.empty()?0:(int32_t)s->log.size()+1;break;case GL_SHADER_TYPE:*out=(int32_t)s->type;break;
        case GL_DELETE_STATUS:*out=0;break;case GL_SHADER_SOURCE_LENGTH:*out=s->source.empty()?0:(int32_t)s->source.size()+1;break;default:return gl_fail(e,"glGetShaderiv pname");}
    return FGO_OK;}
static void copy_log(const Span<char> &log,int32_t max,int32_t *len,char *out){if(!out||max<=0){if(len)*len=0;return;}int32_t n=std::min((int32_t)log.size(),max-1);if(n)memcpy(out,log.data,(size_t)n);out[n]=0;if(len)*len=n;}
H(glGetShaderInfoLog){UNUSED;Shader *s=shader_get(e,U(0));if(!s)return gl_fail(e,"glGetShaderInfoLog");copy_log(s->log,I(1),(int32_t*)P(2),(char*)P(3));return FGO_OK;}
H(glGetShaderSource){UNUSED;Shader *s=shader_get(e,U(0));if(!s)return gl_fail(e,"glGetShaderSource");copy_log(s->source,I(1),(int32_t*)P(2),(char*)P(3));return FGO_OK;}
H(glDeleteShader){UNUSED;shader_delete(e,U(0));return FGO_OK;} /* programs keep attached shaders alive */
H(glIsShader){*r=shader_get(e,U(0))?1:0;(void)a;return FGO_OK;}
H(glCreateProgram){UNUSED;uint32_t id=new_name(e);program_create(e,id);*r=id;return FGO_OK;}
H(glAttachShader){UNUSED;Program *p=program_get(e,U(0));Shader *s=shader_get(e,U(1));if(!p||!s)return gl_fail(e,"glAttachShader objects");
    return program_attach(e,p,s)?FGO_OK:gl_fail(e,"shader attached twice");}
H(glDetachShader){UNUSED;Program *p=program_get(e,U(0));if(!p)return gl_fail(e,"glDetachShader program");program_detach(e,p,U(1));return FGO_OK;}
H(glValidateProgram){UNUSED;Program *p=program_get(e,U(0));if(!p)return gl_fail(e,"validate of an unknown program");p->validated=p->linked;return FGO_OK;}
H(glGetProgramiv){UNUSED;Program *p=program_get(e,U(0));int32_t *out=(int32_t*)P(2);if(!p||!out)return gl_fail(e,"glGetProgramiv");
    switch(U(1)){case GL_LINK_STATUS:*out=p->linked;break;case GL_VALIDATE_STATUS:*out=p->validated;break;case GL_INFO_LOG_LENGTH:*out=p->log.empty()?0:(int32_t)p->log.size()+1;break;
        case GL_ATTACHED_SHADERS:*out=(int32_t)p->attached.size();break;case GL_ACTIVE_UNIFORMS:*out=(int32_t)p->uniform_count;break;case GL_DELETE_STATUS:*out=0;break;
        default:return gl_fail(e,"glGetProgramiv pname");}
    return FGO_OK;}
H(glGetProgramInfoLog){UNUSED;Program *p=program_get(e,U(0));if(!p)return gl_fail(e,"glGetProgramInfoLog");copy_log(p->log,I(1),(int32_t*)P(2),(char*)P(3));return FGO_OK;}
H(glUseProgram){UNUSED;
    uint32_t id=U(0);
    if(id){
        Program *p=program_get(e,id);
        if(!p)return gl_fail(e,"use of an unknown program");
        e->active_program=p;
        e->active_program_name=id;
    }else{
        e->active_program=nullptr;
        e->active_program_name=0;
    }
    e->s.program=id;return FGO_OK;}
H(glIsProgram){*r=program_get(e,U(0))?1:0;(void)a;return FGO_OK;}
H(glGetUniformLocation){UNUSED;*r=(uint64_t)(int64_t)program_uniform_location(program_get(e,U(0)),(const char*)P(1));return FGO_OK;}
static Program *current_program(GLExec *e){
    if(e->active_program&&e->active_program_name==e->s.program)return e->active_program;
    Program *p=program_get(e,e->s.program);
    e->active_program=p;e->active_program_name=e->s.program;
    return p;
}
#define UNIFORM_V(name,comps,base) H(name){UNUSED;Program *p=current_program(e);if(!p)return gl_fail(e,#name " without a program");if(I(1)<0)return gl_fail(e,#name " count");program_set_uniform(e,p,I(0),U(1),comps,base,P(2));return FGO_OK;}
UNIFORM_V(glUniform1fv,1,BT_FLOAT) UNIFORM_V(glUniform2fv,2,BT_FLOAT) UNIFORM_V(glUniform3fv,3,BT_FLOAT) UNIFORM_V(glUniform4fv,4,BT_FLOAT)
UNIFORM_V(glUniform1iv,1,BT_INT) UNIFORM_V(glUniform2iv,2,BT_INT) UNIFORM_V(glUniform3iv,3,BT_INT) UNIFORM_V(glUniform4iv,4,BT_INT)
UNIFORM_V(glUniform1uiv,1,BT_UINT) UNIFORM_V(glUniform2uiv,2,BT_UINT) UNIFORM_V(glUniform3uiv,3,BT_UINT) UNIFORM_V(glUniform4uiv,4,BT_UINT)
#define UNIFORM_F(name,comps) H(name){UNUSED;Program *p=current_program(e);if(!p)return gl_fail(e,#name " without a program");float v[4];for(int k=0;k<comps;++k)v[k]=F(a,k+1);program_set_uniform(e,p,I(0),1,comps,BT_FLOAT,v);return FGO_OK;}
UNIFORM_F(glUniform1f,1) UNIFORM_F(glUniform2f,2) UNIFORM_F(glUniform3f,3) UNIFORM_F(glUniform4f,4)
#define UNIFORM_I(name,comps,base) H(name){UNUSED;Program *p=current_program(e);if(!p)return gl_fail(e,#name " without a program");int32_t v[4];for(int k=0;k<comps;++k)v[k]=I(k+1);program_set_uniform(e,p,I(0),1,comps,base,v);return FGO_OK;}
UNIFORM_I(glUniform1i,1,BT_INT) UNIFORM_I(glUniform2i,2,BT_INT) UNIFORM_I(glUniform3i,3,BT_INT) UNIFORM_I(glUniform4i,4,BT_INT)
UNIFORM_I(glUniform1ui,1,BT_UINT) UNIFORM_I(glUniform2ui,2,BT_UINT) UNIFORM_I(glUniform3ui,3,BT_UINT) UNIFORM_I(glUniform4ui,4,BT_UINT)

static bool vao0(GLExec *e,uint32_t vao){if(vao){gl_note(e,"vao","vertex array object %u (the image uses object 0)",vao);return false;}return true;}
H(glBindVertexArray){UNUSED;if(U(0))return gl_fail(e,"glBindVertexArray of a non-zero object (no vertex array objects are created)");e->s.vao=0;return FGO_OK;}
H(glVertexArrayAttribFormat){UNUSED;if(!vao0(e,U(0)))return FGO_UNAVAILABLE;uint32_t i=U(1);if(i>=16)return gl_fail(e,"attribute index");auto &at=e->s.attrib[i];
    at.size=U(2);at.type=U(3);at.normalized=U(4)!=0;at.relative=U(5);at.integer=false;at.longs=false;return FGO_OK;}
H(glVertexAttribFormat){UNUSED;uint32_t i=U(0);if(i>=16)return gl_fail(e,"attribute index");auto &at=e->s.attrib[i];at.size=U(1);at.type=U(2);at.normalized=U(3)!=0;at.relative=U(4);at.integer=false;return FGO_OK;}
H(glVertexArrayAttribBinding){UNUSED;if(!vao0(e,U(0)))return FGO_UNAVAILABLE;if(U(1)>=16||U(2)>=15)return gl_fail(e,"attribute binding");e->s.attrib[U(1)].binding=U(2);return FGO_OK;}
H(glVertexAttribBinding){UNUSED;if(U(0)>=16||U(1)>=15)return gl_fail(e,"attribute binding");e->s.attrib[U(0)].binding=U(1);return FGO_OK;}
H(glVertexArrayVertexBuffer){UNUSED;if(!vao0(e,U(0)))return FGO_UNAVAILABLE;uint32_t b=U(1);if(b>=15)return gl_fail(e,"vertex binding index");auto &vb=e->s.binding[b];vb.buffer=U(2);vb.offset=a->i[3];vb.stride=U(4);return FGO_OK;}
H(glBindVertexBuffer){UNUSED;uint32_t b=U(0);if(b>=15)return gl_fail(e,"vertex binding index");auto &vb=e->s.binding[b];vb.buffer=U(1);vb.offset=a->i[2];vb.stride=U(3);return FGO_OK;}
H(glEnableVertexArrayAttrib){UNUSED;if(!vao0(e,U(0)))return FGO_UNAVAILABLE;if(U(1)>=16)return gl_fail(e,"attribute index");e->s.attrib[U(1)].enabled=true;return FGO_OK;}
H(glDisableVertexArrayAttrib){UNUSED;if(!vao0(e,U(0)))return FGO_UNAVAILABLE;if(U(1)>=16)return gl_fail(e,"attribute index");e->s.attrib[U(1)].enabled=false;return FGO_OK;}
H(glVertexAttribPointer){UNUSED;uint32_t i=U(0);if(i>=15)return gl_fail(e,"attribute index");auto &at=e->s.attrib[i];at.size=U(1);at.type=U(2);at.normalized=U(3)!=0;at.integer=false;at.relative=0;at.binding=i;
    auto &vb=e->s.binding[i];vb.buffer=e->s.array_buffer;vb.offset=a->i[5];vb.stride=U(4)?U(4):(uint32_t)(at.size*(at.type==GL_FLOAT||at.type==GL_INT||at.type==GL_UNSIGNED_INT?4:at.type==GL_SHORT||at.type==GL_UNSIGNED_SHORT||at.type==GL_HALF_FLOAT?2:1));
    if(!vb.buffer)return gl_fail(e,"client-memory vertex arrays are not used by the image");return FGO_OK;}
H(glVertexAttribIPointer){UNUSED;uint32_t i=U(0);if(i>=15)return gl_fail(e,"attribute index");auto &at=e->s.attrib[i];at.size=U(1);at.type=U(2);at.normalized=false;at.integer=true;at.relative=0;at.binding=i;
    auto &vb=e->s.binding[i];vb.buffer=e->s.array_buffer;vb.offset=a->i[4];vb.stride=U(3);if(!vb.buffer)return gl_fail(e,"client-memory vertex arrays are not used by the image");return FGO_OK;}
H(glVertexAttribFormatNV){UNUSED;uint32_t i=U(0);if(i>=15)return gl_fail(e,"attribute index");auto &at=e->s.attrib[i];at.size=U(1);at.type=U(2);at.normalized=U(3)!=0;at.integer=false;at.relative=0;at.binding=i;
    e->s.binding[i].stride=U(4);return FGO_OK;}
static void client_state(GLExec *e,uint32_t cap,bool on){
    switch(cap){case GL_VERTEX_ATTRIB_ARRAY_UNIFIED_NV:e->s.attrib_unified=on;break;case GL_ELEMENT_ARRAY_UNIFIED_NV:e->s.element_unified=on;break;
        case GL_UNIFORM_BUFFER_UNIFIED_NV:e->s.ubo_unified=on;break;case GL_DRAW_INDIRECT_UNIFIED_NV:if(on)gl_note(e,"indirect-unified","DRAW_INDIRECT_UNIFIED_NV");break;
        default:gl_note(e,"client-state","client state 0x%x",cap);break;}
}
H(glEnableVertexArrayEXT){UNUSED;if(!vao0(e,U(0)))return FGO_UNAVAILABLE;client_state(e,U(1),true);return FGO_OK;}
H(glDisableVertexArrayEXT){UNUSED;if(!vao0(e,U(0)))return FGO_UNAVAILABLE;client_state(e,U(1),false);return FGO_OK;}
H(glEnableClientState){UNUSED;client_state(e,U(0),true);return FGO_OK;}
H(glDisableClientState){UNUSED;client_state(e,U(0),false);return FGO_OK;}
H(glBufferAddressRangeNV){UNUSED;uint32_t pname=U(0),index=U(1);uint64_t addr=a->i[2],len=a->i[3];    switch(pname){
    case GL_VERTEX_ATTRIB_ARRAY_ADDRESS_NV:if(index>=15)return gl_fail(e,"vertex address index");e->s.binding[index].address=addr;e->s.binding[index].length=len;break;
    case GL_ELEMENT_ARRAY_ADDRESS_NV:e->s.element_address={addr,len};break;
    case GL_UNIFORM_BUFFER_ADDRESS_NV:if(index>=MAX_UBO_BINDINGS)return gl_fail(e,"uniform address index");e->s.ubo_address[index]={addr,len};break;
    default:gl_note(e,"address-range","address range pname 0x%x",pname);return FGO_UNAVAILABLE;}
    e->stats.ranges_bound+=addr?1:0;e->stats.ranges_cleared+=addr?0:1;return FGO_OK;}
H(glBindBufferRange){UNUSED;uint32_t t=U(0),i=U(1);
    if(t==GL_UNIFORM_BUFFER){if(i>=MAX_UBO_BINDINGS)return gl_fail(e,"uniform binding index");e->s.ubo[i]={U(2),a->i[3],a->i[4]};return FGO_OK;}
    if(t==GL_SHADER_STORAGE_BUFFER){if(i>=16)return gl_fail(e,"storage binding index");e->s.ssbo[i]={U(2),a->i[3],a->i[4]};return FGO_OK;}
    gl_note(e,"bind-range","indexed buffer target 0x%x",t);return FGO_UNAVAILABLE;}
H(glBindBufferBase){UNUSED;uint32_t t=U(0),i=U(1);
    if(t==GL_UNIFORM_BUFFER){if(i>=MAX_UBO_BINDINGS)return gl_fail(e,"uniform binding index");e->s.ubo[i]={U(2),0,0};return FGO_OK;}
    if(t==GL_SHADER_STORAGE_BUFFER){if(i>=16)return gl_fail(e,"storage binding index");e->s.ssbo[i]={U(2),0,0};return FGO_OK;}
    gl_note(e,"bind-base","indexed buffer target 0x%x",t);return FGO_UNAVAILABLE;}
H(glBindBuffer){UNUSED;uint32_t t=U(0),b=U(1);
    switch(t){case GL_ARRAY_BUFFER:e->s.array_buffer=b;break;case GL_ELEMENT_ARRAY_BUFFER:e->s.element_buffer=b;break;case GL_DRAW_INDIRECT_BUFFER:e->s.indirect_buffer=b;break;default:break;}
    return FGO_OK;}

static fgo_status cap(GLExec *e,uint32_t c,bool on,int32_t index){
    State &s=e->s;
    switch(c){
    case GL_BLEND:if(index<0)for(auto &b:s.blend)b.enable=on;else if(index<8)s.blend[index].enable=on;break;
    case GL_DEPTH_TEST:s.depth_test=on;break;case GL_CULL_FACE:s.cull=on;break;case GL_SCISSOR_TEST:s.scissor_test=on;break;case GL_STENCIL_TEST:s.stencil_test=on;break;
    case GL_PRIMITIVE_RESTART_FIXED_INDEX:s.restart_fixed=on;break;case GL_PRIMITIVE_RESTART:s.restart=on;if(on)gl_note(e,"restart","GL_PRIMITIVE_RESTART (index assumed the type's maximum)");break;
    case GL_RASTERIZER_DISCARD:s.discard=on;break;case GL_SAMPLE_ALPHA_TO_COVERAGE:s.alpha_to_coverage=on;break;case GL_DEPTH_CLAMP:s.depth_clamp=on;break;
    case GL_DEPTH_BOUNDS_TEST_EXT:s.depth_bounds_test=on;break;
    case GL_DITHER:case GL_MULTISAMPLE:case GL_TEXTURE_CUBE_MAP_SEAMLESS:case GL_PROGRAM_POINT_SIZE:case GL_DEBUG_OUTPUT:case GL_DEBUG_OUTPUT_SYNCHRONOUS:
        break; /* dither: implementation-defined; single-sampled targets; Vulkan cube sampling is seamless; point size comes from the shader */
    case GL_POLYGON_OFFSET_FILL:if(on){gl_note(e,"polygon-offset","GL_POLYGON_OFFSET_FILL");return FGO_UNAVAILABLE;}break;
    case GL_FRAMEBUFFER_SRGB:if(on){gl_note(e,"fb-srgb","GL_FRAMEBUFFER_SRGB");return FGO_UNAVAILABLE;}break;
    case GL_SAMPLE_SHADING:case GL_LINE_SMOOTH:case GL_POLYGON_SMOOTH:if(on)gl_note(e,"cap","capability 0x%x enabled",c);break;
    default:
        if(c>=GL_CLIP_DISTANCE0&&c<GL_CLIP_DISTANCE0+8){uint32_t bit=1u<<(c-GL_CLIP_DISTANCE0);s.clip_mask=on?(s.clip_mask|bit):(s.clip_mask&~bit);break;}
        gl_note(e,"cap","capability 0x%x",c);return FGO_UNAVAILABLE;}
    return FGO_OK;
}
H(glEnable){UNUSED;return cap(e,U(0),true,-1);}
H(glDisable){UNUSED;return cap(e,U(0),false,-1);}
H(glEnablei){UNUSED;return cap(e,U(0),true,I(1));}
H(glDisablei){UNUSED;return cap(e,U(0),false,I(1));}
H(glViewport){UNUSED;e->s.viewport[0]=I(0);e->s.viewport[1]=I(1);e->s.viewport[2]=I(2);e->s.viewport[3]=I(3);return FGO_OK;}
H(glScissor){UNUSED;e->s.scissor[0]=I(0);e->s.scissor[1]=I(1);e->s.scissor[2]=I(2);e->s.scissor[3]=I(3);return FGO_OK;}
H(glDepthFunc){UNUSED;e->s.depth_func=U(0);return FGO_OK;}
H(glDepthMask){UNUSED;e->s.depth_write=U(0)!=0;return FGO_OK;}
H(glColorMask){UNUSED;uint8_t m=(uint8_t)((U(0)?1:0)|(U(1)?2:0)|(U(2)?4:0)|(U(3)?8:0));for(auto &b:e->s.blend)b.mask=m;return FGO_OK;}
H(glColorMaski){UNUSED;if(U(0)>=8)return gl_fail(e,"glColorMaski index");e->s.blend[U(0)].mask=(uint8_t)((U(1)?1:0)|(U(2)?2:0)|(U(3)?4:0)|(U(4)?8:0));return FGO_OK;}
H(glBlendFuncSeparate){UNUSED;for(auto &b:e->s.blend){b.src_rgb=U(0);b.dst_rgb=U(1);b.src_a=U(2);b.dst_a=U(3);}return FGO_OK;}
H(glBlendEquation){UNUSED;for(auto &b:e->s.blend){b.eq_rgb=U(0);b.eq_a=U(0);}return FGO_OK;}
H(glBlendEquationSeparate){UNUSED;for(auto &b:e->s.blend){b.eq_rgb=U(0);b.eq_a=U(1);}return FGO_OK;}
static void stencil_faces(GLExec *e,uint32_t face,const std::function<void(State::StencilFace&)> &f){if(face==GL_FRONT||face==GL_FRONT_AND_BACK)f(e->s.stencil[0]);if(face==GL_BACK||face==GL_FRONT_AND_BACK)f(e->s.stencil[1]);}
H(glStencilFunc){UNUSED;stencil_faces(e,GL_FRONT_AND_BACK,[&](State::StencilFace &s){s.func=U(0);s.ref=U(1);s.mask=U(2);});return FGO_OK;}
H(glStencilFuncSeparate){UNUSED;stencil_faces(e,U(0),[&](State::StencilFace &s){s.func=U(1);s.ref=U(2);s.mask=U(3);});return FGO_OK;}
H(glStencilOp){UNUSED;stencil_faces(e,GL_FRONT_AND_BACK,[&](State::StencilFace &s){s.fail=U(0);s.zfail=U(1);s.zpass=U(2);});return FGO_OK;}
H(glStencilOpSeparate){UNUSED;stencil_faces(e,U(0),[&](State::StencilFace &s){s.fail=U(1);s.zfail=U(2);s.zpass=U(3);});return FGO_OK;}
H(glStencilMaskSeparate){UNUSED;stencil_faces(e,U(0),[&](State::StencilFace &s){s.write=U(1);});return FGO_OK;}
H(glCullFace){UNUSED;e->s.cull_mode=U(0);return FGO_OK;}
H(glFrontFace){UNUSED;e->s.front_face=U(0);return FGO_OK;}
H(glPolygonMode){UNUSED;if(U(1)!=GL_FILL&&!e->d->f10.fillModeNonSolid){gl_note(e,"polygon-mode","polygon mode 0x%x without fillModeNonSolid",U(1));return FGO_UNAVAILABLE;}e->s.polygon_mode=U(1);return FGO_OK;}
H(glLineWidth){UNUSED;e->s.line_width=F(a,0);return FGO_OK;}
H(glClipControl){UNUSED;e->s.clip_origin=U(0);e->s.clip_depth=U(1);if(U(0)!=GL_LOWER_LEFT){gl_note(e,"clip-origin","GL_UPPER_LEFT clip origin");return FGO_UNAVAILABLE;}return FGO_OK;}
H(glPixelStorei){UNUSED;int32_t v=I(1);switch(U(0)){case GL_UNPACK_ALIGNMENT:e->s.unpack_alignment=v>0?(uint32_t)v:1;break;case GL_UNPACK_ROW_LENGTH:e->s.unpack_row_length=(uint32_t)v;break;
    case GL_UNPACK_SKIP_ROWS:e->s.unpack_skip_rows=(uint32_t)v;break;case GL_UNPACK_SKIP_PIXELS:e->s.unpack_skip_pixels=(uint32_t)v;break;case GL_UNPACK_IMAGE_HEIGHT:e->s.unpack_image_height=(uint32_t)v;break;
    case GL_PACK_ALIGNMENT:e->s.pack_alignment=(uint32_t)v;break;default:gl_note(e,"pixel-store","pixel store 0x%x",U(0));break;}return FGO_OK;}
H(glDepthBoundsEXT){UNUSED;e->s.depth_bounds[0]=(float)Dd(a,0);e->s.depth_bounds[1]=(float)Dd(a,1);return FGO_OK;}
H(glPointParameterf){UNUSED;gl_note(e,"point-param","point parameter 0x%x",U(0));return FGO_OK;}

H(glGetError){UNUSED;*r=e->error;e->error=0;return FGO_OK;}
H(glPushDebugGroup){UNUSED;return FGO_OK;} /* debug annotations; no effect on rendering */
H(glPopDebugGroup){UNUSED;return FGO_OK;}

static const struct { const char *name; Handler h; } STATE_HANDLERS[]={
#define E(n) {#n,h_##n},
    E(glGenTextures)E(glCreateTextures)E(glDeleteTextures)E(glIsTexture)E(glTextureSubImage2D)E(glTextureSubImage3D)E(glCompressedTextureSubImage2D)
    E(glCompressedTextureSubImage3D)E(glTextureParameteri)E(glTextureParameterf)E(glTextureParameterfv)E(glTextureView)E(glTextureBuffer)E(glGetTextureSamplerHandleNV)
    {"glGetTextureSamplerHandleARB",h_glGetTextureSamplerHandleNV},E(glGetTextureHandleNV){"glGetTextureHandleARB",h_glGetTextureHandleNV},
    E(glMakeTextureHandleResidentNV){"glMakeTextureHandleResidentARB",h_glMakeTextureHandleResidentNV},E(glMakeTextureHandleNonResidentNV)
    {"glMakeTextureHandleNonResidentARB",h_glMakeTextureHandleNonResidentNV},E(glIsTextureHandleResidentNV){"glIsTextureHandleResidentARB",h_glIsTextureHandleResidentNV},
    E(glGenSamplers)E(glDeleteSamplers)E(glIsSampler)E(glSamplerParameteri)E(glSamplerParameterf)E(glSamplerParameterfv)E(glBindSampler)E(glBindSamplers)
    E(glActiveTexture)E(glBindMultiTextureEXT)E(glBindTextures)E(glBindImageTexture)E(glCreateShader)E(glShaderSource)E(glCompileShader)E(glGetShaderiv)
    E(glGetShaderInfoLog)E(glGetShaderSource)E(glDeleteShader)E(glIsShader)E(glCreateProgram)E(glAttachShader)E(glDetachShader)E(glValidateProgram)E(glGetProgramiv)
    E(glGetProgramInfoLog)E(glUseProgram)E(glIsProgram)E(glGetUniformLocation)E(glUniform1fv)E(glUniform1iv)E(glUniform1uiv)E(glUniform2fv)E(glUniform2iv)E(glUniform2uiv)
    E(glUniform3fv)E(glUniform3iv)E(glUniform3uiv)E(glUniform4fv)E(glUniform4iv)E(glUniform4uiv)E(glUniform1f)E(glUniform1i)E(glUniform1ui)E(glUniform2f)E(glUniform2i)
    E(glUniform2ui)E(glUniform3f)E(glUniform3i)E(glUniform3ui)E(glUniform4f)E(glUniform4i)E(glUniform4ui)E(glBindVertexArray)E(glVertexArrayAttribFormat)
    E(glVertexAttribFormat)E(glVertexArrayAttribBinding)E(glVertexAttribBinding)E(glVertexArrayVertexBuffer)E(glBindVertexBuffer)E(glEnableVertexArrayAttrib)
    E(glDisableVertexArrayAttrib)E(glVertexAttribPointer)E(glVertexAttribIPointer)E(glVertexAttribFormatNV)E(glEnableVertexArrayEXT)E(glDisableVertexArrayEXT)
    E(glEnableClientState)E(glDisableClientState)E(glBufferAddressRangeNV)E(glBindBufferRange)E(glBindBufferBase)E(glBindBuffer)E(glEnable)E(glDisable)E(glEnablei)
    E(glDisablei)E(glViewport)E(glScissor)E(glDepthFunc)E(glDepthMask)E(glColorMask)E(glColorMaski)E(glBlendFuncSeparate)E(glBlendEquation)E(glBlendEquationSeparate)
    E(glStencilFunc)E(glStencilFuncSeparate)E(glStencilOp)E(glStencilOpSeparate)E(glStencilMaskSeparate)E(glCullFace)E(glFrontFace)E(glPolygonMode)E(glLineWidth)
    E(glClipControl)E(glPixelStorei)E(glDepthBoundsEXT)E(glClearColor)E(glClearDepthf)E(glClearStencil)E(glPointParameterf){"glPointParameteri",h_glPointParameterf},
    {"glPointParameterfv",h_glPointParameterf},{"glPointParameteriv",h_glPointParameterf},E(glGetError)E(glPushDebugGroup)E(glPopDebugGroup)
#undef E
};
Handler state_command(const char *name){for(auto &x:STATE_HANDLERS)if(!strcmp(x.name,name))return x.h;return nullptr;}
void state_open(GLExec *){}
void state_close(GLExec *){}
}
