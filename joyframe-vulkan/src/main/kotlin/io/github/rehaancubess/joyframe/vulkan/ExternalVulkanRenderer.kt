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
        ): ExternalVulkanRenderer {
            require(physicalDevice != 0L && device != 0L && renderPass != 0L)
            require(queue != 0L && queueFamilyIndex >= 0 && frameSlots in 1..64)
            require(subpass >= 0 && sampleCount in setOf(1, 2, 4, 8, 16, 32, 64))
            fun shader(name: String) = context.assets.open("shaders/$name.spv").use { it.readBytes() }
            val renderer = ExternalVulkanRenderer(NativeVulkan.create(
                physicalDevice, device, renderPass, subpass, sampleCount, queue, queueFamilyIndex, frameSlots,
                shader("joyframe_vulkan_flat.vert"), shader("joyframe_vulkan_flat.frag"),
                shader("joyframe_vulkan_sky.vert"), shader("joyframe_vulkan_sky.frag"),
            ))
            try {
                renderer.frameSlots = frameSlots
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
    }

    /**
     * Record into an already begun, inline compatible render pass, inside a recording
     * primary command buffer. No clears, image barriers, queue submits or waits occur here.
     * The caller may record each eye separately with its own camera and frustum.
     * Each recorded view must use a distinct frameSlot until its GPU work is retired
     * and any executable command buffers that reference the slot are reset/discarded.
     * The caller externally synchronizes the graphics queue during create/prepareAssets.
     */
    fun render(
        frame: GpuSceneFrame,
        commandBuffer: Long,
        width: Int,
        height: Int,
        frameSlot: Int,
        camera: GpuCamera = frame.camera,
        frustum: PerspectiveFrustum? = null,
        x: Int = 0,
        y: Int = 0,
        drawSky: Boolean = true,
    ) {
        checkOwner()
        require(commandBuffer != 0L && width > 0 && height > 0 && x >= 0 && y >= 0)
        require(frameSlot in 0 until frameSlots)
        check(assetKey == frame.assets.cacheKey) { "Call prepareAssets before recording" }
        val vp = GpuDrawMatrices.vulkanViewProjection(camera, width.toFloat() / height, frustum)
        val draws = collectDraws(frame, camera)
        NativeVulkan.updateFrame(handle, frameSlot, frameUniforms(frame, camera, vp,
            width.toFloat() / height, frustum))
        NativeVulkan.viewport(commandBuffer, x, y, width, height)
        if (drawSky) NativeVulkan.drawSky(handle, commandBuffer, frameSlot)
        for (draw in draws) {
            val slice = slices.getValue(draw.meshId)
            NativeVulkan.draw(handle, commandBuffer, bank,
                slice.firstIndex + draw.first, draw.count, slice.baseVertex, frameSlot,
                draw.textureId?.let(textures::getValue) ?: whiteTexture,
                draw.push, draw.blend, draw.cull, draw.depthWrite)
        }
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
                        queue: Long, queueFamilyIndex: Int, frameSlots: Int,
                        vertexShader: ByteArray, fragmentShader: ByteArray,
                        skyVertex: ByteArray, skyFragment: ByteArray): Long
    external fun upload(renderer: Long, vertices: FloatArray, indices: IntArray): Long
    external fun releaseMesh(renderer: Long, mesh: Long)
    external fun uploadTexture(renderer: Long, width: Int, height: Int, rgba: ByteArray): Long
    external fun releaseTexture(renderer: Long, texture: Long)
    external fun updateFrame(renderer: Long, slot: Int, uniforms: FloatArray)
    external fun prewarm(renderer: Long, blend: Int, cull: Int, depthWrite: Boolean)
    external fun viewport(command: Long, x: Int, y: Int, width: Int, height: Int)
    external fun drawSky(renderer: Long, command: Long, frameSlot: Int)
    external fun draw(renderer: Long, command: Long, mesh: Long, first: Int, count: Int, baseVertex: Int, frameSlot: Int, texture: Long,
                      push: FloatArray, blend: Int, cull: Int, depthWrite: Boolean)
    external fun destroy(renderer: Long)
}
