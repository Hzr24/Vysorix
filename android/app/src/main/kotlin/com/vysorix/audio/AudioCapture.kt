package com.vysorix.audio

import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.media.projection.MediaProjection
import android.os.Build
import android.util.Log

/**
 * Captures device audio and delivers raw PCM frames to [onPcmData].
 *
 * On API 29+ the MediaProjection audio playback capture path is used, which records all
 * audio playing on the device (music, video, games, etc.).
 * On API 26–28 the fallback is [MediaRecorder.AudioSource.VOICE_COMMUNICATION], which
 * captures the microphone instead (the playback capture API is not available).
 *
 * Call [start] to begin capture on a dedicated background thread, [stop] to tear down.
 */
class AudioCapture(
    private val config: AudioCaptureConfig = AudioCaptureConfig.default(),
    /** Called from the capture thread for each filled buffer. bytesRead ≤ data.size. */
    private val onPcmData: (data: ByteArray, bytesRead: Int) -> Unit
) {
    companion object {
        private const val TAG = "Vysorix-AudioCapture"
        // Deliver ~10 ms of audio per callback at 48 kHz stereo 16-bit:
        //   10ms * 48000 * 2ch * 2bytes = 1920 bytes
        private const val FRAMES_PER_CALLBACK = 480   // 10 ms at 48 kHz
    }

    @Volatile private var running = false
    private var captureThread: Thread? = null
    private var audioRecord: AudioRecord? = null

    /**
     * Starts the capture thread.
     * @param mediaProjection Required on API 29+ for playback audio capture. May be null
     *                        on older APIs (microphone fallback is used automatically).
     */
    fun start(mediaProjection: MediaProjection? = null) {
        if (running) return
        running = true

        val bufferSize = maxOf(
            AudioRecord.getMinBufferSize(config.sampleRate, config.channelMask, config.encoding),
            FRAMES_PER_CALLBACK * config.channels * (config.bitsPerSample / 8) * 4
        )

        val record: AudioRecord = buildAudioRecord(mediaProjection, bufferSize)

        if (record.state != AudioRecord.STATE_INITIALIZED) {
            Log.e(TAG, "AudioRecord failed to initialize (state=${record.state}). Audio capture disabled.")
            running = false
            record.release()
            return
        }

        audioRecord = record
        record.startRecording()
        Log.i(TAG, "Audio capture started: ${config.sampleRate} Hz, ${config.channels} ch, ${config.bitsPerSample}-bit, bufSize=$bufferSize")

        captureThread = Thread({
            val readBuf = ByteArray(FRAMES_PER_CALLBACK * config.channels * (config.bitsPerSample / 8))
            while (running) {
                val bytesRead = record.read(readBuf, 0, readBuf.size)
                if (bytesRead > 0) {
                    onPcmData(readBuf, bytesRead)
                } else if (bytesRead < 0) {
                    Log.w(TAG, "AudioRecord.read error: $bytesRead")
                    break
                }
            }
        }, "Vysorix-AudioCapture").apply {
            isDaemon = true
            priority = Thread.MAX_PRIORITY
            start()
        }
    }

    /** Stops capture and releases the AudioRecord. Safe to call multiple times. */
    fun stop() {
        if (!running) return
        running = false
        captureThread?.interrupt()
        captureThread = null
        try {
            audioRecord?.stop()
            audioRecord?.release()
        } catch (e: Exception) {
            Log.w(TAG, "Error releasing AudioRecord: ${e.message}")
        }
        audioRecord = null
        Log.i(TAG, "Audio capture stopped")
    }

    @Suppress("DEPRECATION")
    private fun buildAudioRecord(mediaProjection: MediaProjection?, bufferSize: Int): AudioRecord {
        // API 29+: capture device playback audio (everything the phone plays)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q && mediaProjection != null) {
            try {
                val captureConfig = android.media.AudioPlaybackCaptureConfiguration.Builder(mediaProjection)
                    .addMatchingUsage(android.media.AudioAttributes.USAGE_MEDIA)
                    .addMatchingUsage(android.media.AudioAttributes.USAGE_GAME)
                    .addMatchingUsage(android.media.AudioAttributes.USAGE_UNKNOWN)
                    .build()
                val audioFormat = AudioFormat.Builder()
                    .setSampleRate(config.sampleRate)
                    .setEncoding(config.encoding)
                    .setChannelMask(config.channelMask)
                    .build()
                Log.i(TAG, "Using MediaProjection audio playback capture (API 29+)")
                return AudioRecord.Builder()
                    .setAudioPlaybackCaptureConfig(captureConfig)
                    .setAudioFormat(audioFormat)
                    .setBufferSizeInBytes(bufferSize)
                    .build()
            } catch (e: Exception) {
                Log.w(TAG, "MediaProjection audio capture failed, falling back to mic: ${e.message}")
            }
        }

        // Fallback: microphone
        Log.i(TAG, "Using VOICE_COMMUNICATION microphone fallback (API < 29 or no MediaProjection)")
        return AudioRecord(
            MediaRecorder.AudioSource.VOICE_COMMUNICATION,
            config.sampleRate,
            config.channelMask,
            config.encoding,
            bufferSize
        )
    }
}
