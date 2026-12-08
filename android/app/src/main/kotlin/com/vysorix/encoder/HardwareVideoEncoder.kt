package com.vysorix.encoder

import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.HandlerThread
import android.util.Log
import android.view.Surface
import java.nio.ByteBuffer
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong

/**
 * High-performance hardware video encoder utilizing MediaCodec with COLOR_FormatSurface.
 * Zero-copy: Accepts frames directly on inputSurface from VirtualDisplay and dispatches H.264 bitstream.
 */
class HardwareVideoEncoder(
    val config: VideoEncoderConfig,
    private val frameCallback: (EncodedFrame) -> Unit
) {
    companion object {
        private const val TAG = "Vysorix-HwEncoder"
    }

    private val mediaCodec: MediaCodec = MediaCodec.createEncoderByType(config.codec.mimeType)
    private val encoderThread = HandlerThread("Vysorix-EncoderThread").apply { start() }
    private val encoderHandler = Handler(encoderThread.looper)

    val inputSurface: Surface
    val isRunning = AtomicBoolean(false)
    val totalFramesEncoded = AtomicLong(0)
    val totalKeyFrames = AtomicLong(0)
    val totalBytesEncoded = AtomicLong(0)

    var outputFormat: MediaFormat? = null
        private set

    init {
        mediaCodec.setCallback(object : MediaCodec.Callback() {
            override fun onInputBufferAvailable(codec: MediaCodec, index: Int) {
                // Surface input mode does not use input buffer callbacks
            }

            override fun onOutputBufferAvailable(
                codec: MediaCodec,
                index: Int,
                bufferInfo: MediaCodec.BufferInfo
            ) {
                if (!isRunning.get()) {
                    try {
                        codec.releaseOutputBuffer(index, false)
                    } catch (_: Exception) {}
                    return
                }

                try {
                    val outputBuffer = codec.getOutputBuffer(index)
                    if (outputBuffer != null && bufferInfo.size > 0) {
                        outputBuffer.position(bufferInfo.offset)
                        outputBuffer.limit(bufferInfo.offset + bufferInfo.size)

                        val frameIndex = totalFramesEncoded.incrementAndGet()
                        val isKey = (bufferInfo.flags and MediaCodec.BUFFER_FLAG_KEY_FRAME) != 0
                        if (isKey) {
                            totalKeyFrames.incrementAndGet()
                        }
                        totalBytesEncoded.addAndGet(bufferInfo.size.toLong())

                        val frame = EncodedFrame(
                            data = outputBuffer,
                            size = bufferInfo.size,
                            presentationTimeUs = bufferInfo.presentationTimeUs,
                            flags = bufferInfo.flags,
                            frameIndex = frameIndex,
                            encoderTimestampNs = System.nanoTime()
                        )

                        frameCallback(frame)
                    }
                } catch (e: Exception) {
                    Log.e(TAG, "Error processing encoded output buffer", e)
                } finally {
                    try {
                        codec.releaseOutputBuffer(index, false)
                    } catch (e: Exception) {
                        Log.e(TAG, "Error releasing output buffer", e)
                    }
                }
            }

            override fun onError(codec: MediaCodec, e: MediaCodec.CodecException) {
                Log.e(TAG, "MediaCodec error [isRecoverable=${e.isRecoverable}, isTransient=${e.isTransient}]", e)
            }

            override fun onOutputFormatChanged(codec: MediaCodec, format: MediaFormat) {
                outputFormat = format
                Log.i(TAG, "MediaCodec output format changed: $format")
            }
        }, encoderHandler)

        try {
            mediaCodec.configure(config.toMediaFormat(), null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
        } catch (e: Exception) {
            if (config.codec == VideoCodec.H264 && config.profile != MediaCodecInfo.CodecProfileLevel.AVCProfileBaseline) {
                Log.w(TAG, "Failed to configure encoder with profile ${config.profile}, falling back to Baseline", e)
                val fallbackFormat = config.copy(profile = MediaCodecInfo.CodecProfileLevel.AVCProfileBaseline).toMediaFormat()
                mediaCodec.configure(fallbackFormat, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
            } else {
                throw e
            }
        }
        inputSurface = mediaCodec.createInputSurface()

        // Rate-limit the compositor surface on Android 11+ (API 30+).
        // On 120Hz/144Hz devices, SurfaceFlinger would otherwise render into this surface
        // at the physical screen rate, causing queue thrashing and tearing in the captured stream.
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            try {
                inputSurface.setFrameRate(
                    config.frameRate.toFloat(),
                    Surface.FRAME_RATE_COMPATIBILITY_DEFAULT
                )
                Log.i(TAG, "Input surface frame rate throttled to ${config.frameRate} fps")
            } catch (e: Exception) {
                Log.w(TAG, "Failed to set input surface frame rate: ${e.message}")
            }
        }

        Log.i(TAG, "Hardware encoder initialized for ${config.codec.displayName} (${config.width}x${config.height} @ ${config.bitrate / 1_000_000}Mbps)")
    }

    /**
     * Starts the hardware encoder.
     */
    fun start() {
        if (isRunning.compareAndSet(false, true)) {
            mediaCodec.start()
            Log.i(TAG, "Hardware encoder started successfully")
        }
    }

    /**
     * Dynamically requests an immediate sync keyframe (I-frame) from the hardware encoder.
     */
    fun requestKeyFrame() {
        if (!isRunning.get()) return
        val params = Bundle().apply {
            putInt(MediaCodec.PARAMETER_KEY_REQUEST_SYNC_FRAME, 0)
        }
        try {
            mediaCodec.setParameters(params)
            Log.d(TAG, "Sync keyframe requested")
        } catch (e: Exception) {
            Log.e(TAG, "Failed to request sync keyframe", e)
        }
    }

    /**
     * Dynamically adjusts the target encoding bitrate on the fly.
     */
    fun updateBitrate(newBitrate: Int) {
        if (!isRunning.get() || newBitrate < 500_000) return
        val params = Bundle().apply {
            putInt(MediaCodec.PARAMETER_KEY_VIDEO_BITRATE, newBitrate)
        }
        try {
            mediaCodec.setParameters(params)
            Log.i(TAG, "Bitrate dynamically updated to ${newBitrate / 1_000_000} Mbps")
        } catch (e: Exception) {
            Log.e(TAG, "Failed to update bitrate", e)
        }
    }

    /**
     * Cleanly stops and releases the hardware encoder and background thread.
     */
    fun stop() {
        if (!isRunning.compareAndSet(true, false)) {
            return
        }

        try {
            mediaCodec.signalEndOfInputStream()
        } catch (_: Exception) {}

        try {
            mediaCodec.stop()
        } catch (e: Exception) {
            Log.e(TAG, "Error stopping media codec", e)
        }

        try {
            mediaCodec.release()
        } catch (e: Exception) {
            Log.e(TAG, "Error releasing media codec", e)
        }

        try {
            inputSurface.release()
        } catch (e: Exception) {
            Log.e(TAG, "Error releasing input surface", e)
        }

        encoderThread.quitSafely()
        Log.i(TAG, "Hardware encoder stopped. Encoded: ${totalFramesEncoded.get()} frames (${totalKeyFrames.get()} keyframes, ${totalBytesEncoded.get()} bytes)")
    }
}
