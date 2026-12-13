// SPDX-License-Identifier: Apache-2.0
package io.github.rehaancubess.joyframe.render.gpu

import io.github.rehaancubess.joyframe.render.math.Vec3

/**
 * Optional overrides for the built-in procedural sky. Null fields keep the original palette
 * and sun position. Colors use RGB; alpha is ignored, just like the built-in sky.
 * [sunDirection] points towards the visual sun in world space, not the direction light travels.
 * [sunStrength] fades both the sun and its glow (0 = hidden, 1 = original strength).
 * [sunColor] overrides the color of both the sun and its glow; null keeps their original colors.
 * [cloudCoverage] ranges from 0 (clear) to 1 (overcast), with 0.5 keeping the original pattern.
 * [cloudSpeed] multiplies cloud motion (0 = still, 1 = original speed). It scales absolute
 * render time, so changing it during playback can shift the cloud pattern.
 * Scene lights, fog, water reflections and custom backgrounds remain independent.
 */
data class SkyConfig(
    val zenithColor: PackedColor? = null,
    val horizonColor: PackedColor? = null,
    val cloudColor: PackedColor? = null,
    val sunDirection: Vec3? = null,
    val sunStrength: Float = 1f,
    val sunColor: PackedColor? = null,
    val cloudCoverage: Float = 0.5f,
    val cloudSpeed: Float = 1f,
) {
    init {
        require(sunStrength in 0f..1f) { "Sun strength must be between 0 and 1" }
        require(cloudCoverage in 0f..1f) { "Cloud coverage must be between 0 and 1" }
        require(cloudSpeed.isFinite() && cloudSpeed >= 0f) { "Cloud speed must be finite and nonnegative" }
        if (sunDirection != null) {
            val length = sunDirection.length()
            require(length.isFinite() && length > 1e-6f) { "Sun direction must be finite and nonzero" }
        }
    }
}
