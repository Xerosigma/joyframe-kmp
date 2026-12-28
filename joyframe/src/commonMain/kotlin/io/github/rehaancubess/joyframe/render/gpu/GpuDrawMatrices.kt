// SPDX-License-Identifier: Apache-2.0
// Modified in the Xerosigma fork: an allocation-free model matrix for per-frame planners (2026-12-26).
package io.github.rehaancubess.joyframe.render.gpu

import io.github.rehaancubess.joyframe.render.PerspectiveFrustum
import io.github.rehaancubess.joyframe.render.math.DepthRange
import io.github.rehaancubess.joyframe.render.math.Mat
import io.github.rehaancubess.joyframe.render.math.Vec3
import kotlin.math.abs
import kotlin.math.floor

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

    /**
     * Directional shadow projection in the same units as Joyframe's GL backend.
     * Snap the light-space origin to texels, not to the moving eye.
     */
    fun vulkanShadowViewProjection(direction: Vec3, focus: Vec3, size: Int): FloatArray {
        require(size > 0)
        val forward = direction.normalized().let { if (it.length() < 1e-5f) Vec3(0f, -1f, 0f) else it }
        val up = if (abs(forward.y) > 0.985f) Vec3(0f, 0f, 1f) else Vec3.UP
        val extent = 1_250f
        val distance = 2_400f
        val view = FloatArray(16)
        Mat.lookAt(focus - forward * distance, focus, up, view)
        val texel = 2f * extent / size
        view[12] = floor(view[12] / texel + 0.5f) * texel
        view[13] = floor(view[13] / texel + 0.5f) * texel
        val projection = FloatArray(16)
        Mat.orthographic(extent, extent, 1f, distance * 2f, DepthRange.ZeroToOne, projection)
        projection[5] *= -1f
        return multiply(projection, view)
    }

    fun model(instance: Transform3D, local: Transform3D): FloatArray {
        val a = FloatArray(16)
        val b = FloatArray(16)
        val scratch = FloatArray(16)
        Mat.compose(instance, a, scratch)
        Mat.compose(local, b, scratch)
        return multiply(a, b)
    }

    /** Scratch space for the allocation-free [model]; one per thread. */
    class ModelScratch {
        internal val instance = FloatArray(16)
        internal val local = FloatArray(16)
        internal val normal = FloatArray(16)
    }

    /** [model] written into [out] (16 floats), with no allocation. */
    fun model(instance: Transform3D, local: Transform3D, out: FloatArray, scratch: ModelScratch) {
        require(out.size >= 16)
        Mat.compose(instance, scratch.instance, scratch.normal)
        Mat.compose(local, scratch.local, scratch.normal)
        Mat.multiply(scratch.instance, scratch.local, out)
    }

    fun multiply(a: FloatArray, b: FloatArray): FloatArray {
        require(a.size == 16 && b.size == 16)
        return FloatArray(16).also { Mat.multiply(a, b, it) }
    }
}
