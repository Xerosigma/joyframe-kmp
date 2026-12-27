// SPDX-License-Identifier: Apache-2.0
// Modified in the Xerosigma fork: a new asset bank keeps the GPU copies of meshes and textures it shares with the
// previous one, and frame planning reuses its objects and arrays (2026-12-26).
package io.github.rehaancubess.joyframe.vulkan

import android.content.Context
import io.github.rehaancubess.joyframe.render.PerspectiveFrustum
import io.github.rehaancubess.joyframe.render.gpu.*

/**
 * Experimental Android Vulkan scene renderer. The host owns the VkDevice, render pass,
 * command buffers, swapchain images, submission, synchronization and frame clock.
 * All calls are on the creating thread. Call prepareAssets/close only when no pending
 * or executable command buffers reference resources being retired.
 *
 * Supports textured, lit indexed triangles; advanced environment effects are not yet at parity.
 */
class ExternalVulkanRenderer private constructor(private val handle: Long) : AutoCloseable {
    private val owner = Thread.currentThread()
    private var frameSlots = 0
    private var multiview = false
    private var frustumCulling = true
    private var shadowSize = 1024
    private var generation = 0L
    private var slotSerial = LongArray(0)
    private val planner = FramePlanner()
    /** Each frame slot's instance records and batches, reused while the slot is. */
    private var slotPlans = emptyArray<SlotPlan>()
    private val textureFor: (String?) -> Long = { id -> if (id == null) whiteTexture else textures.getValue(id) }
    private val noTexture: (String?) -> Long = { 0L }
    private var nextSerial = 0L
    private var closed = false
    private var assetKey: String? = null
    private var slices = emptyMap<String, MeshSlice>()
    /** Vertices in each live packed allocation, by its native handle. */
    private var banks = emptyMap<Long, Int>()
    private var meshSources = emptyMap<String, IndexedMesh>()
    private var textures = emptyMap<String, Long>()
    private var textureSources = emptyMap<String, TextureData>()
    private var whiteTexture = 0L

    companion object {
        /**
         * Handles must refer to the same live Vulkan device. The render pass/subpass must
         * have one color and one depth attachment with the specified sample count.
         * Positive-height viewport, forward Z, depth clear 1.0.
         * For color parity with the existing GL shaders use a UNORM color attachment;
         * the shaders output display-referred RGB, not linear RGB for automatic sRGB encoding.
         * For multiview=true the host must create a Vulkan 1.1+ instance/device and enable the multiview device feature
         * and supply a compatible render pass with view mask 0b11 (left layer 0/right 1).
         * Array image views need at least two layers; framebuffer layers must be 1.
         * For multiview=false the host must use a non-multiview pass.
         */
        fun create(
            context: Context,
            physicalDevice: Long,
            device: Long,
            renderPass: Long,
            subpass: Int = 0,
            queue: Long,
            queueFamilyIndex: Int,
            frameSlots: Int = 4,
            sampleCount: Int = 1,
            shadowSize: Int = 1024,
            multiview: Boolean = false,
            frustumCulling: Boolean = true,
        ): ExternalVulkanRenderer {
            require(physicalDevice != 0L && device != 0L && renderPass != 0L)
            require(queue != 0L && queueFamilyIndex >= 0 && frameSlots in 1..64)
            require(shadowSize in 128..4096)
            require(subpass >= 0 && sampleCount in setOf(1, 2, 4, 8, 16, 32, 64))
            fun shader(name: String) = context.assets.open("shaders/$name.spv").use { it.readBytes() }
            val renderer = ExternalVulkanRenderer(NativeVulkan.create(
                physicalDevice, device, renderPass, subpass, sampleCount, queue, queueFamilyIndex, frameSlots, shadowSize,
                multiview,
                shader(if (multiview) "joyframe_vulkan_multiview.vert" else "joyframe_vulkan_flat.vert"),
                shader(if (multiview) "joyframe_vulkan_multiview.frag" else "joyframe_vulkan_flat.frag"),
                shader("joyframe_vulkan_sky.vert"),
                shader(if (multiview) "joyframe_vulkan_sky_multiview.frag" else "joyframe_vulkan_sky.frag"),
                shader("joyframe_vulkan_shadow.vert"), shader("joyframe_vulkan_shadow.frag"),
            ))
            try {
                renderer.frameSlots = frameSlots
                renderer.multiview = multiview
                renderer.frustumCulling = frustumCulling
                renderer.shadowSize = shadowSize
                renderer.slotSerial = LongArray(frameSlots)
                renderer.slotPlans = Array(frameSlots) { SlotPlan() }
                renderer.whiteTexture = NativeVulkan.uploadTextures(renderer.handle, intArrayOf(1, 1),
                    arrayOf(byteArrayOf(-1, -1, -1, -1))).single()
                return renderer
            } catch (t: Throwable) {
                renderer.close()
                throw t
            }
        }
    }

