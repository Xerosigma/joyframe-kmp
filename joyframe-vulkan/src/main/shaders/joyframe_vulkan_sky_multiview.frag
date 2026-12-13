#version 450
#extension GL_EXT_multiview : require
// Generated from mono shader; use tools/generate-vulkan-multiview.mjs.
// SPDX-License-Identifier: Apache-2.0
// Joyframe KMP, Copyright 2026 Rehaan and contributors. See LICENSE and NOTICE.
// Adapted from Joyframe GlShaders.kt for Vulkan by the Xerosigma fork (2026-12-12).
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
};
layout(set=0,binding=0,std140) uniform StereoFrame {
    Frame views[2];
} stereoFrame;
#define frame stereoFrame.views[gl_ViewIndex]
layout(location=0) in vec2 vNdc;










layout(location=0) out vec4 fragColor;

float saturate(float value) { return clamp(value, 0.0, 1.0); }

float skyHash(vec2 p) {
    p = fract(p * vec2(127.31, 311.7));
    p += dot(p, p + 34.53);
    return fract(p.x * p.y);
}

float skyNoise(vec2 p) {
    vec2 cell = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = skyHash(cell);
    float b = skyHash(cell + vec2(1.0, 0.0));
    float c = skyHash(cell + vec2(0.0, 1.0));
    float d = skyHash(cell + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

void main() {
    float sx = mix(frame.skyFrustum.x, frame.skyFrustum.y, vNdc.x * 0.5 + 0.5);
    float sy = mix(frame.skyFrustum.z, frame.skyFrustum.w, 0.5 - vNdc.y * 0.5);
    vec3 direction = normalize(frame.skyForward.xyz + frame.skyRight.xyz * sx + frame.skyUp.xyz * sy);
    float height = saturate(direction.y * 1.25);
    vec3 color = mix(vec3(234.0,248.0,255.0)/255.0, vec3(75.0,184.0,248.0)/255.0, pow(height, 0.62));
    vec3 sunDir = normalize(vec3(0.38, 1.0, 0.22));
    float sun = pow(saturate(dot(direction, sunDir)), 72.0);
    float halo = pow(saturate(dot(direction, sunDir)), 8.0);
    color += vec3(1.0, 0.93, 0.72) * sun * 0.95 + vec3(1.0, 0.82, 0.45) * halo * 0.18;

    if (direction.y > 0.015) {
        vec2 deck = direction.xz / direction.y * 0.6 + frame.skyUp.w * vec2(0.010, 0.004);
        float noise = skyNoise(deck) * 0.54 + skyNoise(deck * 2.13) * 0.29 + skyNoise(deck * 4.37) * 0.17;
        float cover = smoothstep(0.50, 0.76, noise) * smoothstep(0.015, 0.26, direction.y);
        float shading = 0.86 + 0.14 * smoothstep(0.48, 0.82, noise);
        color = mix(color, vec3(253.0,254.0,255.0)/255.0 * shading, cover * 0.94);
    }

    fragColor = vec4(color, 1.0);
}
