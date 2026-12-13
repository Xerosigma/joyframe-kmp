#version 450
// SPDX-License-Identifier: Apache-2.0
// Joyframe KMP, Copyright 2026 Rehaan and contributors. See LICENSE and NOTICE.
// Adapted from Joyframe GlShaders.kt for Vulkan by the Xerosigma fork (2026-12-12).
layout(location=0) out vec2 vNdc;

void main() {
    vec2 corner = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    vNdc = corner * 2.0 - 1.0;
    gl_Position = vec4(vNdc, 1.0, 1.0);
}
