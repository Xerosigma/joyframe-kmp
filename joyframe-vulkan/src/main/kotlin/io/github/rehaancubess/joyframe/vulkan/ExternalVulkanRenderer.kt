// SPDX-License-Identifier: Apache-2.0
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
    private var shadowSize = 1024
    private var generation = 0L
    private var slotSerial = LongArray(0)
    private var nextSerial = 0L
    private var closed = false
    private var assetKey: String? = null
    private var slices = emptyMap<String, MeshSlice>()
    private var bank = 0L
    private var textures = emptyMap<String, Long>()
    private var whiteTexture = 0L

    companion object {
        /**
         * Handles must refer to the same live Vulkan device. The render pass/subpass must
         * have one color and one depth attachment with the specified sample count.
         * Positive-height viewport, forward Z, depth clear 1.0.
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
        ): ExternalVulkanRenderer {
            require(physicalDevice != 0L && device != 0L && renderPass != 0L)
            require(queue != 0L && queueFamilyIndex >= 0 && frameSlots in 1..64)
            require(shadowSize in 128..4096)
            require(subpass >= 0 && sampleCount in setOf(1, 2, 4, 8, 16, 32, 64))
            fun shader(name: String) = context.assets.open("shaders/$name.spv").use { it.readBytes() }
            val renderer = ExternalVulkanRenderer(NativeVulkan.create(
                physicalDevice, device, renderPass, subpass, sampleCount, queue, queueFamilyIndex, frameSlots, shadowSize,
                shader("joyframe_vulkan_flat.vert"), shader("joyframe_vulkan_flat.frag"),
                shader("joyframe_vulkan_sky.vert"), shader("joyframe_vulkan_sky.frag"),
                shader("joyframe_vulkan_shadow.vert"), shader("joyframe_vulkan_shadow.frag"),
            ))
            try {
                renderer.frameSlots = frameSlots
                renderer.shadowSize = shadowSize
                renderer.slotSerial = LongArray(frameSlots)
                renderer.whiteTexture = NativeVulkan.uploadTexture(renderer.handle, 1, 1,
                    byteArrayOf(-1, -1, -1, -1))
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
        val packed = packMeshes(assets)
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
        try {
            if (packed.indices.isNotEmpty()) {
                staged = NativeVulkan.upload(handle, packed.vertices, packed.indices)
            }
            for ((id, texture) in assets.textures) {
                stagedTextures[id] = NativeVulkan.uploadTexture(handle, texture.width, texture.height, texture.rgba)
            }
        } catch (t: Throwable) {
            if (staged != 0L) NativeVulkan.releaseMesh(handle, staged)
            stagedTextures.values.forEach { NativeVulkan.releaseTexture(handle, it) }
            throw t
        }
        if (bank != 0L) NativeVulkan.releaseMesh(handle, bank)
        textures.values.forEach { NativeVulkan.releaseTexture(handle, it) }
        bank = staged
        slices = packed.slices
        textures = stagedTextures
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
        internal val draws: List<FlatDraw>,
    )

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
        val view = planView(frame, commandBuffer, width, height, frameSlot, camera, frustum, shadows)
        if (shadows && frame.lights.any { it.castsShadow }) {
            NativeVulkan.beginShadow(handle, commandBuffer, frameSlot)
            try {
                for (draw in view.draws) {
                    if (!draw.castsShadow) continue
                    val slice = slices.getValue(draw.meshId)
                    NativeVulkan.drawShadow(handle, commandBuffer, bank,
                        slice.firstIndex + draw.first, draw.count, slice.baseVertex,
                        frameSlot, draw.push, if (draw.cull == 0) 0 else 1)
                }
            } finally {
                NativeVulkan.endShadow(commandBuffer)
            }
        }
        return view
    }

    private fun planView(
        frame: GpuSceneFrame, commandBuffer: Long, width: Int, height: Int, frameSlot: Int,
        camera: GpuCamera, frustum: PerspectiveFrustum?, shadows: Boolean,
    ): PreparedView {
        checkOwner()
        require(commandBuffer != 0L && width > 0 && height > 0)
        require(frameSlot in 0 until frameSlots)
        check(assetKey == frame.assets.cacheKey) { "Call prepareAssets before recording" }
        val aspect = width.toFloat() / height
        val vp = GpuDrawMatrices.vulkanViewProjection(camera, aspect, frustum)
        val lightVp = if (shadows) frame.lights.firstOrNull { it.castsShadow }?.let {
            // Shared scene target, rather than a different focus for each stereo eye.
            GpuDrawMatrices.vulkanShadowViewProjection(it.direction, frame.camera.target, shadowSize)
        } else null
        val draws = collectDraws(frame, camera)
        val serial = ++nextSerial
        slotSerial[frameSlot] = serial
        NativeVulkan.updateFrame(handle, frameSlot, frameUniforms(frame, camera, vp, aspect,
            frustum, lightVp, shadowSize))
        return PreparedView(this, commandBuffer, frameSlot, serial, generation, width, height, draws)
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
        for (draw in view.draws) {
            val slice = slices.getValue(draw.meshId)
            NativeVulkan.draw(handle, commandBuffer, bank,
                slice.firstIndex + draw.first, draw.count, slice.baseVertex, view.slot,
                draw.textureId?.let(textures::getValue) ?: whiteTexture,
                draw.push, draw.blend, draw.cull, draw.depthWrite)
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
        bank = 0L
        slices = emptyMap()
        textures = emptyMap()
        whiteTexture = 0L
        closed = true
    }
}

private object NativeVulkan {
    init { System.loadLibrary("joyframe_vulkan") }
    external fun create(physical: Long, device: Long, pass: Long, subpass: Int, samples: Int,
                        queue: Long, queueFamilyIndex: Int, frameSlots: Int, shadowSize: Int,
                        vertexShader: ByteArray, fragmentShader: ByteArray,
                        skyVertex: ByteArray, skyFragment: ByteArray,
                        shadowVertex: ByteArray, shadowFragment: ByteArray): Long
    external fun upload(renderer: Long, vertices: FloatArray, indices: IntArray): Long
    external fun releaseMesh(renderer: Long, mesh: Long)
    external fun uploadTexture(renderer: Long, width: Int, height: Int, rgba: ByteArray): Long
    external fun releaseTexture(renderer: Long, texture: Long)
    external fun updateFrame(renderer: Long, slot: Int, uniforms: FloatArray)
    external fun prewarm(renderer: Long, blend: Int, cull: Int, depthWrite: Boolean)
    external fun viewport(command: Long, x: Int, y: Int, width: Int, height: Int)
    external fun beginShadow(renderer: Long, command: Long, frameSlot: Int)
    external fun drawShadow(renderer: Long, command: Long, mesh: Long, first: Int, count: Int,
                            baseVertex: Int, frameSlot: Int, push: FloatArray, cull: Int)
    external fun endShadow(command: Long)
    external fun drawSky(renderer: Long, command: Long, frameSlot: Int)
    external fun draw(renderer: Long, command: Long, mesh: Long, first: Int, count: Int, baseVertex: Int, frameSlot: Int, texture: Long,
                      push: FloatArray, blend: Int, cull: Int, depthWrite: Boolean)
    external fun destroy(renderer: Long)
}
