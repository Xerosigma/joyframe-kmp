// SPDX-License-Identifier: Apache-2.0
// Xerosigma fork (2026-12-26): the per-frame draw planning of ExternalVulkanRenderer, reusing its objects and
// arrays from frame to frame so a busy scene leaves no garbage for the collector. Same draws, records and
// batches as the original collectDraws/instancePlan.
package io.github.rehaancubess.joyframe.vulkan

import io.github.rehaancubess.joyframe.render.gpu.GpuBlendMode
import io.github.rehaancubess.joyframe.render.gpu.GpuCamera
import io.github.rehaancubess.joyframe.render.gpu.GpuCullMode
import io.github.rehaancubess.joyframe.render.gpu.GpuDrawMatrices
import io.github.rehaancubess.joyframe.render.gpu.GpuSceneFrame
import io.github.rehaancubess.joyframe.render.gpu.InstanceKind

/** One primitive of one instance, as [FlatDraw], but reused. */
internal class PlanDraw {
    var meshId = ""
    var first = 0
    var count = 0
    val push = FloatArray(DRAW_FLOATS)
    var blend = 0
    var cull = 0
    var depthWrite = true
    var distance = 0f
    var textureId: String? = null
    var castsShadow = false
    var inView = true

    fun set(d: FlatDraw): PlanDraw {
        meshId = d.meshId; first = d.first; count = d.count; d.push.copyInto(push)
        blend = d.blend; cull = d.cull; depthWrite = d.depthWrite; distance = d.distance
        textureId = d.textureId; castsShadow = d.castsShadow; inView = d.inView
        return this
    }

    fun flat() = FlatDraw(meshId, first, count, push.copyOf(), blend, cull, depthWrite, distance, textureId,
        castsShadow, inView)
}

/** One instanced draw, as [DrawBatch], but reused. */
internal class PlanBatch {
    var meshId = ""
    var first = 0
    var count = 0
    var firstInstance = 0
    var instanceCount = 0
    var blend = 0
    var cull = 0
    var depthWrite = true
    var textureId: String? = null

    fun batch() = DrawBatch(meshId, first, count, firstInstance, instanceCount, blend, cull, depthWrite, textureId)
}

/** A pass's batches, and the same batches encoded for the native renderer. Reused frame after frame. */
internal class BatchList {
    private val pool = ArrayList<PlanBatch>()
    var size = 0
        private set
    operator fun get(i: Int): PlanBatch = pool[i]

    fun clear() { size = 0 }
    fun add(): PlanBatch {
        if (size == pool.size) pool.add(PlanBatch())
        return pool[size++]
    }

    var commands = IntArray(0)
        private set
    var textures = LongArray(0)
        private set
    /** The packed geometry allocation each batch draws from. */
    var banks = LongArray(0)
        private set

    fun encode(slices: Map<String, MeshSlice>, texture: (String?) -> Long) {
        if (commands.size < size * BATCH_INTS) commands = IntArray(grow(size) * BATCH_INTS)
        if (textures.size < size) { textures = LongArray(grow(size)); banks = LongArray(textures.size) }
        for (i in 0 until size) {
            val batch = pool[i]
            val slice = slices.getValue(batch.meshId)
            val o = i * BATCH_INTS
            commands[o] = Math.addExact(slice.firstIndex, batch.first)
            commands[o + 1] = batch.count
            commands[o + 2] = slice.baseVertex
            commands[o + 3] = batch.firstInstance
            commands[o + 4] = batch.instanceCount
            commands[o + 5] = batch.blend
            commands[o + 6] = batch.cull * 2 + if (batch.depthWrite) 1 else 0
            textures[i] = texture(batch.textureId)
            banks[i] = slice.bank
        }
    }
}

/** One frame's instance records and batches, owned by a frame slot until its view is recorded. */
internal class SlotPlan {
    var records = FloatArray(0)
        private set
    var floats = 0
        private set
    val color = BatchList()
    val shadow = BatchList()

    fun reset(instances: Int) {
        val needed = Math.multiplyExact(instances, DRAW_FLOATS)
        if (records.size < needed) records = FloatArray(grow(needed))
        floats = 0
        color.clear()
        shadow.clear()
    }

