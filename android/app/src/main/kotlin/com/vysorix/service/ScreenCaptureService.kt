package com.vysorix.service

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.hardware.display.DisplayManager
import android.media.AudioManager
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.IBinder
import android.util.Log
import androidx.core.app.NotificationCompat
import com.vysorix.R
import com.vysorix.audio.AudioCapture
import com.vysorix.audio.AudioCaptureConfig
import com.vysorix.capture.MediaProjectionHolder
import com.vysorix.capture.VirtualDisplayManager
import com.vysorix.model.DisplayConfig
import com.vysorix.ui.MainActivity

/**
 * Foreground Service compliant with Android 14+ requirements for MediaProjection capture.
 * Ensures the screen capture pipeline persists in the background without being killed.
 */
class ScreenCaptureService : Service() {

    companion object {
        private const val TAG = "Vysorix-CaptureService"
        private const val NOTIFICATION_ID = 1001
        private const val CHANNEL_ID = "vysorix_capture_channel"

        const val ACTION_START = "com.vysorix.action.START_CAPTURE"
        const val ACTION_STOP = "com.vysorix.action.STOP_CAPTURE"
        const val EXTRA_MAX_DIMENSION = "extra_max_dimension"

        // Cap stream capture at 60 FPS. High-refresh screens (90Hz, 120Hz, 144Hz)
        // produce frames faster than Wi-Fi bandwidth and PC displays (60Hz) can handle,
        // causing compositor buffer thrashing, packet jitter, and severe screen tearing.
        const val TARGET_STREAM_FPS = 60

        @Volatile
        var isServiceRunning = false
            private set

        /**
         * Called on the main thread whenever the service starts or stops.
         * Consumers (e.g. MainActivity) set this to update their UI reactively.
         */
        @Volatile
        var onStateChangedListener: ((isRunning: Boolean) -> Unit)? = null
    }

    private var displayManager: VirtualDisplayManager? = null
    private var videoEncoder: com.vysorix.encoder.HardwareVideoEncoder? = null
    private var serverTransport: com.vysorix.transport.AdbServerTransport? = null
    private var audioCapture: AudioCapture? = null

    // Saved media volume so we can restore it when capture stops
    private var originalMusicVolume: Int = -1

    // Stores the last known capture dimensions so we can detect genuine orientation changes
    @Volatile private var lastCaptureWidth:  Int = 0
    @Volatile private var lastCaptureHeight: Int = 0
    @Volatile private var lastMaxDimension:  Int = 0

    // Tracks the currently active encoder bitrate; updated dynamically via SetBitrate packets
    @Volatile private var currentBitrateBps: Int = com.vysorix.encoder.VideoEncoderConfig.DEFAULT_BITRATE

    // Background thread used exclusively for pipeline restarts on orientation changes
    private var restartThread: HandlerThread? = null
    private var restartHandler: Handler? = null

    // Listens for display size/rotation changes and triggers a pipeline restart
    private val displayChangeListener = object : DisplayManager.DisplayListener {
        override fun onDisplayAdded(displayId: Int) = Unit
        override fun onDisplayRemoved(displayId: Int) = Unit

        override fun onDisplayChanged(displayId: Int) {
            if (displayId != android.view.Display.DEFAULT_DISPLAY) return

            val displayConfig = DisplayConfig.fromContext(this@ScreenCaptureService)
            val (newW, newH) = displayConfig.calculateTargetDimensions(lastMaxDimension)

            // Only restart if the captured dimensions actually changed (portrait ↔ landscape swap)
            if (newW == lastCaptureWidth && newH == lastCaptureHeight) return

            Log.i(TAG, "Display rotated: ${lastCaptureWidth}x${lastCaptureHeight} → ${newW}x${newH}")
            restartHandler?.removeCallbacksAndMessages(null)
            restartHandler?.post {
                restartPipelineForNewDimensions(newW, newH, displayConfig)
            }
        }
    }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        createNotificationChannel()

