package com.vysorix.encoder

import android.media.MediaFormat

enum class VideoCodec(val mimeType: String, val displayName: String) {
    H264(MediaFormat.MIMETYPE_VIDEO_AVC, "H.264 / AVC"),
    H265_HEVC(MediaFormat.MIMETYPE_VIDEO_HEVC, "H.265 / HEVC");

    companion object {
        fun fromMimeType(mimeType: String): VideoCodec {
            return entries.firstOrNull { it.mimeType.equals(mimeType, ignoreCase = true) }
                ?: H264
        }
    }
}