    fun write(push: FloatArray) {
        push.copyInto(records, floats, 0, DRAW_FLOATS)
        floats += DRAW_FLOATS
    }

    val instanceCount get() = floats / DRAW_FLOATS
}

private fun grow(n: Int) = maxOf(16, n + n / 2)

/** Not thread-safe: one per renderer, used on its owning thread. */
internal class FramePlanner {
    private val pool = ArrayList<PlanDraw>()
    private var pooled = 0
    private val opaque = ArrayList<PlanDraw>()
    private val transparent = ArrayList<PlanDraw>()
    /** Opaque draws first, then transparent ones far to near: the order [collect] leaves them in. */
    val draws = ArrayList<PlanDraw>()
    private val run = ArrayList<PlanDraw>()
    private val casters = ArrayList<PlanDraw>()
    private val scratch = GpuDrawMatrices.ModelScratch()

    private fun obtain(): PlanDraw {
        if (pooled == pool.size) pool.add(PlanDraw())
        return pool[pooled++]
    }

    fun collect(frame: GpuSceneFrame, camera: GpuCamera, frusta: List<VulkanFrustum>,
                includeShadows: Boolean): List<PlanDraw> {
        pooled = 0
        opaque.clear(); transparent.clear(); draws.clear()
        val ex = camera.eye.x; val ey = camera.eye.y; val ez = camera.eye.z
        val instances = frame.instances
        for (n in instances.indices) {
            val instance = instances[n]
            if (!instance.visible || instance.opacity <= 0f) continue
            // A still instance needs no blend, and no new transform.
            val world = if (instance.previousTransform == instance.transform) instance.transform
                else instance.interpolatedTransform()
            val dx = world.translation.x - ex
            val dy = world.translation.y - ey
            val dz = world.translation.z - ez
            val distance = dx * dx + dy * dy + dz * dz
            val opacity = instance.opacity.coerceIn(0f, 1f)
            val flash = instance.hitFlash.coerceIn(0f, 1f)
            val foam = instance.foamAge.coerceIn(0f, 1f)
            val parts = frame.assets.models.getValue(instance.modelId).parts
            for (p in parts.indices) {
                val part = parts[p]
                val mesh = frame.assets.meshes.getValue(part.meshId)
                var model: PlanDraw? = null
                var boundsVisible = true
                val primitives = mesh.primitives
                for (q in primitives.indices) {
                    val primitive = primitives[q]
                    if (primitive.indexCount == 0) continue
                    require(primitive.indexCount % 3 == 0) { "Vulkan backend requires triangles" }
                    val slot = part.materialSlot
                    val material = frame.assets.materials.getValue(
                        if (slot != null) instance.materials.getValue(slot) else primitive.materialId)
                    // As materialVariant.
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
                    val draw = obtain()
                    if (model == null) {
                        // The part's matrix and visibility, once for all its primitives.
                        GpuDrawMatrices.model(world, part.localTransform, draw.push, scratch)
                        boundsVisible = frusta.isEmpty()
                        for (f in frusta.indices) if (frusta[f].intersects(mesh.bounds, draw.push)) { boundsVisible = true; break }
                        model = draw
                    } else model.push.copyInto(draw.push, 0, 0, 16)
                    // The vertex shader moves water in world Y; authored bounds need not cover that motion.
                    val inView = boundsVisible || material.waterShade > 0f
                    val castsShadow = includeShadows && instance.kind != InstanceKind.Effect &&
                        blend == 0 && material.waterShade <= 0f
                    if (!inView && !castsShadow) {
                        // Give the slot back, unless it holds the part's matrix for later primitives.
                        if (draw !== model) pooled--
                        else { draw.inView = false; draw.castsShadow = false; draw.meshId = "" }
                        continue
                    }
                    require(material.albedo == null || mesh.textureCoordinates.isNotEmpty()) {
                        "Textured material override requires mesh UVs"
                    }
                    val color = material.baseColor
                    val push = draw.push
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
                    push[31] = foam
                    draw.meshId = part.meshId
                    draw.first = primitive.firstIndex
                    draw.count = primitive.indexCount
                    draw.blend = blend
                    draw.cull = cull
                    draw.depthWrite = material.depthWrite && !fading
                    draw.distance = distance
                    draw.textureId = material.albedo
                    draw.castsShadow = castsShadow
                    draw.inView = inView
                    if (blend == 0) opaque.add(draw) else transparent.add(draw)
                }
            }
        }
        transparent.sortWith(FAR_TO_NEAR)
        draws.addAll(opaque)
        draws.addAll(transparent)
        return draws
    }

