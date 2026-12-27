// SPDX-License-Identifier: Apache-2.0
// Xerosigma fork (2026-12-26): an ordinary Android view drawn by ExternalVulkanRenderer.
package io.github.rehaancubess.joyframe.vulkan

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import io.github.rehaancubess.joyframe.render.GameViewOptions
import io.github.rehaancubess.joyframe.render.gpu.GpuSceneFrame
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock

/**
 * Draws the newest published [GpuSceneFrame] with Vulkan, on a thread of its own, as the GL `GameView` does with
 * GLES. Composition (or any caller) only publishes; the render thread never waits on it for longer than a
 * frame. One mono view, no split panes.
 *
 * The Vulkan device lives as long as the surface: it is made when the surface appears and torn down, with every
 * uploaded mesh and texture, when it goes. If Vulkan cannot start or fails while drawing, [onFailure] is called on
 * the main thread once and the view stops drawing, so the host can swap in its GL view.
 */
class VulkanSceneView(context: Context) : SurfaceView(context), SurfaceHolder.Callback {
    /** Main thread, once, after the first frame reaches the screen. */
    var onFirstFrame: (() -> Unit)? = null
    /** Main thread, once, when Vulkan cannot be used. */
    var onFailure: ((Throwable) -> Unit)? = null
    /** Buffer size, as for the GL view: the compositor scales the buffer up, touch stays at full size. */
    var options = GameViewOptions.Default
        set(value) { if (field != value) { field = value; applySize() } }

    /** Draw calls in the last frame's colour pass, after instancing. */
    @Volatile var lastDraws = 0
        private set
    /** Draw calls in the last frame's shadow pass. */
    @Volatile var lastShadowDraws = 0
        private set

    private val main = Handler(Looper.getMainLooper())
    private val lock = ReentrantLock()
    private val changed = lock.newCondition()
    private var frame: GpuSceneFrame? = null
    private var published = 0L
    private var active = true
    private var running = false
    private var resized = false
    private var failed = false
    private var thread: Thread? = null

    init { holder.addCallback(this) }

    override fun onSizeChanged(width: Int, height: Int, oldWidth: Int, oldHeight: Int) {
        super.onSizeChanged(width, height, oldWidth, oldHeight)
        applySize()
    }

    private fun applySize() {
        if (width <= 0 || height <= 0) return
        val (w, h) = options.renderSize(width, height)
        holder.setFixedSize(w, h)
    }

    fun publish(next: GpuSceneFrame) = lock.withLock {
        frame = next
        published++
        changed.signalAll()
    }

    /** An inactive view keeps its device but stops drawing. */
    fun setActive(value: Boolean) = lock.withLock {
        active = value
        changed.signalAll()
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        val surface = holder.surface
        lock.withLock {
            if (failed) return
            running = true
            resized = false
        }
        thread = Thread({ run(surface) }, "JoyframeVulkan").also { it.start() }
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) = lock.withLock {
        resized = true
        changed.signalAll()
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        lock.withLock {
            running = false
            changed.signalAll()
        }
        // The surface must not outlive this call in Vulkan's hands.
        thread?.join()
        thread = null
    }

    private fun run(surface: Surface) {
        var host = 0L
        var renderer: ExternalVulkanRenderer? = null
        try {
            host = NativeVulkanSurface.create(surface)
            check(host != 0L) { "Vulkan surface host was not created" }
            val h = NativeVulkanSurface.handles(host)
            renderer = ExternalVulkanRenderer.create(context, physicalDevice = h[0], device = h[1], renderPass = h[2],
                queue = h[3], queueFamilyIndex = h[4].toInt(), frameSlots = FRAMES_IN_FLIGHT)
            var assetKey: String? = null
            var taken = -1L
            var drawn = false
            while (true) {
                val (current, resize) = lock.withLock {
                    var remaining = MAX_WAIT_NANOS
                    while (running && (!active || frame == null || (published == taken && remaining > 0L)))
                        remaining = changed.awaitNanos(if (!active || frame == null) MAX_WAIT_NANOS else remaining)
                    if (!running) return
                    taken = published
                    val r = resized
                    resized = false
                    frame!! to r
                }
                if (resize) NativeVulkanSurface.resized(host)
                if (current.assets.cacheKey != assetKey) {
                    // prepareAssets frees the old bank: nothing in flight may still use it.
                    NativeVulkanSurface.waitIdle(host)
                    renderer.prepareAssets(current.assets)
                    assetKey = current.assets.cacheKey
                }
                val begun = NativeVulkanSurface.begin(host) ?: continue
                val command = begun[0]
                val width = begun[2].toInt()
                val height = begun[3].toInt()
                val view = renderer.prepareView(current, command, width, height, begun[1].toInt())
                lastDraws = view.batches.color.size
                lastShadowDraws = view.batches.shadow.size
                val clear = current.environment.clearColor
                NativeVulkanSurface.beginPass(host, clear.red, clear.green, clear.blue)
                renderer.renderPrepared(view, command)
                NativeVulkanSurface.end(host)
                if (!drawn) {
                    drawn = true
                    main.post { onFirstFrame?.invoke() }
                }
            }
        } catch (t: Throwable) {
            Log.e("Joyframe", "Vulkan view failed; it will draw no more", t)
            lock.withLock { failed = true }
            main.post { onFailure?.invoke(t) }
        } finally {
            if (host != 0L) NativeVulkanSurface.waitIdle(host)
            try { renderer?.close() } catch (t: Throwable) { Log.e("Joyframe", "Vulkan renderer close failed", t) }
            if (host != 0L) NativeVulkanSurface.destroy(host)
        }
    }

    private companion object {
        const val FRAMES_IN_FLIGHT = 2
        const val MAX_WAIT_NANOS = 50_000_000L
    }
}

internal object NativeVulkanSurface {
    init { System.loadLibrary("joyframe_vulkan") }
    external fun create(surface: Surface): Long
    /** Physical device, device, render pass, queue, queue family. */
    external fun handles(host: Long): LongArray
    /** Command buffer, frame slot, width, height; null when the swapchain was rebuilt. */
    external fun begin(host: Long): LongArray?
    external fun beginPass(host: Long, red: Float, green: Float, blue: Float)
    external fun end(host: Long)
    external fun resized(host: Long)
    external fun waitIdle(host: Long)
    external fun destroy(host: Long)
}
