/* Owned shaders for shaders_compare.cpp: those of vk_glsl_contract.cpp and guest_vk_int64_lowering.cpp, and a few more. */
struct Owned { const char *name; int stage; const char *source; };
static const Owned OWNED[] = {
    {"pointers", 4, R"glsl(#version 450
#extension GL_NV_gpu_shader5 : enable
#extension GL_NV_shader_buffer_load : enable
struct Rec { vec4 a; vec4 b; };
layout(std140, binding = 1) uniform U { Rec* recs; int* counter; vec4 addr; };
layout(location = 0) out vec4 result;
float sum3(const float* p){ float s = p[0]; p += 1; s += p[0]; ++p; return s + *p; }
void main(){
 const float* f = (const float*)packPtr(floatBitsToUint(addr.xy));
 const float* g = f + 2 * 3;
 int c = atomicAdd(counter, 1);
 int* h = (int*)((uint64_t*)(recs) - 1);
 result = recs[c].b + vec4(sum3(g), float(*h), 0.0, 0.0);
}
)glsl"},
    {"handles", 4, R"glsl(#version 450
#extension GL_NV_gpu_shader5 : enable
#extension GL_NV_shader_buffer_load : enable
#define MAP (2)
layout(std140, binding = 3) uniform M { uint64_t handles[4]; uint64_t single; uvec2 packed_handle; };
layout(std140, binding = 4) uniform N { uint64_t h; } inst;
uniform uint64_t loose;
struct S { uint64_t h; };
layout(std140, binding = 5) uniform P { S* list; uint64_t shadowed; };
flat in int which;
layout(location = 0) out vec4 result;
vec4 f(uint64_t param){ return texture(sampler2D(param), vec2(0.1)); }
void main(){ uint64_t local = handles[0]; uint64_t shadowed = handles[3];
 result = texture(sampler2D(handles[MAP]), vec2(0.5)) + texture(sampler2D(single), vec2(0.5)) + texture(sampler2D(inst.h), vec2(0.5))
   + texture(sampler2D(loose), vec2(0.5)) + texture(sampler2D(handles[1 + 1]), vec2(0.5))
   + texture(sampler2D(handles[which]), vec2(0.2)) + texture(sampler2D(local), vec2(0.3)) + f(single)
   + texture(sampler2D(list[which].h), vec2(0.4)) + texture(sampler2D(shadowed), vec2(0.6)); }
)glsl"},
    {"units", 4, R"glsl(#version 450
#extension GL_NV_gpu_shader5 : enable
layout(std140, binding = 3) uniform M { uint64_t handles[4]; };
layout(binding = 5) uniform sampler2D unit5;
layout(location = 2) uniform vec4 g_consts[3];
uniform float g_scale;
#define UniformIndex_Blur (5)
layout(location = UniformIndex_Blur) uniform vec4 g_blur;
#if VULKAN
layout(push_constant) uniform P { vec4 vk_only; };
#endif
layout(location = 0) out vec4 result;
void main(){ result = texture(sampler2D(handles[1]), vec2(0.5)) * texture(unit5, vec2(0.25)) * g_consts[1] * g_scale * g_blur.x
#if VULKAN
 * vk_only
#endif
; }
)glsl"},
    {"lenient", 4, R"glsl(#version 450
float f(float a);
float f(const highp float a){ return a * 2.0; }
layout(std140, binding = 0) uniform B { struct { vec4 x; } items[2]; };
uniform Unq { uint64_t h[4]; float g[3]; };
in VertexData { flat uint sampler; } frg;
layout(location = 0) out vec4 result;
void main(){ int i = (int) items[1].x.y;
#if 0
 result = vec4(0.0);
#elif 1
 result = vec4(f(float(i)), float(frg.sampler), float(h[1]) + g[2], 1.0);
#else
 result = vec4(1.0);
#else
 result = vec4(2.0);
#endif
}
)glsl"},
    {"two else", 4, R"glsl(#version 450
layout(location=0) out vec4 r;
void main(){
#if 0
 r=vec4(0.0);
#else
 r=vec4(1.0);
#else
 r=vec4(2.0);
#endif
}
)glsl"},
    {"built-ins", 0, R"glsl(#version 450
#extension GL_ARB_shader_draw_parameters : enable
out VertexData { vec4 color; vec2 uv; } vtx;
void main(){ gl_Position = vec4(float(gl_VertexID), float(gl_InstanceID), float(gl_DrawIDARB), 1.0);
 gl_ClipDistance[0] = gl_Position.x - 1.0; vtx.color = vec4(1.0); vtx.uv = vec2(0.0); }
)glsl"},
    {"consumer", 4, R"glsl(#version 450
in vec4 lonely;
in VertexData { vec4 color; vec2 uv; } frg;
layout(location = 0) out vec4 r;
void main(){ r = frg.color + lonely; }
)glsl"},
    {"float add", 4, R"glsl(#version 450
#extension GL_NV_shader_buffer_load : enable
#extension GL_NV_gpu_shader5 : enable
#extension GL_NV_shader_atomic_float : enable
uniform uvec2 addr;
layout(location = 0) out vec4 r;
void main(){ float* p = (float*)packPtr(addr); float before = atomicAdd(p + 1, 2.5); r = vec4(before); }
)glsl"},
    {"storage add", 5, R"glsl(#version 450
#extension GL_NV_shader_atomic_float : enable
layout(local_size_x=1) in;
layout(std430,binding=0) buffer B { float sum; float previous; } b;
void main(){ b.previous=atomicAdd(b.sum,2.5); }
)glsl"},
    {"varying vertex", 0, R"glsl(#version 430
#extension GL_NV_gpu_shader5 : enable
layout(std140, binding = 0) uniform PerDraw{ uint64_t m_opacity_map; vec4 m_t; };
layout(location = 0) in vec4 a_position;
out VertexData{ vec3 texcoord; flat uint64_t sampler; }result;
flat out uint64_t g_handle;
void main(){ gl_Position = a_position; result.texcoord = m_t.xyz; result.sampler = m_opacity_map; g_handle = m_opacity_map + uint64_t(1); }
)glsl"},
    {"varying fragment", 4, R"glsl(#version 430
#extension GL_NV_gpu_shader5 : enable
in VertexData{ vec3 texcoord; flat uint64_t sampler; }frg;
flat in uint64_t g_handle;
layout(location = 0) out vec4 result;
void main(){ float o = texture(sampler2D(frg.sampler), frg.texcoord.xy).r; if(o < frg.texcoord.z) discard;
 result = vec4(float(g_handle & uint64_t(1))); }
)glsl"},
    {"lit vertex", 0, R"glsl(#version 450
#define SHADOW_MAP_COUNT (3)
layout(location = 0) uniform vec4 g_transforms[6 + 4];
layout(std140, binding = 3) uniform PerMaterial{ vec4 g_tangent_transforms[4]; };
layout(std140, binding = 2) uniform PerShadow{ vec4 g_shadow_fetches[3 * SHADOW_MAP_COUNT]; };
layout(std140, binding = 4) uniform PerBatch{ ivec4 g_texcoord_indices[2]; };
layout(location = 0) in vec4 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec4 a_tangent;
layout(location = 3) in vec2 a_texcoords[4];
out VertexData{ vec4 position; vec4 uv; vec3 tangents[4]; vec3 binormals[4]; vec3 normal; vec4 shadow_texcoords[SHADOW_MAP_COUNT]; float view_distance; float fog; }result;
void main(){
 vec3 w;
 w.x = dot(g_transforms[0], a_position);
 w.y = dot(g_transforms[1], a_position);
 w.z = dot(g_transforms[2], a_position);
 result.position.xyz = w;
 vec4 p = vec4(w, 1.f);
 gl_Position.x = dot(g_transforms[6 + 0], a_position);
 gl_Position.y = dot(g_transforms[6 + 1], a_position);
 gl_Position.z = dot(g_transforms[6 + 2], a_position);
 gl_Position.w = dot(g_transforms[6 + 3], a_position);
 result.uv = vec4(a_texcoords[g_texcoord_indices[0].x], a_texcoords[0]);
 result.normal = normalize(a_normal);
 vec3 tangent = normalize(a_tangent.xyz);
 vec3 binormal = normalize(cross(result.normal, tangent) * a_tangent.w);
 vec3 tangents[4];
 vec3 binormals[4];
 for(int i = 0; i < 4; ++ i){
  vec4 t = g_tangent_transforms[i];
  tangents[i] = t.x * tangent + t.y * binormal;
  binormals[i] = t.z * tangent + t.w * binormal;
 }
 result.tangents[0] = tangents[0];
 result.tangents[1] = tangents[1];
 result.tangents[2] = tangents[2];
 result.tangents[3] = tangents[3];
 result.binormals[0] = binormals[0];
 result.binormals[1] = binormals[1];
 result.binormals[2] = binormals[2];
 result.binormals[3] = binormals[3];
 for(int i = 0; i < SHADOW_MAP_COUNT; ++ i){
  result.shadow_texcoords[i].x = dot(g_shadow_fetches[i * 3 + 0], p);
  result.shadow_texcoords[i].y = dot(g_shadow_fetches[i * 3 + 1], p);
  result.shadow_texcoords[i].z = dot(g_shadow_fetches[i * 3 + 2], p);
  result.shadow_texcoords[i].w = 1.f;
 }
 result.view_distance = gl_Position.w;
 result.fog = 0.5f;
 result.position.w = gl_Position.w;
}
)glsl"},
    {"lit fragment", 4, R"glsl(#version 450
#define SHADOW_MAP_COUNT (3)
layout(std140, binding = 1) uniform PerCamera{ vec4 g_projection_view[4]; };
layout(std140, binding = 2) uniform PerShadow{ vec4 g_shadow_fetches[3 * SHADOW_MAP_COUNT]; };
layout(std140, binding = 3) uniform PerMaterial{ vec4 g_tangent_transforms[4]; };
layout(binding = 0) uniform sampler2D g_map;
in VertexData{ vec4 position; vec4 uv; vec3 tangents[4]; vec3 binormals[4]; vec3 normal; vec4 shadow_texcoords[SHADOW_MAP_COUNT]; float view_distance; float fog; }frg;
layout(location = 0) out vec4 result;
vec3 normal_from(in const int idx, in const vec2 uv){ vec3 nm; nm.xy = texture(g_map, uv).rg; nm.z = 1.f; vec3 n;
 n = frg.normal * nm.z;
 n += frg.tangents[idx] * nm.x;
 n += frg.binormals[idx] * nm.y;
 return n; }
float pick(const float vd, const vec4 s0, const vec4 s1, const vec4 s2){ return vd < 10.f ? s0.z : vd < 20.f ? s1.z : s2.z; }
void main(){ vec3 n = normal_from(0, frg.uv.xy) + normal_from(3, frg.uv.zw) + frg.tangents[1] + frg.binormals[2];
 result = vec4(n, pick(frg.view_distance, frg.shadow_texcoords[0], frg.shadow_texcoords[1], frg.shadow_texcoords[2]) + frg.fog + frg.position.y); }
)glsl"},
    {"texcoord fragment", 4, R"glsl(#version 450
layout(std140, binding = 4) uniform PerBatch{ ivec4 g_texcoord_indices[2]; vec4 g_texcoord_transforms[10 * 2]; };
layout(binding = 0) uniform sampler2D g_map;
in VertexData{ vec4 position; vec4 opacity_texcoord; vec4 texcoords0; vec4 texcoords1; vec4 texcoords2; vec4 texcoords3; float fog; }frg;
layout(location = 0) out vec4 result;
void main(){ result = texture(g_map, frg.texcoords0.xy) + texture(g_map, frg.opacity_texcoord.zw) + frg.texcoords1 + frg.texcoords2 + frg.texcoords3 + vec4(frg.fog); }
)glsl"},
    {"texcoord vertex", 0, R"glsl(#version 450
layout(std140, binding = 4) uniform PerBatch{ ivec4 g_texcoord_indices[2]; vec4 g_texcoord_transforms[10 * 2]; };
layout(location = 0) in vec4 a_position;
layout(location = 3) in vec2 a_texcoords[4];
out VertexData{ vec4 position; vec4 opacity_texcoord; vec4 texcoords0; vec4 texcoords1; vec4 texcoords2; vec4 texcoords3; float fog; }result;
void main(){ gl_Position = a_position; result.position = a_position; vec3 uv;
 uv.z = float(1.f);
 vec4 opacity_texcoord;
 uv.xy = vec2(a_texcoords[g_texcoord_indices[1].x]);
 opacity_texcoord.x = dot(vec3(g_texcoord_transforms[14].xyz), uv);
 opacity_texcoord.y = dot(vec3(g_texcoord_transforms[15].xyz), uv);
 uv.xy = vec2(a_texcoords[g_texcoord_indices[1].y]);
 opacity_texcoord.z = dot(vec3(g_texcoord_transforms[16].xyz), uv);
 opacity_texcoord.w = dot(vec3(g_texcoord_transforms[17].xyz), uv);
 result.opacity_texcoord = opacity_texcoord;
 uv.xy = vec2(a_texcoords[0]);
 vec4 texcoords0 = vec4(dot(vec3(g_texcoord_transforms[0].xyz), uv), dot(vec3(g_texcoord_transforms[1].xyz), uv), dot(vec3(g_texcoord_transforms[2].xyz), uv), dot(vec3(g_texcoord_transforms[3].xyz), uv));
 vec4 texcoords1 = vec4(dot(vec3(g_texcoord_transforms[4].xyz), uv), dot(vec3(g_texcoord_transforms[5].xyz), uv), dot(vec3(g_texcoord_transforms[6].xyz), uv), dot(vec3(g_texcoord_transforms[7].xyz), uv));
 uv.xy = vec2(a_texcoords[g_texcoord_indices[0].y]);
 vec4 texcoords2;
 texcoords2.x = dot(vec3(g_texcoord_transforms[8].xyz), uv);
 texcoords2.y = dot(vec3(g_texcoord_transforms[9].xyz), uv);
 uv.xy = vec2(a_texcoords[g_texcoord_indices[0].z]);
 texcoords2.z = dot(vec3(g_texcoord_transforms[10].xyz), uv);
 texcoords2.w = dot(vec3(g_texcoord_transforms[11].xyz), uv);
 uv.xy = vec2(a_texcoords[g_texcoord_indices[0].w]);
 vec4 texcoords3;
 texcoords3.x = dot(vec3(g_texcoord_transforms[12].xyz), uv);
 texcoords3.y = dot(vec3(g_texcoord_transforms[13].xyz), uv);
 uv.xy = vec2(a_texcoords[g_texcoord_indices[1].z]);
 texcoords3.z = dot(vec3(g_texcoord_transforms[18].xyz), uv);
 texcoords3.w = dot(vec3(g_texcoord_transforms[19].xyz), uv);
 result.texcoords0 = texcoords0;
 result.texcoords1 = texcoords1;
 result.texcoords2 = texcoords2;
 result.texcoords3 = texcoords3;
 result.fog = 0.f; }
)glsl"},
    {"struct copies", 5, R"glsl(#version 460
layout(local_size_x = 64) in;
struct Inner { vec2 a; uint b[3]; };
struct S { vec4 p; Inner in2[2]; ivec3 q; float r; };
layout(std430, binding = 0) readonly buffer IA { S src[]; };
layout(std430, binding = 2) writeonly buffer O { S dst[]; };
layout(push_constant) uniform P { uint n; };
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= n) return;
    S t = src[i];
    t.in2[1].b[2] ^= 0x5a5a5a5au;
    Inner x[2] = t.in2;
    t.in2[0] = x[1]; t.in2[1] = x[0];
    dst[i] = t;
}
)glsl"},
    {"64-bit arithmetic", 5, R"glsl(#version 460
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#extension GL_EXT_buffer_reference : require
layout(local_size_x = 64) in;
layout(std430, set = 0, binding = 0) readonly buffer InA { uint64_t v[]; } in_a;
layout(std430, set = 0, binding = 1) readonly buffer InB { uint64_t v[]; } in_b;
layout(std430, set = 0, binding = 2) writeonly buffer Out { uint64_t v[]; } outr;
layout(buffer_reference, std430, buffer_reference_align = 4) buffer U32Ref { uint v; };
layout(push_constant) uniform PC { uint n; uint pad; uint64_t scratch; } pc;
void main() {
    uint i = gl_GlobalInvocationID.x;
    if (i >= pc.n) return;
    uint64_t a = in_a.v[i], b = in_b.v[i];
    int64_t sa = int64_t(a), sb = int64_t(b);
    uint o = i * 48u;
    uint64_t s = b & 63ul;
    outr.v[o + 0] = a + b;
    outr.v[o + 1] = a - b;
    outr.v[o + 2] = a * b;
    outr.v[o + 3] = uint64_t(-sa);
    outr.v[o + 4] = a & b;
    outr.v[o + 5] = a | b;
    outr.v[o + 6] = a ^ b;
    outr.v[o + 7] = ~a;
    outr.v[o + 8] = a << s;
    outr.v[o + 9] = a >> s;
    outr.v[o + 10] = uint64_t(sa >> int64_t(s));
    outr.v[o + 11] = a << 1;
    outr.v[o + 12] = a << 31;
    outr.v[o + 13] = a << 32;
    outr.v[o + 14] = a << 33;
    outr.v[o + 15] = a << 63;
    outr.v[o + 16] = a >> 1;
    outr.v[o + 17] = a >> 31;
    outr.v[o + 18] = a >> 32;
    outr.v[o + 19] = a >> 33;
    outr.v[o + 20] = a >> 63;
    outr.v[o + 21] = uint64_t(sa >> 1);
    outr.v[o + 22] = uint64_t(sa >> 32);
    outr.v[o + 23] = uint64_t(sa >> 63);
    uint flags = 0u;
    if (a < b) flags |= 1u;   if (a <= b) flags |= 2u;   if (a > b) flags |= 4u;   if (a >= b) flags |= 8u;
    if (a == b) flags |= 16u; if (a != b) flags |= 32u;
    if (sa < sb) flags |= 64u; if (sa <= sb) flags |= 128u; if (sa > sb) flags |= 256u; if (sa >= sb) flags |= 512u;
    outr.v[o + 24] = uint64_t(flags);
    outr.v[o + 25] = uint64_t(floatBitsToUint(float(a)));
    outr.v[o + 26] = uint64_t(floatBitsToUint(float(sa)));
    outr.v[o + 27] = uint64_t(uint(a));
    outr.v[o + 28] = uint64_t(int64_t(int(a)));
    outr.v[o + 29] = uint64_t(uint(b >> 32));
    uvec2 w = unpackUint2x32(a);
    outr.v[o + 30] = packUint2x32(uvec2(w.y, w.x));
    outr.v[o + 31] = a * 8ul;
    outr.v[o + 32] = a + 0x100000000ul;
    outr.v[o + 33] = a * 0xfffffffful;
    outr.v[o + 34] = b - 0x8000000000000000ul;
    outr.v[o + 35] = 0x0123456789abcdeful;
    outr.v[o + 36] = (a > b) ? a : b;
    outr.v[o + 37] = uint64_t(sa < sb ? sa : sb);
    outr.v[o + 38] = uint64_t(uint(a) * 3u);
    outr.v[o + 39] = (a >> (s & 31ul)) ^ (b << (63ul - s));
    outr.v[o + 40] = uint64_t(sa * sb);
    outr.v[o + 41] = uint64_t(int(sb >> 40));
    outr.v[o + 42] = uint64_t(-1) - a;
    outr.v[o + 43] = (a & 0xfffful) | ((a >> 16) & 0xfffful) << 16 | ((a >> 32) & 0x3ul) << 32; /* the rain splash fields */
    outr.v[o + 44] = uint64_t(floatBitsToUint(float(a & 0xfffffful)));
    outr.v[o + 45] = uint64_t(floatBitsToUint(float(int64_t(a) >> 20)));
    U32Ref r = U32Ref(pc.scratch + uint64_t(i) * 4ul);
    r.v = uint(a ^ b);
    outr.v[o + 46] = uint64_t(r.v);
    outr.v[o + 47] = pc.scratch + uint64_t(i) * 4ul - pc.scratch;
}
)glsl"},
    {"struct stores", 5, R"glsl(#version 450
#extension GL_NV_gpu_shader5 : enable
#extension GL_NV_shader_buffer_load : enable
layout(local_size_x = 4, local_size_y = 2) in;
struct Inner { vec2 a; uint b[3]; uint64_t wide; };
struct Rec { vec4 p; Inner in2[2]; mat3x4 m; const float* next; double d; };
layout(std430, binding = 0) buffer B { Rec* list; Rec one; ivec4 many[]; } b;
layout(rgba8, binding = 3) uniform image2D picture;
layout(binding = 4) uniform samplerBuffer lines;
layout(binding = 7) uniform sampler2DArrayShadow shadows[2];
Rec* at(Rec* from, int index){ return from + index; }
void main(){
 Rec r = b.one; Rec* q = at(b.list, 2); Rec* e = q;
 r.p += texelFetch(lines, 3) + vec4(texture(shadows[1], vec4(0.5)));
 *q = r; Rec* n = q + 1; n->in2[1] = r.in2[0]; q[3].p = r.p; q->in2[0].b[1] = uint(q - e);
 e++; --e; e -= 2; if (e != q && q[0].next[4] > 1.0e-3) b.one = *e;
 r.in2[0].wide = uint64_t(q) + b.list->in2[1].wide; b.one.in2[1] = r.in2[0];
 int t = (int) r.p.x > 0 ? (1) : -1; b.many[t] = ivec4(r.next[1]);
 imageStore(picture, ivec2(t), r.p);
}
)glsl"},
    {"subgroups", 5, R"glsl(#version 450
#extension GL_ARB_shader_ballot : enable
#extension GL_ARB_shader_group_vote : enable
#extension GL_NV_shader_thread_group : enable
layout(local_size_x = 8) in;
layout(std430, binding = 1) buffer B { uint64_t mask; uint v[]; };
void main(){ uint i = gl_ThreadInWarpNV + gl_WarpSizeNV + gl_SubGroupInvocationARB + gl_SubGroupSizeARB;
 if (anyInvocationARB(i > 3u) || allInvocationsARB(i < 9u) || anyThreadNV(i == 1u) || allThreadsNV(i == 2u) || allInvocationsEqualARB(i > 1u)) v[i] = readFirstInvocationARB(i);
 mask = ballotARB(i > 2u); v[0] = ballotThreadNV(true) + activeThreadsNV(); }
)glsl"},
    {"vendor built-in", 5, R"glsl(#version 450
layout(local_size_x = 1) in;
layout(std430, binding = 1) buffer B { uint v; };
void main(){ v = gl_SMIDNV; }
)glsl"},
    {"vertex inputs", 0, R"glsl(#version 450
layout(location = 0) in vec4 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in float a_weight;
layout(location = 3) in vec2 a_uv[4];
layout(location = 8) in ivec4 a_bones;
layout(location = 9) in vec4 a_color;
layout(std140, binding = 2) uniform Bones { mat4 bones[64]; uint64_t hidden; int64_t offset; double scale; bool lit; };
uniform int64_t loose_wide[2];
uniform dmat2 loose_double;
uniform mat3 loose_matrix[2];
layout(location = 7) uniform uint64_t sampler;
out vec4 color; out vec2 uv; flat out ivec2 pair[2];
void main(){ gl_Position = bones[a_bones.x] * a_position * a_weight + vec4(loose_matrix[1][2], float(loose_double[1].x));
 gl_Position.xyz += a_normal * a_normal.y; uv = a_uv[2] + a_uv[a_bones.y].yx; color = a_color.wzyx + vec4(float(loose_wide[1] - offset), float(sampler >> 3), lit, scale);
 pair[0] = ivec2(1); pair[1] = a_bones.zw; }
)glsl"},
    {"several outputs", 4, R"glsl(#version 450
precision highp float;
in vec4 color; in vec2 uv; flat in ivec2 pair[2]; in vec3 nobody;
layout(location = 0) out vec4 first; layout(location = 2) out vec4 others[2];
layout(binding = 9) uniform sampler3D volume; layout(binding = 1) uniform usamplerCube cube; layout(binding = 2) uniform isampler2DMS samples;
layout(shared) uniform Shared { float s[4]; }; layout(packed, binding = 4) uniform Packed { vec3 t; float u; }; layout(binding = 6) uniform Bound { float w[3]; } bound;
float max3(float a, float b, float c){ return max(a, max(b, c)); }
void main(){ mediump float x = max3(s[1], u, bound.w[2]); first = color * x; others[0] = texture(volume, vec3(uv, nobody.x)); others[1] = vec4(texture(cube, t)) + vec4(texelFetch(samples, pair[1], 0)); }
)glsl"},
    {"geometry", 3, R"glsl(#version 450
layout(triangles) in; layout(triangle_strip, max_vertices = 3) out;
in VertexData { vec4 color; vec2 uv; } from[]; out VertexData { vec4 color; vec2 uv; } to;
void main(){ for (int i = 0; i < 3; ++i) { gl_Position = gl_in[i].gl_Position; to.color = from[i].color; to.uv = from[i].uv; gl_ClipDistance[1] = to.uv.x; EmitVertex(); } EndPrimitive(); }
)glsl"},
    {"no version", 4, R"glsl(void main(){}
)glsl"},
    {"does not compile", 4, R"glsl(#version 450
out vec4 r;
void main(){ r = vec4(unknown); }
)glsl"},
};
