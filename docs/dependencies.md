# Dependencies and attribution

Joyframe is Apache-2.0. Dependencies are not relicensed by this project.

- Kotlin, kotlinx.coroutines and Compose Multiplatform: JetBrains/Kotlin contributors.
- LWJGL and lwjgl3-awt: their respective authors; platform native bindings.
- JNA: its respective authors; Objective-C/OpenAL interop on desktop macOS.
- Gradle wrapper: Gradle, Inc., Apache-2.0.
- Android and Apple system APIs and browser Web APIs: supplied by their platforms.

## Xerosigma fork: optional Android Vulkan backend

The Vulkan additions and adapted Joyframe shader sources are Apache-2.0, retaining Joyframe's original attribution (Copyright 2026 Rehaan and contributors), the JetBrains template notice and existing Gradle/dependency notices. The port is based on this fork's Joyframe baseline `e7775e8e85f67b81efdbad70b95494cd70d6917a`, including `GlShaders.kt`. The Vulkan shader sources carry explicit provenance and modification notices; the multiview generator preserves them. The optional AAR is configured to include unmodified copies of the repository LICENSE and NOTICE under `assets/joyframe-vulkan/licenses/` and CI checks them byte-for-byte. No third-party shader samples, models, textures or private game assets were imported for this backend. Vulkan is an Android system API; the NDK, CMake and Shaderc are build tools, not relicensed by Joyframe. Native runtime components, if redistributed (including any linked C++ runtime), remain subject to their own applicable licenses and exceptions. Review actual packaged native dependencies and their notices before a public binary release. The module is not published.

Review dependency licenses when bundling an application. Joyframe source contains
no models, textures, recorded audio, store configuration, backend keys or private
gameplay code. The sample geometry, sounds and music are generated in code. The
images under `docs/media/` are renders made with `:sample:captureDemo`.
