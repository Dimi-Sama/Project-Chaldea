/* GLSL translation, experimental stage-interface optimisations (included by vk_glsl.cpp; see vk_glsl.h, glsl_shader_opt).
 *
 * FGO_SHADER_OPT=<comma list>, default empty (every guest shader translated exactly as before). Each rewrite works on the
 * preprocessed guest source, recognises one exact token pattern of the game's lit stage shaders and leaves the stage
 * unchanged when any part of the pattern is missing or used in another way. The two stages of a program use an interface
 * rewrite only when both took it (program_link recompiles them without it otherwise), so a vertex shader never feeds a
 * fragment shader that expects the original block.
 *
 *   tangent-frame         the vertex stage passes the tangent and binormal once instead of the four per-normal-map pairs
 *                         tangents[i] = t.x*T + t.y*B, binormals[i] = t.z*T + t.w*B (t = g_tangent_transforms[i], a
 *                         per-material uniform both stages read); the fragment stage forms the same combination from the
 *                         interpolated T and B. Interpolation is linear, so both are equal up to float rounding.
 *                         24 interpolated floats (8 locations) become 6 (2 locations).
 *   shadow-from-position  the cascaded shadow coordinates g_shadow_fetches[3i+k] . (world, 1) and the view distance
 *                         g_projection_view[3] . (world, 1) are affine in the world position the fragment stage already
 *                         receives; they are formed there, where they are read (only in the transparent-shadow branch).
 *                         13 interpolated floats (4 locations) less. The view distance relies on gl_Position being
 *                         projection_view * world, which the guest source states (its vertex-colour variant computes it
 *                         that way, the other from the pre-multiplied matrix "for precision").
 *   attr-select           a vertex input array read with a dynamic index (a_texcoords[g_texcoord_indices[...]]) becomes a
 *                         select chain of its constant elements: the same values, no indexed register file access. No
 *                         measurable effect on the Adreno 830 (stock driver), so not part of "all".
 *   texcoord-in-fragment  the vertex stage passes its four raw texture coordinate sets (8 floats) instead of the ten
 *                         per-batch affine maps of them (20 floats: opacity_texcoord, texcoords0..3); the fragment stage
 *                         applies the same maps g_texcoord_transforms[k] . (uv, 1) with the same per-batch set indices.
 *                         Affine maps commute with (perspective-correct) interpolation: equal up to float rounding.
 *   (no precision rewrite: glslang drops precision qualifiers of desktop GLSL, so a mediump member gets no RelaxedPrecision,
 *   and the Adreno 830's stock driver has no storageInputOutput16 for 16-bit interface types; see vk_backend.cpp's log line)
 *   verify                diagnostic: the original members stay and drive the shading; the fragment stage writes the largest
 *                         difference between the original and the reconstructed values to colour output 0 instead
 *                         (x tangent frame, y shadow coordinates, z largest relative view distance / texture coordinate
 *                         difference, w = -1 marks such pixels).
 *   all                   tangent-frame, shadow-from-position.
 *
 * Measured on the AYN Odin 3 (Adreno 830, stock driver, Fuyuki battle):
 * the scenery program's G-buffer pass costs 5.20 us per thousand vertices unchanged, 3.71 with tangent-frame, 4.04 with
 * shadow-from-position, 3.12 with both (vertex shader invocations unchanged); attr-select 5.22.
 */
