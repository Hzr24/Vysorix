package com.vysorix.encoder

import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.os.Build

data class VideoEncoderConfig(
    val codec: VideoCodec = VideoCodec.H264,
    val width: Int,
    val height: Int,
    val bitrate: Int = DEFAULT_BITRATE,
    val frameRate: Int = DEFAULT_FRAME_RATE,
    val iFrameIntervalSeconds: Int = DEFAULT_IFRAME_INTERVAL_SECONDS,
    val bitrateMode: Int = MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_CBR,
    val profile: Int = MediaCodecInfo.CodecProfileLevel.AVCProfileBaseline, // Baseline = no B-frames, lowest encoder latency
    val repeatPreviousFrameAfterUs: Long = DEFAULT_REPEAT_FRAME_US
) {
    companion object {
        const val DEFAULT_BITRATE = 16_000_000 // 16 Mbps — crisp 1080p–1440p on PC monitors
        const val DEFAULT_FRAME_RATE = 60
        const val DEFAULT_IFRAME_INTERVAL_SECONDS = 1
        const val DEFAULT_REPEAT_FRAME_US = 100_000L // 100ms keep-alive
    }

    init {
        require(width > 0 && width % 2 == 0) { "Width must be positive and even (got $width)" }
        require(height > 0 && height % 2 == 0) { "Height must be positive and even (got $height)" }
        require(bitrate >= 500_000) { "Bitrate must be at least 500 kbps (got $bitrate)" }
        require(frameRate >= 15) { "Framerate must be at least 15 fps (got $frameRate)" }
    }

    /**
     * Constructs an Android MediaFormat tailored for real-time, low-latency streaming.
     */
    fun toMediaFormat(): MediaFormat {
        val format = MediaFormat.createVideoFormat(codec.mimeType, width, height).apply {
            setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
            setInteger(MediaFormat.KEY_BIT_RATE, bitrate)
            setInteger(MediaFormat.KEY_FRAME_RATE, frameRate)
            setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, iFrameIntervalSeconds)
            setInteger(MediaFormat.KEY_BITRATE_MODE, bitrateMode)
            setLong(MediaFormat.KEY_REPEAT_PREVIOUS_FRAME_AFTER, repeatPreviousFrameAfterUs)

            // Real-time lowest latency priority hints
            setInteger(MediaFormat.KEY_PRIORITY, 0)

            // Complexity 0: request fastest (lowest quality/effort) encoding path.
            // On hardware encoders (Qualcomm, MediaTek) this disables multi-pass rate
            // control and look-ahead that would add 1–3 frames of encoder pipeline delay.
            setInteger(MediaFormat.KEY_COMPLEXITY, 0)

            // Vendor low-latency hint recognised by most SoC encoder HALs.
            // This is separate from KEY_LATENCY (which is an Android 11+ framework key);
            // some HALs only respond to this numeric form.
            setInteger("low-latency", 1)
        }

        // Apply profile for H.264
        if (codec == VideoCodec.H264) {
            format.setInteger(MediaFormat.KEY_PROFILE, profile)
        }

        // Prepend SPS/PPS headers to every IDR sync frame (Android 10+)
        // Guarantees PC decoder can sync immediately after reconfig or client connect
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            format.setInteger(MediaFormat.KEY_PREPEND_HEADER_TO_SYNC_FRAMES, 1)
        }

        // Latency tuning for Android 11+
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            format.setInteger(MediaFormat.KEY_LATENCY, 0)
        }

        // Limit maximum input frame rate to encoder (Android 10+ / API 29+).
        // Prevents high-refresh displays (90Hz / 120Hz / 144Hz) from overwhelming
        // the hardware encoder pipeline with excess surface frames.
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            format.setFloat(MediaFormat.KEY_MAX_FPS_TO_ENCODER, frameRate.toFloat())
        }

        return format
    }
}
