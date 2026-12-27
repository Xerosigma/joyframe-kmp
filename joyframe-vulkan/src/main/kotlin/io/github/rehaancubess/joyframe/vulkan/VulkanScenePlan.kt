// SPDX-License-Identifier: Apache-2.0
// Modified in the Xerosigma fork: the frame record carries the configurable sky (2026-12-26).
package io.github.rehaancubess.joyframe.vulkan

import io.github.rehaancubess.joyframe.render.gpu.*
import io.github.rehaancubess.joyframe.render.math.Vec3
import io.github.rehaancubess.joyframe.render.PerspectiveFrustum
import io.github.rehaancubess.joyframe.render.water.WaterConfig
import kotlin.math.tan

internal const val VERTEX_FLOATS = 8
internal const val DRAW_FLOATS = 32
internal const val FRAME_FLOATS = 180

/** Where a mesh lives: its offsets in a packed vertex/index allocation, and which allocation ([bank]). */
internal data class MeshSlice(val baseVertex: Int, val firstIndex: Int, val bank: Long = 0L)
internal data class PackedMeshes(val vertices: FloatArray, val indices: IntArray, val slices: Map<String, MeshSlice>)

/** One immutable vertex/index allocation pair per cache key, with mesh-local indices. */
internal fun packMeshes(assets: GpuSceneAssets): PackedMeshes = packMeshes(assets.meshes)

internal fun packMeshes(meshes: Map<String, IndexedMesh>): PackedMeshes {
    val slices = LinkedHashMap<String, MeshSlice>()
    var vertexCount = 0
    var indexCount = 0
    for ((id, mesh) in meshes) {
        if (mesh.indices.isEmpty()) continue
        slices[id] = MeshSlice(vertexCount, indexCount)
        vertexCount = Math.addExact(vertexCount, mesh.positions.size)
        indexCount = Math.addExact(indexCount, mesh.indices.size)
    }
    val vertices = FloatArray(Math.multiplyExact(vertexCount, VERTEX_FLOATS))
    val indices = IntArray(indexCount)
    for ((id, slice) in slices) {
        val mesh = meshes.getValue(id)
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
    val fading = material.baseColor.alpha * opacity < 0.995f && material.blendMode == GpuBlendMode.Opaque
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
    val castsShadow: Boolean,
    val inView: Boolean = true,
)

internal fun collectDraws(
    frame: GpuSceneFrame, camera: GpuCamera,
    frusta: List<VulkanFrustum> = emptyList(), includeShadows: Boolean = true,
): List<FlatDraw> {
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
            val boundsVisible = frusta.isEmpty() || frusta.any { it.intersects(mesh.bounds, modelMatrix) }
            for (primitive in mesh.primitives) {
                if (primitive.indexCount == 0) continue
                require(primitive.indexCount % 3 == 0) { "Vulkan backend requires triangles" }
                val material = frame.assets.materials.getValue(
                    part.materialSlot?.let(instance.materials::getValue) ?: primitive.materialId)
                val variant = materialVariant(material, opacity)
                val color = material.baseColor
                // The vertex shader moves water in world Y; authored bounds need not cover that motion.
                val inView = boundsVisible || material.waterShade > 0f
                val castsShadow = includeShadows && instance.kind != InstanceKind.Effect &&
                    variant.blend == 0 && material.waterShade <= 0f
                if (!inView && !castsShadow) continue
                require(material.albedo == null || mesh.textureCoordinates.isNotEmpty()) {
                    "Textured material override requires mesh UVs"
                }
                val push = modelMatrix.copyOf(DRAW_FLOATS)
                push[16] = color.red + (1f - color.red) * flash
                push[17] = color.green + (1f - color.green) * flash
                push[18] = color.blue + (1f - color.blue) * flash
                push[19] = (color.alpha * opacity).coerceIn(0f, 1f)
                val glow = if (material.albedo != null) flash * 0.9f else 0f
                push[20] = material.emissive.red * material.emissiveStrength + glow
                push[21] = material.emissive.green * material.emissiveStrength + glow
                push[22] = material.emissive.blue * material.emissiveStrength + glow
                push[23] = if (material.isBubble) 1f else 0f
                push[24] = material.roughness.coerceIn(0.05f, 1f)
                push[25] = material.metallic.coerceIn(0f, 1f)
                push[26] = if (material.emissiveStrength > 0.001f) 0f else 1f
                push[27] = if (material.albedo != null) 1f else 0f
                push[28] = material.waterShade
                push[29] = if (material.isVortex) 1f else 0f
                push[30] = if (material.isFoam) 1f else 0f
                push[31] = instance.foamAge.coerceIn(0f, 1f)
                val item = FlatDraw(part.meshId, primitive.firstIndex, primitive.indexCount, push,
                    variant.blend, variant.cull, variant.depthWrite, distance, material.albedo,
                    castsShadow, inView)
                if (variant.blend == 0) opaque.add(item) else transparent.add(item)
            }
        }
    }
    transparent.sortByDescending { it.distance }
    return opaque + transparent
}


