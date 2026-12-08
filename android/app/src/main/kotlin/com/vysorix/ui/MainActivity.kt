package com.vysorix.ui

import android.Manifest
import android.app.Activity
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.media.projection.MediaProjectionManager
import android.os.Build
import android.os.Bundle
import android.widget.Button
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import com.vysorix.R
import com.vysorix.capture.MediaProjectionHolder
import com.vysorix.model.DisplayConfig
import com.vysorix.service.ScreenCaptureService
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import java.net.Inet4Address
import java.net.InetSocketAddress
import java.net.NetworkInterface
import java.net.Socket

class MainActivity : AppCompatActivity() {

    private lateinit var tvResolution: TextView
    private lateinit var tvDpi: TextView
    private lateinit var tvRefreshRate: TextView
    private lateinit var tvServiceStatus: TextView
    private lateinit var btnToggleCapture: Button

    // Wireless connection info views
    private lateinit var tvWirelessIp: TextView
    private lateinit var tvWirelessPort: TextView
    private lateinit var tvStreamPort: TextView
    private lateinit var tvConnectTarget: TextView
    private lateinit var tvWirelessNote: TextView

    private var nsdManager: NsdManager? = null
    private var nsdDiscoveryListener: NsdManager.DiscoveryListener? = null
    private var detectedWirelessDebuggingPort: Int? = null

    private val capturePermissionLauncher = registerForActivityResult(
        ActivityResultContracts.StartActivityForResult()
    ) { result ->
        if (result.resultCode == Activity.RESULT_OK && result.data != null) {
            MediaProjectionHolder.setIntentResult(result.resultCode, result.data!!)
            startScreenCaptureService()
        } else {
            Toast.makeText(this, "Screen capture permission was denied", Toast.LENGTH_SHORT).show()
            updateUiState(ScreenCaptureService.isServiceRunning)
        }
    }