    private fun checkOwner() {
        check(Thread.currentThread() === owner) { "Use Vulkan renderer on its owning thread" }
        check(!closed) { "Renderer is closed" }
    }

    /**
     * Uploads immutable meshes once per cache key. Host must retire all recorded/submitted
     * uses of the old cache before changing the key. On failure the old cache is retained.
     */
    fun prepareAssets(assets: GpuSceneAssets) {
        checkOwner()
        if (assetKey == assets.cacheKey) return
        // A mesh or texture is kept only when the new bank holds the very same object under the same id: banks are
        // usually built by adding to the last one, so only the new parts upload.
        val kept = HashMap<String, MeshSlice>()
        val fresh = LinkedHashMap<String, IndexedMesh>()
        for ((id, mesh) in assets.meshes) {
            if (mesh.indices.isEmpty()) continue
            val old = slices[id]
            if (old != null && meshSources[id] === mesh) kept[id] = old else fresh[id] = mesh
        }
        // An allocation less than half used is packed again with the new meshes, so dropped meshes do not pile up.
        val live = HashMap<Long, Long>()
        for ((id, slice) in kept) live[slice.bank] = (live[slice.bank] ?: 0L) + assets.meshes.getValue(id).positions.size
        val sparse = live.filter { (bank, used) -> used * 2 < (banks[bank] ?: 0) }.keys
        if (sparse.isNotEmpty()) {
            val moving = kept.filterValues { it.bank in sparse }.keys
            for (id in moving) { kept.remove(id); fresh[id] = assets.meshes.getValue(id) }
        }
        val packed = packMeshes(fresh)
        // Compile only material variants needed by this asset bank (including faded opaque).
        for (material in assets.materials.values) {
            val variant = materialVariant(material, 1f)
            NativeVulkan.prewarm(handle, variant.blend, variant.cull, variant.depthWrite)
            if (material.blendMode == GpuBlendMode.Opaque) {
                val faded = materialVariant(material, 0.5f)
                NativeVulkan.prewarm(handle, faded.blend, faded.cull, faded.depthWrite)
            }
        }
        var staged = 0L
        val stagedTextures = LinkedHashMap<String, Long>()
        val keptTextures = HashMap<String, Long>()
        for ((id, texture) in assets.textures) {
            val old = textures[id]
            if (old != null && textureSources[id] === texture) keptTextures[id] = old
        }
        try {
            if (packed.indices.isNotEmpty()) {
                staged = NativeVulkan.upload(handle, packed.vertices, packed.indices)
            }
            for (group in textureUploadGroups(assets.textures.filterKeys { it !in keptTextures })) {
                val dimensions = IntArray(group.size * 2)
                val pixels = Array(group.size) { i ->
                    val texture = group[i].value
                    dimensions[i * 2] = texture.width
                    dimensions[i * 2 + 1] = texture.height
                    texture.rgba
                }
                val ids = NativeVulkan.uploadTextures(handle, dimensions, pixels)
                try {
                    check(ids.size == group.size && ids.all { it != 0L }) { "Invalid texture batch result" }
                    for (i in group.indices) stagedTextures[group[i].key] = ids[i]
                } catch (t: Throwable) {
                    ids.forEach { if (it != 0L) NativeVulkan.releaseTexture(handle, it) }
                    throw t
                }
            }
        } catch (t: Throwable) {
            if (staged != 0L) NativeVulkan.releaseMesh(handle, staged)
            stagedTextures.values.forEach { NativeVulkan.releaseTexture(handle, it) }
            throw t
        }
        val nextSlices = LinkedHashMap<String, MeshSlice>(kept)
        for ((id, slice) in packed.slices) nextSlices[id] = slice.copy(bank = staged)
        val nextBanks = HashMap<Long, Int>()
        for (slice in nextSlices.values) nextBanks[slice.bank] = banks[slice.bank] ?: 0
        if (staged != 0L) nextBanks[staged] = packed.vertices.size / VERTEX_FLOATS
        for (old in banks.keys) if (old !in nextBanks) NativeVulkan.releaseMesh(handle, old)
        val keptIds = keptTextures.values.toHashSet()
        textures.values.forEach { if (it !in keptIds) NativeVulkan.releaseTexture(handle, it) }
        banks = nextBanks
        slices = nextSlices
        meshSources = assets.meshes
        textures = keptTextures + stagedTextures
        textureSources = assets.textures
        assetKey = assets.cacheKey
        generation++
    }