/** std140 layout shared by scene, sky and shadow stages; per-eye immutable-in-flight slot. */
internal fun frameUniforms(
    frame: GpuSceneFrame, camera: GpuCamera, vp: FloatArray,
    aspect: Float = 1f, frustum: PerspectiveFrustum? = null,
    lightVp: FloatArray? = null, shadowSize: Int = 1024,
): FloatArray {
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
    out[46] = 0.88f
    out[47] = frame.renderTimeSeconds
    if (lightVp != null) {
        require(lightVp.size == 16 && shadowSize > 0)
        lightVp.copyInto(out, 48)
        out[64] = 1f / shadowSize
        out[65] = 0.001f
        out[66] = 0.72f
    }
    out[67] = 0.75f

    // Derive sky basis from the very same view matrix as scene geometry.
    val basis = GpuDrawMatrices.viewBasis(camera)
    vector(68, Vec3(-basis[2], -basis[6], -basis[10]))
    vector(72, Vec3(basis[0], basis[4], basis[8]))
    vector(76, Vec3(basis[1], basis[5], basis[9]), frame.renderTimeSeconds)
    val half = tan(camera.verticalFovDegrees * kotlin.math.PI.toFloat() / 360f)
    val horizontal = half * aspect
    fun values(offset: Int, a: Float, b: Float, c: Float, d: Float) {
        out[offset] = a; out[offset + 1] = b; out[offset + 2] = c; out[offset + 3] = d
    }
    values(80, frustum?.leftTan ?: -horizontal, frustum?.rightTan ?: horizontal,
        frustum?.bottomTan ?: -half, frustum?.topTan ?: half)

    val water = frame.water
    check(WaterConfig.SWELL_TRAINS == 5 && WaterConfig.FLOATS_PER_TRAIN == 4)
    water.packSwell(out, frame.renderTimeSeconds, 84)
    color(104, water.shallowColor); out[107] = water.inverseMaximumAmplitude
    color(108, water.deepColor); out[111] = water.depthTint
    values(112, water.fresnelStrength, water.fresnelHardness, water.specularStrength, water.specularSharpness)
    values(116, water.rippleStrength, water.rippleScale, water.rippleSpeed * water.animationSpeed, water.quality.shaderLevel)
    values(120, water.resolvedDetailFadeStart, water.resolvedDetailFadeEnd, water.causticScale, water.causticSpeed * water.animationSpeed)
    values(124, water.foamCrestStart, water.foamCrestEnd, water.foamIntensity, water.causticIntensity)
    values(128, water.shoreFoamEdge, water.shoreFoamSurge, water.chopPatchScale, water.shallowCalm)
    val vortex = frame.vortex
    val surge = frame.vortexSurge
    values(132, vortex.dishEnergy, vortex.dishDepth, vortex.boatInteraction, vortex.throatFraction)
    values(136, vortex.rotationSpeed, vortex.inflowSpeed, vortex.armCount, vortex.spiralTightness)
    values(140, vortex.distortionStrength, vortex.turbulence, vortex.foamAmount, vortex.foamSpeed)
    values(144, vortex.foamBreakup, vortex.centerDarkness, vortex.rippleStrength, vortex.highlightIntensity)
    values(148, surge.hullX, surge.hullZ, surge.hullSuction, 1f / vortex.boatReach.coerceAtLeast(1f))
    values(152, surge.deathX, surge.deathZ, surge.deathEnvelope, vortex.deathIntensity)
    // The configurable sky, as GL and Metal draw it; defaults match their built-in sky.
    val sky = frame.environment.sky
    color(156, sky?.zenithColor ?: SKY_ZENITH)
    color(160, sky?.horizonColor ?: SKY_HORIZON)
    color(164, sky?.cloudColor ?: SKY_CLOUD)
    vector(168, sky?.sunDirection?.normalized() ?: Vec3.ZERO, sky?.sunStrength ?: 1f)
    val sunColor = sky?.sunColor
    if (sunColor != null) { color(172, sunColor); out[175] = 1f }
    values(176, sky?.cloudCoverage ?: 0.5f, sky?.cloudSpeed ?: 1f, 0f, 0f)
    return out
}

private val SKY_ZENITH = PackedColor(0xff4bb8f8.toInt())
private val SKY_HORIZON = PackedColor(0xffeaf8ff.toInt())
private val SKY_CLOUD = PackedColor(0xfffdfeff.toInt())

internal const val BATCH_INTS = 7
internal data class DrawBatch(
    val meshId: String, val first: Int, val count: Int,
    val firstInstance: Int, val instanceCount: Int,
    val blend: Int, val cull: Int, val depthWrite: Boolean, val textureId: String?,
)
internal data class InstancePlan(val instances: FloatArray, val color: List<DrawBatch>, val shadow: List<DrawBatch>)
private data class BatchKey(
    val meshId: String, val first: Int, val count: Int,
    val blend: Int, val cull: Int, val depthWrite: Boolean, val textureId: String?,
)

