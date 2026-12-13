// SPDX-License-Identifier: Apache-2.0
package io.github.rehaancubess.joyframe.vulkan

import io.github.rehaancubess.joyframe.render.gpu.*
import io.github.rehaancubess.joyframe.render.math.Vec3

internal const val VERTEX_FLOATS = 8
internal const val DRAW_FLOATS = 28
internal const val FRAME_FLOATS = 48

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
    val vertices = FloatArray(Math.multiplyExact(vertexCount, VERTEX_FLOATS))
    val indices = IntArray(indexCount)
    for ((id, slice) in slices) {
        val mesh = assets.meshes.getValue(id)
        mesh.positions.forEachIndexed { i, position ->
            val offset = (slice.baseVertex + i) * VERTEX_FLOATS
            val normal = mesh.normals[i]
            val uv = mesh.textureCoordinates.getOrNull(i)
            vertices[offset] = position.x
            vertices[offset + 1] = position.y
            vertices[offset + 2] = position.z
            vertices[offset + 3] = normal.x
            vertices[offset + 4] = normal.y
            vertices[offset + 5] = normal.z
            vertices[offset + 6] = uv?.x ?: 0f
            vertices[offset + 7] = uv?.y ?: 0f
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
    val textureId: String?,
)

internal fun collectDraws(frame: GpuSceneFrame, camera: GpuCamera): List<FlatDraw> {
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
            val modelMatrix = GpuDrawMatrices.model(world, part.localTransform)
            for (primitive in mesh.primitives) {
                if (primitive.indexCount == 0) continue
                require(primitive.indexCount % 3 == 0) { "Vulkan backend requires triangles" }
                val material = frame.assets.materials.getValue(
                    part.materialSlot?.let(instance.materials::getValue) ?: primitive.materialId)
                val variant = materialVariant(material, opacity)
                val color = material.baseColor
                require(material.albedo == null || mesh.textureCoordinates.isNotEmpty()) {
                    "Textured material override requires mesh UVs"
                }
                val push = modelMatrix.copyOf(DRAW_FLOATS)
                push[16] = color.red
                push[17] = color.green
                push[18] = color.blue
                push[19] = color.alpha * opacity
                push[20] = material.emissive.red * material.emissiveStrength
                push[21] = material.emissive.green * material.emissiveStrength
                push[22] = material.emissive.blue * material.emissiveStrength
                push[23] = flash
                push[24] = material.roughness.coerceIn(0.05f, 1f)
                push[25] = material.metallic.coerceIn(0f, 1f)
                push[26] = if (material.isBubble) 1f else 0f
                val item = FlatDraw(part.meshId, primitive.firstIndex, primitive.indexCount, push,
                    variant.blend, variant.cull, variant.depthWrite, distance, material.albedo)
                if (variant.blend == 0) opaque.add(item) else transparent.add(item)
            }
        }
    }
    transparent.sortByDescending { it.distance }
    return opaque + transparent
}


/** std140 layout: mat4 + eight vec4s. Each eye has its own immutable-in-flight slot. */
internal fun frameUniforms(frame: GpuSceneFrame, camera: GpuCamera, vp: FloatArray): FloatArray {
    require(vp.size == 16)
    val out = vp.copyOf(FRAME_FLOATS)
    fun vector(offset: Int, v: Vec3, w: Float = 0f) {
        out[offset] = v.x; out[offset + 1] = v.y; out[offset + 2] = v.z; out[offset + 3] = w
    }
    fun color(offset: Int, c: PackedColor, scale: Float = 1f) {
        out[offset] = c.red * scale; out[offset + 1] = c.green * scale; out[offset + 2] = c.blue * scale
    }
    val environment = frame.environment
    val key = frame.lights.firstOrNull()
    val fill = frame.lights.getOrNull(1)
    vector(16, camera.eye)
    color(20, environment.ambientColor, environment.ambientIntensity)
    vector(24, key?.direction ?: Vec3(0f, -1f, 0f))
    color(28, key?.color ?: PackedColor.White, key?.intensity ?: 1f)
    vector(32, fill?.direction ?: Vec3.UP)
    color(36, fill?.color ?: PackedColor.Black, fill?.intensity ?: 0f)
    color(40, environment.fogColor)
    out[44] = environment.fogStart
    out[45] = environment.fogEnd
    return out
}
