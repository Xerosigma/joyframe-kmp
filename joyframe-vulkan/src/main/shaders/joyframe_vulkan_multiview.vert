#version 450
#extension GL_EXT_multiview : require
// Generated from mono shader; use tools/generate-vulkan-multiview.mjs.
// SPDX-License-Identifier: Apache-2.0
// Joyframe KMP, Copyright 2026 Rehaan and contributors. See LICENSE and NOTICE.
// Adapted from Joyframe GlShaders.kt for Vulkan by the Xerosigma fork (2026-12-12).
// Port of Joyframe's GlShaders.SCENE_VERTEX; shared water math must stay in sync.
#define WATER_SWELL_TRAINS 5
#define WATER_QUALITY_MEDIUM 1.0
#define WATER_QUALITY_HIGH 2.0
struct Frame {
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
    vec4 skyZenith; vec4 skyHorizon; vec4 skyCloud; vec4 skySun; vec4 skySunColor; vec4 skyCloudMotion;
};
layout(set=0,binding=0,std140) uniform StereoFrame {
    Frame views[2];
} stereoFrame;
#define frame stereoFrame.views[gl_ViewIndex]
layout(location=3) in mat4 instanceModel;
layout(location=7) in vec4 instanceColor;
layout(location=8) in vec4 instanceEmissive;
layout(location=9) in vec4 instanceMaterial;
layout(location=10) in vec4 instanceWater;
layout(location=6) flat out vec4 drawColor;
layout(location=7) flat out vec4 drawEmissive;
layout(location=8) flat out vec4 drawMaterial;
layout(location=9) flat out vec4 drawWater;
#define uViewProjection frame.viewProjection
#define uLightViewProjection frame.lightViewProjection
#define uModel instanceModel
#define uTime frame.fogParams.w
#define uWaterShade instanceWater.x
#define uVortex instanceWater.y
#define uFoam instanceWater.zw
#define uCameraPosition frame.eye
#define uLightDirection frame.keyDirection
#define uLightColor frame.keyColor
#define uFillDirection frame.fillDirection
#define uFillColor frame.fillColor
#define uAmbientColor frame.ambient
#define uFogColor frame.fogColor
#define uFogParams frame.fogParams
#define uShadowParams frame.shadowParams
#define uBaseColor instanceColor
#define uEmissive instanceEmissive
#define uMaterialParams instanceMaterial
#define uWaterWaves frame.waterWaves
#define uWaterShallow frame.waterShallow
#define uWaterDeep frame.waterDeep
#define uWaterOptics frame.waterOptics
#define uWaterDetail frame.waterDetail
#define uWaterLod frame.waterLod
#define uWaterFoam frame.waterFoam
#define uWaterSurf frame.waterSurf
#define uVortexMask frame.vortexMask
#define uVortexSpin frame.vortexSpin
#define uVortexChurn frame.vortexChurn
#define uVortexLook frame.vortexLook
#define uVortexHull frame.vortexHull
#define uVortexDeath frame.vortexDeath
layout(location=0) in vec3 aPosition;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec2 aTexCoord;


















layout(location=0) out vec3 vWorldPosition;
layout(location=1) out vec3 vWorldNormal;
layout(location=2) out vec4 vLightClip;
layout(location=3) out vec2 vTexCoord;

layout(location=4) out float vWaterCrest;

layout(location=5) out float vWaterFade;

vec3 waterWaves(vec2 position, float time) {
    vec3 wave = vec3(0.0);
    const float peak = 0.16;
    for (int index = 0; index < WATER_SWELL_TRAINS; ++index) {
        vec4 train = uWaterWaves[index];
        float phase = dot(position, train.xy) + time * train.z;
        float s = sin(phase);
        float c = cos(phase);
        wave.x += (s + peak * s * s * s) * train.w;
        wave.yz += c * (1.0 + 3.0 * peak * s * s) * train.w * train.xy;
    }
    return wave;
}

void main() {
    drawColor = instanceColor;
    drawEmissive = instanceEmissive;
    drawMaterial = instanceMaterial;
    drawWater = instanceWater;
    vec4 world = uModel * vec4(aPosition, 1.0);
    mat3 basis = mat3(instanceModel);
    mat3 cof = mat3(cross(basis[1],basis[2]), cross(basis[2],basis[0]), cross(basis[0],basis[1]));
    float determinant = dot(basis[0], cof[0]);
    vec3 normal = cof * aNormal * (determinant < 0.0 ? -1.0 : 1.0);
    if (dot(normal,normal) < 1e-20) normal = basis * aNormal;
    vTexCoord = aTexCoord;
    vWaterCrest = 0.0;
    vWaterFade = 1.0;

    if (uVortex > 0.5) {
        float energy = uVortexMask.x;
        vec3 wave = waterWaves(world.xz, uTime);
        world.y += wave.x * energy;
        normal = normalize(normal + vec3(-wave.y * energy, 0.0, -wave.z * energy));
        vWaterCrest = wave.x * uWaterShallow.a;
    } else if (uWaterShade > 0.0) {
        float energy = aTexCoord.x;
        vec3 wave = waterWaves(world.xz, uTime);
        world.y += wave.x * energy;
        vWaterFade = aNormal.x;
        normal = normalize(vec3(-wave.y * energy, 1.0, -wave.z * energy));
        vWaterCrest = wave.x * uWaterShallow.a;
    }

    vWorldPosition = world.xyz;
    vWorldNormal = normal;
    vLightClip = uLightViewProjection * world;
    gl_Position = uViewProjection * world;
}
