/* GLSL translation for the Vulkan renderer: see vk_glsl.h. */
#include "vk_glsl.h"
#include "vk_spirv_int64.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "fgo_host.h"
#include <glslang/Public/ShaderLang.h>
#include <glslang/Public/ResourceLimits.h>
#include <glslang/SPIRV/GlslangToSpv.h>
/* glslang's SPIRV-Tools validator entry (SPIRV/SpvTools.h, built in with ENABLE_OPT; the header needs the SPIRV-Tools headers,
   which the pinned package does not ship, so only this declaration is repeated) */
#ifdef FGO_SPIRV_TOOLS
namespace glslang { class TIntermediate; void SpirvToolsValidate(const TIntermediate &, std::vector<unsigned int> &, spv::SpvBuildLogger *, bool); }
#endif
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace fgovk {
namespace {

/* ---------------------------------------------------------------- tokens */
struct Tok { enum K { ID, NUM, PUN, PRE } k; std::string t, ws; };
static bool id_start(char c){return isalpha((unsigned char)c)||c=='_';}
static bool id_char(char c){return isalnum((unsigned char)c)||c=='_';}
static std::vector<Tok> tokenize(const std::string &s){
    std::vector<Tok> out;size_t i=0,n=s.size();std::string ws;bool line_start=true;
    static const char *ops3[]={"<<=",">>=",nullptr};
    static const char *ops2[]={"++","--","<<",">>","<=",">=","==","!=","&&","||","^^","+=","-=","*=","/=","%=","&=","|=","^=","->",nullptr};
    while(i<n){
        char c=s[i];
        if(c==' '||c=='\t'||c=='\r'||c=='\n'||c=='\f'||c=='\v'){if(c=='\n')line_start=true;ws+=c;++i;continue;}
        if(c=='/'&&i+1<n&&s[i+1]=='/'){while(i<n&&s[i]!='\n')++i;continue;}
        if(c=='/'&&i+1<n&&s[i+1]=='*'){size_t e=s.find("*/",i+2);if(e==std::string::npos)e=n;else e+=2;ws+=' ';i=e;continue;}
        if(c=='#'&&line_start){size_t e=s.find('\n',i);if(e==std::string::npos)e=n;
            /* line continuations */
            while(e>i&&e<n&&s[e-1]=='\\'){size_t f=s.find('\n',e+1);if(f==std::string::npos){e=n;break;}e=f;}
            out.push_back({Tok::PRE,s.substr(i,e-i),ws});ws.clear();i=e;continue;}
        line_start=false;
        if(id_start(c)){size_t b=i;while(i<n&&id_char(s[i]))++i;out.push_back({Tok::ID,s.substr(b,i-b),ws});ws.clear();continue;}
        if(isdigit((unsigned char)c)||(c=='.'&&i+1<n&&isdigit((unsigned char)s[i+1]))){
            size_t b=i;bool hex=c=='0'&&i+1<n&&(s[i+1]=='x'||s[i+1]=='X');
            while(i<n){char d=s[i];
                if(id_char(d)||d=='.'){++i;continue;}
                if(!hex&&(d=='+'||d=='-')&&(s[i-1]=='e'||s[i-1]=='E')){++i;continue;}
                break;}
            out.push_back({Tok::NUM,s.substr(b,i-b),ws});ws.clear();continue;}
        std::string op;
        for(const char **o=ops3;*o&&op.empty();++o)if(!s.compare(i,3,*o))op=*o;
        for(const char **o=ops2;*o&&op.empty();++o)if(!s.compare(i,2,*o))op=*o;
        if(op.empty())op=std::string(1,c);
        out.push_back({Tok::PUN,op,ws});ws.clear();i+=op.size();
    }
    if(!ws.empty())out.push_back({Tok::PUN,"",ws});
    return out;
}
static std::string join(const std::vector<Tok> &t,size_t b,size_t e){std::string s;for(size_t i=b;i<e;++i){s+=t[i].ws;s+=t[i].t;}return s;}

/* ---------------------------------------------------------------- types and std430 sizes */
static const std::unordered_set<std::string> &builtin_types(){
    static const std::unordered_set<std::string> t={"void","bool","int","uint","float","double","vec2","vec3","vec4","ivec2","ivec3","ivec4",
        "uvec2","uvec3","uvec4","bvec2","bvec3","bvec4","dvec2","dvec3","dvec4","mat2","mat3","mat4","mat2x2","mat2x3","mat2x4","mat3x2","mat3x3",
        "mat3x4","mat4x2","mat4x3","mat4x4","int8_t","uint8_t","int16_t","uint16_t","int32_t","uint32_t","int64_t","uint64_t","float16_t","float32_t",
        "float64_t","i64vec2","i64vec3","i64vec4","u64vec2","u64vec3","u64vec4","f16vec2","f16vec3","f16vec4","i8vec2","i8vec3","i8vec4","u8vec2",
        "u8vec3","u8vec4","i16vec2","i16vec3","i16vec4","u16vec2","u16vec3","u16vec4","i32vec2","i32vec3","i32vec4","u32vec2","u32vec3","u32vec4",
        "f32vec2","f32vec3","f32vec4","f64vec2","f64vec3","f64vec4"};
    return t;
}
struct Layout { uint32_t size=0, align=1; };
struct Translator;
static void fail(const std::string &m){throw std::runtime_error(m);}

/* Constant integer expression of numbers, + - * / % ( ) (array sizes after preprocessing). */
static long long const_eval(const std::vector<Tok> &t,size_t &i,size_t e,int prec=0);
static long long const_primary(const std::vector<Tok> &t,size_t &i,size_t e){
    if(i>=e)fail("array size expression ends early");
    if(t[i].t=="("){++i;long long v=const_eval(t,i,e);if(i>=e||t[i].t!=")")fail("array size: missing )");++i;return v;}
    if(t[i].t=="-"){++i;return -const_primary(t,i,e);}
    if(t[i].t=="+"){++i;return const_primary(t,i,e);}
    if(t[i].k==Tok::NUM){std::string s=t[i].t;while(!s.empty()&&(s.back()=='u'||s.back()=='U'||s.back()=='l'||s.back()=='L'))s.pop_back();++i;return strtoll(s.c_str(),nullptr,0);}
    fail("array size is not a constant: "+t[i].t);return 0;
}
static long long const_eval(const std::vector<Tok> &t,size_t &i,size_t e,int prec){
    long long v=const_primary(t,i,e);
    for(;;){if(i>=e)return v;const std::string &o=t[i].t;int p=o=="+"||o=="-"?1:o=="*"||o=="/"||o=="%"?2:0;if(!p||p<=prec)return v;++i;
        long long r=const_eval(t,i,e,p);
        if(o=="+")v+=r;else if(o=="-")v-=r;else if(o=="*")v*=r;else{if(!r)fail("array size divides by zero");v=o=="/"?v/r:v%r;}}
}

/* ---------------------------------------------------------------- pointer lowering */
struct Value { std::string s; std::string ptr; std::string elem; bool lvalue_ptr_var=false; };
struct Translator {
    std::vector<Tok> t; size_t n=0;
    std::unordered_set<std::string> types;
    std::unordered_map<std::string,std::vector<std::pair<std::string,std::string>>> struct_members; /* name -> (type, array suffix text) list; pointer members typed "T*" */
    std::unordered_map<std::string,std::string> ptr_vars, ptr_members, ptr_funcs; /* name -> pointee type */
    std::set<std::string> pointees; std::map<std::string,Layout> layouts;std::set<std::string> measuring;
    bool any_pointer=false,float_atomic_emulated=false;

    bool is_type(const std::string &s)const{return types.count(s)!=0;}
    const Tok &at(size_t i)const{static const Tok end={Tok::PUN,"",""};return i<n?t[i]:end;}

    Layout scalar_layout(const std::string &ty){
        if(ty=="bool"||ty=="int"||ty=="uint"||ty=="float"||ty=="int32_t"||ty=="uint32_t"||ty=="float32_t")return {4,4};
        if(ty=="double"||ty=="int64_t"||ty=="uint64_t"||ty=="float64_t")return {8,8};
        if(ty=="int16_t"||ty=="uint16_t"||ty=="float16_t")return {2,2};
        if(ty=="int8_t"||ty=="uint8_t")return {1,1};
        return {0,0};
    }
    Layout layout_of(const std::string &ty){
        auto f=layouts.find(ty);if(f!=layouts.end())return f->second;
        Layout l=scalar_layout(ty);if(l.size){layouts[ty]=l;return l;}
        /* vectors */
        static const struct{const char *p;const char *b;}vp[]={{"vec","float"},{"ivec","int"},{"uvec","uint"},{"bvec","bool"},{"dvec","double"},{"i64vec","int64_t"},{"u64vec","uint64_t"},
            {"f16vec","float16_t"},{"i8vec","int8_t"},{"u8vec","uint8_t"},{"i16vec","int16_t"},{"u16vec","uint16_t"},{"i32vec","int"},{"u32vec","uint"},{"f32vec","float"},{"f64vec","double"}};
        for(auto &v:vp){size_t pl=strlen(v.p);if(ty.size()==pl+1&&!ty.compare(0,pl,v.p)&&ty[pl]>='2'&&ty[pl]<='4'){Layout s=scalar_layout(v.b);uint32_t c=(uint32_t)(ty[pl]-'0');
            Layout r{s.size*c,s.size*(c==2?2:4)};layouts[ty]=r;return r;}}
        if(!ty.compare(0,3,"mat")){uint32_t c=0,r=0;if(ty.size()==4){c=r=(uint32_t)(ty[3]-'0');}else if(ty.size()==6&&ty[4]=='x'){c=(uint32_t)(ty[3]-'0');r=(uint32_t)(ty[5]-'0');}
            if(c>=2&&c<=4&&r>=2&&r<=4){Layout col=layout_of(std::string("vec")+(char)('0'+r));uint32_t stride=(col.size+col.align-1)/col.align*col.align;Layout m{stride*c,col.align};layouts[ty]=m;return m;}}
        auto s=struct_members.find(ty);
        if(s==struct_members.end())fail("pointer arithmetic on a type without a known layout: "+ty);
        if(!measuring.insert(ty).second)fail("struct "+ty+" contains itself");
        uint32_t off=0,al=1;
        for(auto &m:s->second){
            Layout ml=m.first.back()=='*'?Layout{8,8}:layout_of(m.first);
            uint32_t count=1;
            if(!m.second.empty()){auto at=tokenize(m.second);size_t i=0,e=at.size();while(i<e&&at[i].t.empty())++i;
                while(i<e&&at[i].t=="["){++i;size_t b=i;int d=0;while(i<e&&!(at[i].t=="]"&&d==0)){if(at[i].t=="[")++d;if(at[i].t=="]")--d;++i;}
                    size_t j=b;long long v=const_eval(at,j,i);if(v<=0)fail("array size not positive in "+ty);count*=(uint32_t)v;++i;}}
            uint32_t stride=(ml.size+ml.align-1)/ml.align*ml.align;
            off=(off+ml.align-1)/ml.align*ml.align;off+=count>1||!m.second.empty()?stride*count:ml.size;if(ml.align>al)al=ml.align;}
        Layout r{(off+al-1)/al*al,al};layouts[ty]=r;measuring.erase(ty);return r;
    }
    uint32_t stride_of(const std::string &ty){if(ty=="void")fail("arithmetic on an untyped pointer (packPtr result)");Layout l=layout_of(ty);return (l.size+l.align-1)/l.align*l.align;}
    std::string ref_name(const std::string &ty){return "fgo_ref_"+ty;}
    std::string ref_decl(const std::string &ty){
        Layout l=layout_of(ty);uint32_t al=l.align<4?4:l.align>16?16:l.align;
        char b[64];snprintf(b,sizeof b,"%u",al);
        return "layout(buffer_reference, std430, buffer_reference_align = "+std::string(b)+") buffer "+ref_name(ty)+" { "+ty+" v; };\n";
    }

    /* prescan: struct definitions (members, for layouts), pointee types */
    void prescan(){
        for(size_t i=0;i+2<n;++i){
            if(t[i].k==Tok::ID&&t[i].t=="struct"&&t[i+1].k==Tok::ID)types.insert(t[i+1].t);
        }
        for(size_t i=0;i+2<n;++i){
            if(!(t[i].t=="struct"&&t[i+1].k==Tok::ID&&t[i+2].t=="{"))continue;
            std::string name=t[i+1].t;size_t j=i+3;std::vector<std::pair<std::string,std::string>> members;
            while(j<n&&t[j].t!="}"){
                size_t b=j;while(j<n&&t[j].t!=";"&&t[j].t!="}")++j;
                /* member: qualifiers* TYPE ['*'] name [arrays] (, name [arrays])* */
                size_t k=b;while(k<j&&(t[k].t=="highp"||t[k].t=="mediump"||t[k].t=="lowp"||t[k].t=="const"||t[k].t=="flat"||t[k].t=="precise"))++k;
                if(k<j&&is_type(t[k].t)){std::string ty=t[k].t;++k;bool p=false;if(k<j&&t[k].t=="*"){p=true;++k;}
                    if(k<j&&t[k].t=="[")fail("array-typed struct member not supported: "+name);
                    while(k<j){if(t[k].k!=Tok::ID)fail("unexpected token in struct member: "+t[k].t);std::string arr;size_t a=k+1;while(a<j&&t[a].t!=",")++a;arr=join(t,k+1,a);
                        members.push_back({p?ty+"*":ty,arr});k=a;if(k<j&&t[k].t==","){++k;if(k<j&&t[k].t=="*")fail("second pointer declarator in one member list");}}}
                if(j<n&&t[j].t==";")++j;
            }
            struct_members[name]=members;
        }
        for(size_t i=1;i+1<n;++i)if(t[i].t=="*"&&is_type(t[i-1].t)&&t[i-1].t!="void"){
            /* "TYPE *" in declarations and casts names a pointee */
            pointees.insert(t[i-1].t);}
    }
    std::string context(size_t i)const{size_t b=i>6?i-6:0,e=i+6<n?i+6:n;return join(t,b,e);}
    /* C-style conversion of a builtin type, "(int)x", accepted by the NVIDIA compiler: becomes the constructor int(x). */
    bool is_scalar_cast(size_t i,size_t *end,std::string *ty){
        if(at(i).t!="("||at(i+2).t!=")")return false;const Tok &x=at(i+1);
        if(x.k!=Tok::ID||!builtin_types().count(x.t)||x.t=="void")return false;
        const Tok &y=at(i+3);
        if(!(y.k==Tok::ID||y.k==Tok::NUM||y.t=="("||y.t=="-"||y.t=="+"||y.t=="!"||y.t=="~"))return false;
        *ty=x.t;*end=i+3;return true;
    }

    /* ------------ expressions */
    struct Op { int prec; bool right; };
    static Op binop(const std::string &o){
        static const std::unordered_map<std::string,Op> m={{",",{1,false}},{"=",{2,true}},{"+=",{2,true}},{"-=",{2,true}},{"*=",{2,true}},{"/=",{2,true}},{"%=",{2,true}},
            {"<<=",{2,true}},{">>=",{2,true}},{"&=",{2,true}},{"^=",{2,true}},{"|=",{2,true}},{"?",{3,true}},{"||",{4,false}},{"^^",{5,false}},{"&&",{6,false}},
            {"|",{7,false}},{"^",{8,false}},{"&",{9,false}},{"==",{10,false}},{"!=",{10,false}},{"<",{11,false}},{">",{11,false}},{"<=",{11,false}},{">=",{11,false}},
            {"<<",{12,false}},{">>",{12,false}},{"+",{13,false}},{"-",{13,false}},{"*",{14,false}},{"/",{14,false}},{"%",{14,false}}};
        auto f=m.find(o);return f==m.end()?Op{0,false}:f->second;
    }
    bool is_cast(size_t i,size_t *end,std::string *ty){
        if(at(i).t!="(")return false;size_t j=i+1;if(at(j).t=="const")++j;
        if(!is_type(at(j).t)||at(j+1).t!="*")return false;
        if(at(j+2).t=="*")fail("pointer to pointer cast");
        if(at(j+2).t!=")")return false;
        *ty=at(j).t;*end=j+3;return true;
    }
    std::string scaled(const std::string &p,const std::string &rhs,const std::string &ty,const char *op){
        char b[32];snprintf(b,sizeof b,"%uul",stride_of(ty));
        return "("+p+" "+op+" uint64_t("+rhs+") * "+b+")";
    }
    Value parse_expr(size_t &i,int min_prec){
        Value l=parse_unary(i);
        for(;;){
            const Tok &tk=at(i);if(tk.k!=Tok::PUN)return l;Op op=binop(tk.t);if(!op.prec||op.prec<min_prec)return l;
            std::string o=tk.t,ws=tk.ws;++i;
            if(o=="?"){Value a=parse_expr(i,2);if(at(i).t!=":")fail("ternary without ':'");std::string cws=at(i).ws;++i;Value b=parse_expr(i,3);
                Value r;r.s=l.s+ws+"?"+a.s+cws+":"+b.s;r.ptr=!a.ptr.empty()?a.ptr:b.ptr;l=r;continue;}
            Value r=parse_expr(i,op.right?op.prec:op.prec+1);
            Value v;
            if(!l.ptr.empty()||!r.ptr.empty()){
                if((o=="+"||o=="-")&&!l.ptr.empty()&&r.ptr.empty()){v.s=ws+scaled(l.s,r.s,l.ptr,o.c_str());v.ptr=l.ptr;}
                else if(o=="+"&&l.ptr.empty()&&!r.ptr.empty()){v.s=ws+scaled(r.s,l.s,r.ptr,"+");v.ptr=r.ptr;}
                else if(o=="-"&&!l.ptr.empty()&&!r.ptr.empty()){char b[32];snprintf(b,sizeof b,"%uul",stride_of(l.ptr));v.s=ws+"int64_t(("+l.s+" - "+r.s+") / "+b+")";}
                else if((o=="+="||o=="-=")&&!l.ptr.empty()){char b[32];snprintf(b,sizeof b,"%uul",stride_of(l.ptr));v.s=l.s+ws+o+" uint64_t("+r.s+") * "+b;v.ptr=l.ptr;}
                else if(o=="="&&!l.ptr.empty()){v.s=l.s+ws+"= uint64_t("+r.s+")";v.ptr=l.ptr;}
                else if(o=="=="||o=="!="||o=="<"||o==">"||o=="<="||o==">="){v.s=l.s+ws+o+r.s;}
                else if(o==","){v.s=l.s+ws+o+r.s;v.ptr=r.ptr;}
                else fail("unsupported operator on a pointer: "+o);
            }else v.s=l.s+ws+o+r.s;
            l=v;
        }
    }
    Value parse_unary(size_t &i){
        const Tok &tk=at(i);std::string ty;size_t ce;
        if(is_cast(i,&ce,&ty)){std::string ws=tk.ws;i=ce;Value v=parse_unary(i);any_pointer=true;Value r;r.s=ws+"uint64_t("+v.s+")";r.ptr=ty;return r;}
        if(is_scalar_cast(i,&ce,&ty)){std::string ws=tk.ws;i=ce;Value v=parse_unary(i);Value r;r.s=ws+ty+"("+v.s+")";return r;}
        if(tk.k==Tok::PUN&&tk.t=="*"){std::string ws=tk.ws;++i;Value v=parse_unary(i);if(v.ptr.empty())fail("dereference of a non-pointer");
            Value r;r.s=ws+ref_name(v.ptr)+"("+v.s+").v";r.elem=v.ptr;return parse_postfix_tail(i,r);}
        if(tk.k==Tok::PUN&&tk.t=="&")fail("address-of operator");
        if(tk.k==Tok::PUN&&(tk.t=="++"||tk.t=="--")){std::string ws=tk.ws,o=tk.t;++i;Value v=parse_unary(i);
            if(!v.ptr.empty()){char b[32];snprintf(b,sizeof b,"%uul",stride_of(v.ptr));Value r;r.s=ws+"("+v.s+(o=="++"?" += ":" -= ")+b+")";r.ptr=v.ptr;return r;}
            Value r;r.s=ws+o+v.s;return r;}
        if(tk.k==Tok::PUN&&(tk.t=="-"||tk.t=="+"||tk.t=="!"||tk.t=="~")){std::string ws=tk.ws,o=tk.t;++i;Value v=parse_unary(i);if(!v.ptr.empty())fail("unary "+o+" on a pointer");Value r;r.s=ws+o+v.s;return r;}
        Value p=parse_primary(i);return parse_postfix_tail(i,p);
    }
    std::string parse_args(size_t &i,bool atomic_target=false){
        /* at '(' : returns "(...)" text with each argument parsed. An atomic function whose first argument is a pointer
           (GL_NV_shader_buffer_load's atomics on GPU addresses) operates on the pointed-to value. */
        std::string s=at(i).ws+"(";++i;
        if(at(i).t==")"){s+=at(i).ws+")";++i;return s;}
        for(unsigned k=0;;++k){Value a=parse_expr(i,2);
            if(k==0&&atomic_target&&!a.ptr.empty())s+=ref_name(a.ptr)+"("+a.s+").v";else s+=a.s;
            if(at(i).t==","){s+=at(i).ws+",";++i;continue;}
            if(at(i).t!=")")fail("call arguments: expected ')' near '"+context(i)+"'");s+=at(i).ws+")";++i;return s;}
    }
    Value parse_primary(size_t &i){
        const Tok &tk=at(i);Value v;
        if(tk.t=="("){std::string ws=tk.ws;++i;Value in=parse_expr(i,1);if(at(i).t!=")")fail("expected ')'");std::string cws=at(i).ws;++i;v.s=ws+"("+in.s+cws+")";v.ptr=in.ptr;return v;}
        if(tk.k==Tok::NUM){v.s=tk.ws+tk.t;++i;return v;}
        if(tk.k==Tok::ID){
            std::string name=tk.t,ws=tk.ws;++i;
            if(name=="packPtr"&&at(i).t=="("){v.s=ws+"packUint2x32"+parse_args(i);v.ptr="void";any_pointer=true;return v;}
            if(name=="unpackPtr"&&at(i).t=="("){v.s=ws+"unpackUint2x32"+parse_args(i);return v;}
            if(is_type(name)&&at(i).t=="["){ /* array constructor TYPE[N](...) */
                std::string s=ws+name;while(at(i).t=="["){size_t b=i;int d=0;do{if(at(i).t=="[")++d;if(at(i).t=="]")--d;++i;}while(i<n&&d>0);s+=join(t,b,i);}
                if(at(i).t!="(")fail("array type without constructor");v.s=s+parse_args(i);return v;}
            /* float atomic add through a pointer on a device without VK_EXT_shader_atomic_float: the same add as a
               compare-and-swap loop on the 32-bit word (fgo_atomic_add_f32 returns the previous value, as atomicAdd does) */
            if(glsl_emulate_float_atomics&&name=="atomicAdd"&&at(i).t=="("){
                size_t save=i;std::string pws=at(i).ws;++i;Value a=parse_expr(i,2);
                if(a.ptr=="float"&&at(i).t==","){std::string cws=at(i).ws;++i;Value b=parse_expr(i,2);
                    if(at(i).t!=")")fail("atomicAdd: expected ')'");std::string ews=at(i).ws;++i;
                    pointees.insert("uint");float_atomic_emulated=true;v.s=ws+"fgo_atomic_add_f32"+pws+"("+a.s+cws+","+b.s+ews+")";return v;}
                i=save;}
            if(at(i).t=="("){v.s=ws+name+parse_args(i,!name.compare(0,6,"atomic"));auto f=ptr_funcs.find(name);if(f!=ptr_funcs.end())v.ptr=f->second;return v;}
            v.s=ws+name;auto f=ptr_vars.find(name);if(f!=ptr_vars.end()){v.ptr=f->second;v.lvalue_ptr_var=true;}
            return v;
        }
        fail("unexpected token in expression: '"+tk.t+"' in '"+context(i)+"'");return v;
    }
    Value parse_postfix_tail(size_t &i,Value v){
        for(;;){
            const Tok &tk=at(i);
            if(tk.t=="["){std::string ws=tk.ws;++i;Value idx=parse_expr(i,1);if(at(i).t!="]")fail("expected ']'");std::string cws=at(i).ws;++i;
                if(!v.ptr.empty()){char b[32];snprintf(b,sizeof b,"%uul",stride_of(v.ptr));Value r;r.s=ws+ref_name(v.ptr)+"("+v.s+" + uint64_t("+idx.s+") * "+b+").v";r.elem=v.ptr;v=r;}
                else{v.s+=ws+"["+idx.s+cws+"]";v.ptr.clear();v.lvalue_ptr_var=false;}
                continue;}
            if(tk.t=="."){std::string ws=tk.ws;++i;if(at(i).k!=Tok::ID)fail("member name expected");std::string m=at(i).t,mws=at(i).ws;++i;
                if(at(i).t=="("){v.s+=ws+"."+mws+m+parse_args(i);v.ptr.clear();continue;} /* .length() */
                if(!v.ptr.empty())fail("'.' applied to a pointer");
                v.s+=ws+"."+mws+m;auto f=ptr_members.find(m);v.ptr=f!=ptr_members.end()?f->second:std::string();v.lvalue_ptr_var=false;continue;}
            if(tk.t=="->"){std::string ws=tk.ws;++i;if(v.ptr.empty())fail("'->' on a non-pointer");if(at(i).k!=Tok::ID)fail("member name expected after ->");
                std::string m=at(i).t;++i;Value r;r.s=ws+ref_name(v.ptr)+"("+v.s+").v."+m;auto f=ptr_members.find(m);if(f!=ptr_members.end())r.ptr=f->second;v=r;continue;}
            if(tk.t=="++"||tk.t=="--"){std::string ws=tk.ws,o=tk.t;++i;
                if(!v.ptr.empty()){char b[32];snprintf(b,sizeof b,"%uul",stride_of(v.ptr));Value r;r.s=ws+"(("+v.s+(o=="++"?" += ":" -= ")+b+")"+(o=="++"?" - ":" + ")+b+")";r.ptr=v.ptr;v=r;}
                else v.s+=ws+o;
                continue;}
            return v;
        }
    }

    /* ------------ statement-level scan */
    std::string run(){
        n=t.size();types=builtin_types();prescan();
        std::vector<std::string> out;out.reserve(n);
        std::vector<int> braces; /* 1 struct/block body, 0 other */
        std::string pending_struct; /* name of struct whose body is open */
        std::vector<std::string> struct_stack;
        auto prev_sig=[&](size_t i)->const Tok&{static const Tok none={Tok::PUN,";",""};return i?t[i-1]:none;};
        size_t i=0;
        while(i<n){
            const Tok &tk=t[i];
            if(tk.k==Tok::PRE){out.push_back(tk.ws+tk.t);++i;continue;}
            if(tk.t=="{"){bool body=false;
                if(i>=2&&t[i-1].k==Tok::ID&&(t[i-2].t=="struct"||t[i-2].t=="uniform"||t[i-2].t=="buffer"||t[i-2].t=="in"||t[i-2].t=="out")){body=true;struct_stack.push_back(t[i-2].t=="struct"?t[i-1].t:std::string());}
                braces.push_back(body?1:0);out.push_back(tk.ws+tk.t);++i;continue;}
            if(tk.t=="}"){bool body=!braces.empty()&&braces.back()==1;if(!braces.empty())braces.pop_back();out.push_back(tk.ws+tk.t);++i;
                if(body){std::string sname=struct_stack.back();struct_stack.pop_back();
                    if(!sname.empty()&&pointees.count(sname)){ /* after "};" */
                        if(i<n&&t[i].t==";"){out.push_back(t[i].ws+";\n"+ref_decl(sname));++i;}
                        else fail("struct "+sname+" definition not closed by ';'");}}
                continue;}
            const bool in_body=!braces.empty()&&braces.back()==1;
            /* pointer declaration: [const] TYPE * IDENT */
            {size_t j=i;std::string cws;if(t[j].t=="const"){cws=t[j].ws;++j;}
             size_t ce;std::string cty;
             if(j+2<n&&is_type(t[j].t)&&t[j+1].t=="*"&&t[j+2].k==Tok::ID&&!(i>0&&t[i-1].t=="(")&&!is_cast(i,&ce,&cty)){
                if(i>0&&(t[i-1].t=="."))fail("pointer declaration after '.'");
                std::string ty=t[j].t,name=t[j+2].t;any_pointer=true;
                out.push_back((cws.empty()?t[j].ws:cws)+"uint64_t");
                out.push_back(t[j+2].ws+name);i=j+3;
                if(at(i).t=="(")ptr_funcs[name]=ty;
                else{ if(in_body){ptr_members[name]=ty;if(struct_stack.back().empty())ptr_vars[name]=ty;} else ptr_vars[name]=ty;
                      if(at(i).t==","&&at(i+1).t=="*")fail("second pointer declarator");}
                continue;}
             /* a function parameter list also starts with '(' */
             if(j+2<n&&is_type(t[j].t)&&t[j+1].t=="*"&&t[j+2].k==Tok::ID&&i>0&&t[i-1].t=="("){
                std::string ty=t[j].t,name=t[j+2].t;any_pointer=true;out.push_back((cws.empty()?t[j].ws:cws)+"uint64_t");out.push_back(t[j+2].ws+name);i=j+3;ptr_vars[name]=ty;continue;}
            }
            /* a non-pointer declaration shadows a pointer name */
            if(tk.k==Tok::ID&&is_type(tk.t)&&at(i+1).k==Tok::ID&&ptr_vars.count(at(i+1).t)&&at(i+1).t!=tk.t){ptr_vars.erase(at(i+1).t);}
            bool start=false;size_t ce;std::string cty;
            if(is_cast(i,&ce,&cty)||is_scalar_cast(i,&ce,&cty))start=true;
            else if(tk.k==Tok::ID&&tk.t=="packPtr")start=true;
            else if(tk.k==Tok::ID&&!tk.t.compare(0,6,"atomic")&&at(i+1).t=="("&&any_pointer)start=true;
            else if(tk.k==Tok::ID&&ptr_vars.count(tk.t)&&!(i>0&&(t[i-1].t=="."||is_type(t[i-1].t))))start=true;
            else if(tk.k==Tok::ID&&i>0&&t[i-1].t=="."&&ptr_members.count(tk.t)){
                /* chain like a.b.ptr : back up to the chain start */
                size_t b=i-1;
                for(;;){ if(b==0)break; size_t c=b-1; /* t[b]=='.' */
                    if(t[c].k==Tok::ID){b=c;if(b>0&&t[b-1].t=="."){b=b-1;continue;}break;}
                    if(t[c].t=="]"){int d=0;size_t k=c;for(;;){if(t[k].t=="]")++d;else if(t[k].t=="["){--d;if(!d)break;}if(!k)break;--k;}
                        if(k==0)fail("unbalanced brackets before member");b=k-1;if(t[b].k!=Tok::ID)fail("member chain start");if(b>0&&t[b-1].t=="."){b=b-1;continue;}break;}
                    fail("unsupported member chain before pointer member");}
                for(size_t k=b;k<i;++k)out.pop_back();
                i=b;start=true;}
            else if(tk.t=="*"&&i>0){const Tok &p=prev_sig(i);bool unary=p.k==Tok::PUN&&(binop(p.t).prec||p.t=="("||p.t=="["||p.t==";"||p.t=="{"||p.t=="}"||p.t==":"||p.t=="?")&&p.t!=")"&&p.t!="]";
                if(p.k==Tok::ID&&p.t=="return")unary=true;
                if(unary&&p.t!="++"&&p.t!="--")start=true;}
            else if((tk.t=="++"||tk.t=="--")&&at(i+1).k==Tok::ID&&ptr_vars.count(at(i+1).t))start=true;
            if(start){
                const Tok &p=prev_sig(i);int minp=2;
                bool right_of_additive=false;
                if(p.k==Tok::PUN){Op o=binop(p.t);
                    if(o.prec>=4){right_of_additive=p.t=="+"||p.t=="-";minp=o.prec+1;}}
                Value v=parse_expr(i,minp);
                if(right_of_additive&&!v.ptr.empty())fail("pointer as right operand of '"+p.t+"' in '"+context(i)+"'");
                out.push_back(v.s);continue;
            }
            out.push_back(tk.ws+tk.t);++i;
        }
        std::string s;for(auto &x:out)s+=x;return s;
    }
};

/* ---------------------------------------------------------------- other source passes */
static bool sampler_type(const std::string &s,std::string *suffix){
    size_t p=0;if(s[0]=='i'||s[0]=='u')p=1;
    if(s.compare(p,7,"sampler"))return false;std::string rest=s.substr(p+7);
    static const char *dims[]={"1D","2D","3D","Cube","2DRect","1DArray","2DArray","CubeArray","Buffer","2DMS","2DMSArray",nullptr};
    std::string base=rest;bool shadow=false;if(base.size()>6&&!base.compare(base.size()-6,6,"Shadow")){shadow=true;base=base.substr(0,base.size()-6);}
    for(const char **d=dims;*d;++d)if(base==*d){*suffix=(p?std::string(1,s[0]):std::string())+base+(shadow?"Shadow":"");return true;}
    return false;
}
/* FGO_GLSL_UNIFORM_HANDLES=1: a bindless handle whose expression reads only uniform-block / default-block uniform names and
   integer literals (g_map_handles[(5)], g_ssao_map_handle, block.member) is the same for every invocation of a draw
   command (a uniform buffer does not change inside one), so its descriptor index needs no nonuniformEXT; any other
   handle (a local, a parameter, a varying, a pointer load, a function result) keeps it. A name that is also declared
   anywhere outside the uniform declarations (a local or parameter that could shadow it) is not treated as uniform.
   Read at translation time (the environment is complete then); part of the translation cache key. */
static bool uniform_handles(){if(glsl_uniform_handles<0){const char *e=getenv("FGO_GLSL_UNIFORM_HANDLES");glsl_uniform_handles=e&&*e=='1';}return glsl_uniform_handles==1;}
static std::unordered_set<std::string> uniform_names(const std::vector<Tok> &t){
    std::unordered_set<std::string> names,shadowed;const size_t n=t.size();std::vector<bool> in_decl(n,false);
    static const std::unordered_set<std::string> not_types={"return","else","case","uniform","in","out","inout","const","flat","layout"};
    for(size_t i=0;i<n;++i){
        if(t[i].k!=Tok::ID||t[i].t!="uniform")continue;
        size_t j=i+1;
        if(j+1<n&&t[j].k==Tok::ID&&t[j+1].t=="{"){ /* a block: its members, and an instance name after it */
            size_t k=j+2;int depth=1;
            for(;k<n&&depth;++k){in_decl[k]=true;if(t[k].t=="{")++depth;else if(t[k].t=="}"){--depth;continue;}
                if(depth==1&&t[k].k==Tok::ID&&k+1<n&&(t[k+1].t==";"||t[k+1].t=="["||t[k+1].t==",")&&k>0&&(t[k-1].k==Tok::ID||t[k-1].t==","))names.insert(t[k].t);}
            if(k<n&&t[k].k==Tok::ID){names.insert(t[k].t);in_decl[k]=true;}
            in_decl[i]=in_decl[j]=true;continue;}
        /* a plain uniform: uniform <type> <name> [ ... ] ; */
        size_t k=j;for(;k<n&&t[k].t!=";"&&t[k].t!="{";++k){in_decl[k]=true;
            if(t[k].k==Tok::ID&&k+1<n&&(t[k+1].t==";"||t[k+1].t=="["||t[k+1].t=="="||t[k+1].t==",")&&t[k-1].k==Tok::ID)names.insert(t[k].t);}
        in_decl[i]=true;}
    /* declarations elsewhere: <type> <name> followed by ; = [ , ) */
    for(size_t i=1;i+1<n;++i)if(!in_decl[i]&&t[i].k==Tok::ID&&names.count(t[i].t)&&t[i-1].k==Tok::ID&&!not_types.count(t[i-1].t)&&
        (t[i+1].t==";"||t[i+1].t=="="||t[i+1].t=="["||t[i+1].t==","||t[i+1].t==")"))shadowed.insert(t[i].t);
    for(auto &s:shadowed)names.erase(s);
    return names;
}
static bool uniform_expression(const std::vector<Tok> &t,size_t b,size_t e,const std::unordered_set<std::string> &names){
    if(b>=e)return false;
    for(size_t i=b;i<e;++i){const Tok &x=t[i];
        if(x.k==Tok::NUM)continue;
        if(x.k==Tok::ID){if(i>b&&t[i-1].t==".")continue; /* a member of a uniform block instance */
            if(!names.count(x.t))return false;continue;}
        if(x.t=="("||x.t==")"||x.t=="["||x.t=="]"||x.t=="+"||x.t=="-"||x.t=="*"||x.t==".")continue;
        return false;}
    return true;
}
static std::string pass_bindless(const std::string &src,std::set<std::string> &used){
    std::vector<Tok> t=tokenize(src);std::string out;size_t n=t.size();
    const bool uh=uniform_handles();std::unordered_set<std::string> unames;if(uh)unames=uniform_names(t);
    for(size_t i=0;i<n;++i){
        std::string suf;
        if(t[i].k==Tok::ID&&i+1<n&&t[i+1].t=="("&&sampler_type(t[i].t,&suf)&&!(i>0&&(t[i-1].t=="uniform"))){
            size_t j=i+2;int d=1;bool comma=false;size_t b=j;
            while(j<n){if(t[j].t=="("||t[j].t=="[")++d;else if(t[j].t==")"||t[j].t=="]"){if(--d==0)break;}else if(t[j].t==","&&d==1)comma=true;++j;}
            if(j>=n)fail("unbalanced sampler constructor");
            if(!comma){used.insert(suf);
                if(uh&&uniform_expression(t,b,j,unames))out+=t[i].ws+"fgo_tex_"+suf+"[fgo_hidx("+join(t,b,j)+")]";
                else out+=t[i].ws+"fgo_tex_"+suf+"[nonuniformEXT(fgo_hidx("+join(t,b,j)+"))]";
                i=j;continue;}
        }
        out+=t[i].ws+t[i].t;
    }
    return out;
}
static std::string pass_builtins(const std::string &src,StageModule &m,bool &need_draw_params,bool &need_subgroup){
    std::vector<Tok> t=tokenize(src);std::string out;size_t n=t.size();
    for(size_t i=0;i<n;++i){
        const Tok &k=t[i];
        if(k.k==Tok::ID){
            if(k.t=="gl_VertexID"){out+=k.ws+"gl_VertexIndex";continue;}
            if(k.t=="gl_InstanceID"){out+=k.ws+"(gl_InstanceIndex - gl_BaseInstanceARB)";need_draw_params=true;continue;}
            if(k.t=="gl_BaseInstanceARB"||k.t=="gl_BaseVertexARB"){need_draw_params=true;}
            if(k.t=="gl_DrawIDARB"){out+=k.ws+"fgo_pc.draw_id";m.uses_draw_id=true;continue;}
            if(k.t=="gl_ThreadInWarpNV"){out+=k.ws+"gl_SubgroupInvocationID";need_subgroup=true;continue;}
            if(k.t=="gl_WarpSizeNV"){out+=k.ws+"gl_SubgroupSize";need_subgroup=true;continue;}
            if(k.t=="gl_SubGroupInvocationARB"){out+=k.ws+"gl_SubgroupInvocationID";need_subgroup=true;continue;}
            if(k.t=="gl_SubGroupSizeARB"){out+=k.ws+"gl_SubgroupSize";need_subgroup=true;continue;}
            if(k.t=="anyInvocationARB"||k.t=="anyThreadNV"){out+=k.ws+"subgroupAny";need_subgroup=true;continue;}
            if(k.t=="allInvocationsARB"||k.t=="allThreadsNV"){out+=k.ws+"subgroupAll";need_subgroup=true;continue;}
            if(k.t=="allInvocationsEqualARB"){out+=k.ws+"subgroupAllEqual";need_subgroup=true;continue;}
            if(k.t=="readFirstInvocationARB"){out+=k.ws+"subgroupBroadcastFirst";need_subgroup=true;continue;}
            if(k.t=="ballotARB"){out+=k.ws+"fgo_ballot64";need_subgroup=true;continue;}
            if(k.t=="ballotThreadNV"){out+=k.ws+"fgo_ballot32";need_subgroup=true;continue;}
            if(k.t=="activeThreadsNV"){out+=k.ws+"fgo_active32";need_subgroup=true;continue;}
            if(k.t=="gl_WarpIDNV"||k.t=="gl_SMIDNV"||k.t=="gl_WarpsPerSMNV"||k.t=="gl_SMCountNV"||k.t=="readInvocationARB"||k.t=="gl_ThreadEqMaskNV"||k.t=="gl_ThreadGeMaskNV"||
               k.t=="gl_ThreadGtMaskNV"||k.t=="gl_ThreadLeMaskNV"||k.t=="gl_ThreadLtMaskNV"||k.t=="gl_SubGroupEqMaskARB"||k.t=="gl_SubGroupGeMaskARB"||k.t=="gl_SubGroupGtMaskARB"||
               k.t=="gl_SubGroupLeMaskARB"||k.t=="gl_SubGroupLtMaskARB")fail("unsupported vendor built-in "+k.t);
            /* gl_ClipDistance[N] = expr;  ->  written only when plane N is enabled (GL_CLIP_DISTANCEi). */
            if(k.t=="gl_ClipDistance"&&i+3<n&&t[i+1].t=="["){
                size_t j=i+2;int d=1;while(j<n&&d){if(t[j].t=="[")++d;else if(t[j].t=="]")--d;if(d)++j;}
                if(j+1<n&&t[j+1].t=="="){std::string index=join(t,i+2,j);size_t e=j+2;int pd=0;while(e<n){if(t[e].t=="("||t[e].t=="["||t[e].t=="{")++pd;else if(t[e].t==")"||t[e].t=="]"||t[e].t=="}")--pd;else if(t[e].t==";"&&pd==0)break;++e;}
                    out+=join(t,i,j+1)+" = ((fgo_clip_mask & (1u << uint("+index+"))) != 0u) ? ("+join(t,j+2,e)+") : 1.0";m.writes_clip_distance=true;i=e-1;continue;}
            }
        }
        out+=k.ws+k.t;
    }
    return out;
}

/* ---------------------------------------------------------------- SPIR-V reflection and patching */
struct Spv {
    std::vector<uint32_t> &w;
    struct Deco { long set=-1,binding=-1,location=-1,builtin=-1,array_stride=-1; bool block=false,buffer_block=false; size_t set_word=0,binding_word=0,location_word=0; };
    std::unordered_map<uint32_t,Deco> deco;
    std::map<std::pair<uint32_t,uint32_t>,uint32_t> member_offset,member_matrix_stride;std::set<std::pair<uint32_t,uint32_t>> member_builtin;
    std::unordered_map<uint32_t,std::string> names; std::map<std::pair<uint32_t,uint32_t>,std::string> member_names;
    struct Type { uint32_t op=0; std::vector<uint32_t> a; };
    std::unordered_map<uint32_t,Type> types; std::unordered_map<uint32_t,uint64_t> constants;
    struct Var { uint32_t id,type,storage; };
    std::vector<Var> vars; uint32_t local[3]={1,1,1};
    explicit Spv(std::vector<uint32_t> &v):w(v){
        if(w.size()<5||w[0]!=0x07230203)fail("not SPIR-V");
        for(size_t i=5;i<w.size();){uint32_t wc=w[i]>>16,op=w[i]&0xffff;if(!wc||i+wc>w.size())fail("bad SPIR-V instruction");
            const uint32_t *a=&w[i+1];size_t na=wc-1;
            auto str=[&](size_t from)->std::string{std::string s;for(size_t k=from;k<na;++k){uint32_t x=a[k];for(int b=0;b<4;++b){char c=(char)((x>>(8*b))&0xff);if(!c)return s;s+=c;}}return s;};
            switch(op){
            case 5:names[a[0]]=str(1);break;
            case 6:member_names[{a[0],a[1]}]=str(2);break;
            case 16:if(na>=5&&a[1]==17){local[0]=a[2];local[1]=a[3];local[2]=a[4];}break;
            case 71:{Deco &d=deco[a[0]];switch(a[1]){case 34:d.set=a[2];d.set_word=i+3;break;case 33:d.binding=a[2];d.binding_word=i+3;break;case 30:d.location=a[2];d.location_word=i+3;break;
                case 11:d.builtin=a[2];break;case 2:d.block=true;break;case 3:d.buffer_block=true;break;case 6:d.array_stride=a[2];break;default:break;}break;}
            case 72:{if(a[2]==35)member_offset[{a[0],a[1]}]=a[3];else if(a[2]==7)member_matrix_stride[{a[0],a[1]}]=a[3];else if(a[2]==11)member_builtin.insert({a[0],a[1]});break;}
            case 19:case 20:case 21:case 22:case 23:case 24:case 25:case 26:case 27:case 28:case 29:case 30:case 32:{Type ty;ty.op=op;ty.a.assign(a+1,a+na);types[a[0]]=ty;break;}
            case 43:{constants[a[1]]=na>=3?a[2]:0;break;}
            case 59:vars.push_back({a[1],a[0],a[2]});break;
            default:break;}
            i+=wc;}
    }
    const Type *type(uint32_t id)const{auto f=types.find(id);return f==types.end()?nullptr:&f->second;}
    uint32_t pointee(uint32_t ptr)const{const Type *t=type(ptr);return t&&t->op==32?t->a[1]:0;}
    /* size in bytes of an explicitly laid out type (block members carry Offset / ArrayStride / MatrixStride) */
    uint32_t type_size(uint32_t id,uint32_t matrix_stride=16)const{
        const Type *t=type(id);if(!t)return 0;
        switch(t->op){
        case 20:return 4; case 21:case 22:return t->a[0]/8;
        case 23:return type_size(t->a[0])*t->a[1];
        case 24:return matrix_stride*t->a[1];
        case 28:{auto c=constants.find(t->a[1]);auto dd=deco.find(id);uint32_t stride=dd!=deco.end()&&dd->second.array_stride>0?(uint32_t)dd->second.array_stride:type_size(t->a[0]);
                 return (uint32_t)(c==constants.end()?0:c->second)*stride;}
        case 29:return 0;
        case 30:{uint32_t end=0;for(uint32_t k=0;k<t->a.size();++k){auto of=member_offset.find({id,k});auto ms=member_matrix_stride.find({id,k});
                 uint32_t e=(of==member_offset.end()?0:of->second)+type_size(t->a[k],ms==member_matrix_stride.end()?16:ms->second);if(e>end)end=e;}return end;}
        case 32:return 8; /* physical storage buffer pointer */
        default:return 0;}
    }
    /* scalar base type and vector size of a (vector / scalar / matrix column) type */
    void scalar_of(uint32_t id,uint32_t *base,uint32_t *components)const{
        const Type *t=type(id);*components=1;*base=BT_OTHER;
        if(t&&t->op==24){t=type(t->a[0]);}
        if(t&&t->op==23){*components=t->a[1];t=type(t->a[0]);}
        if(!t)return;
        if(t->op==22)*base=t->a[0]==64?BT_DOUBLE:BT_FLOAT;else if(t->op==21)*base=t->a[0]==64?(t->a[1]?BT_INT64:BT_UINT64):(t->a[1]?BT_INT:BT_UINT);else if(t->op==20)*base=BT_BOOL;
    }
    uint32_t unwrap_arrays(uint32_t id,uint32_t *count)const{*count=1;for(;;){const Type *t=type(id);if(!t)return id;if(t->op==28){auto c=constants.find(t->a[1]);*count*=(uint32_t)(c==constants.end()?1:c->second);id=t->a[0];continue;}
        if(t->op==29){*count=0;id=t->a[0];continue;}return id;}}
};

static void reflect_uniform_members(Spv &s,uint32_t st,StageModule &m){
    const Spv::Type *t=s.type(st);if(!t||t->op!=30)return;
    uint32_t end=0;
    for(uint32_t k=0;k<t->a.size();++k){
        UniformInfo u;auto nm=s.member_names.find({st,k});u.name=nm==s.member_names.end()?std::string():nm->second;
        auto of=s.member_offset.find({st,k});u.offset=of==s.member_offset.end()?0:of->second;
        uint32_t ty=t->a[k];
        const Spv::Type *tt=s.type(ty);
        if(tt&&tt->op==28){auto c=s.constants.find(tt->a[1]);u.array=(uint32_t)(c==s.constants.end()?0:c->second);auto d=s.deco.find(ty);u.array_stride=d==s.deco.end()?0:(uint32_t)d->second.array_stride;ty=tt->a[0];tt=s.type(ty);}
        if(tt&&tt->op==24){u.columns=tt->a[1];auto ms=s.member_matrix_stride.find({st,k});u.matrix_stride=ms==s.member_matrix_stride.end()?16:ms->second;ty=tt->a[0];tt=s.type(ty);}
        if(tt&&tt->op==23){u.components=tt->a[1];ty=tt->a[0];tt=s.type(ty);}
        if(!tt)continue;
        if(tt->op==22)u.base=tt->a[0]==64?BT_DOUBLE:BT_FLOAT;
        else if(tt->op==21)u.base=tt->a[0]==64?(tt->a[1]?BT_INT64:BT_UINT64):(tt->a[1]?BT_INT:BT_UINT);
        else if(tt->op==20)u.base=BT_BOOL;
        else u.base=BT_OTHER;
        /* a 64-bit integer lowered to a pair of 32-bit words (vk_spirv_int64.h) keeps its 64-bit meaning for the uploads */
        {auto f=m.int64_members.find({st,k});if(f!=m.int64_members.end()){u.base=f->second?BT_INT64:BT_UINT64;u.components=1;}}
        uint32_t scalar=(u.base==BT_DOUBLE||u.base==BT_INT64||u.base==BT_UINT64)?8:4;
        uint32_t elem=u.columns>1?u.columns*u.matrix_stride:u.components*scalar;
        uint32_t size=u.array?u.array*u.array_stride:elem;
        if(u.offset+size>end)end=u.offset+size;
        m.uniforms.push_back(u);
    }
    m.default_block_size=(end+15)&~15u;
}

static void reflect_and_patch(StageModule &m){
    Spv s(m.spirv);
    m.local_size[0]=s.local[0];m.local_size[1]=s.local[1];m.local_size[2]=s.local[2];
    for(auto &v:s.vars){
        uint32_t pt=s.pointee(v.type);uint32_t count=1;uint32_t base=s.unwrap_arrays(pt,&count);
        const Spv::Type *bt=s.type(base);auto d=s.deco.find(v.id);Spv::Deco dc=d==s.deco.end()?Spv::Deco():d->second;
        auto nm=s.names.find(v.id);std::string name=nm==s.names.end()?std::string():nm->second;
        if(v.storage==1||v.storage==3){ /* Input / Output */
            if(dc.builtin>=0)continue;
            if(bt&&bt->op==30){bool builtin_block=false;for(uint32_t k=0;k<bt->a.size();++k)if(s.member_builtin.count({base,k}))builtin_block=true;if(builtin_block)continue;
                auto tn=s.names.find(base);if(tn!=s.names.end())name=tn->second;}
            InterfaceVar iv;iv.name=name;iv.has_location=dc.location>=0;iv.location=dc.location>=0?(uint32_t)dc.location:0;iv.location_word=dc.location_word;
            if(bt&&bt->op!=30){s.scalar_of(base,&iv.base,&iv.components);iv.locations=(bt->op==24?bt->a[1]:1)*(count?count:1);}
            (v.storage==1?m.inputs:m.outputs).push_back(iv);
            if(v.storage==3&&m.stage==ST_FRAGMENT&&dc.location>=0){uint32_t c=count?count:1;for(uint32_t k=0;k<c;++k)m.fragment_outputs|=1u<<((uint32_t)dc.location+k);}
            continue;}
        if(v.storage!=0&&v.storage!=2&&v.storage!=12)continue;
        if(!bt)continue;
        DescriptorInfo di;di.name=name;di.count=count;
        if(v.storage==12||(v.storage==2&&bt->op==30&&s.deco[base].buffer_block))di.kind=DK_SSBO;
        else if(v.storage==2&&bt->op==30){
            if(name=="fgo_DefaultUniforms"||s.names[base]=="fgo_DefaultUniforms"){reflect_uniform_members(s,base,m);di.kind=DK_UBO;
                if(dc.set_word)m.spirv[dc.set_word]=SET_UBO;if(dc.binding_word)m.spirv[dc.binding_word]=DEFAULT_BLOCK_BINDING+m.stage;
                di.set=SET_UBO;di.binding=DEFAULT_BLOCK_BINDING+m.stage;m.descriptors.push_back(di);continue;}
            di.kind=DK_UBO;}
        else if(v.storage==0&&bt->op==27){const Spv::Type *im=s.type(bt->a[0]);di.kind=im&&im->a[1]==5?DK_TEXEL_BUFFER:DK_SAMPLED;}
        else if(v.storage==0&&bt->op==25){di.kind=bt->a[1]==5?(bt->a[5]==2?DK_STORAGE_TEXEL_BUFFER:DK_TEXEL_BUFFER):(bt->a[5]==2?DK_STORAGE_IMAGE:DK_SAMPLED);}
        else if(v.storage==0&&(bt->op==26))fail("separate sampler objects are not GL GLSL");
        else continue;
        if(di.kind==DK_UBO||di.kind==DK_SSBO)di.size=s.type_size(base);
        {const Spv::Type *im=bt->op==27?s.type(bt->a[0]):bt->op==25?bt:nullptr;
         if(im){di.dim=im->a[1];di.shadow=im->a[2]==1;di.arrayed=im->a[3]!=0;di.multisampled=im->a[4]!=0;uint32_t c;s.scalar_of(im->a[0],&di.base,&c);}}
        if(!dc.set_word||!dc.binding_word)fail("resource '"+name+"' without set/binding decorations");
        uint32_t set=0,binding=(uint32_t)dc.binding;
        if(!name.compare(0,8,"fgo_tex_")){set=SET_BINDLESS;di.kind=DK_BINDLESS;}
        else switch(di.kind){
            case DK_UBO:set=SET_UBO;if(binding>=MAX_UBO_BINDINGS)fail("uniform block binding out of range");break;
            case DK_SSBO:set=SET_SSBO;break;
            case DK_SAMPLED:case DK_TEXEL_BUFFER:set=SET_UNITS;if(binding>=IMAGE_UNIT_BASE)fail("texture unit out of range");break;
            default:set=SET_UNITS;if(binding>=IMAGE_UNIT_BASE)fail("image unit out of range");binding+=IMAGE_UNIT_BASE;break;}
        m.spirv[dc.set_word]=set;m.spirv[dc.binding_word]=binding;di.set=set;di.binding=binding;
        m.descriptors.push_back(di);
    }
}

static EShLanguage lang_of(Stage s){
    switch(s){case ST_VERTEX:return EShLangVertex;case ST_TESS_CONTROL:return EShLangTessControl;case ST_TESS_EVAL:return EShLangTessEvaluation;
        case ST_GEOMETRY:return EShLangGeometry;case ST_FRAGMENT:return EShLangFragment;default:return EShLangCompute;}
}
static std::once_flag init_once;
}

void glsl_init(){std::call_once(init_once,[]{glslang::InitializeProcess();});}
bool glsl_validation=false;
bool glsl_emulate_float_atomics=false;
bool glsl_lower_int64=false;
int glsl_uniform_handles=-1;

/* Source-level steps before glslang. The vendor extension directives whose constructs are rewritten here are removed;
   the extensions this translation relies on are added after preprocessing (see glsl_translate). */
static std::vector<std::string> split_lines(const std::string &s){
    std::vector<std::string> v;size_t pos=0;
    while(pos<=s.size()){size_t e=s.find('\n',pos);if(e==std::string::npos){v.push_back(s.substr(pos));break;}v.push_back(s.substr(pos,e-pos));pos=e+1;}
    return v;
}
static std::string directive_of(const std::string &line){
    size_t k=0;while(k<line.size()&&(line[k]==' '||line[k]=='\t'))++k;
    if(k>=line.size()||line[k]!='#')return std::string();
    ++k;while(k<line.size()&&(line[k]==' '||line[k]=='\t'))++k;
    size_t b=k;while(k<line.size()&&isalpha((unsigned char)line[k]))++k;
    return line.substr(b,k-b);
}
static std::string drop_vendor_extensions(const std::string &gl,std::string &log){
    std::vector<std::string> lines=split_lines(gl);std::string out;bool version=false;
    for(auto &line:lines){
        std::string d=directive_of(line);
        if(d=="version")version=true;
        if(d=="extension"){
            static const char *drop[]={"GL_NV_gpu_shader5","GL_NV_shader_buffer_load","GL_NV_shader_thread_group","GL_ARB_shader_ballot","GL_ARB_shader_group_vote",
                "GL_NV_shader_atomic_float","GL_ARB_shader_draw_parameters","GL_ARB_bindless_texture","GL_NV_bindless_texture","GL_ARB_gpu_shader_int64",nullptr};
            bool dropped=false;for(const char **x=drop;*x;++x)if(line.find(*x)!=std::string::npos){dropped=true;break;}
            if(dropped){out+="\n";continue;}
        }
        out+=line;out+="\n";
    }
    if(!version){log+="source has no #version line\n";return std::string();}
    return out;
}
/* A conditional with more than one #else, as the device's OpenGL compiler reads it (measured with the owned probe
   tests/guest_gl_else_probe.c): once a branch has been taken every later #else group is skipped, and the stage does not
   compile at all when no branch was taken before the first #else. The extra #else lines are blanked (their groups join the
   first #else group); the caller then proves with a marker that this first #else group is inactive. */
static std::string normalise_duplicate_else(const std::string &src,std::vector<size_t> &first_else){
    std::vector<std::string> lines=split_lines(src);std::vector<long> stack;bool changed=false;
    for(size_t i=0;i<lines.size();++i){
        std::string d=directive_of(lines[i]);
        if(d=="if"||d=="ifdef"||d=="ifndef")stack.push_back(-1);
        else if(d=="else"&&!stack.empty()){if(stack.back()<0)stack.back()=(long)i;else{lines[i].clear();changed=true;if(std::find(first_else.begin(),first_else.end(),(size_t)stack.back())==first_else.end())first_else.push_back((size_t)stack.back());}}
        else if(d=="endif"&&!stack.empty())stack.pop_back();
    }
    if(!changed)return src;
    std::string out;for(size_t i=0;i<lines.size();++i){out+=lines[i];if(i+1<lines.size())out+="\n";}
    return out;
}
static const char *const VULKAN_PREAMBLE=
    "#extension GL_EXT_nonuniform_qualifier : require\n"
    "#extension GL_ARB_gpu_shader_int64 : require\n"
    "#extension GL_EXT_buffer_reference : require\n"
    "#extension GL_EXT_buffer_reference2 : require\n"
    "#extension GL_EXT_scalar_block_layout : require\n"
    "#extension GL_ARB_shader_draw_parameters : require\n"
    "#extension GL_KHR_shader_subgroup_basic : require\n"
    "#extension GL_KHR_shader_subgroup_vote : require\n"
    "#extension GL_KHR_shader_subgroup_ballot : require\n"
    "#extension GL_EXT_shader_atomic_float : enable\n";
static void configure(glslang::TShader &sh,EShLanguage lang,Stage stage){
    sh.setEnvInput(glslang::EShSourceGlsl,lang,glslang::EShClientVulkan,100);
    sh.setEnvClient(glslang::EShClientVulkan,glslang::EShTargetVulkan_1_2);
    sh.setEnvTarget(glslang::EShTargetSpv,glslang::EShTargetSpv_1_5);
    sh.setEnvInputVulkanRulesRelaxed();
    sh.setGlobalUniformBlockName("fgo_DefaultUniforms");
    sh.setGlobalUniformSet(SET_UBO);sh.setGlobalUniformBinding(DEFAULT_BLOCK_BINDING+(unsigned)stage);
    sh.setAutoMapLocations(true);sh.setAutoMapBindings(true);
}
static bool gl_preprocess(EShLanguage lang,const std::string &src,std::string &out,std::string &log){
    glslang::TShader sh(lang);const char *s=src.c_str();sh.setStrings(&s,1);
    sh.setEnvInput(glslang::EShSourceGlsl,lang,glslang::EShClientOpenGL,100);sh.setEnvClient(glslang::EShClientOpenGL,glslang::EShTargetOpenGL_450);
    glslang::TShader::ForbidIncluder inc;
    if(!sh.preprocess(GetDefaultResources(),450,ECoreProfile,false,false,EShMsgDefault,&out,inc)){log+=sh.getInfoLog();return false;}
    return true;
}

/* Token passes that make the NVIDIA compiler's lenient forms standard GLSL, each meaning-preserving:
   - identifiers that are keywords only in Vulkan GLSL (sampler, texture2D, ...) are renamed;
   - 'const' is removed from function parameter lists (a prototype and its definition may differ in it under the NVIDIA
     compiler; a const parameter only forbids assignment, which the original already compiled without);
   - struct definitions nested in a struct or block body are hoisted in front of the enclosing declaration. */
static bool vulkan_keyword(const std::string &s){
    static const std::unordered_set<std::string> k={"sampler","samplerShadow","texture1D","texture2D","texture3D","textureCube","texture2DRect","texture1DArray",
        "texture2DArray","textureCubeArray","textureBuffer","texture2DMS","texture2DMSArray","itexture1D","itexture2D","itexture3D","itextureCube","itexture2DRect",
        "itexture1DArray","itexture2DArray","itextureCubeArray","itextureBuffer","itexture2DMS","itexture2DMSArray","utexture1D","utexture2D","utexture3D","utextureCube",
        "utexture2DRect","utexture1DArray","utexture2DArray","utextureCubeArray","utextureBuffer","utexture2DMS","utexture2DMSArray","subpassInput","isubpassInput",
        "usubpassInput","subpassInputMS","isubpassInputMS","usubpassInputMS"};
    return k.count(s)!=0;
}
static std::string pass_lenient(const std::string &src){
    std::vector<Tok> t0=tokenize(src),t;
    /* GLSL has no "->": the preprocessor prints the NV pointer operator as "- >"; join it again. Precision qualifiers are
       no-ops on the desktop compiler (and a prototype may differ from its definition in them): removed, together with
       "precision ... ;" statements. */
    for(size_t i=0;i<t0.size();++i){
        if(t0[i].k==Tok::PUN&&t0[i].t=="-"&&i+1<t0.size()&&t0[i+1].k==Tok::PUN&&t0[i+1].t==">"&&t0[i+1].ws.find('\n')==std::string::npos){Tok x=t0[i];x.t="->";t.push_back(x);++i;continue;}
        if(t0[i].k==Tok::ID&&t0[i].t=="precision"){while(i<t0.size()&&t0[i].t!=";")++i;continue;}
        if(t0[i].k==Tok::ID&&(t0[i].t=="highp"||t0[i].t=="mediump"||t0[i].t=="lowp"))continue;
        t.push_back(t0[i]);
    }
    size_t n=t.size();
    /* 32-bit explicit types are the base types (the explicit arithmetic extensions change overload resolution, under
       which length(ivec2) becomes ambiguous; the original compiler picks the float overload as GLSL 4.60 6.1 rule 3 says).
       Names of vendor built-ins that a stage defines itself (AMD trinary min/max) are renamed. */
    static const std::unordered_map<std::string,std::string> same={{"uint32_t","uint"},{"int32_t","int"},{"float32_t","float"},
        {"u32vec2","uvec2"},{"u32vec3","uvec3"},{"u32vec4","uvec4"},{"i32vec2","ivec2"},{"i32vec3","ivec3"},{"i32vec4","ivec4"},
        {"f32vec2","vec2"},{"f32vec3","vec3"},{"f32vec4","vec4"},{"min3","fgo_fn_min3"},{"max3","fgo_fn_max3"},{"mid3","fgo_fn_mid3"}};
    for(auto &x:t)if(x.k==Tok::ID){auto f=same.find(x.t);if(f!=same.end())x.t=f->second;}
    for(auto &x:t)if(x.k==Tok::ID&&vulkan_keyword(x.t))x.t="fgo_kw_"+x.t;
    /* const in parameter lists of function declarations at file scope */
    int depth=0;
    for(size_t i=0;i<n;++i){
        if(t[i].t=="{")++depth;else if(t[i].t=="}")--depth;
        if(depth==0&&t[i].k==Tok::ID&&i+2<n&&t[i+1].k==Tok::ID&&t[i+2].t=="("&&t[i].t!="layout"&&t[i].t!="return"){
            size_t j=i+3;int d=1;while(j<n&&d){if(t[j].t=="(")++d;else if(t[j].t==")")--d;if(d){if(t[j].t=="const"&&d==1){t[j].t.clear();}++j;}}
            i=j;}
    }
    /* Uniform blocks without a packing qualifier ("shared" in GL, chosen by the implementation) and "shared" / "packed"
       blocks are laid out by the device's OpenGL compiler with std430 rules: measured with the owned probe
       tests/guest_gl_layout_probe.c (a uint64_t array has stride 8, a float array stride 4, a float packs after a vec3).
       glslang would give them std140, so they are declared std430 here (VkPhysicalDeviceVulkan12Features::
       uniformBufferStandardLayout). Blocks declared std140 keep std140. */
    {std::vector<Tok> u;u.reserve(n+64);int dep=0;
     for(size_t i=0;i<n;++i){
        if(t[i].t=="{")++dep;else if(t[i].t=="}")--dep;
        if(dep==0&&t[i].k==Tok::ID&&t[i].t=="uniform"&&i+2<n&&t[i+1].k==Tok::ID&&t[i+2].t=="{"){
            /* a layout(...) right before? (u holds everything emitted so far) */
            size_t k=u.size();bool has_layout=false;
            if(k&&u[k-1].t==")"){size_t j=k-1;int pd=0;for(;;){if(u[j].t==")")++pd;else if(u[j].t=="("){if(--pd==0)break;}if(!j)break;--j;}
                if(j>0&&u[j-1].t=="layout"){has_layout=true;
                    bool packing=false;for(size_t q=j+1;q+1<k;++q){const std::string &w=u[q].t;
                        if(w=="std140"||w=="std430"||w=="scalar")packing=true;
                        if(w=="shared"||w=="packed"){u[q].t="std430";packing=true;}}
                    if(!packing){Tok x{Tok::ID,"std430",""};Tok c{Tok::PUN,",",""};u.insert(u.begin()+(long)j+1,c);u.insert(u.begin()+(long)j+1,x);}}}
            if(!has_layout){u.push_back({Tok::ID,"layout",t[i].ws});u.push_back({Tok::PUN,"(",""});u.push_back({Tok::ID,"std430",""});u.push_back({Tok::PUN,")",""});
                Tok x=t[i];x.ws=" ";u.push_back(x);continue;}
        }
        u.push_back(t[i]);}
     t.swap(u);n=t.size();}
    /* nested struct definitions */
    std::vector<Tok> out;out.reserve(n);
    std::vector<int> kinds; size_t decl_start=0; int hoisted=0;
    for(size_t i=0;i<n;++i){
        const Tok &x=t[i];
        if(kinds.empty()&&(x.k==Tok::PRE||x.t==";"||x.t=="}")){out.push_back(x);decl_start=out.size();continue;}
        if(x.t=="{"){bool body=i>=2&&((t[i-1].k==Tok::ID&&(t[i-2].t=="struct"||t[i-2].t=="uniform"||t[i-2].t=="buffer"||t[i-2].t=="in"||t[i-2].t=="out"))||t[i-1].t=="struct");
            kinds.push_back(body?1:0);out.push_back(x);continue;}
        if(x.t=="}"){if(!kinds.empty())kinds.pop_back();out.push_back(x);if(kinds.empty())decl_start=out.size();continue;}
        if(x.t=="struct"&&!kinds.empty()&&kinds.back()==1){
            size_t j=i+1;std::string name;
            if(j<n&&t[j].k==Tok::ID){name=t[j].t;++j;}else{char b[32];snprintf(b,sizeof b,"fgo_nested_%d",hoisted++);name=b;}
            if(j>=n||t[j].t!="{"){out.push_back(x);continue;}
            size_t e=j;int d=0;do{if(t[e].t=="{")++d;else if(t[e].t=="}")--d;++e;}while(e<n&&d>0);
            std::vector<Tok> def;def.push_back({Tok::ID,"struct","\n"});def.push_back({Tok::ID,name," "});
            for(size_t k=j;k<e;++k)def.push_back(t[k]);def.push_back({Tok::PUN,";",""});
            out.insert(out.begin()+(long)decl_start,def.begin(),def.end());decl_start+=def.size();
            out.push_back({Tok::ID,name,x.ws});i=e-1;continue;}
        out.push_back(x);
    }
    return join(out,0,out.size());
}

/* 64-bit scalars passed between shader stages (the game's bindless texture handles: "flat uint64_t sampler" in an
   interface block) travel as uvec2: written with unpackUint2x32, read with packUint2x32, bit for bit the same value. A
   64-bit varying made the Adreno 830 driver refuse the foliage shadow pipeline (VK_ERROR_UNKNOWN, the tutorial on the
   AYN Odin 3). Only scalar members of non-arrayed in/out blocks and non-arrayed in/out globals are rewritten; any other use
   (a compound assignment, an increment) leaves the source unchanged. */
static std::string pass_wide_varyings(const std::string &src){
    std::vector<Tok> t=tokenize(src);
    struct Var { std::string instance,member; bool is_signed; };
    std::vector<Var> vars;std::vector<size_t> type_at;
    int depth=0;
    for(size_t i=0;i<t.size();++i){
        if(t[i].t=="{"){++depth;continue;} if(t[i].t=="}"){--depth;continue;}
        if(depth||(t[i].t!="in"&&t[i].t!="out"))continue;
        if(i+2<t.size()&&t[i+1].k==Tok::ID&&t[i+2].t=="{"){ /* in|out Block { ... } instance ; */
            size_t j=i+3;int d=1;std::vector<std::pair<size_t,std::string>> members;
            while(j<t.size()&&d){if(t[j].t=="{")++d;else if(t[j].t=="}"){if(!--d)break;}
                else if(d==1&&(t[j].t=="uint64_t"||t[j].t=="int64_t")&&j+2<t.size()&&t[j+1].k==Tok::ID&&t[j+2].t==";")members.push_back({j,t[j+1].t});
                ++j;}
            if(j+2>=t.size()||t[j+1].k!=Tok::ID||t[j+2].t!=";")continue; /* nameless or arrayed instance: left alone */
            for(auto &m:members){vars.push_back({t[j+1].t,m.second,t[m.first].t=="int64_t"});type_at.push_back(m.first);}
            i=j;continue;}
        if(i+3<t.size()&&(t[i+1].t=="uint64_t"||t[i+1].t=="int64_t")&&t[i+2].k==Tok::ID&&t[i+3].t==";"){ /* in|out uint64_t name ; */
            vars.push_back({"",t[i+2].t,t[i+1].t=="int64_t"});type_at.push_back(i+1);}
    }
    if(vars.empty())return src;
    std::vector<Tok> o;o.reserve(t.size()+32);
    auto match=[&](size_t i)->int{for(size_t v=0;v<vars.size();++v){const Var &x=vars[v];
        if(x.instance.empty()){if(t[i].k==Tok::ID&&t[i].t==x.member&&(i==0||t[i-1].t!="."))return (int)v;}
        else if(t[i].t==x.instance&&i+2<t.size()&&t[i+1].t=="."&&t[i+2].t==x.member)return (int)v;}return -1;};
    for(size_t i=0;i<t.size();++i){
        if(std::find(type_at.begin(),type_at.end(),i)!=type_at.end()){Tok k=t[i];k.t="uvec2";o.push_back(k);continue;}
        const int v=match(i);
        if(v<0){o.push_back(t[i]);continue;}
        const Var &x=vars[(size_t)v];const size_t len=x.instance.empty()?1:3;
        /* the declaration itself (global form): "in|out uint64_t name" */
        if(x.instance.empty()&&i>=1&&std::find(type_at.begin(),type_at.end(),i-1)!=type_at.end()){o.push_back(t[i]);continue;}
        const size_t after=i+len;
        std::string ref;for(size_t k=i;k<after;++k)ref+=t[k].t;
        if(after<t.size()&&t[after].t=="="){ /* a write: the value up to the statement's ';' */
            size_t e=after+1;int p=0;while(e<t.size()&&(p||t[e].t!=";")){if(t[e].t=="("||t[e].t=="[")++p;else if(t[e].t==")"||t[e].t=="]")--p;++e;}
            if(e>=t.size())return src;
            Tok w=t[i];w.t=ref+" = unpackUint2x32(uint64_t("+join(t,after+1,e)+"))";o.push_back(w);i=e-1;continue;}
        if(after<t.size()&&(t[after].t=="+="||t[after].t=="-="||t[after].t=="++"||t[after].t=="--"||t[after].t=="*="||t[after].t=="|="||t[after].t=="&="||t[after].t=="^="||t[after].t=="<<="||t[after].t==">>="))return src;
        if(i>0&&(t[i-1].t=="++"||t[i-1].t=="--"))return src;
        Tok r=t[i];r.t=std::string(x.is_signed?"int64_t":"uint64_t")+"(packUint2x32("+ref+"))";o.push_back(r);i=after-1;
    }
    std::string out;for(auto &k:o){out+=k.ws;out+=k.t;}
    return out;
}
#include "vk_glsl_opt.inc"
static thread_local uint32_t so_allowed=0; /* the rewrites glsl_translate may apply (set by glsl_compile_opt) */
int glsl_shader_opt=-1;
uint32_t glsl_shader_opt_mask(){if(glsl_shader_opt<0)glsl_shader_opt=(int)shader_opt_parse(getenv("FGO_SHADER_OPT"));return (uint32_t)glsl_shader_opt;}
bool glsl_translate(Stage stage,const std::string &gl,std::string &vk,std::string &log,StageModule *flags){
    glsl_init();
    StageModule scratch;StageModule &m=flags?*flags:scratch;
    try{
        std::string pre=drop_vendor_extensions(gl,log);if(pre.empty())return false;
        EShLanguage lang=lang_of(stage);
        std::vector<size_t> first_else;pre=normalise_duplicate_else(pre,first_else);
        if(!first_else.empty()){
            /* the first #else group of each such conditional must be inactive, as on the device's compiler */
            std::vector<std::string> lines=split_lines(pre);
            for(size_t l:first_else)lines[l]+="\n#error FGO_FIRST_ELSE_GROUP_ACTIVE";
            std::string probe;for(size_t i=0;i<lines.size();++i){probe+=lines[i];probe+="\n";}
            std::string dummy,plog;if(!gl_preprocess(lang,probe,dummy,plog)){log+="a conditional with two #else groups takes its first #else group: the OpenGL compiler rejects that form\n";return false;}
        }
        /* Preprocess as the OpenGL driver does: the OpenGL client, so VULKAN is not defined (the image's sources carry their
           own "#if VULKAN" variants, which the GL game never compiles). Macros and conditionals resolved, comments gone. */
        std::string expanded;
        if(!gl_preprocess(lang,pre,expanded,log)){log+="preprocessing failed\n";return false;}
        if(so_allowed){SoResult so=shader_opt_rewrite(stage,expanded,so_allowed);expanded=so.src;m.shader_opt=so.applied;log+=so.log;}
        /* #version 460 and the extensions of this translation */
        {size_t v=expanded.find("#version");if(v==std::string::npos){log+="preprocessed source lost #version\n";return false;}
         size_t e=expanded.find('\n',v);if(e==std::string::npos)e=expanded.size();
         /* 16-bit types only where the stage uses them: their implicit conversions make integer-vector calls of float
            functions (length(ivec2)) ambiguous, which the original compiler resolves to the float overload */
         std::string extra;
         for(auto &x:tokenize(expanded)){if(x.k!=Tok::ID)continue;
             if((x.t=="float16_t"||!x.t.compare(0,6,"f16vec")||!x.t.compare(0,6,"f16mat"))&&extra.find("float16")==std::string::npos)extra+="#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require\n";
             if((x.t=="int16_t"||x.t=="uint16_t"||!x.t.compare(0,6,"i16vec")||!x.t.compare(0,6,"u16vec"))&&extra.find("int16")==std::string::npos)extra+="#extension GL_EXT_shader_explicit_arithmetic_types_int16 : require\n";
             if((x.t=="int8_t"||x.t=="uint8_t"||!x.t.compare(0,5,"i8vec")||!x.t.compare(0,5,"u8vec"))&&extra.find("int8")==std::string::npos)extra+="#extension GL_EXT_shader_explicit_arithmetic_types_int8 : require\n";}
         expanded=expanded.substr(0,v)+"#version 460\n"+VULKAN_PREAMBLE+extra+expanded.substr(e==expanded.size()?e:e+1);}
        expanded=pass_lenient(expanded);
        Translator tr;tr.t=tokenize(expanded);
        std::string lowered=tr.run();
        m.uses_pointers=tr.any_pointer;
        /* pointee refs of builtin types go first; struct refs were placed after their definitions */
        std::string refs;
        for(auto &p:tr.pointees)if(builtin_types().count(p)&&p!="void")refs+=tr.ref_decl(p);
        if(tr.float_atomic_emulated)refs+="float fgo_atomic_add_f32(uint64_t a, float v){ uint seen = fgo_ref_uint(a).v; uint want; "
            "do { want = seen; seen = atomicCompSwap(fgo_ref_uint(a).v, want, floatBitsToUint(uintBitsToFloat(want) + v)); } while (seen != want); "
            "return uintBitsToFloat(want); }\n";
        std::set<std::string> used;std::string bl=pass_bindless(lowered,used);
        bool draw_params=false,subgroup=false;std::string bi=pass_builtins(bl,m,draw_params,subgroup);
        if(stage!=ST_COMPUTE)bi=pass_wide_varyings(bi);
        std::string decl;
        for(auto &u:used){
            std::string prefix,base=u;
            if((u[0]=='i'||u[0]=='u')&&u.size()>1&&(isdigit((unsigned char)u[1])||u[1]=='C'||u[1]=='B')){prefix=u.substr(0,1);base=u.substr(1);}
            decl+="layout(set = 1, binding = 0) uniform "+prefix+"sampler"+base+" fgo_tex_"+u+"[];\n";m.bindless_types.push_back(u);}
        if(!used.empty()){decl+="uint fgo_hidx(uint64_t h){ return uint(h); }\nuint fgo_hidx(uvec2 h){ return h.x; }\nuint fgo_hidx(uint h){ return h; }\n";m.uses_bindless=true;}
        if(m.uses_draw_id)decl+="layout(push_constant) uniform fgo_PushConstants { int draw_id; int fgo_pad0; int fgo_pad1; int fgo_pad2; } fgo_pc;\n";
        if(m.writes_clip_distance)decl+="layout(constant_id = 0) const uint fgo_clip_mask = 255u;\n";
        if(subgroup)decl+="uint64_t fgo_ballot64(bool b){ uvec4 v = subgroupBallot(b); return packUint2x32(v.xy); }\n"
                          "uint fgo_ballot32(bool b){ return subgroupBallot(b).x; }\nuint fgo_active32(){ return subgroupBallot(true).x; }\n";
        (void)draw_params;
        /* insert after the directive block at the top (version / extensions / line markers) */
        std::vector<Tok> tt=tokenize(bi);size_t first=0;while(first<tt.size()&&tt[first].k==Tok::PRE)++first;
        /* explicit locations of default-block uniforms, "layout(location = N) uniform T name": GL clients may use them
           without asking glGetUniformLocation; glslang drops them from the Vulkan block, so they are kept here */
        {int depth=0;
         for(size_t i=0;i<tt.size();++i){
            if(tt[i].t=="{")++depth;else if(tt[i].t=="}")--depth;
            if(depth||tt[i].t!="layout"||i+1>=tt.size()||tt[i+1].t!="(")continue;
            /* the value may be a macro the preprocessor expanded to a parenthesised number: location = (1) */
            size_t j=i+2;long loc=-1;int paren=0;
            while(j<tt.size()&&(paren||tt[j].t!=")")){
                if(tt[j].t=="location"&&j+2<tt.size()&&tt[j+1].t=="="){size_t v=j+2,open=0;while(v<tt.size()&&tt[v].t=="("){++v;++open;}
                    if(v<tt.size()&&tt[v].k==Tok::NUM){size_t c=v+1,close=0;while(c<tt.size()&&close<open&&tt[c].t==")"){++c;++close;}if(close==open){loc=strtol(tt[v].t.c_str(),nullptr,0);j=c;continue;}}}
                if(tt[j].t=="(")++paren;else if(tt[j].t==")")--paren;
                ++j;}
            if(loc<0||j+3>=tt.size()||tt[j+1].t!="uniform")continue;
            size_t k=j+2;if(tt[k].k!=Tok::ID||tt[k+1].k!=Tok::ID)continue;
            m.explicit_locations.push_back({tt[k+1].t,(int)loc});}}
        std::string head=join(tt,0,first),body=join(tt,first,tt.size());
        vk=head+"\n"+refs+decl+body;
        return true;
    }catch(const std::exception &e){log+=std::string("translation: ")+e.what()+"\n";return false;}
}

/* ---- translation cache: <dir>/<key>.spv holds the module as glslang produced it (before reflection, which is redone on
   load) and the translation's outputs. The key covers the stage, the guest source and this translator build (compile
   time of this file), so any change of the translator invalidates every entry; the entry also repeats a second hash and
   the length of the source. Entries are written whole to a temporary name and renamed. */
static std::string cache_dir;static std::mutex cache_mutex;static uint64_t cache_hits_count,cache_misses_count;
/* FGO_SHADER_CACHE_SEED: a read-only directory of entries made by this same build (the PS4 package carries one), read
   when the writable cache has no entry; entries are checked like any other, a stale one is a miss */
static std::string cache_seed_dir;
void glsl_set_cache_dir(const std::string &dir){std::lock_guard<std::mutex> lk(cache_mutex);cache_dir=dir;if(!dir.empty())fgo_host_mkdir(dir.c_str());
    const char *seed=getenv("FGO_SHADER_CACHE_SEED");cache_seed_dir=seed&&*seed?seed:"";}
void glsl_cache_stats(uint64_t *hits,uint64_t *misses){std::lock_guard<std::mutex> lk(cache_mutex);*hits=cache_hits_count;*misses=cache_misses_count;}
static uint64_t fnv64(const std::string &s,uint64_t h){for(unsigned char c:s){h^=c;h*=0x100000001b3ULL;}return h;}
static const char CACHE_BUILD[]=__DATE__ " " __TIME__;
static const uint32_t CACHE_MAGIC=0x31565053; /* "SPV1" */
struct CacheKey { uint64_t key=0,check=0,length=0; std::string path,seed_path; };
static bool cache_key(Stage stage,const std::string &gl,CacheKey &k){
    std::lock_guard<std::mutex> lk(cache_mutex);if(cache_dir.empty())return false;
    std::string salt=std::string(CACHE_BUILD)+"|"+std::to_string((int)stage)+"|"+(glsl_emulate_float_atomics?"fa-emu|":"")+(uniform_handles()?"uh|":"");
    if(so_allowed)salt+="so"+std::to_string(so_allowed)+"|";
    k.key=fnv64(gl,fnv64(salt,0xcbf29ce484222325ULL));k.check=fnv64(gl,fnv64(salt,0x84222325cbf29ce4ULL));k.length=gl.size();
#ifdef _WIN32
    const char sep='\\';
#else
    const char sep='/'; /* a backslash is part of the name on POSIX systems */
#endif
    char name[40];snprintf(name,sizeof name,"%c%016llx.spv",sep,(unsigned long long)k.key);k.path=cache_dir+name;
    if(!cache_seed_dir.empty())k.seed_path=cache_seed_dir+name;
    return true;
}
static void put_u32(std::string &b,uint32_t v){b.append((const char*)&v,4);}
static void put_str(std::string &b,const std::string &s){put_u32(b,(uint32_t)s.size());b+=s;}
struct Reader { const std::string &b;size_t p=0;bool ok=true;
    uint32_t u32(){if(p+4>b.size()){ok=false;return 0;}uint32_t v;memcpy(&v,b.data()+p,4);p+=4;return v;}
    uint64_t u64(){uint64_t lo=u32();return lo|((uint64_t)u32()<<32);}
    std::string str(){uint32_t n=u32();if(!ok||p+n>b.size()){ok=false;return std::string();}std::string s=b.substr(p,n);p+=n;return s;} };
static bool cache_load(const CacheKey &k,StageModule &m){
    FILE *f=fopen(k.path.c_str(),"rb");if(!f&&!k.seed_path.empty())f=fopen(k.seed_path.c_str(),"rb");if(!f)return false;
    std::string b;char buf[65536];size_t got;while((got=fread(buf,1,sizeof buf,f))>0)b.append(buf,got);fclose(f);
    Reader r{b};
    if(r.u32()!=CACHE_MAGIC||r.u64()!=k.key||r.u64()!=k.check||r.u64()!=k.length||!r.ok)return false;
    uint32_t fl=r.u32();m.uses_draw_id=fl&1;m.writes_clip_distance=(fl&2)!=0;m.uses_pointers=(fl&4)!=0;m.uses_bindless=(fl&8)!=0;m.shader_opt=(fl>>8)&0xff;
    uint32_t n=r.u32();for(uint32_t i=0;i<n&&r.ok&&i<64;++i)m.bindless_types.push_back(r.str());
    n=r.u32();for(uint32_t i=0;i<n&&r.ok&&i<4096;++i){std::string nm=r.str();int loc=(int)r.u32();m.explicit_locations.push_back({nm,loc});}
    n=r.u32();if(!r.ok||n==0||r.p+(size_t)n*4!=b.size())return false;
    m.spirv.resize(n);memcpy(m.spirv.data(),b.data()+r.p,(size_t)n*4);return true;
}
static void cache_store(const CacheKey &k,const StageModule &m){
    std::string b;put_u32(b,CACHE_MAGIC);put_u32(b,(uint32_t)k.key);put_u32(b,(uint32_t)(k.key>>32));put_u32(b,(uint32_t)k.check);put_u32(b,(uint32_t)(k.check>>32));
    put_u32(b,(uint32_t)k.length);put_u32(b,(uint32_t)(k.length>>32));
    put_u32(b,(m.uses_draw_id?1u:0)|(m.writes_clip_distance?2u:0)|(m.uses_pointers?4u:0)|(m.uses_bindless?8u:0)|((m.shader_opt&0xffu)<<8));
    put_u32(b,(uint32_t)m.bindless_types.size());for(auto &t:m.bindless_types)put_str(b,t);
    put_u32(b,(uint32_t)m.explicit_locations.size());for(auto &e:m.explicit_locations){put_str(b,e.first);put_u32(b,(uint32_t)e.second);}
    put_u32(b,(uint32_t)m.spirv.size());b.append((const char*)m.spirv.data(),m.spirv.size()*4);
    char tmp[64];snprintf(tmp,sizeof tmp,".%u.tmp",fgo_host_thread_id());std::string t=k.path+tmp;
    FILE *f=fopen(t.c_str(),"wb");if(!f)return;bool ok=fwrite(b.data(),1,b.size(),f)==b.size();ok=fclose(f)==0&&ok;
    if(ok)fgo_host_replace_file(t.c_str(),k.path.c_str());else remove(t.c_str());
}
/* reflection, set / binding placement and uniform naming of a module that has its SPIR-V */
static bool finish_module(StageModule &m){
    /* no shaderInt64: 64-bit integers become pairs of 32-bit words before reflection (which then reads the final module) */
    if(glsl_lower_int64){
        Int64Lowering li;
        if(!spirv_lower_int64(m.spirv,li,m.log))return false;
        if(!spirv_free_of_int64(m.spirv)){m.log+="64-bit integer lowering left a 64-bit integer type or capability\n";return false;}
        m.int64_lowered=li.changed;m.int64_members=li.int64_members;
        /* the devices of this mode (older drivers without shaderInt64) get OpCopyLogical as member copies (the Adreno 740 driver
           0676.76 refuses or mis-handles it; FGO_GLSL_EXPAND_COPY_LOGICAL=0 keeps it); composite buffer stores member by
           member only with FGO_GLSL_SPLIT_COMPOSITE_STORES=1 (measured: not needed once the copies are expanded) */
        static const int split_mode=[]{const char *v=getenv("FGO_GLSL_SPLIT_COMPOSITE_STORES");return v&&*v?(*v=='1'?1:0):-1;}();
        if(split_mode==1){unsigned n=0;if(!spirv_split_buffer_composite_stores(m.spirv,n,m.log))return false;}
        static const int copy_mode=[]{const char *v=getenv("FGO_GLSL_EXPAND_COPY_LOGICAL");return v&&*v?(*v=='1'?1:0):-1;}();
        if(copy_mode!=0){unsigned n=0;if(!spirv_expand_copy_logical(m.spirv,n,m.log))return false;}
        for(auto &o:li.opcodes){char b[48];snprintf(b,sizeof b,"int64-op %u x%u\n",o.first,o.second);m.log+=b;}
    }
    /* Emulation is a capability requirement, including warm cache loads. Pointer adds are lowered to CAS;
       an unhandled float lvalue must fail explicitly instead of reaching a driver without buffer float adds. */
    if(glsl_emulate_float_atomics){
        for(size_t k=5;k<m.spirv.size();){
            const uint32_t op=m.spirv[k]&0xffffu,len=m.spirv[k]>>16;
            if(!len||len>m.spirv.size()-k){m.log+="invalid SPIR-V instruction length\n";return false;}
            if(op==17&&len==2&&m.spirv[k+1]==6033){m.log+="float32 atomic add is not lowered for buffer CAS emulation\n";return false;}
            if(op==54)break;
            k+=len;
        }
    }
    try{reflect_and_patch(m);}catch(const std::exception &e){m.log+=std::string("reflection: ")+e.what()+"\n";return false;}
    for(auto &u:m.uniforms){
        if(!u.name.compare(0,7,"fgo_kw_"))u.name=u.name.substr(7);
        for(auto &e:m.explicit_locations)if(e.first==u.name||e.first=="fgo_kw_"+u.name)u.explicit_location=e.second;}
    m.ok=true;return true;
}
static std::string patch_post_process_shader(Stage stage, const std::string &src) {
    if (stage != ST_FRAGMENT) return src;
    bool bypass_mb = false, bypass_dof = false, bypass_bloom = false;
    const char *mb_env = getenv("FGO_MOTION_BLUR");
    if (mb_env && !strcmp(mb_env, "0")) {
        if (src.find("g_velocity_neighbor_max_sampler") != std::string::npos &&
            src.find("g_per_pixel_velocity_sampler") != std::string::npos) {
            bypass_mb = true;
        }
    }
    const char *dof_env = getenv("FGO_DEPTH_OF_FIELD");
    if (dof_env && !strcmp(dof_env, "0")) {
        if (src.find("g_full_res_color_sampler") != std::string::npos &&
            src.find("g_filtered_rgb_sampler") != std::string::npos) {
            bypass_dof = true;
        }
    }
    const char *bloom_env = getenv("FGO_BLOOM");
    if (bloom_env && !strcmp(bloom_env, "0")) {
        if (src.find("g_map_sampler[5]") != std::string::npos &&
            src.find("g_resolution_scale") != std::string::npos) {
            bypass_bloom = true;
        }
    }
    if (!bypass_mb && !bypass_dof && !bypass_bloom) return src;
    size_t main_pos = src.find("void main()");
    if (main_pos == std::string::npos) main_pos = src.find("void main ()");
    if (main_pos == std::string::npos) return src;
    size_t brace_pos = src.find('{', main_pos);
    if (brace_pos == std::string::npos) return src;
    std::string injection;
    if (bypass_mb) injection = "\nresult = textureLod(g_color_sampler, frg.texcoord, 0.0); return;\n";
    else if (bypass_dof) injection = "\nresult = textureLod(g_full_res_color_sampler, frg.texcoord.zw, 0.0); result.a = 1.0; return;\n";
    else if (bypass_bloom) injection = "\nresult = textureLod(g_map_sampler[4], frg.texcoord * g_resolution_scale, 0.0); return;\n";
    std::string patched = src;
    patched.insert(brace_pos + 1, injection);
    return patched;
}
bool glsl_compile(Stage stage,const std::string &gl_in,StageModule &m){return glsl_compile_opt(stage,gl_in,m,glsl_shader_opt_mask());}
bool glsl_compile_opt(Stage stage,const std::string &gl_in,StageModule &m,uint32_t allowed){
    glsl_init();
    struct Allowed { uint32_t saved; Allowed(uint32_t a):saved(so_allowed){so_allowed=a;} ~Allowed(){so_allowed=saved;} } allowed_scope(allowed);
    std::string gl = patch_post_process_shader(stage, gl_in);
    m=StageModule();m.stage=stage;
    CacheKey key;const bool cached=!glsl_validation&&cache_key(stage,gl,key);
    if(cached&&cache_load(key,m)){{std::lock_guard<std::mutex> lk(cache_mutex);cache_hits_count++;}return finish_module(m);}
    if(cached){m=StageModule();m.stage=stage;std::lock_guard<std::mutex> lk(cache_mutex);cache_misses_count++;}
    std::string vk;
    if(!glsl_translate(stage,gl,vk,m.log,&m))return false;
    m.vulkan_source=vk;
    EShLanguage lang=lang_of(stage);
    glslang::TShader sh(lang);const char *s=vk.c_str();sh.setStrings(&s,1);configure(sh,lang,stage);
    EShMessages msg=(EShMessages)(EShMsgSpvRules|EShMsgVulkanRules);
    if(!sh.parse(GetDefaultResources(),460,false,msg)){m.log+=sh.getInfoLog();return false;}
    glslang::TProgram prog;prog.addShader(&sh);
    if(!prog.link(msg)){m.log+=prog.getInfoLog();return false;}
    if(!prog.mapIO()){m.log+=prog.getInfoLog();m.log+="mapIO failed\n";return false;}
    glslang::SpvOptions opt;opt.disableOptimizer=true;opt.validate=glsl_validation;
    spv::SpvBuildLogger logger;
    glslang::GlslangToSpv(*prog.getIntermediate(lang),m.spirv,&logger,&opt);
    std::string msgs=logger.getAllMessages();if(!msgs.empty())m.log+=msgs;
    if(glsl_validation&&(msgs.find("error")!=std::string::npos||msgs.find("Error")!=std::string::npos)){m.log+="SPIR-V validation failed\n";return false;}
    if(m.spirv.empty()){m.log+="SPIR-V generation produced nothing\n";return false;}
    /* validation runs also check the module a device without shaderInt64 is given (finish_module lowers it again) */
    if(glsl_validation&&glsl_lower_int64){
        std::vector<uint32_t> lowered=m.spirv;Int64Lowering li;
        if(!spirv_lower_int64(lowered,li,m.log))return false;
        {unsigned n=0;const char *sv=getenv("FGO_GLSL_SPLIT_COMPOSITE_STORES"),*cv=getenv("FGO_GLSL_EXPAND_COPY_LOGICAL");
        if(sv&&*sv=='1'&&!spirv_split_buffer_composite_stores(lowered,n,m.log))return false;
        if(!(cv&&*cv=='0')&&!spirv_expand_copy_logical(lowered,n,m.log))return false;}
        spv::SpvBuildLogger vlog;
#ifdef FGO_SPIRV_TOOLS
        glslang::SpirvToolsValidate(*prog.getIntermediate(lang),lowered,&vlog,false);
#endif
        const std::string vm=vlog.getAllMessages();
        if(!vm.empty()){m.log+="lowered module: "+vm;if(vm.find("rror")!=std::string::npos){m.log+="SPIR-V validation of the 64-bit integer lowering failed\n";return false;}}
    }
    if(cached)cache_store(key,m);
    return finish_module(m);
}

/* An owned Vulkan GLSL compute shader (not a guest source): compiled as written, no translation, no cache. */
static bool compile_owned(EShLanguage lang,const std::string &src,std::vector<uint32_t> &spirv,std::string &log){
    glsl_init();
    glslang::TShader sh(lang);const char *s=src.c_str();sh.setStrings(&s,1);
    sh.setEnvInput(glslang::EShSourceGlsl,lang,glslang::EShClientVulkan,100);
    sh.setEnvClient(glslang::EShClientVulkan,glslang::EShTargetVulkan_1_2);sh.setEnvTarget(glslang::EShTargetSpv,glslang::EShTargetSpv_1_5);
    EShMessages msg=(EShMessages)(EShMsgSpvRules|EShMsgVulkanRules);
    if(!sh.parse(GetDefaultResources(),450,false,msg)){log+=sh.getInfoLog();return false;}
    glslang::TProgram prog;prog.addShader(&sh);if(!prog.link(msg)){log+=prog.getInfoLog();return false;}
    glslang::SpvOptions opt;opt.disableOptimizer=false;spv::SpvBuildLogger logger;
    glslang::GlslangToSpv(*prog.getIntermediate(lang),spirv,&logger,&opt);log+=logger.getAllMessages();
    return !spirv.empty();
}
bool glsl_compile_vulkan_compute(const std::string &src,std::vector<uint32_t> &spirv,std::string &log){
    return compile_owned(EShLangCompute,src,spirv,log);
}
bool glsl_compile_vulkan_graphics(bool fragment,const std::string &src,std::vector<uint32_t> &spirv,std::string &log){
    return compile_owned(fragment?EShLangFragment:EShLangVertex,src,spirv,log);
}
bool glsl_link(std::vector<StageModule*> &stages,std::string &log){
    for(size_t i=1;i<stages.size();++i){
        StageModule *p=stages[i-1],*c=stages[i];
        if(!p||!c)continue;
        uint32_t top=0;for(auto &o:p->outputs)if(o.has_location&&o.location+1>top)top=o.location+1;
        uint32_t extra=top+8;
        for(auto &in:c->inputs){
            if(!in.has_location||!in.location_word)continue;
            const InterfaceVar *match=nullptr;for(auto &o:p->outputs)if(o.name==in.name){match=&o;break;}
            uint32_t loc=match&&match->has_location?match->location:extra++;
            if(in.location_word>=c->spirv.size()){log+="interface patch outside module\n";return false;}
            c->spirv[in.location_word]=loc;in.location=loc;
        }
    }
    return true;
}
}
