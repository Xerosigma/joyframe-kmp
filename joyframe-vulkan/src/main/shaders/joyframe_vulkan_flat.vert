#version 450
layout(location=0) in vec3 position;
layout(location=1) in vec3 normal;
layout(location=2) in vec2 texCoord;
layout(location=0) out vec3 worldPosition;
layout(location=1) out vec3 worldNormal;
layout(location=2) out vec2 uv;
layout(set=0,binding=0,std140) uniform Frame {
    mat4 viewProjection;
    vec4 eye; vec4 ambient; vec4 keyDirection; vec4 keyColor;
    vec4 fillDirection; vec4 fillColor; vec4 fogColor; vec4 fogParams;
} frame;
layout(push_constant) uniform Draw {
    mat4 model;
    vec4 color;
    vec4 emissiveFlash;
    vec4 material;
} pc;

void main() {
    vec4 world = pc.model * vec4(position, 1.0);
    mat3 basis = mat3(pc.model);
    // Cofactor matrix = inverse transpose * determinant. Avoid singular inverse.
    mat3 cof = mat3(cross(basis[1],basis[2]), cross(basis[2],basis[0]), cross(basis[0],basis[1]));
    float determinant = dot(basis[0], cof[0]);
    vec3 transformed = cof * normal * (determinant < 0.0 ? -1.0 : 1.0);
    worldNormal = dot(transformed,transformed) > 1e-20 ? transformed : basis * normal;
    worldPosition = world.xyz;
    uv = texCoord;
    gl_Position = frame.viewProjection * world;
}
