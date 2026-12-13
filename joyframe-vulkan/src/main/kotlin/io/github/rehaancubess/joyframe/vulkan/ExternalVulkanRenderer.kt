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
    private var meshes = emptyMap<String, Long>()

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
        val staged = LinkedHashMap<String, Long>()
        try {
            for ((id, mesh) in assets.meshes) {
                if (mesh.indices.isEmpty()) continue
                val vertices = FloatArray(mesh.positions.size * 3)
                mesh.positions.forEachIndexed { i, v ->
                    vertices[i * 3] = v.x
                    vertices[i * 3 + 1] = v.y
                    vertices[i * 3 + 2] = v.z
                }
                staged[id] = NativeVulkan.upload(handle, vertices, mesh.indices.toIntArray())
            }
        } catch (t: Throwable) {
            staged.values.forEach { NativeVulkan.releaseMesh(handle, it) }
            throw t
        }
        meshes.values.forEach { NativeVulkan.releaseMesh(handle, it) }
        meshes = staged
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
            NativeVulkan.draw(handle, commandBuffer, meshes.getValue(draw.meshId),
                draw.first, draw.count, draw.push, draw.blend, draw.cull, draw.depthWrite)
        }
    }

    override fun close() {
        if (closed) return
        checkOwner()
        // Caller guarantees device/queue and recorded buffers no longer use these resources.
        NativeVulkan.destroy(handle)
        meshes = emptyMap()
        closed = true
    }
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
                val color = material.baseColor
                val push = mvp.copyOf(20)
                push[16] = color.red + (1f - color.red) * flash
                push[17] = color.green + (1f - color.green) * flash
                push[18] = color.blue + (1f - color.blue) * flash
                push[19] = color.alpha * opacity
                val item = FlatDraw(part.meshId, primitive.firstIndex, primitive.indexCount, push,
                    blend, cull, material.depthWrite && !fading, distance)
                if (blend == 0) opaque.add(item) else transparent.add(item)
            }
        }
    }
    transparent.sortByDescending { it.distance }
    return opaque + transparent
}

private object NativeVulkan {
    init { System.loadLibrary("joyframe_vulkan") }
    external fun create(physical: Long, device: Long, pass: Long, subpass: Int, samples: Int,
                        vertexShader: ByteArray, fragmentShader: ByteArray): Long
    external fun upload(renderer: Long, vertices: FloatArray, indices: IntArray): Long
    external fun releaseMesh(renderer: Long, mesh: Long)
    external fun viewport(command: Long, x: Int, y: Int, width: Int, height: Int)
    external fun draw(renderer: Long, command: Long, mesh: Long, first: Int, count: Int,
                      push: FloatArray, blend: Int, cull: Int, depthWrite: Boolean)
    external fun destroy(renderer: Long)
}
