# Changelog

<!-- SPDX-License-Identifier: Apache-2.0 -->
<!-- Modified in the Xerosigma fork: configurable procedural sky, sun and clouds (2026-12-13). -->
<!-- Modified in the Xerosigma fork: asset banks keep unchanged GPU meshes and textures (2026-12-26). -->

> Xerosigma XR fix (2026): modified to document external GL rendering and asymmetric projection.

## Unreleased

- Xerosigma fork: the XR release workflow builds `0.1.0-alpha04-xr.4`; a manual run on any branch builds the Maven archive as a workflow artifact, and only a manual run on main (or the xr.4 tag) publishes a prerelease.
- Xerosigma fork: the experimental Vulkan renderer plans each frame with reused draw, batch and instance-record objects and arrays instead of allocating them per draw, so a busy scene leaves almost no garbage. Opaque batches within a run are ordered by mesh, primitive, pipeline and texture rather than first appearance.
- Xerosigma fork: the experimental Vulkan renderer draws the configurable `SceneEnvironment.sky`, as GL and Metal do. The frame record grows from 156 to 180 floats.
- Xerosigma fork: `VulkanSceneView` in `joyframe-vulkan` draws an ordinary Android view with the experimental Vulkan renderer: its own instance, device, FIFO swapchain, render pass and two frames in flight, on a render thread of its own. Mono only, no split panes. It reports failure on the main thread so a host can fall back to GL. Not yet compiled or run on a device.
- Xerosigma fork: a new `GpuSceneAssets` key no longer re-uploads the whole bank on GL and Metal. Meshes and textures held as the same object under the same id as in the previous bank keep their GPU copies; only new or replaced ones upload, and only dropped ones are freed. The experimental Vulkan renderer does the same: new meshes go into a new packed allocation, and an allocation less than half in use is packed again. Not yet compiled or run on hardware; see [verification](docs/verification.md).
- Xerosigma fork: experimental, opt-in Android Vulkan external renderer (`joyframe-vulkan`), including textured lighting, sky/water/vortex/foam, directional shadows, staged geometry and textures, mipmaps, instancing, batched submission, stereo multiview and conservative frustum culling. Existing renderer selection stays unchanged; host-owned graphics integration is required. Android build and packaging verified at the implementation checkpoint; GPU parity and performance not yet verified. See [Vulkan integration](joyframe-vulkan/README.md) and [verification](docs/verification.md).
- Xerosigma fork: align Android compile SDK and sample target SDK with documented platform 36; add dedicated native/shader build and artifact checks, including license and notice packaging.

- Optional `SceneEnvironment.sky` overrides procedural sky colors, sun direction/strength/color and cloud coverage/speed on GL and Metal. The default sky is unchanged.

- Android/desktop `ExternalGlRenderer` draws into caller-owned GL framebuffers with optional camera overrides and asymmetric projection. Existing view APIs retain symmetric defaults.

- Android `GameView`/`SplitGameView` draw with 4x MSAA, like iOS, macOS and the browser already do,
  falling back to no antialiasing on a GPU that offers no multisample config. Before, every edge on
  Android was aliased, and badly so when `GameViewOptions` scales the buffer up to a large screen.

## 0.1.0-alpha04 — smooth by default, tilt steering (Maven Central, 28 September 2026)

- `GameViewOptions` on `GameView`/`SplitGameView`, with the source game's measured defaults:
  0.8 render scale on Android, 1920-pixel / 2.07 MP cap on iOS and browsers, 60 Hz on high-refresh
  Android panels, sustained performance mode. `GameViewOptions.Full` renders every native pixel.
- Android `GameView` now draws on a free-running GL thread from a frame mailbox instead of being
  pumped by composition (the change that took the game from 39 to 60 fps on a mid-range phone).
- iOS sizes the Metal drawable explicitly; browsers size the WebGL buffer from the options.
- `FramePacing`/`FramePacingReport`: fps, late-frame %, p95/p99 and worst interval. Lake Lab shows it.
- `DeviceTilt`/`TiltMath` and `ActionInput.tiltSteer`: roll-to-steer from gravity on Android, iOS and
  phone browsers; Lake Lab's "Tilt to steer".
- Audio: loop-volume changes under 0.005 are skipped and `MusicPlayer` fades step at 20 Hz.
- iOS ignores the Simulator's synthetic "Gamepad" stand-in, as the source game does.
- Docs: `why.md` (the measured problems behind the library), `comparison.md`, `vibe-coding.md`,
  and `AGENTS.md` / `CLAUDE.md` for AI coding assistants.

## 0.1.0-alpha03 — the game's feel, couch play and sound (local, not yet released)

- `ChaseCamera`: the source game's damped chase framing, speed-widened lens, cuts and shake.
- `FixedTimestep` for constant-rate physics with interpolated drawing.
- `Buoyancy.pose` (hull rides the drawn swell) and `Whirlpool` pull/swallow physics.
- Whirlpool funnel dishes (`Primitives.whirlpool`, `whirlpoolMaterial`) and lake holes (`WaterHole`).
- `Weather`: camera-following snow, rain and blowing sand, with matching fog.
- `SplitGameView` and `SplitLayout`: up to four panes in one GPU surface on every target.
- `PlatformGamepad.pollAll()`, `GamepadSeats`, full raw buttons/triggers/right stick.
- `KeyBindings` (two players on one keyboard) and `ActionFrame.drive` (steer + throttle incl. triggers).
- Stereo pan on `AudioPlayer.play`, `SpatialMix`/`GpuCamera.hear`, loop volume, and `MusicPlayer` with fades.
- `ModelTurntable`, `turntableCamera`, `modelBounds`, `Primitives.octahedron`.
- `OffscreenRenderer` (desktop macOS) for screenshots and GIFs.
- Lake Lab: Lake / Split screen / Hangar modes, chase toggle, whirlpools, weather, bell buoy,
  generated music, and `:sample:captureDemo`. GitHub Pages workflow for the browser build.
- Behaviour changes: D-pad now moves `ActionFrame.movement`; browser raw `leftStickX` no longer
  includes the D-pad; `AudioBackend.play` gained a pan argument (internal).

## 0.1.0-alpha02 — Lake Lab and consumer APIs (local, not yet released)

- Procedural lake/boat/tree showcase with live settings, code panel and diagnostics.
- Scene builders, mesh primitives, shared input actions, touch stick and GameSession.
- Uniform positive-up raw controller Y (behavior change on Android/browser/GLFW).
- Owned AudioPlayer, readiness/failure/closed states, PCM16 WAV input and cleanup.
- Android sample host, browser executable, iOS framework entry and independent Maven consumer.
- Additional API/lifecycle/audio/scene regression tests. See verification.md for actual runtime coverage.

## 0.1.0-alpha01 — initial extraction (not yet a Central release)

- Shared scene, material, mesh, GLB and water APIs; OpenGL/GLES/WebGL2 and Metal backends.
- Compose game viewport, including offscreen CGL compositing on macOS.
- First-controller arcade mapping and configurable deadzones/sensitivity.
- User-defined PCM sound bank, native bounded cue queues and optional loop.
- Standalone asset-free desktop playground, 18 tests, platform compile CI,
  source-disclosure guard and local/Central publishing configuration.

Experimental: see the platform guide for mapping/rumble limitations, audio
bank lifetime, browser context loss and viewport-overlay restrictions.
