// SPDX-License-Identifier: Apache-2.0
package io.github.rehaancubess.joyframe.render.gpu

import io.github.rehaancubess.joyframe.render.PerspectiveFrustum
import io.github.rehaancubess.joyframe.render.math.Vec3
import kotlin.test.Test
import kotlin.test.assertEquals

class GpuDrawMatricesTest {
    private val camera = GpuCamera(Vec3.ZERO, Vec3(0f, 0f, -1f),
        verticalFovDegrees = 90f, nearPlane = 1f, farPlane = 10f)
    private fun ndc(m: FloatArray, x: Float, y: Float, z: Float): FloatArray {
        val v = floatArrayOf(x, y, z, 1f)
        val out = FloatArray(4) { row -> (0 until 4).sumOf { col ->
            (m[col * 4 + row] * v[col]).toDouble()
        }.toFloat() }
        return FloatArray(3) { out[it] / out[3] }
    }
    private fun near(expected: Float, actual: Float) = assertEquals(expected, actual, 0.0001f)

    @Test fun symmetricVulkanDepthAndY() {
        val m = GpuDrawMatrices.vulkanViewProjection(camera, 1f)
        near(0f, ndc(m, 0f, 0f, -1f)[2])
        near(1f, ndc(m, 0f, 0f, -10f)[2])
        near(-1f, ndc(m, 0f, 2f, -2f)[1])
        near(1f, ndc(m, 2f, 0f, -2f)[0])
    }

    @Test fun asymmetricEyeFrustum() {
        val f = PerspectiveFrustum(-0.8f, 1.2f, -0.5f, 1.1f, 1f, 10f)
        val m = GpuDrawMatrices.vulkanViewProjection(camera, 1f, f)
        near(-1f, ndc(m, -1.6f, 0f, -2f)[0])
        near(1f, ndc(m, 2.4f, 0f, -2f)[0])
        near(1f, ndc(m, 0f, -1f, -2f)[1])
        near(-1f, ndc(m, 0f, 2.2f, -2f)[1])
        near(0f, ndc(m, 0f, 0f, -1f)[2])
        near(1f, ndc(m, 0f, 0f, -10f)[2])
    }

    @Test fun modelPartUsesParentRotationAndScale() {
        val parent = Transform3D(translation = Vec3(2f, 0f, 0f),
            rotation = Vec3(0f, kotlin.math.PI.toFloat() / 2f, 0f), scale = Vec3(2f, 2f, 2f))
        val m = GpuDrawMatrices.model(parent, Transform3D(translation = Vec3(1f, 0f, 0f)))
        near(2f, m[12])
        near(0f, m[13])
        near(-2f, m[14])
    }
}