    /** A view recorded once into the same primary command buffer, before the host color pass. */
    class PreparedView internal constructor(
        internal val renderer: ExternalVulkanRenderer,
        internal val command: Long,
        internal val slot: Int,
        internal val serial: Long,
        internal val generation: Long,
        internal val width: Int,
        internal val height: Int,
        internal val plan: SlotPlan,
    ) {
        /** Draw calls this view records in its colour pass, after instancing. */
        internal val colorDraws get() = plan.color.size
        /** Draw calls in its shadow pass. */
        internal val shadowDraws get() = plan.shadow.size
    }

    /**
     * Call OUTSIDE all render passes, after beginning a primary command buffer.
     * Records the depth-only shadow pass, if a scene light casts shadows. The host
     * then begins its own compatible color/depth pass and calls renderPrepared.
     * Each view needs a distinct retired frameSlot; no hidden queue submission.
     * Asset and slot reuse require all prior GPU work and executable buffers retired.
     */
    fun prepareView(
        frame: GpuSceneFrame,
        commandBuffer: Long,
        width: Int,
        height: Int,
        frameSlot: Int,
        camera: GpuCamera = frame.camera,
        frustum: PerspectiveFrustum? = null,
        shadows: Boolean = true,
    ): PreparedView {
        check(!multiview) { "Use prepareStereoView for a multiview renderer" }
        val view = planView(frame, commandBuffer, width, height, frameSlot, camera, frustum, shadows)
        recordShadow(view, shadows && frame.lights.any { it.castsShadow })
        return view
    }

    /**
     * Prepare both eyes in one command buffer, with one shared shadow pass and instance plan.
     * The host must begin its two-layer multiview color/depth pass before renderPrepared.
     * Transparent draws use a common midpoint ordering, not an independently sorted list per eye.
     */
    fun prepareStereoView(
        frame: GpuSceneFrame, commandBuffer: Long, width: Int, height: Int, frameSlot: Int,
        left: GpuCamera, right: GpuCamera,
        leftFrustum: PerspectiveFrustum, rightFrustum: PerspectiveFrustum,
        shadows: Boolean = true,
    ): PreparedView {
        checkOwner()
        check(multiview) { "Create a multiview renderer first" }
        checkPlanInputs(frame, commandBuffer, width, height, frameSlot)
        val lightVp = lightProjection(frame, shadows)
        val uniforms = stereoUniforms(frame, left, right, leftFrustum, rightFrustum,
            width.toFloat() / height, lightVp, shadowSize)
        val view = preparePlan(frame, commandBuffer, width, height, frameSlot,
            stereoSortCamera(left, right), uniforms, lightVp != null)
        recordShadow(view, lightVp != null)
        return view
    }

