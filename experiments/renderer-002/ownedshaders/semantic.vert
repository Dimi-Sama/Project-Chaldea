#version 450
layout(location=0) in vec3 position;
layout(location=1) in vec2 texcoord;
layout(location=2) in vec4 vertex_color;
layout(location=0) out vec2 uv;
layout(location=1) out vec4 tint;
void main() {
    gl_Position = vec4(position.x, -position.y, position.z, 1.0);
    uv = texcoord;
    tint = vertex_color;
}
