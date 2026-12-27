// SPDX-License-Identifier: Apache-2.0
// Modified in the Xerosigma fork: reads the matrix from the front of a longer instance record (2026-12-26).
package io.github.rehaancubess.joyframe.vulkan

import io.github.rehaancubess.joyframe.render.gpu.Bounds3
import kotlin.math.abs

/**
 * Conservative local-box vs Vulkan clip frustum test. Clip inequalities are
 * -w <= x,y <= w and 0 <= z <= w (not OpenGL's -w near plane).
 * Planes are extracted once per view. Transform each plane into mesh-local
 * space, so nested rotation, reflection, nonuniform scale and shear are safe.
 */
internal class VulkanFrustum(viewProjection: FloatArray) {
    private val planes = Array(6) { DoubleArray(4) }

    init {
        require(viewProjection.size == 16)
        for (column in 0 until 4) {
            val i = column * 4
            val x = viewProjection[i].toDouble()
            val y = viewProjection[i+1].toDouble()
            val z = viewProjection[i+2].toDouble()
            val w = viewProjection[i+3].toDouble()
            planes[0][column] = w + x
            planes[1][column] = w - x
            planes[2][column] = w + y
            planes[3][column] = w - y
            planes[4][column] = z
            planes[5][column] = w - z
        }
    }

    /** [model] is a column-major matrix in its first 16 floats; a longer array (an instance record) is fine. */
    fun intersects(bounds: Bounds3, model: FloatArray): Boolean {
        require(model.size >= 16)
        var finite = true
        for (i in 0 until 16) if (!model[i].isFinite()) { finite = false; break }
        val lo = bounds.minimum
        val hi = bounds.maximum
        if (!lo.x.isFinite() || !lo.y.isFinite() || !lo.z.isFinite() ||
            !hi.x.isFinite() || !hi.y.isFinite() || !hi.z.isFinite() ||
            lo.x > hi.x || lo.y > hi.y || lo.z > hi.z ||
            !finite) return true
        val cx = (lo.x.toDouble() + hi.x) * 0.5
        val cy = (lo.y.toDouble() + hi.y) * 0.5
        val cz = (lo.z.toDouble() + hi.z) * 0.5
        val hx = (hi.x.toDouble() - lo.x) * 0.5
        val hy = (hi.y.toDouble() - lo.y) * 0.5
        val hz = (hi.z.toDouble() - lo.z) * 0.5
        for (p in planes) {
            fun local(column: Int): Double {
                val i = column * 4
                return p[0]*model[i] + p[1]*model[i+1] + p[2]*model[i+2] + p[3]*model[i+3]
            }
            val a = local(0); val b = local(1); val c = local(2); val d = local(3)
            val center = a*cx + b*cy + c*cz + d
            val radius = abs(a)*hx + abs(b)*hy + abs(c)*hz
            // Include a relative margin for Float shader arithmetic; uncertain edges stay visible.
            val margin = 1e-5 * (abs(a*cx) + abs(b*cy) + abs(c*cz) + abs(d) + radius + 1.0)
            if (center.isFinite() && radius.isFinite() && center + radius < -margin) return false
        }
        return true
    }
}
