// SPDX-License-Identifier: Apache-2.0
import { readFileSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

const shaders = new URL('../joyframe-vulkan/src/main/shaders/', import.meta.url);
const pairs = [
    ['joyframe_vulkan_flat.vert', 'joyframe_vulkan_multiview.vert'],
    ['joyframe_vulkan_flat.frag', 'joyframe_vulkan_multiview.frag'],
    ['joyframe_vulkan_sky.frag', 'joyframe_vulkan_sky_multiview.frag'],
];
const replace = (s, before, after) => {
    if (!s.includes(before)) throw new Error('Shader ABI changed: ' + before);
    return s.replace(before, after);
};
let bad = false;
for (const [source, output] of pairs) {
    let s = readFileSync(new URL(source, shaders), 'utf8');
    s = replace(s, '#version 450\n', '#version 450\n#extension GL_EXT_multiview : require\n// Generated from mono shader; use tools/generate-vulkan-multiview.mjs.\n');
    s = replace(s, 'layout(set=0,binding=0,std140) uniform Frame {', 'struct Frame {');
    s = replace(s, '} frame;', '};\nlayout(set=0,binding=0,std140) uniform StereoFrame {\n    Frame views[2];\n} stereoFrame;\n#define frame stereoFrame.views[gl_ViewIndex]');
    const file = fileURLToPath(new URL(output, shaders));
    if (process.argv.includes('--check')) {
        if (readFileSync(file, 'utf8') !== s) { console.error('Stale multiview shader: ' + output); bad = true; }
    } else writeFileSync(file, s);
}
if (bad) process.exitCode = 1;
