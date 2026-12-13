// SPDX-License-Identifier: Apache-2.0
package io.github.rehaancubess.joyframe.vulkan

import io.github.rehaancubess.joyframe.render.gpu.*
import io.github.rehaancubess.joyframe.render.math.Vec3
import org.junit.Assert.*
import org.junit.Test

class VulkanScenePlanTest {
    private val solid = GpuMaterial("solid", PackedColor(0xff336699.toInt()))
    private val alpha = GpuMaterial("alpha", PackedColor(0x80336699.toInt()), cullMode = GpuCullMode.Back)
    private fun mesh(id: String, offset: Float = 0f) = IndexedMesh(id,
        listOf(Vec3(offset, 0f, 0f), Vec3(offset + 1f, 0f, 0f), Vec3(offset, 1f, 0f)),
        List(3) { Vec3(0f, 0f, 1f) }, emptyList(), listOf(0, 1, 2),
        listOf(MeshPrimitive(0, 3, "solid")), Bounds3(Vec3(offset, 0f, 0f), Vec3(offset + 1f, 1f, 0f)))
    private val assets = GpuSceneAssets("fixture", linkedMapOf("a" to mesh("a"), "b" to mesh("b", 2f)),
        mapOf("solid" to solid, "alpha" to alpha), mapOf("model" to ModelDefinition("model",
            listOf(ModelPart("a", materialSlot = "paint")))))
    private val camera = GpuCamera(Vec3.ZERO, Vec3(0f, 0f, -1f),
        verticalFovDegrees = 90f, nearPlane = 0.1f, farPlane = 100f)

    @Test fun packedBankKeepsLocalIndicesAndOffsets() {
        val bank = packMeshes(assets)
        assertEquals(MeshSlice(0, 0), bank.slices["a"])
        assertEquals(MeshSlice(3, 3), bank.slices["b"])
        assertArrayEquals(intArrayOf(0, 1, 2, 0, 1, 2), bank.indices)
        assertEquals(2f, bank.vertices[9], 0f)
    }

    @Test fun fadingOpaqueUsesAlphaWithoutDepthWrites() {
        assertEquals(MaterialVariant(0, 0, true), materialVariant(solid, 1f))
        assertEquals(MaterialVariant(1, 0, false), materialVariant(solid, 0.4f))
        assertEquals(MaterialVariant(1, 1, false), materialVariant(alpha, 1f))
    }

    @Test fun visibleOpaqueThenFarToNearTransparentWithOverride() {
        fun instance(id: String, z: Float, material: String, visible: Boolean = true): SceneInstance {
            val transform = Transform3D(translation = Vec3(0f, 0f, z))
            return SceneInstance(id, InstanceKind.Dynamic, "model", transform, transform, 1f,
                mapOf("paint" to material), visible = visible)
        }
        val frame = GpuSceneFrame(assets, camera, SceneEnvironment(), emptyList(),
            listOf(instance("near", -2f, "alpha"), instance("solid", -4f, "solid"),
                instance("far", -6f, "alpha"), instance("hidden", -8f, "solid", false)), 0, 0f)
        val vp = GpuDrawMatrices.vulkanViewProjection(camera, 1f)
        val draws = collectDraws(frame, camera, vp)
        assertEquals(listOf(0, 1, 1), draws.map { it.blend })
        assertEquals(listOf(16f, 36f, 4f), draws.map { it.distance })
        assertEquals(128f / 255f, draws[1].push[19], 0.0001f)
    }
}