    private fun recordShadow(view: PreparedView, enabled: Boolean) {
        if (!enabled) return
        NativeVulkan.beginShadow(handle, view.command, view.slot)
        try {
            recordBatches(view, view.command, true)
        } finally {
            NativeVulkan.endShadow(view.command)
        }
    }

    private fun planView(
        frame: GpuSceneFrame, commandBuffer: Long, width: Int, height: Int, frameSlot: Int,
        camera: GpuCamera, frustum: PerspectiveFrustum?, shadows: Boolean,
    ): PreparedView {
        checkOwner()
        check(!multiview) { "Use prepareStereoView for a multiview renderer" }
        checkPlanInputs(frame, commandBuffer, width, height, frameSlot)
        val aspect = width.toFloat() / height
        val vp = GpuDrawMatrices.vulkanViewProjection(camera, aspect, frustum)
        val lightVp = lightProjection(frame, shadows)
        val uniforms = frameUniforms(frame, camera, vp, aspect, frustum, lightVp, shadowSize)
        return preparePlan(frame, commandBuffer, width, height, frameSlot, camera, uniforms, lightVp != null)
    }

    private fun checkPlanInputs(frame: GpuSceneFrame, commandBuffer: Long, width: Int,
                                height: Int, frameSlot: Int) {
        require(commandBuffer != 0L && width > 0 && height > 0)
        require(frameSlot in 0 until frameSlots)
        check(assetKey == frame.assets.cacheKey) { "Call prepareAssets before recording" }
    }

    private fun lightProjection(frame: GpuSceneFrame, shadows: Boolean): FloatArray? =
        if (shadows) frame.lights.firstOrNull { it.castsShadow }?.let {
            GpuDrawMatrices.vulkanShadowViewProjection(it.direction, frame.camera.target, shadowSize)
        } else null

    private fun preparePlan(frame: GpuSceneFrame, commandBuffer: Long, width: Int, height: Int,
                            frameSlot: Int, sortCamera: GpuCamera, uniforms: FloatArray,
                            includeShadows: Boolean): PreparedView {
        val frusta = if (!frustumCulling) emptyList() else {
            val first = VulkanFrustum(uniforms.copyOfRange(0, 16))
            if (multiview) listOf(first, VulkanFrustum(uniforms.copyOfRange(FRAME_FLOATS, FRAME_FLOATS + 16)))
            else listOf(first)
        }
        val plan = slotPlans[frameSlot]
        planner.plan(planner.collect(frame, sortCamera, frusta, includeShadows), plan)
        plan.color.encode(slices, textureFor)
        plan.shadow.encode(slices, noTexture)
        val serial = ++nextSerial
        slotSerial[frameSlot] = 0L
        NativeVulkan.updateFrame(handle, frameSlot, uniforms)
        NativeVulkan.updateInstancesRange(handle, frameSlot, plan.records, plan.floats)
        slotSerial[frameSlot] = serial
        return PreparedView(this, commandBuffer, frameSlot, serial, generation, width, height, plan)
    }

    /** Record into the host's already begun inline color/depth pass. Consumes a prepared view. */
    fun renderPrepared(view: PreparedView, commandBuffer: Long, x: Int = 0, y: Int = 0,
                       drawSky: Boolean = true) {
        checkOwner()
        require(x >= 0 && y >= 0 && commandBuffer != 0L)
        check(view.renderer === this && view.command == commandBuffer && view.generation == generation &&
            slotSerial[view.slot] == view.serial) { "Stale, consumed or foreign prepared view" }
        slotSerial[view.slot] = 0L
        NativeVulkan.viewport(commandBuffer, x, y, view.width, view.height)
        if (drawSky) NativeVulkan.drawSky(handle, commandBuffer, view.slot)
        recordBatches(view, commandBuffer, false)
    }

