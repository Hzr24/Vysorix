package com.vysorix.audio

import android.media.AudioFormat

/**
 * Configuration parameters for the on-device PCM audio capture.
 * Defaults to CD-quality stereo at 48 kHz, matching the AudioConfigPayload sent to the PC.
 */
data class AudioCaptureConfig(
    val sampleRate: Int = 48_000,
    val channelMask: Int = AudioFormat.CHANNEL_IN_STEREO,
    val encoding: Int = AudioFormat.ENCODING_PCM_16BIT,
) {
    /** Channels count derived from the channel mask. */
    val channels: Int get() = if (channelMask == AudioFormat.CHANNEL_IN_STEREO) 2 else 1

    /** Bits per sample (always 16 for PCM_16BIT). */
    val bitsPerSample: Int get() = 16

    companion object {
        fun default() = AudioCaptureConfig()
    }
}
