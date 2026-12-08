package com.vysorix.capture

import android.content.Context
import android.content.Intent
import android.media.projection.MediaProjection
import android.media.projection.MediaProjectionManager

/**
 * Thread-safe singleton holder for MediaProjection permission token.
 * Transfers authorization from MainActivity's launcher result to ScreenCaptureService.
 */
object MediaProjectionHolder {
    @Volatile
    private var resultCode: Int = 0

    @Volatile
    private var resultData: Intent? = null

    @Volatile
    private var mediaProjection: MediaProjection? = null

    @Synchronized
    fun setIntentResult(code: Int, data: Intent) {
        resultCode = code
        resultData = data
    }

    @Synchronized
    fun hasPermission(): Boolean {
        return resultCode != 0 && resultData != null
    }

    @Synchronized
    fun getOrCreateMediaProjection(context: Context): MediaProjection? {
        if (mediaProjection != null) {
            return mediaProjection
        }

        val data = resultData ?: return null
        val manager = context.getSystemService(Context.MEDIA_PROJECTION_SERVICE) as MediaProjectionManager
        mediaProjection = manager.getMediaProjection(resultCode, data)
        return mediaProjection
    }

    @Synchronized
    fun release() {
        try {
            mediaProjection?.stop()
        } catch (_: Exception) {}
        mediaProjection = null
        resultCode = 0
        resultData = null
    }
}