    private fun recordBatches(view: PreparedView, commandBuffer: Long, shadow: Boolean) {
        val batches = if (shadow) view.plan.shadow else view.plan.color
        // One native call per run of batches in the same geometry allocation; runs keep the plan's order.
        var start = 0
        while (start < batches.size) {
            val bank = batches.banks[start]
            var end = start + 1
            while (end < batches.size && batches.banks[end] == bank) end++
            NativeVulkan.drawBatchRange(handle, commandBuffer, bank, view.slot,
                batches.commands, batches.textures, start, end - start, shadow)
            start = end
        }
    }

    /** Compatibility path for hosts that only expose an active render pass. Shadows are off. */
    fun render(
        frame: GpuSceneFrame, commandBuffer: Long, width: Int, height: Int, frameSlot: Int,
        camera: GpuCamera = frame.camera, frustum: PerspectiveFrustum? = null,
        x: Int = 0, y: Int = 0, drawSky: Boolean = true,
    ) {
        val view = planView(frame, commandBuffer, width, height, frameSlot, camera, frustum, false)
        renderPrepared(view, commandBuffer, x, y, drawSky)
    }

    override fun close() {
        if (closed) return
        checkOwner()
        // Caller guarantees device/queue and recorded buffers no longer use these resources.
        NativeVulkan.destroy(handle)
        banks = emptyMap()
        slices = emptyMap()
        meshSources = emptyMap()
        textures = emptyMap()
        textureSources = emptyMap()
        whiteTexture = 0L
        closed = true
    }
}

private object NativeVulkan {
    init { System.loadLibrary("joyframe_vulkan") }
    external fun create(physical: Long, device: Long, pass: Long, subpass: Int, samples: Int,
                        queue: Long, queueFamilyIndex: Int, frameSlots: Int, shadowSize: Int,
                        multiview: Boolean, vertexShader: ByteArray, fragmentShader: ByteArray,
                        skyVertex: ByteArray, skyFragment: ByteArray,
                        shadowVertex: ByteArray, shadowFragment: ByteArray): Long
    external fun upload(renderer: Long, vertices: FloatArray, indices: IntArray): Long
    external fun releaseMesh(renderer: Long, mesh: Long)
    external fun uploadTextures(renderer: Long, dimensions: IntArray, rgba: Array<ByteArray>): LongArray
    external fun releaseTexture(renderer: Long, texture: Long)
    external fun updateFrame(renderer: Long, slot: Int, uniforms: FloatArray)
    external fun updateInstances(renderer: Long, slot: Int, instances: FloatArray)
    external fun updateInstancesRange(renderer: Long, slot: Int, instances: FloatArray, floatCount: Int)
    external fun prewarm(renderer: Long, blend: Int, cull: Int, depthWrite: Boolean)
    external fun viewport(command: Long, x: Int, y: Int, width: Int, height: Int)
    external fun beginShadow(renderer: Long, command: Long, frameSlot: Int)
    external fun endShadow(command: Long)
    external fun drawSky(renderer: Long, command: Long, frameSlot: Int)
    external fun drawBatches(renderer: Long, command: Long, mesh: Long, frameSlot: Int,
                             commands: IntArray, textures: LongArray, shadow: Boolean)
    external fun drawBatchRange(renderer: Long, command: Long, mesh: Long, frameSlot: Int,
                                commands: IntArray, textures: LongArray, firstBatch: Int, batchCount: Int,
                                shadow: Boolean)
    external fun destroy(renderer: Long)
}
