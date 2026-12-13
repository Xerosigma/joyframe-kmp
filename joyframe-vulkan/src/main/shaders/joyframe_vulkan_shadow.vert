#version 450
layout(set=0,binding=0,std140) uniform Frame {
    mat4 viewProjection;
    vec4 eye; vec4 ambient; vec4 keyDirection; vec4 keyColor;
    vec4 fillDirection; vec4 fillColor; vec4 fogColor; vec4 fogParams;
    mat4 lightViewProjection;
    vec4 shadowParams;
    vec4 skyForward; vec4 skyRight; vec4 skyUp; vec4 skyFrustum;
    vec4 waterWaves[5];
    vec4 waterShallow; vec4 waterDeep; vec4 waterOptics; vec4 waterDetail;
    vec4 waterLod; vec4 waterFoam; vec4 waterSurf;
    vec4 vortexMask; vec4 vortexSpin; vec4 vortexChurn; vec4 vortexLook;
    vec4 vortexHull; vec4 vortexDeath;
} frame;
layout(push_constant) uniform Draw {
    mat4 model;
    vec4 color; vec4 emissive; vec4 material; vec4 water;
} pc;
layout(location=0) in vec3 position;
void main() { gl_Position = frame.lightViewProjection * pc.model * vec4(position, 1.0); }
