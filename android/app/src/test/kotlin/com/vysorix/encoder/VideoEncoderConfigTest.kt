package com.vysorix.encoder

import android.media.MediaCodec
import android.media.MediaCodecInfo
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.ByteBuffer

class VideoEncoderConfigTest {

    @Test
    fun testDefaultConfiguration() {
        val config = VideoEncoderConfig(
            width = 1088,
            height = 2400
        )

        assertEquals(VideoCodec.H264, config.codec)
        assertEquals(1088, config.width)
        assertEquals(2400, config.height)
        assertEquals(16_000_000, config.bitrate)
        assertEquals(60, config.frameRate)
        assertEquals(1, config.iFrameIntervalSeconds)
        assertEquals(MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_CBR, config.bitrateMode)
        assertEquals(MediaCodecInfo.CodecProfileLevel.AVCProfileBaseline, config.profile)
    }

    @Test(expected = IllegalArgumentException::class)
    fun testRejectsOddWidth() {
        VideoEncoderConfig(
            width = 1081, // Odd dimension
            height = 1920
        )
    }

    @Test(expected = IllegalArgumentException::class)
    fun testRejectsOddHeight() {
        VideoEncoderConfig(
            width = 1080,
            height = 1921 // Odd dimension
        )
    }

    @Test(expected = IllegalArgumentException::class)
    fun testRejectsLowBitrate() {
        VideoEncoderConfig(
            width = 1080,
            height = 1920,
            bitrate = 100_000 // Less than 500 kbps
        )
    }

    @Test(expected = IllegalArgumentException::class)
    fun testRejectsLowFramerate() {
        VideoEncoderConfig(
            width = 1080,
            height = 1920,
            frameRate = 10 // Less than 15 fps
        )
    }

    @Test
    fun testVideoCodecProperties() {
        assertEquals("video/avc", VideoCodec.H264.mimeType)
        assertEquals("video/hevc", VideoCodec.H265_HEVC.mimeType)

        assertEquals(VideoCodec.H264, VideoCodec.fromMimeType("video/avc"))
        assertEquals(VideoCodec.H264, VideoCodec.fromMimeType("VIDEO/AVC"))
        assertEquals(VideoCodec.H265_HEVC, VideoCodec.fromMimeType("video/hevc"))
        assertEquals(VideoCodec.H264, VideoCodec.fromMimeType("unknown/mime"))
    }

    @Test
    fun testCustomConfigParameters() {
        val config = VideoEncoderConfig(
            codec = VideoCodec.H265_HEVC,
            width = 1440,
            height = 2560,
            bitrate = 15_000_000,
            frameRate = 120,
            iFrameIntervalSeconds = 2,
            bitrateMode = MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_VBR
        )

        assertEquals(VideoCodec.H265_HEVC, config.codec)
        assertEquals(1440, config.width)
        assertEquals(2560, config.height)
        assertEquals(15_000_000, config.bitrate)
        assertEquals(120, config.frameRate)
        assertEquals(2, config.iFrameIntervalSeconds)
        assertEquals(MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_VBR, config.bitrateMode)
    }

    @Test
    fun testEncodedFrameFlags() {
        val buffer = ByteBuffer.allocate(64)

        val keyFrame = EncodedFrame(
            data = buffer,
            size = 64,
            presentationTimeUs = 1000L,
            flags = MediaCodec.BUFFER_FLAG_KEY_FRAME,
            frameIndex = 1L,
            encoderTimestampNs = 123456789L
        )
        assertTrue(keyFrame.isKeyFrame)
        assertFalse(keyFrame.isConfig)
        assertFalse(keyFrame.isEndOfStream)

        val configFrame = EncodedFrame(
            data = buffer,
            size = 32,
            presentationTimeUs = 0L,
            flags = MediaCodec.BUFFER_FLAG_CODEC_CONFIG,
            frameIndex = 0L,
            encoderTimestampNs = 123450000L
        )
        assertFalse(configFrame.isKeyFrame)
        assertTrue(configFrame.isConfig)

        val eosFrame = EncodedFrame(
            data = buffer,
            size = 0,
            presentationTimeUs = 5000L,
            flags = MediaCodec.BUFFER_FLAG_END_OF_STREAM,
            frameIndex = 100L,
            encoderTimestampNs = 123500000L
        )
        assertTrue(eosFrame.isEndOfStream)

        val pFrame = EncodedFrame(
            data = buffer,
            size = 128,
            presentationTimeUs = 2000L,
            flags = 0,
            frameIndex = 2L,
            encoderTimestampNs = 123460000L
        )
        assertFalse(pFrame.isKeyFrame)
        assertFalse(pFrame.isConfig)
    }
}
