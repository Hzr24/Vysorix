package com.vysorix.protocol

import com.vysorix.encoder.EncodedFrame
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * Vysorix binary protocol packetizer for ultra-low latency USB streaming.
 * Header size: strictly 36 bytes, little-endian.
 */
object VysorixProtocol {
    const val PROTOCOL_MAGIC = 0x56595358 // "VYSX"
    const val PROTOCOL_VERSION: Short = 1
    const val HEADER_SIZE = 36

    const val TYPE_VIDEO_CONFIG: Short = 0x0001
    const val TYPE_VIDEO_FRAME: Short = 0x0002
    const val TYPE_KEY_FRAME: Short = 0x0003
    const val TYPE_HEARTBEAT: Short = 0x0004
    const val TYPE_CONTROL: Short = 0x0005
    const val TYPE_INPUT_EVENT: Short = 0x0006
    const val TYPE_AUDIO_CONFIG: Short = 0x0007
    const val TYPE_AUDIO_FRAME: Short = 0x0008
    const val TYPE_REQUEST_KEY_FRAME: Short = 0x0009
    const val TYPE_SET_BITRATE: Short = 0x000A

    const val FLAG_NONE = 0x00000000
    const val FLAG_KEYFRAME = 0x00000001
    const val FLAG_CONFIG = 0x00000002
    const val FLAG_DROPPABLE = 0x00000004

    /**
     * Builds a packet header into the target ByteBuffer.
     */
    fun writeHeader(
        target: ByteBuffer,
        type: Short,
        flags: Int,
        frameId: Long,
        packetId: Int,
        timestampNs: Long,
        payloadSize: Int
    ) {
        target.order(ByteOrder.LITTLE_ENDIAN)
        target.putInt(PROTOCOL_MAGIC)
        target.putShort(PROTOCOL_VERSION)
        target.putShort(type)
        target.putInt(flags)
        target.putLong(frameId)
        target.putInt(packetId)
        target.putLong(timestampNs)
        target.putInt(payloadSize)
    }

    /**
     * Encapsulates an EncodedFrame into a Vysorix protocol packet.
     */
    fun packetizeFrame(frame: EncodedFrame): ByteArray {
        val totalSize = HEADER_SIZE + frame.size
        val packetBuffer = ByteBuffer.allocate(totalSize).order(ByteOrder.LITTLE_ENDIAN)

        val type = if (frame.isKeyFrame) TYPE_KEY_FRAME else TYPE_VIDEO_FRAME
        val flags = if (frame.isKeyFrame) FLAG_KEYFRAME else FLAG_NONE

        writeHeader(
            target = packetBuffer,
            type = type,
            flags = flags,
            frameId = frame.frameIndex,
            packetId = 0,
            timestampNs = frame.encoderTimestampNs,
            payloadSize = frame.size
        )

        val originalPos = frame.data.position()
        frame.data.get(packetBuffer.array(), HEADER_SIZE, frame.size)
        frame.data.position(originalPos)

        return packetBuffer.array()
    }

    /**
     * Builds a VideoConfig packet sent during initial handshake or resolution changes.
     */
    fun buildVideoConfigPacket(
        width: Int,
        height: Int,
        frameRate: Int,
        bitrate: Int,
        codecId: Int = 0 // 0 = H264, 1 = HEVC
    ): ByteArray {
        val payloadSize = 20
        val totalSize = HEADER_SIZE + payloadSize
        val buffer = ByteBuffer.allocate(totalSize).order(ByteOrder.LITTLE_ENDIAN)

        writeHeader(
            target = buffer,
            type = TYPE_VIDEO_CONFIG,
            flags = FLAG_CONFIG,
            frameId = 0L,
            packetId = 0,
            timestampNs = System.nanoTime(),
            payloadSize = payloadSize
        )

        buffer.putInt(width)
        buffer.putInt(height)
        buffer.putInt(frameRate)
        buffer.putInt(bitrate)
        buffer.putInt(codecId)

        return buffer.array()
    }

    /**
     * Builds an AudioConfig packet sent once when audio capture starts.
     * Payload: 16 bytes (sampleRate:u32, channels:u16, bitsPerSample:u16, reserved:u64).
     */
    fun buildAudioConfigPacket(
        sampleRate: Int = 48000,
        channels: Int = 2,
        bitsPerSample: Int = 16
    ): ByteArray {
        val payloadSize = 16
        val totalSize = HEADER_SIZE + payloadSize
        val buffer = ByteBuffer.allocate(totalSize).order(ByteOrder.LITTLE_ENDIAN)

        writeHeader(
            target = buffer,
            type = TYPE_AUDIO_CONFIG,
            flags = FLAG_NONE,
            frameId = 0L,
            packetId = 0,
            timestampNs = System.nanoTime(),
            payloadSize = payloadSize
        )

        buffer.putInt(sampleRate)
        buffer.putShort(channels.toShort())
        buffer.putShort(bitsPerSample.toShort())
        buffer.putLong(0L) // reserved

        return buffer.array()
    }

    /**
     * Wraps a raw PCM byte array in an AudioFrame packet.
     */
    fun packetizeAudioData(pcmData: ByteArray, timestampNs: Long): ByteArray {
        val totalSize = HEADER_SIZE + pcmData.size
        val buffer = ByteBuffer.allocate(totalSize).order(ByteOrder.LITTLE_ENDIAN)

        writeHeader(
            target = buffer,
            type = TYPE_AUDIO_FRAME,
            flags = FLAG_NONE,
            frameId = 0L,
            packetId = 0,
            timestampNs = timestampNs,
            payloadSize = pcmData.size
        )

        buffer.put(pcmData)
        return buffer.array()
    }
}