namespace {
enum { SO_TANGENT_FRAME=1, SO_SHADOW_POSITION=2, SO_ATTR_SELECT=4, SO_VERIFY=16, SO_TEXCOORD=32 };
static std::vector<Tok> so_pat(const std::string &s){std::vector<Tok> v=tokenize(s);if(!v.empty()&&v.back().t.empty())v.pop_back();return v;}
/* the pattern's tokens at i; "$" matches any one token */
static bool so_at(const std::vector<Tok> &t,size_t i,const std::vector<Tok> &p){
    if(i+p.size()>t.size())return false;
    for(size_t k=0;k<p.size();++k)if(p[k].t!="$"&&t[i+k].t!=p[k].t)return false;
    return true;}
static std::vector<size_t> so_find(const std::vector<Tok> &t,const std::vector<Tok> &p,size_t from=0,size_t to=SIZE_MAX){
    std::vector<size_t> r;if(p.empty())return r;to=std::min(to,t.size());
    for(size_t i=from;i<to;++i)if(so_at(t,i,p))r.push_back(i);return r;}
static std::string so_text(const std::vector<Tok> &t,size_t b,size_t e){std::string s;for(size_t i=b;i<e;++i)s+=t[i].t;return s;}
struct SoBlock { size_t open=0,close=0; std::string instance; };
/* "in|out Name { ... } instance ;" at file scope */
static bool so_block(const std::vector<Tok> &t,const char *dir,SoBlock &b,const std::vector<std::string> &must_have){
    int depth=0;
    for(size_t i=0;i<t.size();++i){
        if(t[i].t=="{"){
            if(!depth&&i>=2&&t[i-1].k==Tok::ID&&t[i-2].t==dir){
                size_t j=i+1;int d=1;while(j<t.size()&&d){if(t[j].t=="{")++d;else if(t[j].t=="}")--d;if(d)++j;}
                if(j+2<t.size()&&t[j+1].k==Tok::ID&&t[j+2].t==";"){
                    bool all=true;for(auto &m:must_have){bool f=false;for(size_t k=i+1;k<j;++k)if(t[k].k==Tok::ID&&t[k].t==m&&(t[k+1].t==";"||t[k+1].t=="[")){f=true;break;}if(!f){all=false;break;}}
                    if(all){b.open=i;b.close=j;b.instance=t[j+1].t;return true;}}}
            ++depth;continue;}
        if(t[i].t=="}")--depth;
    }
    return false;}
/* a member declaration "type name [n] ;" of the block: [begin, end) and its type / array text */
struct SoMember { size_t begin=0,end=0; std::string type,array; };
static bool so_member(const std::vector<Tok> &t,const SoBlock &b,const std::string &name,SoMember &m){
    for(size_t k=b.open+1;k<b.close;++k){
        if(t[k].k!=Tok::ID||t[k].t!=name||k==b.open+1||t[k-1].k!=Tok::ID)continue;
        size_t e=k+1;std::string arr;
        if(t[e].t=="["){size_t c=e;while(c<b.close&&t[c].t!="]")++c;if(c>=b.close)return false;arr=so_text(t,e+1,c);e=c+1;}
        if(t[e].t!=";")return false;
        m.begin=k-1;m.end=e+1;m.type=t[k-1].t;m.array=arr;
        if(m.begin>b.open+1&&(t[m.begin-1].t=="flat"||t[m.begin-1].t=="smooth"||t[m.begin-1].t=="noperspective"||t[m.begin-1].t=="highp"||t[m.begin-1].t=="mediump"))return false; /* qualified: not the expected form */
        return true;}
    return false;}
/* "instance . member" outside the block declaration */
static std::vector<size_t> so_uses(const std::vector<Tok> &t,const SoBlock &b,const std::string &member){
    std::vector<size_t> r;
    for(size_t i=0;i+2<t.size();++i){if(i>=b.open&&i<=b.close+2)continue;
        if(t[i].t==b.instance&&t[i+1].t=="."&&t[i+2].t==member&&(i==0||t[i-1].t!="."))r.push_back(i);}
    return r;}
static bool so_declared(const std::vector<Tok> &t,const std::string &type,const std::string &name,size_t before=SIZE_MAX){
    for(size_t i=1;i+1<t.size()&&i<before;++i)if(t[i].t==name&&t[i-1].t==type&&t[i+1].t=="[")return true;return false;}
/* edits: replace tokens [b, e) by text (b == e inserts before token b) */
struct SoEdit { size_t b,e; std::string text; };
static std::string so_apply(const std::vector<Tok> &t,std::vector<SoEdit> edits){
    std::sort(edits.begin(),edits.end(),[](const SoEdit &x,const SoEdit &y){return x.b<y.b||(x.b==y.b&&x.e<y.e);});
    for(size_t k=1;k<edits.size();++k)if(edits[k].b<edits[k-1].e)throw std::runtime_error("overlapping interface edits");
    std::string o;size_t ei=0;
    for(size_t i=0;i<=t.size();){
        if(ei<edits.size()&&edits[ei].b==i){const SoEdit &x=edits[ei++];
            if(x.e>x.b){if(i<t.size())o+=t[i].ws;o+=x.text;i=x.e;}else o+=x.text; /* an insertion keeps the next token's spacing */
            continue;}
        if(i==t.size())break;
        o+=t[i].ws;o+=t[i].t;++i;}
    return o;}
static size_t so_main_close(const std::vector<Tok> &t){
    for(size_t i=0;i+3<t.size();++i)if(t[i].t=="void"&&t[i+1].t=="main"&&t[i+2].t=="("){
        size_t o=i+3;while(o<t.size()&&t[o].t!="{")++o;if(o>=t.size())return SIZE_MAX;
        int d=0;for(size_t j=o;j<t.size();++j){if(t[j].t=="{")++d;else if(t[j].t=="}"&&!--d)return j;}}
    return SIZE_MAX;}

struct SoResult { std::string src; uint32_t applied=0; std::string log; };
static SoResult shader_opt_rewrite(Stage stage,const std::string &src,uint32_t allowed){
    SoResult r;r.src=src;
    if(!allowed||(stage!=ST_VERTEX&&stage!=ST_FRAGMENT))return r;
    std::vector<Tok> t=tokenize(src);
    std::vector<SoEdit> edits;uint32_t applied=0;
    const bool verify=(allowed&SO_VERIFY)!=0;
    const bool vs=stage==ST_VERTEX;
    SoBlock blk;bool have_block=false;
    /* ---- tangent-frame */
    if((allowed&SO_TANGENT_FRAME)&&so_block(t,vs?"out":"in",blk,{"tangents","binormals"})){
        have_block=true;
        SoMember mt,mb;
        bool ok=so_member(t,blk,"tangents",mt)&&so_member(t,blk,"binormals",mb)&&mt.type=="vec3"&&mb.type=="vec3"&&(mt.array=="4"||mt.array=="(4)")&&mb.array==mt.array&&mb.begin==mt.end;
        const std::string R=blk.instance;
        std::vector<SoEdit> e;
        if(ok&&vs){
            auto loop=so_find(t,so_pat("for ( int i = 0 ; i < 4 ; ++ i ) { vec4 t = g_tangent_transforms [ i ] ; tangents [ i ] = t . x * tangent + t . y * binormal ; binormals [ i ] = t . z * tangent + t . w * binormal ; }"));
            ok=loop.size()==1;
            std::vector<size_t> stmts;
            for(int k=0;ok&&k<4;++k)for(const char *n:{"tangents","binormals"}){
                char p[160];snprintf(p,sizeof p,"%s . %s [ %d ] = %s [ %d ] ;",R.c_str(),n,k,n,k);auto f=so_find(t,so_pat(p));
                if(f.size()!=1){ok=false;break;}stmts.push_back(f[0]);}
            ok=ok&&so_uses(t,blk,"tangents").size()==4&&so_uses(t,blk,"binormals").size()==4;
            if(ok){
                const size_t after=loop[0]+so_pat("for ( int i = 0 ; i < 4 ; ++ i ) { vec4 t = g_tangent_transforms [ i ] ; tangents [ i ] = t . x * tangent + t . y * binormal ; binormals [ i ] = t . z * tangent + t . w * binormal ; }").size();
                if(verify)e.push_back({mb.end,mb.end," vec3 fgo_tangent; vec3 fgo_binormal;"});
                else{e.push_back({mt.begin,mt.end,"vec3 fgo_tangent;"});e.push_back({mb.begin,mb.end,"vec3 fgo_binormal;"});
                    for(size_t s:stmts)e.push_back({s,s+so_pat("R . tangents [ 0 ] = tangents [ 0 ] ;").size(),""});}
                e.push_back({after,after," "+R+".fgo_tangent = tangent; "+R+".fgo_binormal = binormal;"});}
        }else if(ok){
            auto ut=so_uses(t,blk,"tangents"),ub=so_uses(t,blk,"binormals");
            size_t first=SIZE_MAX;for(size_t u:ut)first=std::min(first,u);for(size_t u:ub)first=std::min(first,u);
            ok=so_declared(t,"vec4","g_tangent_transforms",first); /* declared before the first rewritten use */
            for(size_t u:ut)if(!(u+6<t.size()&&t[u+3].t=="["&&(t[u+4].k==Tok::ID||t[u+4].k==Tok::NUM)&&t[u+5].t=="]"))ok=false;
            for(size_t u:ub)if(!(u+6<t.size()&&t[u+3].t=="["&&(t[u+4].k==Tok::ID||t[u+4].k==Tok::NUM)&&t[u+5].t=="]"))ok=false;
            if(ok){
                if(verify)e.push_back({mb.end,mb.end," vec3 fgo_tangent; vec3 fgo_binormal;"});
                else{e.push_back({mt.begin,mt.end,"vec3 fgo_tangent;"});e.push_back({mb.begin,mb.end,"vec3 fgo_binormal;"});
                    std::set<size_t> done;
                    /* ACC += F.tangents[X] * A.c ; ACC += F.binormals[X] * A.d ;  ->  T * (t.x a + t.z b) + B * (t.y a + t.w b) */
                    char p[200];snprintf(p,sizeof p,"$ += %s . tangents [ $ ] * $ . $ ; $ += %s . binormals [ $ ] * $ . $ ;",R.c_str(),R.c_str());
                    const std::vector<Tok> pp=so_pat(p);
                    for(size_t i:so_find(t,pp)){
                        const std::string acc=t[i].t,x=t[i+6].t,a=t[i+9].t,c=t[i+11].t,acc2=t[i+13].t,x2=t[i+19].t,a2=t[i+22].t,d=t[i+24].t;
                        if(acc!=acc2||x!=x2||a!=a2||t[i].k!=Tok::ID||t[i+9].k!=Tok::ID)continue;
                        const std::string tt="g_tangent_transforms["+x+"]";
                        e.push_back({i,i+pp.size(),acc+" += "+R+".fgo_tangent * ("+tt+".x * "+a+"."+c+" + "+tt+".z * "+a+"."+d+"); "+
                                                    acc+" += "+R+".fgo_binormal * ("+tt+".y * "+a+"."+c+" + "+tt+".w * "+a+"."+d+");"});
                        done.insert(i+2);done.insert(i+15);}
                    for(size_t u:ut)if(!done.count(u))e.push_back({u,u+6,"(g_tangent_transforms["+t[u+4].t+"].x * "+R+".fgo_tangent + g_tangent_transforms["+t[u+4].t+"].y * "+R+".fgo_binormal)"});
                    for(size_t u:ub)if(!done.count(u))e.push_back({u,u+6,"(g_tangent_transforms["+t[u+4].t+"].z * "+R+".fgo_tangent + g_tangent_transforms["+t[u+4].t+"].w * "+R+".fgo_binormal)"});}
            }
        }
        if(ok){edits.insert(edits.end(),e.begin(),e.end());applied|=SO_TANGENT_FRAME;}
        else r.log+="shader-opt: tangent-frame pattern not complete\n";
    }
    /* ---- shadow-from-position */
    SoBlock sblk;
    if((allowed&SO_SHADOW_POSITION)&&so_block(t,vs?"out":"in",sblk,{"shadow_texcoords","view_distance","position"})){
        if(!have_block){blk=sblk;have_block=true;}
        SoMember ms,mv,mp;const std::string R=sblk.instance;
        bool ok=so_member(t,sblk,"shadow_texcoords",ms)&&so_member(t,sblk,"view_distance",mv)&&so_member(t,sblk,"position",mp)&&ms.type=="vec4"&&mv.type=="float"&&mp.type=="vec4"&&!ms.array.empty()&&mv.array.empty()&&mp.array.empty();
        std::vector<SoEdit> e;
        if(ok&&vs){
            auto wp=so_find(t,so_pat(R+" . position . xyz = w ; vec4 p = vec4 ( w , 1.f ) ;"));
            std::string lp="for ( int i = 0 ; i < "+ms.array+" ; ++ i ) { ";
            for(int k=0;k<3;++k){char b[160];snprintf(b,sizeof b,"%s . shadow_texcoords [ i ] . %c = dot ( g_shadow_fetches [ i * 3 + %d ] , p ) ; ",R.c_str(),"xyz"[k],k);lp+=b;}
            lp+=R+" . shadow_texcoords [ i ] . w = 1.f ; }";
            const std::vector<Tok> lpp=so_pat(lp);auto loop=so_find(t,lpp);
            auto vd=so_find(t,so_pat(R+" . view_distance = gl_Position . w ;"));
            auto gw1=so_find(t,so_pat("gl_Position . w = dot ( g_transforms [ 6 + 3 ] , a_position ) ;")),gw2=so_find(t,so_pat("gl_Position . w = dot ( g_projection_view [ 3 ] , p ) ;"));
            auto gwall=so_find(t,so_pat("gl_Position . w =")),gall=so_find(t,so_pat("gl_Position ="));
            ok=wp.size()==1&&loop.size()==1&&vd.size()==1&&gw1.size()+gw2.size()==1&&gwall.size()==1&&gall.empty()&&
               so_uses(t,sblk,"shadow_texcoords").size()==4&&so_uses(t,sblk,"view_distance").size()==1&&(gw1.empty()?gw2[0]:gw1[0])<vd[0];
            if(ok&&!verify){e.push_back({ms.begin,ms.end,""});e.push_back({mv.begin,mv.end,""});
                e.push_back({loop[0],loop[0]+lpp.size(),""});e.push_back({vd[0],vd[0]+so_pat("R . view_distance = gl_Position . w ;").size(),""});}
        }else if(ok){
            auto us=so_uses(t,sblk,"shadow_texcoords"),uv=so_uses(t,sblk,"view_distance");
            size_t first=SIZE_MAX;for(size_t u:us)first=std::min(first,u);for(size_t u:uv)first=std::min(first,u);
            ok=so_declared(t,"vec4","g_shadow_fetches",first)&&so_declared(t,"vec4","g_projection_view",first);
            for(size_t u:us)if(!(u+6<t.size()&&t[u+3].t=="["&&t[u+4].k==Tok::NUM&&t[u+5].t=="]"))ok=false;
            for(size_t u:uv)if(u+3<t.size()&&(t[u+3].t=="="||t[u+3].t=="."))ok=false;
            if(ok&&!verify){e.push_back({ms.begin,ms.end,""});e.push_back({mv.begin,mv.end,""});
                const std::string wp="vec4("+R+".position.xyz, 1.f)";
                for(size_t u:us){const std::string k=t[u+4].t;
                    e.push_back({u,u+6,"vec4(dot(g_shadow_fetches[("+k+") * 3 + 0], "+wp+"), dot(g_shadow_fetches[("+k+") * 3 + 1], "+wp+"), dot(g_shadow_fetches[("+k+") * 3 + 2], "+wp+"), 1.f)"});}
                for(size_t u:uv)e.push_back({u,u+3,"dot(g_projection_view[3], "+wp+")"});}
        }
        if(ok){edits.insert(edits.end(),e.begin(),e.end());applied|=SO_SHADOW_POSITION;}
        else r.log+="shader-opt: shadow-from-position pattern not complete\n";
    }
    /* ---- texcoord-in-fragment */
    SoBlock tblk;static const char *const TC[5]={"opacity_texcoord","texcoords0","texcoords1","texcoords2","texcoords3"};
    if((allowed&SO_TEXCOORD)&&so_block(t,vs?"out":"in",tblk,{TC[0],TC[1],TC[2],TC[3],TC[4]})){
        if(!have_block){blk=tblk;have_block=true;}
        const std::string R=tblk.instance;SoMember m[5];bool ok=true;
        for(int k=0;k<5&&ok;++k)ok=so_member(t,tblk,TC[k],m[k])&&m[k].type=="vec4"&&m[k].array.empty()&&(k==0||m[k].begin==m[k-1].end);
        std::vector<SoEdit> e;
        if(ok&&vs){
            /* the guest's texture coordinate section, exactly: 10 affine maps g_texcoord_transforms[k] . (a_texcoords[i], 1) */
            std::string p="uv . z = float ( 1.f ) ; vec4 opacity_texcoord ; "
                "uv . xy = vec2 ( a_texcoords [ g_texcoord_indices [ 1 ] . x ] ) ; opacity_texcoord . x = dot ( vec3 ( g_texcoord_transforms [ 14 ] . xyz ) , uv ) ; opacity_texcoord . y = dot ( vec3 ( g_texcoord_transforms [ 15 ] . xyz ) , uv ) ; "
                "uv . xy = vec2 ( a_texcoords [ g_texcoord_indices [ 1 ] . y ] ) ; opacity_texcoord . z = dot ( vec3 ( g_texcoord_transforms [ 16 ] . xyz ) , uv ) ; opacity_texcoord . w = dot ( vec3 ( g_texcoord_transforms [ 17 ] . xyz ) , uv ) ; "
                "@ . opacity_texcoord = opacity_texcoord ; uv . xy = vec2 ( a_texcoords [ 0 ] ) ; "
                "vec4 texcoords0 = vec4 ( dot ( vec3 ( g_texcoord_transforms [ 0 ] . xyz ) , uv ) , dot ( vec3 ( g_texcoord_transforms [ 1 ] . xyz ) , uv ) , dot ( vec3 ( g_texcoord_transforms [ 2 ] . xyz ) , uv ) , dot ( vec3 ( g_texcoord_transforms [ 3 ] . xyz ) , uv ) ) ; "
                "vec4 texcoords1 = vec4 ( dot ( vec3 ( g_texcoord_transforms [ 4 ] . xyz ) , uv ) , dot ( vec3 ( g_texcoord_transforms [ 5 ] . xyz ) , uv ) , dot ( vec3 ( g_texcoord_transforms [ 6 ] . xyz ) , uv ) , dot ( vec3 ( g_texcoord_transforms [ 7 ] . xyz ) , uv ) ) ; "
                "uv . xy = vec2 ( a_texcoords [ g_texcoord_indices [ 0 ] . y ] ) ; vec4 texcoords2 ; texcoords2 . x = dot ( vec3 ( g_texcoord_transforms [ 8 ] . xyz ) , uv ) ; texcoords2 . y = dot ( vec3 ( g_texcoord_transforms [ 9 ] . xyz ) , uv ) ; "
                "uv . xy = vec2 ( a_texcoords [ g_texcoord_indices [ 0 ] . z ] ) ; texcoords2 . z = dot ( vec3 ( g_texcoord_transforms [ 10 ] . xyz ) , uv ) ; texcoords2 . w = dot ( vec3 ( g_texcoord_transforms [ 11 ] . xyz ) , uv ) ; "
                "uv . xy = vec2 ( a_texcoords [ g_texcoord_indices [ 0 ] . w ] ) ; vec4 texcoords3 ; texcoords3 . x = dot ( vec3 ( g_texcoord_transforms [ 12 ] . xyz ) , uv ) ; texcoords3 . y = dot ( vec3 ( g_texcoord_transforms [ 13 ] . xyz ) , uv ) ; "
                "uv . xy = vec2 ( a_texcoords [ g_texcoord_indices [ 1 ] . z ] ) ; texcoords3 . z = dot ( vec3 ( g_texcoord_transforms [ 18 ] . xyz ) , uv ) ; texcoords3 . w = dot ( vec3 ( g_texcoord_transforms [ 19 ] . xyz ) , uv ) ; "
                "@ . texcoords0 = texcoords0 ; @ . texcoords1 = texcoords1 ; @ . texcoords2 = texcoords2 ; @ . texcoords3 = texcoords3 ;";
            for(size_t a;(a=p.find('@'))!=std::string::npos;)p.replace(a,1,R);
            const std::vector<Tok> pp=so_pat(p);auto f=so_find(t,pp);
            bool attr=false;for(size_t i=0;i+5<t.size();++i)if(t[i].t=="in"&&t[i+1].t=="vec2"&&t[i+2].t=="a_texcoords"&&t[i+3].t=="["&&t[i+4].t=="4"&&t[i+5].t=="]")attr=true;
            for(int k=0;k<5&&ok;++k)ok=so_uses(t,tblk,TC[k]).size()==1;
            ok=ok&&attr&&f.size()==1;
            if(ok){
                const size_t end=f[0]+pp.size();
                if(verify)e.push_back({m[4].end,m[4].end," vec4 fgo_uv01; vec4 fgo_uv23;"});
                else{e.push_back({m[0].begin,m[4].end,"vec4 fgo_uv01; vec4 fgo_uv23;"});
                    for(int k=0;k<5;++k){size_t u=so_uses(t,tblk,TC[k])[0];e.push_back({u,u+6,""});}} /* "R . member = member ;" */
                e.push_back({end,end," "+R+".fgo_uv01 = vec4(a_texcoords[0], a_texcoords[1]); "+R+".fgo_uv23 = vec4(a_texcoords[2], a_texcoords[3]);"});}
        }else if(ok){
            ok=so_declared(t,"vec4","g_texcoord_transforms",tblk.open)&&so_declared(t,"ivec4","g_texcoord_indices",tblk.open); /* visible to the functions inserted after the block */
            std::vector<size_t> uses[5];for(int k=0;k<5;++k){uses[k]=so_uses(t,tblk,TC[k]);for(size_t u:uses[k])if(u+3<t.size()&&t[u+3].t=="=")ok=false;}
            if(ok){
                const std::string U="vec2 fgo_uv(int i) { return i == 1 ? "+R+".fgo_uv01.zw : i == 2 ? "+R+".fgo_uv23.xy : i == 3 ? "+R+".fgo_uv23.zw : "+R+".fgo_uv01.xy; }\n"
                    "float fgo_tcx(int k, vec2 st) { return dot(vec3(g_texcoord_transforms[k].xyz), vec3(st, float(1.f))); }\n"
                    "vec4 fgo_tc_opacity() { vec2 a = fgo_uv(g_texcoord_indices[1].x), b = fgo_uv(g_texcoord_indices[1].y); return vec4(fgo_tcx(14, a), fgo_tcx(15, a), fgo_tcx(16, b), fgo_tcx(17, b)); }\n"
                    "vec4 fgo_tc0() { vec2 a = "+R+".fgo_uv01.xy; return vec4(fgo_tcx(0, a), fgo_tcx(1, a), fgo_tcx(2, a), fgo_tcx(3, a)); }\n"
                    "vec4 fgo_tc1() { vec2 a = "+R+".fgo_uv01.xy; return vec4(fgo_tcx(4, a), fgo_tcx(5, a), fgo_tcx(6, a), fgo_tcx(7, a)); }\n"
                    "vec4 fgo_tc2() { vec2 a = fgo_uv(g_texcoord_indices[0].y), b = fgo_uv(g_texcoord_indices[0].z); return vec4(fgo_tcx(8, a), fgo_tcx(9, a), fgo_tcx(10, b), fgo_tcx(11, b)); }\n"
                    "vec4 fgo_tc3() { vec2 a = fgo_uv(g_texcoord_indices[0].w), b = fgo_uv(g_texcoord_indices[1].z); return vec4(fgo_tcx(12, a), fgo_tcx(13, a), fgo_tcx(18, b), fgo_tcx(19, b)); }\n";
                if(verify)e.push_back({m[4].end,m[4].end," vec4 fgo_uv01; vec4 fgo_uv23;"});
                else{e.push_back({m[0].begin,m[4].end,"vec4 fgo_uv01; vec4 fgo_uv23;"});
                    static const char *const FN[5]={"fgo_tc_opacity()","fgo_tc0()","fgo_tc1()","fgo_tc2()","fgo_tc3()"};
                    for(int k=0;k<5;++k)for(size_t u:uses[k])e.push_back({u,u+3,FN[k]});}
                e.push_back({tblk.close+3,tblk.close+3,"\n"+U});}
        }
        if(ok){edits.insert(edits.end(),e.begin(),e.end());applied|=SO_TEXCOORD;}
        else r.log+="shader-opt: texcoord-in-fragment pattern not complete\n";
    }
    /* ---- verify: the fragment stage reports the differences instead of its colour */
    if(verify&&(applied&(SO_TANGENT_FRAME|SO_SHADOW_POSITION|SO_TEXCOORD))){
        if(!vs){
            size_t mc=so_main_close(t);std::string out0;
            for(const char *p:{"layout ( location = 0 ) out vec4 $ ;","layout ( location = ( 0 ) ) out vec4 $ ;"}){auto f=so_find(t,so_pat(p));if(f.size()==1)out0=t[f[0]+so_pat(p).size()-2].t;}
            if(mc==SIZE_MAX||out0.empty()){r.log+="shader-opt: verify needs main and colour output 0\n";applied&=~(SO_TANGENT_FRAME|SO_SHADOW_POSITION|SO_TEXCOORD);}
            else{const std::string R=blk.instance;std::string v="\n { float fgo_e0 = 0.f, fgo_e1 = 0.f, fgo_e2 = 0.f;\n";
                if(applied&SO_TANGENT_FRAME)v+="  for (int k = 0; k < 4; ++k) { vec4 q = g_tangent_transforms[k];\n"
                    "   vec3 a = abs("+R+".tangents[k] - (q.x * "+R+".fgo_tangent + q.y * "+R+".fgo_binormal)); vec3 b = abs("+R+".binormals[k] - (q.z * "+R+".fgo_tangent + q.w * "+R+".fgo_binormal));\n"
                    "   fgo_e0 = max(fgo_e0, max(max(max(a.x, a.y), a.z), max(max(b.x, b.y), b.z))); }\n";
                if(applied&SO_SHADOW_POSITION){const std::string S=sblk.instance;const std::string wp="vec4("+S+".position.xyz, 1.f)";
                    v+="  for (int k = 0; k < 3; ++k) { vec3 c = vec3(dot(g_shadow_fetches[k * 3 + 0], "+wp+"), dot(g_shadow_fetches[k * 3 + 1], "+wp+"), dot(g_shadow_fetches[k * 3 + 2], "+wp+"));\n"
                       "   vec3 a = abs("+S+".shadow_texcoords[k].xyz - c); fgo_e1 = max(fgo_e1, max(max(a.x, a.y), a.z)); }\n"
                       "  fgo_e2 = abs("+S+".view_distance - dot(g_projection_view[3], "+wp+")) / max(abs("+S+".view_distance), 1e-6);\n";}
                if(applied&SO_TEXCOORD){const std::string T=tblk.instance;
                    v+="  { vec4 o[5] = vec4[5]("+T+".opacity_texcoord, "+T+".texcoords0, "+T+".texcoords1, "+T+".texcoords2, "+T+".texcoords3);\n"
                       "   vec4 c[5] = vec4[5](fgo_tc_opacity(), fgo_tc0(), fgo_tc1(), fgo_tc2(), fgo_tc3());\n"
                       "   for (int k = 0; k < 5; ++k) { vec4 a = abs(o[k] - c[k]) / max(vec4(1.f), abs(o[k])); fgo_e2 = max(fgo_e2, max(max(a.x, a.y), max(a.z, a.w))); } }\n";}
                v+="  "+out0+" = vec4(fgo_e0, fgo_e1, fgo_e2, -1.f); }\n";
                edits.push_back({mc,mc,v});}
        }
        if(applied&(SO_TANGENT_FRAME|SO_SHADOW_POSITION|SO_TEXCOORD))applied|=SO_VERIFY;
    }
    /* ---- attr-select (vertex inputs only; not part of the interface) */
    if((allowed&SO_ATTR_SELECT)&&vs){
        std::string funcs;
        int depth=0;
        for(size_t i=0;i+5<t.size();++i){
            if(t[i].t=="{")++depth;else if(t[i].t=="}")--depth;
            if(depth||t[i].t!="in"||t[i+1].k!=Tok::ID||t[i+2].k!=Tok::ID||t[i+3].t!="["||t[i+4].k!=Tok::NUM||t[i+5].t!="]")continue;
            const std::string type=t[i+1].t,name=t[i+2].t;const long n=strtol(t[i+4].t.c_str(),nullptr,0);
            if(n<2||n>8||(type!="vec2"&&type!="vec3"&&type!="vec4"&&type!="float"))continue;
            std::vector<size_t> dyn;bool ok=true;
            for(size_t u=0;u+1<t.size();++u){if(u==i+2||t[u].t!=name||(u&&t[u-1].t=="."))continue;
                if(t[u+1].t!="["){ok=false;break;}
                size_t c=u+2;int d=1;while(c<t.size()&&d){if(t[c].t=="[")++d;else if(t[c].t=="]")--d;if(d)++c;}
                if(c>=t.size()){ok=false;break;}
                if(c==u+3&&t[u+2].k==Tok::NUM)continue; /* constant element */
                if(c+1<t.size()&&(t[c+1].t=="="||t[c+1].t=="+="||t[c+1].t=="-="||t[c+1].t=="*="||t[c+1].t=="/="||t[c+1].t=="++"||t[c+1].t=="--")){ok=false;break;}
                dyn.push_back(u);}
            if(!ok||dyn.empty())continue;
            std::string f=type+" fgo_attr_"+name+"(int fgo_i) { return ";
            for(long k=1;k<n;++k){char b[96];snprintf(b,sizeof b,"fgo_i == %ld ? %s[%ld] : ",k,name.c_str(),k);f+=b;}
            f+=name+"[0]; }\n";funcs+=f;
            for(size_t u:dyn){size_t c=u+2;int d=1;while(c<t.size()&&d){if(t[c].t=="[")++d;else if(t[c].t=="]")--d;if(d)++c;}
                bool overlap=false;for(auto &x:edits)if(x.b<c+1&&u<x.e)overlap=true;if(overlap)continue;
                edits.push_back({u,c+1,"fgo_attr_"+name+"(int("+join(t,u+2,c)+"))"});}
        }
        if(!funcs.empty()){
            size_t m=SIZE_MAX;for(size_t i=0;i+2<t.size();++i)if(t[i].t=="void"&&t[i+1].t=="main"&&t[i+2].t=="("){m=i;break;}
            bool clash=false;for(auto &x:edits)if(x.b<=m&&m<x.e)clash=true;
            if(m!=SIZE_MAX&&!clash){edits.push_back({m,m,funcs});applied|=SO_ATTR_SELECT;}
            else{edits.erase(std::remove_if(edits.begin(),edits.end(),[](const SoEdit &x){return !x.text.compare(0,9,"fgo_attr_");}),edits.end());}
        }
    }
    if(!applied)return r;
    try{r.src=so_apply(t,edits);r.applied=applied;}catch(const std::exception &ex){r.src=src;r.applied=0;r.log+=std::string("shader-opt: ")+ex.what()+"\n";}
    return r;
}
static uint32_t shader_opt_parse(const char *s){
    uint32_t m=0;if(!s)return 0;std::string v=s;size_t at=0;
    while(at<=v.size()){size_t e=v.find(',',at);if(e==std::string::npos)e=v.size();std::string k=v.substr(at,e-at);at=e+1;
        if(k=="tangent-frame")m|=SO_TANGENT_FRAME;else if(k=="shadow-from-position")m|=SO_SHADOW_POSITION;else if(k=="attr-select")m|=SO_ATTR_SELECT;
        else if(k=="texcoord-in-fragment")m|=SO_TEXCOORD;else if(k=="verify")m|=SO_VERIFY;else if(k=="all")m|=SO_TANGENT_FRAME|SO_SHADOW_POSITION;
        if(e==v.size())break;}
    return m;}
}
