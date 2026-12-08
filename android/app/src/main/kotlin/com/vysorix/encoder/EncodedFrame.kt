package com.vysorix.encoder

import android.media.MediaCodec
import java.nio.ByteBuffer

data class EncodedFrame(
    val data: ByteBuffer,
    val size: Int,
    val presentationTimeUs: Long,
    val flags: Int,
    val frameIndex: Long,
    val encoderTimestampNs: Long
) {
    val isKeyFrame: Boolean
        get() = (flags and MediaCodec.BUFFER_FLAG_KEY_FRAME) != 0

    val isConfig: Boolean
        get() = (flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0

    val isEndOfStream: Boolean
        get() = (flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0
}
