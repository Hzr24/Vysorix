package com.vysorix.model

import android.content.Context
import android.graphics.Rect
import android.hardware.display.DisplayManager
import android.os.Build
import android.view.Display
import android.view.Surface
import android.view.WindowManager
import kotlin.math.roundToInt

/**
 * Encapsulates the display characteristics of the Android device.
 * Dynamically queries native resolution, density, and refresh rate without hard-coding values.
 */
data class DisplayConfig(
    val nativeWidth: Int,
    val nativeHeight: Int,
    val densityDpi: Int,
    val refreshRate: Float,
    val rotation: Int = Surface.ROTATION_0
) {
    val isPortrait: Boolean
        get() = nativeHeight >= nativeWidth

    /**
     * Calculates capture dimensions based on an optional max dimension constraint (e.g. 1080, 1440, 2160),
     * preserving the device's exact aspect ratio and aligning to 16-pixel boundaries required by hardware video encoders.
     */
    fun calculateTargetDimensions(maxDimension: Int = 0): Pair<Int, Int> {
        val currentMax = maxOf(nativeWidth, nativeHeight)
        val currentMin = minOf(nativeWidth, nativeHeight)

        if (maxDimension <= 0 || currentMax <= maxDimension) {
            // Native resolution aligned to 16 pixels
            return alignDimensions(nativeWidth, nativeHeight)
        }

        val scale = maxDimension.toFloat() / currentMax.toFloat()
        val scaledMin = (currentMin * scale).roundToInt()

        val (targetWidth, targetHeight) = if (isPortrait) {
            scaledMin to maxDimension
        } else {
            maxDimension to scaledMin
        }

        return alignDimensions(targetWidth, targetHeight)
    }

    companion object {
        /**
         * Aligns width and height to 16-pixel boundaries (macroblock alignment)
         * to guarantee hardware encoder compatibility across all SoC vendors.
         */
        fun alignDimensions(width: Int, height: Int, alignment: Int = 16): Pair<Int, Int> {
            val alignedW = (width / alignment) * alignment
            val alignedH = (height / alignment) * alignment
            return maxOf(alignedW, alignment) to maxOf(alignedH, alignment)
        }

        /**
         * Queries the primary display metrics from the system WindowManager.
         * Uses modern WindowMetrics on Android 11+ (API 30+) with DisplayMetrics fallback.
         */
        fun fromContext(context: Context): DisplayConfig {
            val displayManager = context.getSystemService(Context.DISPLAY_SERVICE) as DisplayManager
            val display: Display? = displayManager.getDisplay(Display.DEFAULT_DISPLAY)

            val rotation = display?.rotation ?: Surface.ROTATION_0
            val refreshRate = display?.refreshRate ?: 60.0f

            // Query physical display metrics directly from the default display.
            // getRealMetrics accounts for active display orientation (width x height swap).
            val metrics = android.util.DisplayMetrics()
            @Suppress("DEPRECATION")
            display?.getRealMetrics(metrics)

            var width = metrics.widthPixels
            var height = metrics.heightPixels
            val dpi = if (metrics.densityDpi > 0) metrics.densityDpi else context.resources.configuration.densityDpi

            if (width <= 0 || height <= 0) {
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R && display != null) {
                    val displayContext = context.createDisplayContext(display)
                    val wm = displayContext.getSystemService(WindowManager::class.java)
                    val bounds = wm.maximumWindowMetrics.bounds
                    width = bounds.width()
                    height = bounds.height()
                }
            }

            return DisplayConfig(
                nativeWidth = width,
                nativeHeight = height,
                densityDpi = dpi,
                refreshRate = refreshRate,
                rotation = rotation
            )
        }
    }
}
