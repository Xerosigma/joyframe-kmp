// SPDX-License-Identifier: Apache-2.0
package io.github.rehaancubess.joyframe.render

import io.github.rehaancubess.joyframe.render.gpu.GpuCamera
import io.github.rehaancubess.joyframe.render.gpu.GpuSceneAssets
import io.github.rehaancubess.joyframe.render.gpu.GpuSceneFrame
import io.github.rehaancubess.joyframe.render.gpu.PackedColor
import io.github.rehaancubess.joyframe.render.gpu.SceneEnvironment
import io.github.rehaancubess.joyframe.render.gpu.SkyConfig
import io.github.rehaancubess.joyframe.render.math.Vec3
import kotlin.test.Test
import kotlin.test.assertContentEquals
import kotlin.test.assertEquals
import kotlin.test.assertTrue

class SkyRenderTest {
    // Opt in on a macOS host with a working CGL context, as required by OffscreenRenderer.
    @Test
    fun optionalSkyOverridesAndReset() {
        if (System.getenv("JOYFRAME_SKY_RENDER_TEST") != "1") return
        val camera = GpuCamera(Vec3.ZERO, Vec3(0f, 0f, -1f),
            verticalFovDegrees = 60f, nearPlane = 1f, farPlane = 100f)
        val frame = GpuSceneFrame(
            GpuSceneAssets("sky-test", emptyMap(), emptyMap(), emptyMap()),
            camera, SceneEnvironment(), emptyList(), emptyList(), 0L, 0f,
        )
        val black = SkyConfig(zenithColor = PackedColor.Black, horizonColor = PackedColor.Black,
            cloudColor = PackedColor.Black, sunStrength = 0f)
        OffscreenRenderer().use { renderer ->
            fun pixels(config: SkyConfig?, seconds: Float = 0f): IntArray =
                renderer.render(frame.copy(environment = frame.environment.copy(sky = config), renderTimeSeconds = seconds), 32, 32)
                    .getRGB(0, 0, 32, 32, null, 0, 32)
            val original = pixels(null)
            assertContentEquals(original, pixels(SkyConfig()))
            assertTrue(pixels(black).all { it and 0x00ffffff == 0 })
            val red = black.copy(horizonColor = PackedColor(0xffff0000.toInt()))
            val centerBelowHorizon = 17 * 32 + 16
            assertEquals(0xff0000, pixels(red)[centerBelowHorizon] and 0x00ffffff)

            val facing = pixels(black.copy(sunStrength = 1f, sunDirection = Vec3(0f, 0f, -1f)))
            val away = pixels(black.copy(sunStrength = 1f, sunDirection = Vec3(0f, 0f, 1f)))
            assertTrue((facing[centerBelowHorizon] and 0xff0000) > (away[centerBelowHorizon] and 0xff0000))
            val blueSun = pixels(black.copy(sunStrength = 1f, sunDirection = Vec3(0f, 0f, -1f),
                sunColor = PackedColor(0xff0000ff.toInt())))
            val bluePixel = blueSun[centerBelowHorizon]
            assertTrue((bluePixel and 0xff) > 0)
            assertEquals(0, bluePixel and 0xffff00)

            val clouds = black.copy(cloudColor = PackedColor.White)
            assertTrue(pixels(clouds.copy(cloudCoverage = 0f)).all { it and 0x00ffffff == 0 })
            assertTrue((pixels(clouds.copy(cloudCoverage = 1f))[16] and 0x00ffffff) > 0)
            val still = clouds.copy(cloudSpeed = 0f)
            assertContentEquals(pixels(still), pixels(still, 120f))
            assertTrue(!pixels(clouds).contentEquals(pixels(clouds, 120f)))
            assertContentEquals(pixels(clouds, 120f), pixels(clouds.copy(cloudSpeed = 2f), 60f))
            assertContentEquals(original, pixels(null))
        }
    }
}