/**
 * Instance records are contiguous for each batch; native firstInstance selects the first record.
 * Only contiguous runs of depth-writing opaque draws may be regrouped. Ordered passes retain
 * their exact order (including depth-disabled opaque and transparent objects).
 * Shadow batches use a separate contiguous range; material texture is irrelevant to depth-only.
 */
internal fun instancePlan(draws: List<FlatDraw>): InstancePlan {
    val records = FloatArray(Math.multiplyExact(
        Math.addExact(draws.count { it.inView }, draws.count { it.castsShadow }), DRAW_FLOATS))
    var cursor = 0
    fun emit(key: BatchKey, group: List<FlatDraw>, into: MutableList<DrawBatch>) {
        val first = cursor
        for (draw in group) {
            require(draw.push.size == DRAW_FLOATS)
            draw.push.copyInto(records, cursor * DRAW_FLOATS)
            cursor++
        }
        into.add(DrawBatch(key.meshId, key.first, key.count, first, group.size,
            key.blend, key.cull, key.depthWrite, key.textureId))
    }
    fun colorKey(d: FlatDraw) = BatchKey(d.meshId, d.first, d.count,
        d.blend, d.cull, d.depthWrite, d.textureId)
    val color = ArrayList<DrawBatch>()
    val pending = LinkedHashMap<BatchKey, MutableList<FlatDraw>>()
    fun flush() {
        for ((key, group) in pending) emit(key, group, color)
        pending.clear()
    }
    for (draw in draws) {
        if (!draw.inView) continue
        val key = colorKey(draw)
        if (draw.blend == 0 && draw.depthWrite) pending.getOrPut(key) { ArrayList() }.add(draw)
        else { flush(); emit(key, listOf(draw), color) }
    }
    flush()
    val shadow = ArrayList<DrawBatch>()
    val casters = draws.filter { it.castsShadow }.groupBy {
        BatchKey(it.meshId, it.first, it.count, 0, if (it.cull == 0) 0 else 1, true, null)
    }
    for ((key, group) in casters) emit(key, group, shadow)
    check(cursor * DRAW_FLOATS == records.size)
    return InstancePlan(records, color, shadow)
}

internal data class NativeBatches(val commands: IntArray, val textures: LongArray)
internal fun encodeBatches(batches: List<DrawBatch>, slices: Map<String, MeshSlice>,
                           texture: (String?) -> Long): NativeBatches {
    val commands = IntArray(Math.multiplyExact(batches.size, BATCH_INTS))
    val textures = LongArray(batches.size)
    for ((i, batch) in batches.withIndex()) {
        val slice = slices.getValue(batch.meshId)
        val o = i * BATCH_INTS
        commands[o] = Math.addExact(slice.firstIndex, batch.first)
        commands[o+1] = batch.count
        commands[o+2] = slice.baseVertex
        commands[o+3] = batch.firstInstance
        commands[o+4] = batch.instanceCount
        commands[o+5] = batch.blend
        commands[o+6] = batch.cull * 2 + if (batch.depthWrite) 1 else 0
        textures[i] = texture(batch.textureId)
    }
    return NativeBatches(commands, textures)
}

/** The multiview UBO is two std140 Frame records, left eye then right eye. */
internal fun stereoUniforms(
    frame: GpuSceneFrame, left: GpuCamera, right: GpuCamera,
    leftFrustum: PerspectiveFrustum, rightFrustum: PerspectiveFrustum,
    aspect: Float, lightVp: FloatArray?, shadowSize: Int,
): FloatArray {
    val leftVp = GpuDrawMatrices.vulkanViewProjection(left, aspect, leftFrustum)
    val rightVp = GpuDrawMatrices.vulkanViewProjection(right, aspect, rightFrustum)
    return frameUniforms(frame, left, leftVp, aspect, leftFrustum, lightVp, shadowSize) +
        frameUniforms(frame, right, rightVp, aspect, rightFrustum, lightVp, shadowSize)
}

/** Multiview has one draw order; sort transparent objects from the midpoint of the eyes. */
internal fun stereoSortCamera(left: GpuCamera, right: GpuCamera): GpuCamera =
    left.copy(eye = (left.eye + right.eye) * 0.5f)

/** Bound staging memory and descriptor count per synchronous upload, except an individual large texture. */
internal fun textureUploadGroups(
    textures: Map<String, TextureData>, maxBytes: Long = 32L * 1024 * 1024, maxCount: Int = 64,
): List<List<Map.Entry<String, TextureData>>> {
    require(maxBytes > 0 && maxCount > 0)
    val groups = ArrayList<List<Map.Entry<String, TextureData>>>()
    var group = ArrayList<Map.Entry<String, TextureData>>()
    var bytes = 0L
    for (entry in textures.entries) {
        val size = entry.value.rgba.size.toLong()
        if (group.isNotEmpty() && (size > maxBytes - bytes || group.size >= maxCount)) {
            groups.add(group)
            group = ArrayList()
            bytes = 0L
        }
        group.add(entry)
        bytes += size
    }
    if (group.isNotEmpty()) groups.add(group)
    return groups
}
