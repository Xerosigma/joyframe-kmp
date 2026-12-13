// SPDX-License-Identifier: Apache-2.0
package io.github.rehaancubess.joyframe

import io.github.rehaancubess.joyframe.render.gpu.PackedColor
import io.github.rehaancubess.joyframe.render.gpu.SceneEnvironment
import io.github.rehaancubess.joyframe.render.gpu.SkyConfig
import io.github.rehaancubess.joyframe.render.math.Vec3
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFailsWith
import kotlin.test.assertNull

class SkyConfigTest {
    @Test
    fun skyIsOptionalAndOverridesAreIndependent() {
        val original = SceneEnvironment()
        assertNull(original.sky)
        val defaults = SkyConfig()
        assertNull(defaults.zenithColor)
        assertNull(defaults.horizonColor)
        assertNull(defaults.cloudColor)
        assertNull(defaults.sunDirection)
        assertEquals(1f, defaults.sunStrength)
        assertNull(defaults.sunColor)
        assertEquals(0.5f, defaults.cloudCoverage)
        assertEquals(1f, defaults.cloudSpeed)

        val sunset = defaults.copy(horizonColor = PackedColor(0xffeb8461.toInt()))
        val changed = original.copy(sky = sunset.copy(sunDirection = Vec3(1f, 0.1f, 0f)))
        assertEquals(sunset.horizonColor, changed.sky?.horizonColor)
        assertNull(changed.sky?.zenithColor)
        assertEquals(original, changed.copy(sky = null))
    }

    @Test
    fun cloudSettingsAndSunColorAreIndependent() {
        val blue = PackedColor(0xffaaccff.toInt())
        val sky = SkyConfig(sunColor = blue, cloudCoverage = 0f, cloudSpeed = 0f)
        assertEquals(blue, sky.sunColor)
        assertEquals(0f, sky.cloudCoverage)
        assertEquals(0f, sky.cloudSpeed)
        val storm = sky.copy(cloudCoverage = 1f, cloudSpeed = 2f)
        assertEquals(blue, storm.sunColor)
        assertEquals(1f, storm.cloudCoverage)
        assertEquals(2f, storm.cloudSpeed)
        assertFailsWith<IllegalArgumentException> { SkyConfig(cloudCoverage = -0.1f) }
        assertFailsWith<IllegalArgumentException> { SkyConfig(cloudCoverage = 1.1f) }
        assertFailsWith<IllegalArgumentException> { SkyConfig(cloudCoverage = Float.NaN) }
        assertFailsWith<IllegalArgumentException> { SkyConfig(cloudSpeed = -0.1f) }
        assertFailsWith<IllegalArgumentException> { SkyConfig(cloudSpeed = Float.NaN) }
        assertFailsWith<IllegalArgumentException> { SkyConfig(cloudSpeed = Float.POSITIVE_INFINITY) }
    }

    @Test
    fun sunStrengthAndDirectionAreValidated() {
        assertEquals(0f, SkyConfig(sunStrength = 0f).sunStrength)
        assertEquals(Vec3(0f, -1f, 0f), SkyConfig(sunDirection = Vec3(0f, -1f, 0f)).sunDirection)
        assertFailsWith<IllegalArgumentException> { SkyConfig(sunStrength = -0.1f) }
        assertFailsWith<IllegalArgumentException> { SkyConfig(sunStrength = 1.1f) }
        assertFailsWith<IllegalArgumentException> { SkyConfig(sunStrength = Float.NaN) }
        assertFailsWith<IllegalArgumentException> { SkyConfig(sunDirection = Vec3.ZERO) }
        assertFailsWith<IllegalArgumentException> { SkyConfig(sunDirection = Vec3(Float.POSITIVE_INFINITY)) }
        assertFailsWith<IllegalArgumentException> { SkyConfig(sunDirection = Vec3(Float.NaN)) }
    }
}