    private val notificationPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) {
        // Notification permission handled
    }

    private val audioPermissionLauncher = registerForActivityResult(
        ActivityResultContracts.RequestPermission()
    ) { granted ->
        if (!granted) {
            Toast.makeText(this, "Microphone permission denied — phone audio won't stream", Toast.LENGTH_LONG).show()
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)

        tvResolution = findViewById(R.id.tvResolution)
        tvDpi = findViewById(R.id.tvDpi)
        tvRefreshRate = findViewById(R.id.tvRefreshRate)
        tvServiceStatus = findViewById(R.id.tvServiceStatus)
        btnToggleCapture = findViewById(R.id.btnToggleCapture)

        tvWirelessIp = findViewById(R.id.tvWirelessIp)
        tvWirelessPort = findViewById(R.id.tvWirelessPort)
        tvStreamPort = findViewById(R.id.tvStreamPort)
        tvConnectTarget = findViewById(R.id.tvConnectTarget)
        tvWirelessNote = findViewById(R.id.tvWirelessNote)

        displayMetrics()
        requestNotificationPermission()
        requestAudioPermission()

        btnToggleCapture.setOnClickListener {
            if (ScreenCaptureService.isServiceRunning) {
                btnToggleCapture.isEnabled = false
                btnToggleCapture.text = "Stopping..."
                stopScreenCaptureService()
            } else {
                btnToggleCapture.isEnabled = false
                btnToggleCapture.text = "Starting..."
                requestScreenCapture()
            }
        }

        // Register reactive state listener — updates the UI instantly when the service
        // starts or stops (including when stopped from the notification).
        ScreenCaptureService.onStateChangedListener = { isRunning ->
            runOnUiThread { updateUiState(isRunning) }
        }
    }

    override fun onResume() {
        super.onResume()
        displayMetrics()
        updateUiState(ScreenCaptureService.isServiceRunning)
        val ip = getWifiIpAddress()
        updateWirelessInfo(ip)
        if (ip != null) {
            startNsdDiscovery(ip)
        }
    }

    override fun onPause() {
        super.onPause()
        stopNsdDiscovery()
    }

    override fun onDestroy() {
        super.onDestroy()
        stopNsdDiscovery()
        ScreenCaptureService.onStateChangedListener = null
    }

    private fun displayMetrics() {
        val config = DisplayConfig.fromContext(this)
        val (alignedW, alignedH) = config.calculateTargetDimensions()

        tvResolution.text = "Native: ${config.nativeWidth} x ${config.nativeHeight} (Aligned: ${alignedW}x${alignedH})"
        tvDpi.text = "Density: ${config.densityDpi} dpi"
        val hz = config.refreshRate.toInt()
        tvRefreshRate.text = if (hz > 60) "Refresh Rate: ${hz} Hz (Stream capped to 60 FPS)" else "Refresh Rate: ${hz} Hz"
    }

    private fun updateWirelessInfo(ip: String?) {
        if (ip == null) {
            tvWirelessIp.text = "Device IP: Not connected to Wi-Fi"
            tvWirelessPort.text = "ADB Port: --"
            tvStreamPort.text = "Stream Port: 27183 (Direct LAN)"
            tvConnectTarget.text = "PC Connect Target: No Wi-Fi"
            tvWirelessNote.text = "⚠️ Please connect your phone to Wi-Fi to mirror wirelessly."
            return
        }

        tvWirelessIp.text = "Device IP: $ip"
        tvStreamPort.text = "Stream Port: 27183 (Direct LAN)"

        val wPort = detectedWirelessDebuggingPort
        if (wPort != null && wPort > 0) {
            tvWirelessPort.text = "ADB Port: $wPort (Wireless Debugging Active)"
            tvConnectTarget.text = "PC Connect Target: $ip:$wPort"
            tvWirelessNote.text = "✅ Wireless Debugging detected!\nIn Vysorix on PC: click 'Connect via IP' and enter Port: $wPort."
            return
        }

        // Check if standard ADB TCP port 5555 is listening in background
        Thread {
            val port5555Open = try {
                Socket().use { sock ->
                    sock.connect(InetSocketAddress("127.0.0.1", 5555), 100)
                    true
                }
            } catch (_: Exception) {
                false
            }

            runOnUiThread {
                if (detectedWirelessDebuggingPort != null) return@runOnUiThread
                if (port5555Open) {
                    tvWirelessPort.text = "ADB Port: 5555 (Active - TCP Mode)"
                    tvConnectTarget.text = "PC Connect Target: $ip:5555"
                    tvWirelessNote.text = "✅ Port 5555 is active!\nIn Vysorix on PC: click 'Connect via IP' or Start Mirroring."
                } else {
                    tvWirelessPort.text = "ADB Port: 5555 (Default / Standby)"
                    tvConnectTarget.text = "PC Connect Target: $ip:5555"
                    tvWirelessNote.text = "💡 How to connect:\n1. Easiest: Plug USB once and click '📶 Switch to Wi-Fi' in Vysorix PC.\n2. Or turn ON 'Wireless Debugging' in Android Developer Options."
                }
            }
        }.start()
    }

    private fun startNsdDiscovery(currentIp: String) {
        stopNsdDiscovery()
        try {
            val nsd = getSystemService(Context.NSD_SERVICE) as? NsdManager ?: return
            nsdManager = nsd
            val listener = object : NsdManager.DiscoveryListener {
                override fun onDiscoveryStarted(regType: String) {}
                override fun onServiceLost(service: NsdServiceInfo) {}
                override fun onDiscoveryStopped(serviceType: String) {}
                override fun onStartDiscoveryFailed(serviceType: String, errorCode: Int) {}
                override fun onStopDiscoveryFailed(serviceType: String, errorCode: Int) {}

                override fun onServiceFound(service: NsdServiceInfo) {
                    try {
                        nsd.resolveService(service, object : NsdManager.ResolveListener {
                            override fun onResolveFailed(serviceInfo: NsdServiceInfo, errorCode: Int) {}
                            override fun onServiceResolved(serviceInfo: NsdServiceInfo) {
                                val port = serviceInfo.port
                                val host = serviceInfo.host?.hostAddress
                                if (port > 0 && (host == null || host == currentIp || host.startsWith("127.") || host == "::1")) {
                                    detectedWirelessDebuggingPort = port
                                    runOnUiThread {
                                        updateWirelessInfo(currentIp)
                                    }
                                }
                            }
                        })
                    } catch (_: Exception) {}
                }
            }
            nsdDiscoveryListener = listener
            nsd.discoverServices("_adb-tls-connect._tcp", NsdManager.PROTOCOL_DNS_SD, listener)
        } catch (_: Exception) {}
    }

    private fun stopNsdDiscovery() {
        try {
            val nsd = nsdManager
            val listener = nsdDiscoveryListener
            if (nsd != null && listener != null) {
                nsd.stopServiceDiscovery(listener)
            }
        } catch (_: Exception) {}
        nsdDiscoveryListener = null
        nsdManager = null
    }

    private fun getWifiIpAddress(): String? {
        try {
            val interfaces = NetworkInterface.getNetworkInterfaces() ?: return null
            val list = interfaces.toList()
            // 1. Look for known Wi-Fi interface prefixes (wlan*, swlan*)
            for (intf in list) {
                if (!intf.isUp || intf.isLoopback) continue
                val name = intf.name.lowercase()
                if (name.startsWith("wlan") || name.startsWith("swlan")) {
                    for (addr in intf.inetAddresses.toList()) {
                        if (!addr.isLoopbackAddress && addr is Inet4Address) {
                            val host = addr.hostAddress
                            if (!host.isNullOrEmpty() && !host.startsWith("127.")) {
                                return host
                            }
                        }
                    }
                }
            }
            // 2. Fallback: any non-loopback IPv4 address
            for (intf in list) {
                if (!intf.isUp || intf.isLoopback) continue
                for (addr in intf.inetAddresses.toList()) {
                    if (!addr.isLoopbackAddress && addr is Inet4Address) {
                        val host = addr.hostAddress
                        if (!host.isNullOrEmpty() && !host.startsWith("127.")) {
                            return host
                        }
                    }
                }
            }
        } catch (_: Exception) {}
        return null
    }

    private fun updateUiState(isRunning: Boolean = ScreenCaptureService.isServiceRunning) {
        btnToggleCapture.isEnabled = true
        if (isRunning) {
            tvServiceStatus.text = "Status: Mirroring Active (VirtualDisplay Running)"
            tvServiceStatus.setTextColor(getColor(R.color.status_green))
            btnToggleCapture.text = "Stop Screen Capture"
            btnToggleCapture.backgroundTintList = getColorStateList(R.color.border_dark)
        } else {
            tvServiceStatus.text = "Status: Ready (Idle)"
            tvServiceStatus.setTextColor(getColor(R.color.status_amber))
            btnToggleCapture.text = "Start Screen Capture"
            btnToggleCapture.backgroundTintList = getColorStateList(R.color.primary)
        }
    }

    private fun requestNotificationPermission() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            if (ContextCompat.checkSelfPermission(this, Manifest.permission.POST_NOTIFICATIONS)
                != PackageManager.PERMISSION_GRANTED
            ) {
                notificationPermissionLauncher.launch(Manifest.permission.POST_NOTIFICATIONS)
            }
        }
    }

    private fun requestAudioPermission() {
        if (ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO)
            != PackageManager.PERMISSION_GRANTED
        ) {
            audioPermissionLauncher.launch(Manifest.permission.RECORD_AUDIO)
        }
    }

    private fun requestScreenCapture() {
        val manager = getSystemService(Context.MEDIA_PROJECTION_SERVICE) as MediaProjectionManager
        capturePermissionLauncher.launch(manager.createScreenCaptureIntent())
    }

    private fun startScreenCaptureService() {
        val intent = Intent(this, ScreenCaptureService::class.java).apply {
            action = ScreenCaptureService.ACTION_START
            // Cap capture resolution to max 1440p long edge for Wi-Fi optimisation.
            // The phone's native 2.7K resolution (e.g. 1216x2704) overloads 802.11
            // bandwidth and CPU software decoding. 1440p retains crisp text and visuals
            // while significantly cutting frame payload size and transmission latency.
            putExtra(ScreenCaptureService.EXTRA_MAX_DIMENSION, 1440)
        }
        ContextCompat.startForegroundService(this, intent)
        // UI will be updated reactively via onStateChangedListener
    }

    private fun stopScreenCaptureService() {
        val intent = Intent(this, ScreenCaptureService::class.java).apply {
            action = ScreenCaptureService.ACTION_STOP
        }
        startService(intent)
        // UI will be updated reactively via onStateChangedListener
    }
}
