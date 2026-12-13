# Experimental opt-in Android Vulkan backend

Status: first source checkpoint, no verified Android build or device run. Default OpenGL/Metal/WebGL remain unchanged.

Enable with `-Pjoyframe.vulkan=true`, then `./gradlew -Pjoyframe.vulkan=true :joyframe-vulkan:assembleDebug`. Requires Android SDK 37, NDK, CMake and Android shader compiler. Android ARM64/x86_64 only. Not published to Maven; for local integration use the optional project and explicit application dependency.

This is a real flat-color triangle renderer using native Vulkan calls, not a GL wrapper. It consumes the same GpuSceneFrame and immutable GpuSceneAssets as Joyframe. Vulkan device, render pass (one color + depth attachment, matching samples), image ownership, command buffer begin/end, clears, synchronization, queue submission and XR session are external. Record in an inline compatible render pass, clear depth to 1, call prepareAssets before recording, then render for each eye with its own camera and asymmetric frustum. Never reuse a command buffer after retiring the resources referenced by it. Host must wait for all affected work and discard/reset old recorded buffers before replacing an asset cache or closing the renderer. Use a single owning thread.

The host should recover by aborting the recording on a render exception. OpenXR graphics binding (XR_KHR_vulkan_enable2), image acquire/wait/release, session recreation and GLES fallback belong in a separate Descention adapter; no change to Descention is included here. No automatic fallback after a Vulkan session has started.

Current scope: shared matrix conventions, Vulkan depth/Y conversion, per-eye cameras, indexed triangle uploads, cache key reuse, model transforms and material overrides, flat RGBA, depth, blend/cull pipeline variants, transparency sorting and native resource teardown. No texture, water, sky, fog, lighting, shadows, multiview, frustum culling, device-local staging or production performance parity yet. Textured/water materials currently render as flat base colors; do not ship this as a full renderer. Pipeline creation is lazy, not optimized for frame-time stability. No validation-layer or headset evidence yet.

Next: build with Android SDK/NDK, validate shader packaging, smoke-test known triangle + depth + winding using validation layers, implement XR swapchain host, compare scene images against GLES, then texture/descriptors, light and shadow parity, staging/cache retirement, batching and multiview. Keep existing backends unchanged.
