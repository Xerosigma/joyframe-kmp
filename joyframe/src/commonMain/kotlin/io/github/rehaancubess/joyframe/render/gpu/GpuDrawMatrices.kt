// SPDX-License-Identifier: Apache-2.0
package io.github.rehaancubess.joyframe.render.gpu

import io.github.rehaancubess.joyframe.render.PerspectiveFrustum
import io.github.rehaancubess.joyframe.render.math.DepthRange
import io.github.rehaancubess.joyframe.render.math.Mat

/** Backend-neutral access to the renderer's existing transform conventions. */
object GpuDrawMatrices {
    /**
     * Column-major projection * view. Vulkan uses a positive-height viewport,
     * inverted clip-space Y and depth [0, 1].
     */
    fun vulkanViewProjection(camera: GpuCamera, aspect: Float, frustum: PerspectiveFrustum? = null): FloatArray {
        require(aspect.isFinite() && aspect > 0f)
        val view = FloatArray(16)
        val projection = FloatArray(16)
        Mat.lookAt(camera.eye, camera.target, camera.up, view)
        if (frustum == null) {
            require(camera.nearPlane > 0f && camera.farPlane > camera.nearPlane)
            require(camera.verticalFovDegrees > 0f && camera.verticalFovDegrees < 180f)
            Mat.perspective(camera.verticalFovDegrees, aspect, camera.nearPlane,
                camera.farPlane, DepthRange.ZeroToOne, projection)
        } else {
            Mat.perspectiveFrustum(frustum, projection)
            // OpenGL clip z [-w,w] -> Vulkan clip z [0,w].
            for (column in 0 until 4) {
                val i = column * 4
                projection[i + 2] = (projection[i + 2] + projection[i + 3]) * 0.5f
            }
        }
        for (column in 0 until 4) projection[column * 4 + 1] *= -1f
        return multiply(projection, view)
    }

    fun viewBasis(camera: GpuCamera): FloatArray =
        FloatArray(16).also { Mat.lookAt(camera.eye, camera.target, camera.up, it) }

    fun model(instance: Transform3D, local: Transform3D): FloatArray {
        val a = FloatArray(16)
        val b = FloatArray(16)
        val scratch = FloatArray(16)
        Mat.compose(instance, a, scratch)
        Mat.compose(local, b, scratch)
        return multiply(a, b)
    }

    fun multiply(a: FloatArray, b: FloatArray): FloatArray {
        require(a.size == 16 && b.size == 16)
        return FloatArray(16).also { Mat.multiply(a, b, it) }
    }
}
