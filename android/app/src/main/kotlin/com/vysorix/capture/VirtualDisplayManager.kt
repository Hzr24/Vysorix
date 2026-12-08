package com.vysorix.capture

import android.content.Context
import android.graphics.PixelFormat
import android.hardware.display.DisplayManager
import android.hardware.display.VirtualDisplay
import android.media.ImageReader
import android.media.projection.MediaProjection
import android.os.Handler
import android.os.HandlerThread
import android.util.Log
import android.view.Surface
import com.vysorix.model.DisplayConfig
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong

/**
 * Manages the VirtualDisplay lifecycle for zero-copy hardware surface capture.
 * Routes the display pipeline directly to a GPU surface without CPU buffer conversions.
 */
class VirtualDisplayManager(
    private val context: Context,
    private val mediaProjection: MediaProjection
) {
    companion object {
        private const val TAG = "Vysorix-VirtualDisplay"
        private const val VIRTUAL_DISPLAY_NAME = "Vysorix-Capture"
    }

    internal var virtualDisplay: VirtualDisplay? = null
    private var handlerThread: HandlerThread? = null
    private var backgroundHandler: Handler? = null

    // For Phase 2 standalone verification: lightweight hardware surface
    private var verificationReader: ImageReader? = null
    private var targetSurface: Surface? = null

    val isRunning = AtomicBoolean(false)
    val frameCount = AtomicLong(0)
    val lastFrameTimestampNs = AtomicLong(0)

    var currentWidth: Int = 0
        private set
    var currentHeight: Int = 0
        private set
    var currentDpi: Int = 0
        private set

    /**
     * Starts capturing screen into the specified hardware surface.
     * If externalSurface is null, allocates an ImageReader surface for Phase 2 verification.
     */
    fun startCapture(
        displayConfig: DisplayConfig,
        maxDimension: Int = 0,
        externalSurface: Surface? = null,
        onStopCallback: (() -> Unit)? = null
    ) {
        if (isRunning.get()) {
            Log.w(TAG, "VirtualDisplay is already active")
            return
        }

        val (width, height) = displayConfig.calculateTargetDimensions(maxDimension)
        currentWidth = width
        currentHeight = height
        currentDpi = displayConfig.densityDpi

        // Background handler thread for capture callbacks
        val thread = HandlerThread("Vysorix-CaptureThread").apply { start() }
        handlerThread = thread
        val handler = Handler(thread.looper)
        backgroundHandler = handler

        // Register MediaProjection stop callback
        mediaProjection.registerCallback(object : MediaProjection.Callback() {
            override fun onStop() {
                Log.i(TAG, "MediaProjection callback onStop received")
                stopCapture()
                onStopCallback?.invoke()
            }
        }, handler)

        // Select surface: external hardware surface (Phase 3 MediaCodec) or verification surface
        val surface = if (externalSurface != null) {
            targetSurface = externalSurface
            externalSurface
        } else {
            val reader = ImageReader.newInstance(width, height, PixelFormat.RGBA_8888, 2)
            reader.setOnImageAvailableListener({ imageReader ->
                val image = imageReader.acquireLatestImage()
                if (image != null) {
                    frameCount.incrementAndGet()
                    lastFrameTimestampNs.set(System.nanoTime())
                    image.close() // Discard immediately without copying pixels to CPU
                }
            }, handler)
            verificationReader = reader
            reader.surface
        }

        val flags = DisplayManager.VIRTUAL_DISPLAY_FLAG_AUTO_MIRROR or
                    DisplayManager.VIRTUAL_DISPLAY_FLAG_PUBLIC

        virtualDisplay = mediaProjection.createVirtualDisplay(
            VIRTUAL_DISPLAY_NAME,
            width,
            height,
            currentDpi,
            flags,
            surface,
            object : VirtualDisplay.Callback() {
                override fun onPaused() {
                    Log.d(TAG, "VirtualDisplay paused")
                }

                override fun onResumed() {
                    Log.d(TAG, "VirtualDisplay resumed")
                }

                override fun onStopped() {
                    Log.d(TAG, "VirtualDisplay stopped")
                }
            },
            handler
        )

        isRunning.set(true)
        Log.i(TAG, "VirtualDisplay started: ${width}x${height} @ ${currentDpi}dpi")
    }

    /**
     * Dynamically updates the capture resolution/surface when device orientation or config changes.
     */
    fun resize(width: Int, height: Int, densityDpi: Int) {
        val (alignedW, alignedH) = DisplayConfig.alignDimensions(width, height)
        currentWidth = alignedW
        currentHeight = alignedH
        currentDpi = densityDpi
        virtualDisplay?.resize(alignedW, alignedH, densityDpi)
        Log.i(TAG, "VirtualDisplay resized to: ${alignedW}x${alignedH} @ ${densityDpi}dpi")
    }

    /**
     * Atomically sets a new rendering surface and resizes the VirtualDisplay.
     * Used when the hardware encoder is restarted for a new orientation/resolution.
     */
    fun updateSurfaceAndSize(surface: Surface, width: Int, height: Int, densityDpi: Int) {
        val (alignedW, alignedH) = DisplayConfig.alignDimensions(width, height)
        currentWidth = alignedW
        currentHeight = alignedH
        currentDpi = densityDpi
        targetSurface = surface
        virtualDisplay?.setSurface(surface)
        virtualDisplay?.resize(alignedW, alignedH, densityDpi)
        Log.i(TAG, "VirtualDisplay updated surface and resized to: ${alignedW}x${alignedH} @ ${densityDpi}dpi")
    }

    /**
     * Cleanly stops and releases the VirtualDisplay and background thread.
     */
    fun stopCapture() {
        if (!isRunning.compareAndSet(true, false)) {
            return
        }

        try {
            virtualDisplay?.release()
            virtualDisplay = null
        } catch (e: Exception) {
            Log.e(TAG, "Error releasing virtual display", e)
        }

        try {
            verificationReader?.close()
            verificationReader = null
        } catch (e: Exception) {
            Log.e(TAG, "Error closing verification reader", e)
        }

        handlerThread?.quitSafely()
        handlerThread = null
        backgroundHandler = null

        Log.i(TAG, "VirtualDisplay stopped cleanly. Total frames: ${frameCount.get()}")
    }
}
