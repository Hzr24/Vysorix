package com.vysorix.protocol

import com.vysorix.encoder.EncodedFrame
import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder

class VysorixProtocolTest {

    @Test
    fun testVideoConfigPacket() {
        val bytes = VysorixProtocol.buildVideoConfigPacket(
            width = 1080,
            height = 1920,
            frameRate = 60,
            bitrate = 8000000,
            codecId = 0
        )

        assertEquals(VysorixProtocol.HEADER_SIZE + 20, bytes.size)
        val buf = ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN)

        val magic = buf.getInt()
        val version = buf.getShort()
        val type = buf.getShort()
        val flags = buf.getInt()
        val frameId = buf.getLong()
        val packetId = buf.getInt()
        val timestamp = buf.getLong()
        val payloadSize = buf.getInt()

        assertEquals(VysorixProtocol.PROTOCOL_MAGIC, magic)
        assertEquals(VysorixProtocol.PROTOCOL_VERSION, version)
        assertEquals(VysorixProtocol.TYPE_VIDEO_CONFIG, type)
        assertEquals(VysorixProtocol.FLAG_CONFIG, flags)
        assertEquals(0L, frameId)
        assertEquals(0, packetId)
        assertTrue(timestamp > 0)
        assertEquals(20, payloadSize)

        val width = buf.getInt()
        val height = buf.getInt()
        val fps = buf.getInt()
        val bitrate = buf.getInt()
        val codec = buf.getInt()

        assertEquals(1080, width)
        assertEquals(1920, height)
        assertEquals(60, fps)
        assertEquals(8000000, bitrate)
        assertEquals(0, codec)
    }

    @Test
    fun testPacketizeEncodedFrame() {
        val payload = byteArrayOf(0x00, 0x00, 0x00, 0x01, 0x65, 0x88.toByte(), 0x22)
        val frameBuffer = ByteBuffer.wrap(payload)
        val frame = EncodedFrame(
            data = frameBuffer,
            size = payload.size,
            presentationTimeUs = 50000L,
            flags = android.media.MediaCodec.BUFFER_FLAG_KEY_FRAME,
            frameIndex = 42L,
            encoderTimestampNs = 123456789L
        )

        val packetBytes = VysorixProtocol.packetizeFrame(frame)
        assertEquals(VysorixProtocol.HEADER_SIZE + payload.size, packetBytes.size)

        val buf = ByteBuffer.wrap(packetBytes).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(VysorixProtocol.PROTOCOL_MAGIC, buf.getInt())
        assertEquals(VysorixProtocol.PROTOCOL_VERSION, buf.getShort())
        assertEquals(VysorixProtocol.TYPE_KEY_FRAME, buf.getShort())
        assertEquals(VysorixProtocol.FLAG_KEYFRAME, buf.getInt())
        assertEquals(42L, buf.getLong())
        assertEquals(0, buf.getInt())
        assertEquals(123456789L, buf.getLong())
        assertEquals(payload.size, buf.getInt())

        val extractedPayload = ByteArray(payload.size)
        buf.get(extractedPayload)
        for (i in payload.indices) {
            assertEquals(payload[i], extractedPayload[i])
        }
    }
}
