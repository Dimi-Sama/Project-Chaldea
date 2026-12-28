#version 450
layout(set=0,binding=0) uniform DrawUniform { vec4 rgba; } draw_uniform;
layout(set=0,binding=1) uniform sampler2D color_texture;
layout(location=0) in vec2 uv;
layout(location=1) in vec4 tint;
layout(location=0) out vec4 color;
void main() { color = texture(color_texture, uv) * tint * draw_uniform.rgba; }
