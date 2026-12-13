# Experimental opt-in Android Vulkan backend

Status: experimental source checkpoint. Eight isolated Kotlin/JVM smoke cases passed at the textured/lighting checkpoint. See ../docs/verification.md for exact tested revisions. No verified Android build or device run. Default OpenGL/Metal/WebGL remain unchanged.

Enable with `-Pjoyframe.vulkan=true`, then `./gradlew -Pjoyframe.vulkan=true :joyframe-vulkan:assembleDebug`. Requires Android SDK 37, NDK, CMake and Android shader compiler. Android ARM64/x86_64 only. Not published to Maven; for local integration use the optional project and explicit application dependency.

Consumes the existing GpuSceneFrame and immutable GpuSceneAssets. The host owns the physical/logical device, graphics queue and family, render pass (one color + depth attachment, matching samples), image ownership, command buffer begin/end, clears, queue submission and XR session. Clear depth to 1. The graphics queue must be externally synchronized during create and prepareAssets (texture upload submits and waits on the queue).

Call prepareAssets before recording, then render in an inline compatible render pass with a unique frameSlot for each in-flight eye/view. Slot reuse requires the prior GPU work to be finished and old executable command buffers to be reset/discarded. Use separate slots for left and right eyes; 4 slots default allows two stereo frames in flight. The host must retire all references to old resources before replacing an asset cache or closing the renderer. Do not reset slots while queued work uses them. All calls on one owning thread. Render failure means abort/discard recording; device loss requires host teardown.

OpenXR graphics binding (XR_KHR_vulkan_enable2), image acquire/wait/release, session recreation and GLES fallback belong in a separate Descention adapter. No Descention changes included. No automatic fallback after a Vulkan session has started.

Implemented in source: packed indexed vertex/normal/UV banks, model transforms and material overrides, RGBA texture staging into device-local optimal images, white fallback, per-view UBOs and per-draw push constants (112 bytes), depth, blend/cull pipeline variants, transparency ordering, ambient/key/fill lighting, roughness/metallic specular, emissive/hit flash, basic bubble rim and fog. Texture sampling has one mip level; geometry is still host-visible. Lighting approximates the existing GL shader but exact exposure, fog density, special water/foam, sky, shadows and color-space parity are unverified. No multiview or frustum culling yet. One texture descriptor pool per texture and one blocking upload per texture are intentionally simple first implementations, not performance targets.

Next: Android native build and shader packaging; render/readback validation; OpenXR host; compare GLES images, port sky/shadow/water, add mipmaps, batch uploads and draws, device-local geometry staging, multiview and Quest profiling. Keep existing backends unchanged.
