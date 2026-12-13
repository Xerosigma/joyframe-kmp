#version 450
layout(location=0) in vec3 position;
layout(push_constant) uniform Draw { mat4 mvp; vec4 color; } pc;
void main() { gl_Position = pc.mvp * vec4(position, 1.0); }
