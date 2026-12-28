# Verification

<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Modified in the Xerosigma fork: configurable procedural sky, sun and clouds (2026-12-13). -->

> Xerosigma XR fix (2026): modified to document external GL rendering and asymmetric projection.

## Experimental Android Vulkan (unreleased, opt-in)

API compatibility follow-up: Android's Vulkan 1.1 physical-device query exports were introduced at API 28, so resolve them dynamically only for the opt-in stereo path rather than creating a hard loader dependency in the API 26 mono module. Source: https://android.googlesource.com/platform/frameworks/native/+/refs/heads/android13-qpr3-s4-release/vulkan/libvulkan/libvulkan.map.txt. At the pre-reconciliation head `2996d9ab1899fe7c01e4c0f365bc61356307f059`, [PR CI](https://github.com/Xerosigma/joyframe-kmp/actions/runs/49069417360) passed Android compilation, shader packaging, unit tests and the mono/stereo software Vulkan execution gate. The merged branch requires fresh CI.

Added a Linux software-Vulkan execution gate using the production JNI C++ source, actual SPIR-V from the Android AAR, Khronos core/synchronization validation and pixel readback. Covers both mono and two-layer multiview, batched textured/mipmapped geometry, opaque instancing, depth/alpha compositing, sky and shadow pass recording, and reuse of the same retired frame slot. The gate passed at the pre-reconciliation head identified above. This is not Quest hardware validation.

Native review checkpoint: matched the GL alpha-channel blend equation, checked physical graphics-queue/sample-count/multiview capabilities and documented UNORM color encoding and host obligations. These changes require fresh CI and execution evidence. Earlier source/build verification is not GPU runtime evidence.

