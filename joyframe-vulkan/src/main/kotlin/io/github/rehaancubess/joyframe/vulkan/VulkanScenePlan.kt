// SPDX-License-Identifier: Apache-2.0
package io.github.rehaancubess.joyframe.vulkan

import io.github.rehaancubess.joyframe.render.gpu.*

internal data class MeshSlice(val baseVertex: Int, val firstIndex: Int)
internal data class PackedMeshes(val vertices: FloatArray, val indices: IntArray, val slices: Map<String, MeshSlice>)

/** One immutable vertex/index allocation pair per cache key, with mesh-local indices. */
internal fun packMeshes(assets: GpuSceneAssets): PackedMeshes {
    val slices = LinkedHashMap<String, MeshSlice>()
    var vertexCount = 0
    var indexCount = 0
    for ((id, mesh) in assets.meshes) {
        if (mesh.indices.isEmpty()) continue
        slices[id] = MeshSlice(vertexCount, indexCount)
        vertexCount = Math.addExact(vertexCount, mesh.positions.size)
        indexCount = Math.addExact(indexCount, mesh.indices.size)
    }
    val vertices = FloatArray(Math.multiplyExact(vertexCount, 3))
    val indices = IntArray(indexCount)
    for ((id, slice) in slices) {
        val mesh = assets.meshes.getValue(id)
        mesh.positions.forEachIndexed { i, position ->
            val offset = (slice.baseVertex + i) * 3
            vertices[offset] = position.x
            vertices[offset + 1] = position.y
            vertices[offset + 2] = position.z
        }
        mesh.indices.forEachIndexed { i, index -> indices[slice.firstIndex + i] = index }
    }
    return PackedMeshes(vertices, indices, slices)
}

internal data class MaterialVariant(val blend: Int, val cull: Int, val depthWrite: Boolean)

internal fun materialVariant(material: GpuMaterial, opacity: Float): MaterialVariant {
    val fading = opacity < 0.995f && material.blendMode == GpuBlendMode.Opaque
    val blend = if (fading) 1 else when (material.blendMode) {
        GpuBlendMode.Opaque -> 0
        GpuBlendMode.Alpha -> 1
        GpuBlendMode.Additive -> 2
    }
    val cull = when (material.cullMode) {
        GpuCullMode.None -> 0
        GpuCullMode.Back -> 1
        GpuCullMode.Front -> 2
    }
    return MaterialVariant(blend, cull, material.depthWrite && !fading)
}

internal data class FlatDraw(
    val meshId: String, val first: Int, val count: Int, val push: FloatArray,
    val blend: Int, val cull: Int, val depthWrite: Boolean, val distance: Float,
)

internal fun collectDraws(frame: GpuSceneFrame, camera: GpuCamera, vp: FloatArray): List<FlatDraw> {
    val opaque = ArrayList<FlatDraw>()
    val transparent = ArrayList<FlatDraw>()
    for (instance in frame.instances) {
        if (!instance.visible || instance.opacity <= 0f) continue
        val world = instance.interpolatedTransform()
        val delta = world.translation - camera.eye
        val distance = delta.dot(delta)
        val opacity = instance.opacity.coerceIn(0f, 1f)
        val flash = instance.hitFlash.coerceIn(0f, 1f)
        for (part in frame.assets.models.getValue(instance.modelId).parts) {
            val mesh = frame.assets.meshes.getValue(part.meshId)
            val mvp = GpuDrawMatrices.multiply(vp, GpuDrawMatrices.model(world, part.localTransform))
            for (primitive in mesh.primitives) {
                if (primitive.indexCount == 0) continue
                require(primitive.indexCount % 3 == 0) { "Vulkan flat backend requires triangles" }
                val material = frame.assets.materials.getValue(
                    part.materialSlot?.let(instance.materials::getValue) ?: primitive.materialId)
                val variant = materialVariant(material, opacity)
                val color = material.baseColor
                val push = mvp.copyOf(20)
                push[16] = color.red + (1f - color.red) * flash
                push[17] = color.green + (1f - color.green) * flash
                push[18] = color.blue + (1f - color.blue) * flash
                push[19] = color.alpha * opacity
                val item = FlatDraw(part.meshId, primitive.firstIndex, primitive.indexCount, push,
                    variant.blend, variant.cull, variant.depthWrite, distance)
                if (variant.blend == 0) opaque.add(item) else transparent.add(item)
            }
        }
    }
    transparent.sortByDescending { it.distance }
    return opaque + transparent
}

