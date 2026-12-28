/* Owned shaders for the programs of present_compare.cpp, beside those of shaders_compare_sources.h: uniforms of every kind,
 * stages that fit together and stages that do not. */
static const Owned FOR_PROGRAMS[] = {
    {"plain vertex", 0, R"glsl(#version 450
layout(location = 0) in vec4 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 3) in vec2 a_uv[3];
layout(location = 8) in uvec4 a_index;
layout(location = 9) in ivec2 a_signed;
layout(std140, binding = 0) uniform Camera { mat4 view; vec4 eye; };
layout(std140, binding = 15) uniform Last { vec4 last[3]; };
layout(location = 4) uniform vec4 g_rows[5];
layout(location = 20) uniform vec2 g_pairs[3];
uniform mat4 g_matrix;
uniform vec4 g_shared;
uniform float g_list[7];
uniform ivec3 g_steps;
uniform uint g_count;
uniform bool g_on;
out vec4 v_color;
out vec2 v_uv;
flat out ivec2 v_id;
void main(){ gl_Position = view * a_position + g_rows[2] + g_matrix * g_shared + last[1]; if (g_on) gl_Position.x += g_list[a_index.x & 3u] + float(g_steps.y) + float(g_count);
 v_color = vec4(a_normal, eye.w) + g_shared; v_uv = a_uv[0] + a_uv[2] + g_pairs[1]; v_id = a_signed; }
)glsl"},
    {"plain fragment", 4, R"glsl(#version 450
in vec2 v_uv;
flat in ivec2 v_id;
in vec4 v_color;
layout(binding = 0) uniform sampler2D g_color_sampler;
layout(binding = 3) uniform sampler2DArrayShadow g_shadow;
layout(binding = 6) uniform sampler2D g_several[4];
layout(std140, binding = 0) uniform Camera { mat4 view; vec4 eye; vec4 more; };
layout(location = 30) uniform vec4 g_shared;
uniform float g_list[7];
uniform vec4 g_tint;
uniform bvec2 g_switches;
layout(location = 0) out vec4 o_color;
layout(location = 2) out vec4 o_other;
void main(){ o_color = texture(g_color_sampler, v_uv) * g_tint * g_shared + more; o_other = v_color + texture(g_several[2], v_uv) + texture(g_shadow, vec4(v_uv, 1.0, 0.5)) + float(v_id.x) + g_list[6]; if (g_switches.y) o_other.x = 0.0; }
)glsl"},
    {"fragment that reads more", 4, R"glsl(#version 450
in vec4 v_missing;
in vec4 v_color;
in vec3 v_other;
uniform vec4 g_after;
layout(location = 1) uniform float g_first;
uniform int g_numbers[3];
layout(location = 0) out vec4 o;
void main(){ o = v_missing + v_color + vec4(v_other, g_first) + g_after * float(g_numbers[1]); }
)glsl"},
    {"fragment without inputs", 4, R"glsl(#version 450
layout(location = 0) out vec4 o;
void main(){ o = vec4(1.0); }
)glsl"},
    {"fragment with another sampler", 4, R"glsl(#version 450
layout(binding = 2) uniform samplerCube g_cube;
layout(binding = 5) uniform isamplerBuffer g_texels;
layout(binding = 7) uniform usampler2D g_whole;
layout(binding = 1, rgba8) uniform writeonly image2D g_out;
layout(location = 0) out vec4 o;
void main(){ o = texture(g_cube, vec3(1.0)) + vec4(texelFetch(g_texels, 3)) + vec4(texture(g_whole, vec2(0.5))); imageStore(g_out, ivec2(1), o); }
)glsl"},
    {"vertex with a sampler", 0, R"glsl(#version 450
layout(binding = 2) uniform sampler2D g_heights;
layout(location = 2) in vec4 a_position;
uniform vec4 g_offset;
out vec4 v_color;
void main(){ gl_Position = a_position + textureLod(g_heights, a_position.xy, 0.0) + g_offset; v_color = g_offset; gl_ClipDistance[0] = a_position.x; gl_ClipDistance[3] = 1.0; }
)glsl"},
    {"vertex with storage", 0, R"glsl(#version 450
#extension GL_ARB_shader_draw_parameters : enable
layout(std430, binding = 2) buffer Some { vec4 some[]; };
layout(std430, binding = 9) readonly buffer More { mat4 more[]; };
layout(std140, binding = 3) uniform A { vec4 a; };
layout(std140, binding = 1) uniform B { vec4 b; };
void main(){ gl_Position = more[gl_DrawIDARB] * some[gl_VertexID] + a + b; }
)glsl"},
    {"location above all", 4, R"glsl(#version 450
layout(location = 65530) uniform vec4 g_far[9];
layout(location = 0) out vec4 o;
void main(){ o = g_far[1]; }
)glsl"},
    {"locations up to the last", 4, R"glsl(#version 450
layout(location = 65530) uniform vec4 g_far[6];
uniform vec4 g_near;
layout(location = 0) out vec4 o;
void main(){ o = g_far[1] + g_near; }
)glsl"},
    {"no room", 4, R"glsl(#version 450
uniform float g_a[40000];
uniform float g_b[40000];
layout(location = 0) out vec4 o;
void main(){ o = vec4(g_a[int(gl_FragCoord.x)] + g_b[3]); }
)glsl"},
    {"storage too high", 4, R"glsl(#version 450
layout(std430, binding = 16) buffer Some { vec4 some[]; };
layout(location = 0) out vec4 o;
void main(){ o = some[1]; }
)glsl"},
    {"blocks in a row", 4, R"glsl(#version 450
layout(std140, binding = 4) uniform Some { vec4 v; } some[2];
layout(location = 0) out vec4 o;
void main(){ o = some[0].v + some[1].v; }
)glsl"},
    {"control", 1, R"glsl(#version 450
layout(vertices = 3) out;
in vec4 v_color[];
out vec4 c_color[];
uniform float g_level;
void main(){ gl_out[gl_InvocationID].gl_Position = gl_in[gl_InvocationID].gl_Position; c_color[gl_InvocationID] = v_color[gl_InvocationID];
 gl_TessLevelOuter[0] = gl_TessLevelOuter[1] = gl_TessLevelOuter[2] = g_level; gl_TessLevelInner[0] = g_level; }
)glsl"},
    {"evaluation", 2, R"glsl(#version 450
layout(triangles) in;
in vec4 c_color[];
out vec4 v_color;
uniform vec4 g_shared;
void main(){ gl_Position = gl_in[0].gl_Position * gl_TessCoord.x + gl_in[1].gl_Position * gl_TessCoord.y + gl_in[2].gl_Position * gl_TessCoord.z; v_color = c_color[0] + g_shared; }
)glsl"},
    {"points to triangles", 3, R"glsl(#version 450
layout(triangles) in;
layout(triangle_strip, max_vertices = 3) out;
in vec4 v_color[];
out vec4 v_missing;
void main(){ for (int k = 0; k < 3; ++k) { gl_Position = gl_in[k].gl_Position; v_missing = v_color[k]; EmitVertex(); } EndPrimitive(); }
)glsl"},
    {"compute", 5, R"glsl(#version 450
layout(local_size_x = 8, local_size_y = 4) in;
layout(binding = 0, rgba16f) uniform image2D g_target;
layout(binding = 3) uniform sampler2D g_source;
layout(std430, binding = 1) buffer Out { uint total; };
uniform vec4 g_params[2];
uniform uvec2 g_size;
void main(){ imageStore(g_target, ivec2(gl_GlobalInvocationID.xy), texture(g_source, vec2(gl_GlobalInvocationID.xy) / vec2(g_size)) * g_params[1]); atomicAdd(total, 1u); }
)glsl"},
};
static const char *const UNIFORM_NAMES[] = {"g_rows", "g_rows[0]", "g_rows[4]", "g_rows[5]", "g_rows[", "g_rows[2", "g_rows[]", "g_rows[1].x", "g_pairs[2]", "g_matrix", "g_shared", "g_list[6]", "g_list[99999999999]", "g_steps", "g_count", "g_on", "g_tint",
    "g_switches", "g_after", "g_first", "g_numbers[1]", "g_offset", "g_far[8]", "g_near", "g_params[1]", "g_size", "g_level", "g_scale", "g_blur", "loose", "", "[0]", "eye", "gl_Position", "g_consts[2]"};