Xerosigma fork verification additions. Latest completed implementation verification: `803d38682dd4ba1bd98672a2e0cb085094cbe193` (2026-12-12 America/Chicago). Both [push CI](https://github.com/Xerosigma/joyframe-kmp/actions/runs/49063989892) and [PR CI](https://github.com/Xerosigma/joyframe-kmp/actions/runs/49063995488) passed on Ubuntu/JDK 17, Android SDK 36, NDK 28.2.13676358 and CMake 3.22.1: generated shader consistency, `:joyframe-vulkan:assembleDebug`, `:joyframe-vulkan:testDebugUnitTest`, all nine SPIR-V shader magic checks and both ABI ELF magic checks, and AAR upload. Standard Verify toolkit runs 49063989904 and 49063995413 were canceled, so cross-platform regression is still outstanding. No runtime Vulkan execution, visual parity, validation-layer or headset profiling evidence. These results apply to the implementation SHA above, not the subsequent license/documentation checkpoints.

At frustum/texture checkpoint `1ac9be44c4e4409d97ae8250156d8d9c078d08b9`, 17 isolated Kotlin/JVM smoke cases passed with exact planner/frustum blobs `90d46b5e3f516e51510422ff92f9deda2af8d9a7` and `e3eb0c61c61e99543914bfefc431851fd9c4b0fd`; shared scene/math/water sources retained. New cases covered bounded texture grouping, transformed frustum bounds and stereo visibility/offscreen shadows/water. The completed CI results above supersede earlier pending build statements for the earlier revisions below.

License checkpoint `bfe04c43e084ed6dde88bb65c5134b209b5769ee` retains the baseline root LICENSE and NOTICE and adds matching copies for the Vulkan AAR, shader attribution and modification notices, and CI byte-equality checks for packaged notices. New packaging check not yet verified at time of this record.


CI follow-up: run 49063731466 at `6b3299a` successfully installed SDK 36, NDK and CMake, but AGP failed during shader task creation because `glslc.dir` was absent. Configure the compiler directory in untracked local.properties as documented by the AGP 9 release notes (https://developer.android.com/build/releases/agp-9-0-0-release-notes). No native compilation result yet.

Frustum culling source checkpoint: transformed local bounds against Vulkan clip planes, union of both eye frusta, conservative water bypass, separate color/shadow visibility and no shadow records when the prepass is disabled. Added focused planner tests; execution evidence pending.

Texture upload batching source checkpoint: shared staging allocation and fenced command submission per bounded group, transactional native publication, and planner coverage for byte/count limits and oversized inputs. Native build/run verification pending.

CI checkpoint `3d842af`: PR run 49063204884 failed before Gradle at SDK installation (`Failed to find package 'platforms;android-37'`). Align all three Android modules with AGENTS.md and the existing CI platform 36; the sample also targets 36. No renderer build was attempted in that failed run.

Multiview checkpoint `07bf8f7928a1f466e2594e0b014135be8abf02f3`: the exact current planner blob `ccb7f5b459512d0a434f0a5b2866a4523d9fa892`, with the same verified shared scene/water/math sources and platform quality fixture as the environment checkpoint, passed 14 isolated Kotlin/JVM smoke checks. New cases cover grouped instance offsets and shadow ranges, batch encoding/empty input, and two distinct eye matrices/frusta with a shared shadow matrix. Command: `kotlinc -Xmulti-platform *.kt -d smoke-stereo-classes && kotlin -classpath smoke-stereo-classes io.github.rehaancubess.joyframe.vulkan.SmokeKt`. The push and PR Verify toolkit runs for this head (49063089390 and 49063094450) were canceled; no Android build result. Native compilation, SPIR-V compilation and render tests remain outstanding.

Instancing checkpoint: source adds vertex-rate instance records, native batch calls, state caching and opaque/shadow instancing while keeping ordered draws separate. The exact instancing planner blob e36e75fa88daee412c15a42f47516dd10b4d11c1 passed 13 isolated Kotlin smoke checks (previous 11 plus instance grouping/shadow ranges and native batch encoding/empty input). Native and shader execution unverified.

Resource optimization checkpoint: device-local geometry transfer, persistently mapped frame uniforms and capability-gated mip generation. Native compilation and execution still unverified; earlier Kotlin evidence does not cover these changes.

Environment checkpoint `6d9660d5f276a6900faa9486a7cfda297b780b4c`: isolated Kotlin/JVM smoke harness passed 11 checks. Eight exact committed source blobs verified, including GpuDrawMatrices.kt (`01b5ba19b939a0dfbdaea6a5b2ad0af1319e2a86`), VulkanScenePlan.kt (`915caf5d150bbbec16b8731b30907a24868f3727`), WaterSurface.kt (`8f949ebe918ec5c606b77b71f5d5860227e1693d`), WaterVortex.kt (`2e6a72e55f772e62f6ee45a64e24bdb6d849506c`) and the unchanged scene/math/frustum files. Only defaultWaterQuality was supplied as a platform fixture (High). Compiled with `kotlinc -Xmulti-platform *.kt -d smoke-env-classes` and executed `kotlin -classpath smoke-env-classes io.github.rehaancubess.joyframe.vulkan.SmokeKt`. Passed the previous eight checks plus asymmetric sky/actual water uniform packing, CPU emulation of GLSL wave height/slope versus shared physics with nondefault animation speed, and shadow depth/caster selection. Native C++, GLSL/SPIR-V, Android build and actual GPU output remain unverified. Earlier results are retained below.

Textured/lighting checkpoint `653e4e758f7a83c0c6e0d260dd701d0243a31571`: verified the exact current VulkanScenePlan.kt Git blob `e9335acdd5507ebe6ae72d3b98a550670ed8d721` and the five unchanged shared scene/matrix source blobs. Kotlin/JVM 1.9.0 isolated smoke harness (unused water types stubbed) passed 8 cases: symmetric projection, asymmetric projection, parent/local composition, packed mesh offsets, material variants, draw sorting/overrides, frame uniform layout, and texture/material attributes. The Android-facing renderer, native C++ and GLSL have not been built or executed; these are not Gradle/JUnit or GPU tests. The prior six-case result is preserved below.

Source checkpoint: no Android SDK/NDK, Gradle or Vulkan shader compiler available in the development sandbox. Default builds do not include the new module.

- At implementation head `a9efe4c1a778f67733be2295733a7c0d25326c99`, reconstructed and verified Git blob hashes for the exact committed GpuDrawMatrices, VulkanScenePlan, GpuScene, Mat, Vec3 and PerspectiveFrustum source files. Compiled these with Kotlin/JVM 1.9.0 and placeholder water-only types (unused by the Vulkan planner) plus an isolated smoke harness: `kotlinc *.kt -include-runtime -d smoke.jar && java -jar smoke.jar`.
- PASS: symmetric depth/Y mapping, asymmetric eye-frustum edges/depth, parent/local transforms, packed mesh offsets/local indices, faded material variants, and opaque/transparent ordering with material overrides and visibility. These are six equivalent smoke cases, not a run of the Gradle/JUnit suites.
- Native C++/JNI build, shader packaging, validation-layer render/readback, default-platform regression builds and Quest device verification are pending. See `joyframe-vulkan/README.md` for host obligations and feature gaps.


## Unreleased — Android 4x MSAA

Checked on 9 October 2026, macOS / JDK 17:

- 56 desktop tests (library and sample) passed; the library compiled for desktop, Android, Wasm and
  iOS simulator.
- Fire TV Stick (AFTSSS, Fire OS 7.7 / Android 9, MediaTek MT8695 with PowerVR GE8300), in a
  Joyframe game drawing a 1600x900 buffer for a 1080p TV. The device granted the 4x config. Presented
  frames read from SurfaceFlinger held 30.0 fps at a 30 fps cap, early and 75 s into a round, the same
  as without MSAA, and screenshots showed smooth edges where they had been stair-stepped. That run used
  an app-side GLSurfaceView with this same config chooser around Joyframe's renderer; the library
  build with the change compiled but has not itself been run on the device.

## Alpha04 — smooth-by-default views and tilt

- **Maven Central:** released through the GitHub release workflow (signed on a macOS runner;
  12 of 12 components validated) and published on 28 September 2026. About 20 minutes later a
  separate project whose only repositories were Maven Central and Google resolved
  `io.github.rehaancubess:joyframe:0.1.0-alpha04` (desktop variant) with `--refresh-dependencies`
  and passed its 3 tests.
Local checks on 28 September 2026, macOS / JDK 17 / Kotlin 2.3.20:

- 51 library desktop tests passed (new: render sizing against the game's measured iPhone case,
  frame pacing windows and late-frame counting, tilt math, neutral/flip/wrap handling, tilt into
  drive). The library compiled for desktop, Android, Wasm and iOS simulator; the sample built for
  desktop, browser and as an Android APK.
- iOS simulator: Lake Lab ran with the capped Metal drawable in Lake and Split screen, and the new
  diagnostics read 60.0 fps, 0.0% late, worst 16.6 ms in split screen (simulator, not a device
  benchmark). The simulator stand-in pad filter was added after that run and not re-checked on screen.
- The Android render loop, 60 Hz hold and sustained-mode code are ported from the source game,
  where they were measured on a Snapdragon 730G phone. **This library build has not run on an
  Android device yet**, and tilt has not run on any device. See `device-testing.md`.

## Alpha03 — camera, split screen, controllers, weather and sound

Local checks on 28 September 2026, macOS / JDK 17 / Kotlin 2.3.20:

- 45 library desktop tests and 5 sample tests passed. New coverage: chase camera
  framing, damping, cuts and shake; fixed-step counting and caps; buoyancy against the
  swell; whirlpool pull, swirl direction and swallow; lake holes and funnel geometry
  (including the dish staying above the lake across the hole edge); split layouts
  without overlap; weather placement and near-lens fade; model bounds and turntable
  framing; controller seats across disconnects; two-player key bindings and trigger
  throttle; spatial pan and fade; audio pan, loop volume and coalesced state syncs.
- Built: Android sample APK, browser distribution, iOS simulator framework **linked**,
  iOS device sample compiled. Library compiled for desktop, Android, Wasm and iOS.
- Staged 0.1.0-alpha03 Maven artifacts; the independent `consumer-check` (2 tests,
  including the new APIs) passed, and the sample compiled for desktop and browser
  against the staged artifact.
- Offscreen macOS renders (`:sample:captureDemo`) were inspected: overview, chase,
  split screen, snow, rain, sand, a whirlpool close-up and the hangar. Two defects
  found this way were fixed: the lake's hole edge showed through the whirlpool dish,
  and weather particles filled the view near the lens.
- Browser (built-in Chromium): the page loads; overview renders; the C key switches
  to the chase camera; Split screen shows two panes; Hangar shows the boat on its turntable.
  Held-key driving could not be exercised by the test tool (it sends instant taps);
  boat handling is covered by unit tests and the rendered animation instead.

- iOS simulator (iPhone 17 Pro, iOS 26), through `tools/ios-simulator/run.sh`: Lake Lab
  launched and rendered with Metal; touch-stick sailing, the chase camera, **split screen
  (the new single-pass Metal path) at runtime**, and the Hangar all worked, and a local
  GLB loaded from bundled Compose resources. This found that the UI ignored safe areas
  (header under the Dynamic Island); fixed with `WindowInsets.safeDrawing`, which
  Android's enforced edge-to-edge needs too.
- `:sample:windowsJar` was checked to contain the Windows x64 Skia, LWJGL and GLFW
  natives, and the same jar ran on macOS (window opened, audio ready, no errors).
  It has **not** been run on Windows.

Not verified: any physical phone, tablet or controller; Windows or Linux at all; two
real controllers at once; audible output, including pan and music; Android split screen
at runtime; performance with weather on mobile GPUs. See `device-testing.md`.

## Alpha02 — Lake Lab and owned APIs

Local checks on 22 September 2026, macOS / JDK 17 / Kotlin 2.3.20:

- 32 library desktop tests and 2 sample desktop tests passed. New coverage includes
  input normalization/edges, quick keyboard taps, pause/resume, model fitting,
  mesh builders, WAV validation and audio failure/close-during-preload cleanup.
- Desktop sample packaged; Android sample debug APK built; Wasm browser distribution built;
  iOS device sample compiled and iOS ARM64 simulator framework **linked**, not just compiled.
- Maven artifacts for all library targets staged locally. The standalone `consumer-check`
  passed its integration test without a project dependency (35 total tests across the
  three builds). The final desktop/browser/Android/iOS showcase builds also passed
  with `-Pjoyframe.usePublished=true`, consuming the locally staged Maven artifact.
- Native macOS preview rendered the lake, border trees and actual locally injected textured boat.
  Audio reported Ready. Its automated window session remained backgrounded; the complete
  gameplay interaction smoke test below was performed in the browser instead.
- Browser preview visually rendered the same imported boat/water. Drag steering changed
  boat coordinates; pause froze them despite further drag; reset returned to 0,0;
  resume and horn were exercised. Audio changed from AwaitingGesture to Ready.
  Keyboard P paused the game after pointer focus. Narrow layout was visibly checked.
  Audibility itself was not verified.
- Found and fixed a real browser integration error: ComposeViewport must own a dedicated
  div, not body, so its shadow root does not hide the WebGL canvas.
- Public-source audit passed. Preview GLB is opt-in and staged only under ignored build
  outputs. A build without the property was checked to remove it from the browser distribution.

Not yet verified: physical Android/iOS devices, Windows/Linux runtime, physical gamepads,
audible output, memory stability under repeated native scene recreation, browser context-loss
recovery, or an independently signed iOS sample app. No public release/upload was performed.
The original game's existing device coverage is not proof of this new host's coverage.

Known warnings remain: expect/actual beta declarations and duplicate native
Compose/AndroidX metadata names. They did not prevent the simulator framework link.

## Alpha01 — initial extraction

Local checks on 22 September 2026, macOS / JDK 17 / Kotlin 2.3.20:

- **18 desktop-executed tests passed**, no skipped or failing tests: frame timing,
  input mapping, PCM encoding, scene validation, water derivatives, depth ranges,
  GLB geometry/material/texture decoding and malformed data, queued-audio
  non-blocking calls, stop invalidation and foreground/loop state.
- Desktop sample Kotlin compilation passed.
- Android Debug, Kotlin/Wasm, iOS simulator ARM64 and iOS device ARM64 compilation
  passed. All target publications, including iOS x64, generated locally.
- Maven POMs, source artifacts and platform artifacts generated under ignored
  `build/staging`. No Central upload or signing was performed by these checks.
- The packaged macOS playground was visually tested: scene and Compose controls
  are both visible, rotation updates the geometry, and pause/resume updates the
  UI and rendering. The sound button was exercised without an observed crash.
  Runtime startup reached the macOS OpenAL mixer. Audibility and physical
  controller behaviour have not been verified for this extraction.

The unit tests do not render through a GPU; the separate macOS smoke test does.
Neither proves visual correctness or performance on a phone or browser. New view hosts still
need physical-device background/resume, disposal, resize and overlay testing.

Known build warnings: Kotlin expect/actual classes remain beta; native metadata
resolution reports duplicate Compose/AndroidX unique names. They did not fail
compilation, but full native app linking is a separate check not covered above.

Local macOS packaging used the installed Homebrew JDK with
`-Pcompose.desktop.packaging.checkJdkVendor=false`. LWJGL/JNA require the
`jdk.unsupported` module in the packaged runtime; the sample declares it.

Before a stable release, run the independent sample on Android, iOS, macOS,
Windows/Linux and browsers with real controllers, and record exact versions and
outcomes here. Do not substitute the original private app's results.

### External GL renderer (unreleased)

Projection regression tests and an opt-in desktop GL smoke test (two caller-owned targets, near clipping, camera override, sky and lifecycle) are included. Run the latter with JOYFRAME_EXTERNAL_GL_TEST=1 on a compatible desktop GL host; ordinary runs do not exercise the GPU fixture. Full Gradle compile/test, actual GPU execution, Android and headset validation remain pending. No device results are claimed.

### Configurable procedural sky (unreleased)

Common configuration tests and an opt-in desktop pixel test cover defaults,
independent overrides, sun direction/strength/color, cloud coverage/speed and
reset. Run the pixel test with `JOYFRAME_SKY_RENDER_TEST=1` on macOS. Full Gradle
compilation and GPU verification remain pending for the amended change.

### Asset reuse across cache keys (unreleased)

GL, Metal and Vulkan keep a mesh's or texture's GPU copy when the next bank holds the same object under the same id. Written without compiling or running: no Gradle build, test or GPU result is claimed. Check on device that switching banks uploads only new parts and that nothing drawn from a kept mesh or texture is missing.

### Vulkan surface view (unreleased)

`VulkanSceneView` and its native Surface host were written without a local build. Android CI compiles the native code for both ABIs; no device run, image comparison or performance result is claimed.
