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
 * The initial backend draws flat-color indexed triangles, not full Joyframe shader parity.
 */
class ExternalVulkanRenderer private constructor(private val handle: Long) : AutoCloseable {
    private val owner = Thread.currentThread()
    private var closed = false
    private var assetKey: String? = null
    private var slices = emptyMap<String, MeshSlice>()
    private var bank = 0L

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
            sampleCount: Int = 1,
        ): ExternalVulkanRenderer {
            require(physicalDevice != 0L && device != 0L && renderPass != 0L)
            require(subpass >= 0 && sampleCount in setOf(1, 2, 4, 8, 16, 32, 64))
            fun shader(name: String) = context.assets.open("shaders/$name.spv").use { it.readBytes() }
            return ExternalVulkanRenderer(NativeVulkan.create(
                physicalDevice, device, renderPass, subpass, sampleCount,
                shader("joyframe_vulkan_flat.vert"), shader("joyframe_vulkan_flat.frag"),
            ))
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
        val staged = if (packed.indices.isEmpty()) 0L
            else NativeVulkan.upload(handle, packed.vertices, packed.indices)
        if (bank != 0L) NativeVulkan.releaseMesh(handle, bank)
        bank = staged
        slices = packed.slices
        assetKey = assets.cacheKey
    }

    /**
     * Record into an already begun, inline compatible render pass, inside a recording
     * primary command buffer. No clears, image barriers, queue submits or waits occur here.
     * The caller may record each eye separately with its own camera and frustum.
     */
    fun render(
        frame: GpuSceneFrame,
        commandBuffer: Long,
        width: Int,
        height: Int,
        camera: GpuCamera = frame.camera,
        frustum: PerspectiveFrustum? = null,
        x: Int = 0,
        y: Int = 0,
    ) {
        checkOwner()
        require(commandBuffer != 0L && width > 0 && height > 0 && x >= 0 && y >= 0)
        check(assetKey == frame.assets.cacheKey) { "Call prepareAssets before recording" }
        val vp = GpuDrawMatrices.vulkanViewProjection(camera, width.toFloat() / height, frustum)
        val draws = collectDraws(frame, camera, vp)
        NativeVulkan.viewport(commandBuffer, x, y, width, height)
        for (draw in draws) {
            val slice = slices.getValue(draw.meshId)
            NativeVulkan.draw(handle, commandBuffer, bank,
                slice.firstIndex + draw.first, draw.count, slice.baseVertex,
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
        closed = true
    }
}

private object NativeVulkan {
    init { System.loadLibrary("joyframe_vulkan") }
    external fun create(physical: Long, device: Long, pass: Long, subpass: Int, samples: Int,
                        vertexShader: ByteArray, fragmentShader: ByteArray): Long
    external fun upload(renderer: Long, vertices: FloatArray, indices: IntArray): Long
    external fun releaseMesh(renderer: Long, mesh: Long)
    external fun prewarm(renderer: Long, blend: Int, cull: Int, depthWrite: Boolean)
    external fun viewport(command: Long, x: Int, y: Int, width: Int, height: Int)
    external fun draw(renderer: Long, command: Long, mesh: Long, first: Int, count: Int, baseVertex: Int,
                      push: FloatArray, blend: Int, cull: Int, depthWrite: Boolean)
    external fun destroy(renderer: Long)
}