        // Start a dedicated restart thread early so it's ready when orientation changes arrive
        restartThread = HandlerThread("Vysorix-RestartThread").apply { start() }
        restartHandler = Handler(restartThread!!.looper)

        // Register the display listener immediately so we never miss an early rotation
        val dm = getSystemService(DisplayManager::class.java)
        dm.registerDisplayListener(displayChangeListener, restartHandler)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        when (intent?.action) {
            ACTION_STOP -> {
                Log.i(TAG, "Received ACTION_STOP")
                stopForegroundCapture()
                stopSelf()
                return START_NOT_STICKY
            }
            ACTION_START -> {
                Log.i(TAG, "Received ACTION_START")
                val maxDim = intent.getIntExtra(EXTRA_MAX_DIMENSION, 0)
                startForegroundCapture(maxDim)
            }
        }
        return START_STICKY
    }

    private fun startForegroundCapture(maxDimension: Int) {
        val notification = buildNotification()

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
            // Android 14+ requires listing ALL foreground service types that apply.
            // mediaProjection for screen capture, microphone for AudioPlaybackCaptureConfiguration.
            val serviceType = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
                ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION or
                ServiceInfo.FOREGROUND_SERVICE_TYPE_MICROPHONE
            } else {
                ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION
            }
            startForeground(NOTIFICATION_ID, notification, serviceType)
        } else {
            startForeground(NOTIFICATION_ID, notification)
        }

        // Mute the phone's media speaker so audio only plays through the PC's earphones.
        // AudioPlaybackCaptureConfiguration captures audio BEFORE the output stage, so
        // setting stream volume to 0 does NOT affect what we capture — only what the speaker plays.
        val audioManager = getSystemService(Context.AUDIO_SERVICE) as AudioManager
        originalMusicVolume = audioManager.getStreamVolume(AudioManager.STREAM_MUSIC)
        audioManager.setStreamVolume(AudioManager.STREAM_MUSIC, 0, 0)
        Log.i(TAG, "Phone speaker muted (was volume $originalMusicVolume) — audio routed to PC")

        val mediaProjection = MediaProjectionHolder.getOrCreateMediaProjection(this)
        if (mediaProjection == null) {
            Log.e(TAG, "Cannot start capture: MediaProjection is null. Stopping service.")
            // Restore volume before bailing
            if (originalMusicVolume >= 0) {
                audioManager.setStreamVolume(AudioManager.STREAM_MUSIC, originalMusicVolume, 0)
                originalMusicVolume = -1
            }
            stopSelf()
            return
        }

        val displayConfig = DisplayConfig.fromContext(this)
        val (width, height) = displayConfig.calculateTargetDimensions(maxDimension)
        lastCaptureWidth  = width
        lastCaptureHeight = height
        lastMaxDimension  = maxDimension

        try {
            // 1. Initialize ADB Server Transport
            val transport = com.vysorix.transport.AdbServerTransport(
                onClientConnected = {
                    Log.i(TAG, "Client connected: sending VideoConfig + SPS/PPS + keyframe")
                    // 1. Send resolution/codec config (capped to TARGET_STREAM_FPS)
                    val targetFps = displayConfig.refreshRate.toInt().coerceIn(30, TARGET_STREAM_FPS)
                    val configPacket = com.vysorix.protocol.VysorixProtocol.buildVideoConfigPacket(
                        width = width,
                        height = height,
                        frameRate = targetFps,
                        bitrate = com.vysorix.encoder.VideoEncoderConfig.DEFAULT_BITRATE,
                        codecId = 0
                    )
                    serverTransport?.sendPacket(configPacket)

                    // 1b. Send AudioConfig so the PC knows our PCM format
                    val audioCfg = AudioCaptureConfig.default()
                    serverTransport?.sendPacket(
                        com.vysorix.protocol.VysorixProtocol.buildAudioConfigPacket(
                            sampleRate = audioCfg.sampleRate,
                            channels = audioCfg.channels,
                            bitsPerSample = audioCfg.bitsPerSample
                        )
                    )

                    // 2. Re-send SPS + PPS so the PC decoder has codec parameters.
                    //    MediaCodec emits BUFFER_FLAG_CODEC_CONFIG only once at encoder start.
                    //    Any client connecting later never receives it and gets only a bare
                    //    IDR (NAL type 5) from requestKeyFrame(), which the Windows MFT can't
                    //    decode without prior SPS/PPS. We reconstruct from outputFormat here.
                    //    Note: use 'videoEncoder' (member) not 'encoder' (local val defined below).
                    val fmt = videoEncoder?.outputFormat
                    if (fmt != null) {
                        try {
                            val csd0 = fmt.getByteBuffer("csd-0") // SPS (Annex B, starts 00 00 00 01 67)
                            val csd1 = fmt.getByteBuffer("csd-1") // PPS (Annex B, starts 00 00 00 01 68)
                            if (csd0 != null && csd1 != null) {
                                val spsBytes = ByteArray(csd0.remaining()).also { csd0.get(it) }
                                val ppsBytes = ByteArray(csd1.remaining()).also { csd1.get(it) }
                                val spsPpsData = spsBytes + ppsBytes
                                val spsPpsFrame = com.vysorix.encoder.EncodedFrame(
                                    data = java.nio.ByteBuffer.wrap(spsPpsData),
                                    size = spsPpsData.size,
                                    presentationTimeUs = 0L,
                                    flags = android.media.MediaCodec.BUFFER_FLAG_KEY_FRAME,
                                    frameIndex = 0L,
                                    encoderTimestampNs = System.nanoTime()
                                )
                                val spsPpsPacket = com.vysorix.protocol.VysorixProtocol.packetizeFrame(spsPpsFrame)
                                serverTransport?.sendPacket(spsPpsPacket)
                                Log.i(TAG, "Sent SPS+PPS to new client (${spsPpsData.size} bytes)")
                            } else {
                                Log.w(TAG, "csd-0/csd-1 not available in outputFormat yet")
                            }
                        } catch (e: Exception) {
                            Log.w(TAG, "Could not send SPS+PPS: ${e.message}")
                        }
                    } else {
                        Log.w(TAG, "outputFormat not yet set — SPS/PPS not sent, will rely on stream")
                    }

                    // 3. Request a fresh IDR keyframe (arrives asynchronously after SPS+PPS packet)
                    videoEncoder?.requestKeyFrame()
                },

                onClientDisconnected = {
                    Log.i(TAG, "Client disconnected")
                },

                onControlPacket = { type, payload ->
                    // PC → Android control packet received on the reader thread.
                    // 0x0009 = RequestKeyFrame: PC decoder queue is building up (stream burst),
                    // emit a fresh IDR immediately so the decoder can resync without waiting
                    // for the 1-second iFrameInterval.
                    when (type) {
                        0x0009 -> {
                            Log.d(TAG, "RequestKeyFrame received from PC — requesting IDR")
                            videoEncoder?.requestKeyFrame()
                        }
                        0x000A -> {
                            // SetBitrate: PC requests a live encoder bitrate update.
                            // Payload layout: bitrateBps:u32 + reserved0:u32 + reserved1:u64
                            if (payload.size >= 4) {
                                val newBitrate = java.nio.ByteBuffer
                                    .wrap(payload, 0, 4)
                                    .order(java.nio.ByteOrder.LITTLE_ENDIAN)
                                    .int
                                if (newBitrate >= 500_000) {
                                    currentBitrateBps = newBitrate
                                    videoEncoder?.updateBitrate(newBitrate)
                                    Log.i(TAG, "Bitrate updated to ${newBitrate / 1_000_000} Mbps by PC")
                                }
                            }
                        }
                        else -> Log.v(TAG, "Unknown control packet type: 0x${type.toString(16)}")
                    }
                }
            )
            serverTransport = transport
            // NOTE: transport.start() is called AFTER videoEncoder is assigned below,
            // so that onClientConnected always sees a non-null videoEncoder/outputFormat.

            // 2. Initialize Hardware Video Encoder (paced at targetFps)
            val targetFps = displayConfig.refreshRate.toInt().coerceIn(30, TARGET_STREAM_FPS)
            val encoderConfig = com.vysorix.encoder.VideoEncoderConfig(
                codec = com.vysorix.encoder.VideoCodec.H264,
                width = width,
                height = height,
                bitrate = currentBitrateBps,
                frameRate = targetFps
            )

            val encoder = com.vysorix.encoder.HardwareVideoEncoder(encoderConfig) { frame ->
                val packetBytes = com.vysorix.protocol.VysorixProtocol.packetizeFrame(frame)
                transport.sendPacket(packetBytes)
            }
            videoEncoder = encoder
            encoder.start()

            // 3. Connect VirtualDisplay → encoder surface so frames flow immediately.
            //    This triggers onOutputFormatChanged which sets encoder.outputFormat (SPS/PPS).
            //    Transport must start AFTER this so onClientConnected finds a valid outputFormat.
            displayManager = VirtualDisplayManager(this, mediaProjection).apply {
                startCapture(
                    displayConfig = displayConfig,
                    maxDimension = maxDimension,
                    externalSurface = encoder.inputSurface,
                    onStopCallback = {
                        stopSelf()
                    }
                )
            }

            // 4. Now start accepting PC connections — encoder.outputFormat is populated by now.
            transport.start()

            // 5. Start audio capture and stream PCM frames alongside video
            val audioCfg = AudioCaptureConfig.default()
            val capture = AudioCapture(audioCfg) { pcmData, bytesRead ->
                val packet = com.vysorix.protocol.VysorixProtocol.packetizeAudioData(
                    pcmData = if (bytesRead == pcmData.size) pcmData else pcmData.copyOf(bytesRead),
                    timestampNs = System.nanoTime()
                )
                transport.sendPacket(packet)
            }
            audioCapture = capture
            capture.start(mediaProjection)

            isServiceRunning = true
            android.os.Handler(android.os.Looper.getMainLooper()).post {
                onStateChangedListener?.invoke(true)
            }
            Log.i(TAG, "Hardware H.264 video+audio pipeline started (${width}x${height} -> TCP ${transport.port})")

        } catch (e: Exception) {
            Log.e(TAG, "Failed to start hardware video pipeline", e)
            stopForegroundCapture()
            stopSelf()
        }
    }

    private fun stopForegroundCapture() {
        // Unregister display listener before tearing down state
        val dm = getSystemService(DisplayManager::class.java)
        dm.unregisterDisplayListener(displayChangeListener)

        audioCapture?.stop()
        audioCapture = null
        displayManager?.stopCapture()
        displayManager = null
        videoEncoder?.stop()
        videoEncoder = null
        serverTransport?.stop()
        serverTransport = null
        MediaProjectionHolder.release()

        // Restore the phone speaker volume that was saved when capture started
        if (originalMusicVolume >= 0) {
            try {
                val audioManager = getSystemService(Context.AUDIO_SERVICE) as AudioManager
                audioManager.setStreamVolume(AudioManager.STREAM_MUSIC, originalMusicVolume, 0)
                Log.i(TAG, "Phone speaker volume restored to $originalMusicVolume")
            } catch (e: Exception) {
                Log.w(TAG, "Could not restore speaker volume: ${e.message}")
            }
            originalMusicVolume = -1
        }

        isServiceRunning = false
        android.os.Handler(android.os.Looper.getMainLooper()).post {
            onStateChangedListener?.invoke(false)
        }
        stopForeground(STOP_FOREGROUND_REMOVE)
    }

    override fun onDestroy() {
        super.onDestroy()
        stopForegroundCapture()
        restartThread?.quitSafely()
        restartThread = null
        restartHandler = null
        Log.i(TAG, "ScreenCaptureService destroyed")
    }

    /**
     * Restarts the encoder + VirtualDisplay for new capture dimensions (e.g., after rotation).
     * Must be called off the main thread (runs on restartHandler).
     *
     * Strategy:
     *   1. Stop the old encoder (releases its inputSurface and MediaCodec).
     *   2. Create a new encoder with the new dimensions and connect it to the VirtualDisplay.
     *   3. Send a new VideoConfig packet so the PC decoder re-configures its MFT.
     *   4. Request a fresh IDR keyframe so the PC can start decoding immediately.
     */
    private fun restartPipelineForNewDimensions(newW: Int, newH: Int, displayConfig: DisplayConfig) {
        Log.i(TAG, "Restarting pipeline for ${newW}x${newH}")

        val transport = serverTransport ?: return // Client disconnected — abort

        val targetFps = displayConfig.refreshRate.toInt().coerceIn(30, TARGET_STREAM_FPS)

        // 1. Tell the PC first about the new resolution so its MFT and window are ready
        val configPacket = com.vysorix.protocol.VysorixProtocol.buildVideoConfigPacket(
            width     = newW,
            height    = newH,
            frameRate = targetFps,
            bitrate   = com.vysorix.encoder.VideoEncoderConfig.DEFAULT_BITRATE,
            codecId   = 0
        )
        transport.sendPacket(configPacket)

        // 2. Stop the old encoder (its inputSurface will be released)
        videoEncoder?.stop()
        videoEncoder = null

        // 3. Build a new encoder at the new dimensions
        val encoderConfig = com.vysorix.encoder.VideoEncoderConfig(
            codec = com.vysorix.encoder.VideoCodec.H264,
            width  = newW,
            height = newH,
            bitrate    = currentBitrateBps, // preserve live-adjusted bitrate across rotations
            frameRate  = targetFps
        )

        val newEncoder = com.vysorix.encoder.HardwareVideoEncoder(encoderConfig) { frame ->
            val packetBytes = com.vysorix.protocol.VysorixProtocol.packetizeFrame(frame)
            transport.sendPacket(packetBytes)
        }
        videoEncoder = newEncoder
        newEncoder.start()

        // 4. Reconnect VirtualDisplay to the new encoder surface AND resize it
        displayManager?.updateSurfaceAndSize(newEncoder.inputSurface, newW, newH, displayConfig.densityDpi)
        lastCaptureWidth  = newW
        lastCaptureHeight = newH

        // 5. Request an immediate IDR so the PC decoder can resync without waiting
        newEncoder.requestKeyFrame()

        Log.i(TAG, "Pipeline restarted successfully at ${newW}x${newH}")
    }

    private fun createNotificationChannel() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val channel = NotificationChannel(
                CHANNEL_ID,
                getString(R.string.notification_channel_name),
                NotificationManager.IMPORTANCE_LOW
            ).apply {
                description = getString(R.string.notification_channel_desc)
                setShowBadge(false)
            }
            val manager = getSystemService(NotificationManager::class.java)
            manager.createNotificationChannel(channel)
        }
    }

    private fun buildNotification(): Notification {
        val openIntent = Intent(this, MainActivity::class.java).apply {
            flags = Intent.FLAG_ACTIVITY_SINGLE_TOP
        }
        val openPendingIntent = PendingIntent.getActivity(
            this,
            0,
            openIntent,
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        )

        val stopIntent = Intent(this, ScreenCaptureService::class.java).apply {
            action = ACTION_STOP
        }
        val stopPendingIntent = PendingIntent.getService(
            this,
            1,
            stopIntent,
            PendingIntent.FLAG_IMMUTABLE or PendingIntent.FLAG_UPDATE_CURRENT
        )

        return NotificationCompat.Builder(this, CHANNEL_ID)
            .setSmallIcon(android.R.drawable.ic_menu_camera)
            .setContentTitle(getString(R.string.notification_title))
            .setContentText(getString(R.string.notification_text))
            .setContentIntent(openPendingIntent)
            .setOngoing(true)
            .setPriority(NotificationCompat.PRIORITY_LOW)
            .addAction(
                android.R.drawable.ic_menu_close_clear_cancel,
                getString(R.string.action_stop),
                stopPendingIntent
            )
            .build()
    }
}