    /**
     * Instance records are contiguous for each batch; native firstInstance selects the first record.
     * Only contiguous runs of depth-writing opaque draws may be regrouped. Ordered passes retain
     * their exact order (including depth-disabled opaque and transparent objects).
     * Shadow batches use a separate contiguous range; material texture is irrelevant to depth-only.
     */
    fun plan(draws: List<PlanDraw>, out: SlotPlan) {
        var views = 0
        var shadows = 0
        for (d in draws) { if (d.inView) views++; if (d.castsShadow) shadows++ }
        out.reset(Math.addExact(views, shadows))
        run.clear()
        for (draw in draws) {
            if (!draw.inView) continue
            if (draw.blend == 0 && draw.depthWrite) run.add(draw)
            else { flush(out); emit(draw, out.color, out) }
        }
        flush(out)
        casters.clear()
        for (draw in draws) if (draw.castsShadow) casters.add(draw)
        casters.sortWith(SHADOW_ORDER)
        var start = 0
        while (start < casters.size) {
            val head = casters[start]
            var end = start + 1
            while (end < casters.size && SHADOW_ORDER.compare(head, casters[end]) == 0) end++
            val batch = out.shadow.add()
            batch.meshId = head.meshId; batch.first = head.first; batch.count = head.count
            batch.firstInstance = out.instanceCount; batch.instanceCount = end - start
            batch.blend = 0; batch.cull = if (head.cull == 0) 0 else 1; batch.depthWrite = true
            batch.textureId = null
            for (i in start until end) out.write(casters[i].push)
            start = end
        }
    }

    /** The pending run of depth-writing opaque draws, grouped by mesh, primitive, pipeline and texture. */
    private fun flush(out: SlotPlan) {
        if (run.isEmpty()) return
        run.sortWith(COLOR_ORDER)
        var start = 0
        while (start < run.size) {
            val head = run[start]
            var end = start + 1
            while (end < run.size && COLOR_ORDER.compare(head, run[end]) == 0) end++
            val batch = out.color.add()
            fill(batch, head, out.instanceCount, end - start)
            for (i in start until end) out.write(run[i].push)
            start = end
        }
        run.clear()
    }

    private fun emit(draw: PlanDraw, into: BatchList, out: SlotPlan) {
        fill(into.add(), draw, out.instanceCount, 1)
        out.write(draw.push)
    }

    private fun fill(batch: PlanBatch, d: PlanDraw, firstInstance: Int, instances: Int) {
        batch.meshId = d.meshId; batch.first = d.first; batch.count = d.count
        batch.firstInstance = firstInstance; batch.instanceCount = instances
        batch.blend = d.blend; batch.cull = d.cull; batch.depthWrite = d.depthWrite; batch.textureId = d.textureId
    }

    private companion object {
        // Stable sorts: draws in one group keep their submitted order.
        val FAR_TO_NEAR = Comparator<PlanDraw> { a, b -> b.distance.compareTo(a.distance) }
        val COLOR_ORDER = Comparator<PlanDraw> { a, b ->
            var c = a.meshId.compareTo(b.meshId)
            if (c == 0) c = a.first.compareTo(b.first)
            if (c == 0) c = a.count.compareTo(b.count)
            if (c == 0) c = a.blend.compareTo(b.blend)
            if (c == 0) c = a.cull.compareTo(b.cull)
            if (c == 0) c = a.depthWrite.compareTo(b.depthWrite)
            if (c == 0) c = compareValues(a.textureId, b.textureId)
            c
        }
        val SHADOW_ORDER = Comparator<PlanDraw> { a, b ->
            var c = a.meshId.compareTo(b.meshId)
            if (c == 0) c = a.first.compareTo(b.first)
            if (c == 0) c = a.count.compareTo(b.count)
            if (c == 0) c = (if (a.cull == 0) 0 else 1).compareTo(if (b.cull == 0) 0 else 1)
            c
        }
    }
}
