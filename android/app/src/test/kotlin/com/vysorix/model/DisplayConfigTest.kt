package com.vysorix.model

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class DisplayConfigTest {

    @Test
    fun testAlignDimensionsTo16Pixels() {
        // Standard non-divisible numbers should align to 16
        val (w1, h1) = DisplayConfig.alignDimensions(1080, 2400)
        assertEquals(1072, w1) // 1072 is 67 * 16
        assertEquals(2400, h1) // 2400 is 150 * 16

        assertTrue(w1 % 16 == 0)
        assertTrue(h1 % 16 == 0)

        // Minimum boundary
        val (wMin, hMin) = DisplayConfig.alignDimensions(5, 5)
        assertEquals(16, wMin)
        assertEquals(16, hMin)
    }

    @Test
    fun testNativePortraitCalculation() {
        val config = DisplayConfig(
            nativeWidth = 1080,
            nativeHeight = 2400,
            densityDpi = 420,
            refreshRate = 120.0f
        )

        assertTrue(config.isPortrait)

        val (targetW, targetH) = config.calculateTargetDimensions(maxDimension = 0)
        assertEquals(1072, targetW)
        assertEquals(2400, targetH)
        assertTrue(targetW % 16 == 0)
        assertTrue(targetH % 16 == 0)
    }

    @Test
    fun testDownscalePreservesAspectRatio() {
        // 1440 x 3200 phone downscaled to 1920 max edge
        val config = DisplayConfig(
            nativeWidth = 1440,
            nativeHeight = 3200,
            densityDpi = 560,
            refreshRate = 120.0f
        )

        val (targetW, targetH) = config.calculateTargetDimensions(maxDimension = 1920)

        // Aspect ratio: 1440 / 3200 = 0.45
        // 1920 * 0.45 = 864
        assertEquals(1920, targetH)
        assertEquals(864, targetW) // 864 is 54 * 16

        assertTrue(targetW % 16 == 0)
        assertTrue(targetH % 16 == 0)
    }

    @Test
    fun testLandscapeResolution() {
        val config = DisplayConfig(
            nativeWidth = 2560,
            nativeHeight = 1600,
            densityDpi = 320,
            refreshRate = 90.0f
        )

        assertTrue(!config.isPortrait)

        val (targetW, targetH) = config.calculateTargetDimensions(maxDimension = 1920)
        assertEquals(1920, targetW)
        // 1600 * (1920 / 2560) = 1200
        assertEquals(1200, targetH) // 1200 is 75 * 16

        assertTrue(targetW % 16 == 0)
        assertTrue(targetH % 16 == 0)
    }
}
