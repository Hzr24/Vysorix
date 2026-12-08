package com.vysorix.transport

import android.util.Log
import com.vysorix.encoder.EncodedFrame
import java.io.BufferedOutputStream
import java.io.IOException
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket
import java.nio.ByteBuffer
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong

/**
 * Manages the TCP server socket on the Android device for USB streaming via ADB forward
 * and direct LAN streaming over Wi-Fi.
 * Binds to 0.0.0.0 with TCP_NODELAY enabled for lowest possible transport latency.
 */
class AdbServerTransport(
    val port: Int = DEFAULT_PORT,
    private val onClientConnected: (() -> Unit)? = null,
    private val onClientDisconnected: (() -> Unit)? = null,
    // Called on the reader thread when a control packet arrives from the PC.
    // type: packet type (e.g. 0x0009 = RequestKeyFrame), payload: packet payload bytes.
    private val onControlPacket: ((type: Int, payload: ByteArray) -> Unit)? = null
) {
    companion object {
        private const val TAG = "Vysorix-Transport"
        const val DEFAULT_PORT = 27183
        private const val SOCKET_BUFFER_SIZE = 64 * 1024 // 64 KB
    }

    private var serverSocket: ServerSocket? = null
    private var clientSocket: Socket? = null
    private var outputStream: OutputStream? = null

    private var acceptThread: Thread? = null
    val isRunning = AtomicBoolean(false)
    val isClientConnected = AtomicBoolean(false)

    val totalBytesSent = AtomicLong(0)
    val totalFramesSent = AtomicLong(0)
    val totalFramesDropped = AtomicLong(0)

    private val writeLock = Any()
    private val sendBuffer = ByteArray(SOCKET_BUFFER_SIZE)

    /**
     * Starts the TCP server socket on a dedicated background accept thread.
     */
    fun start() {
        if (!isRunning.compareAndSet(false, true)) {
            return
        }

        try {
            val server = ServerSocket()
            server.reuseAddress = true
            server.bind(InetSocketAddress("0.0.0.0", port))
            serverSocket = server
            Log.i(TAG, "ADB Transport server listening on 0.0.0.0:$port")

            val thread = Thread({
                while (isRunning.get()) {
                    try {
                        val socket = server.accept()
                        handleNewClient(socket)
                    } catch (e: IOException) {
                        if (!isRunning.get()) {
                            break // Expected on serverSocket.close()
                        }
                        Log.e(TAG, "Error accepting client connection", e)
                    }
                }
            }, "Vysorix-TransportAccept").apply {
                isDaemon = true
                start()
            }

            acceptThread = thread
        } catch (e: Exception) {
            isRunning.set(false)
            Log.e(TAG, "Failed to start transport server", e)
        }
    }

    private fun handleNewClient(socket: Socket) {
        // Close any previous client socket if active
        disconnectClient()

        try {
            socket.tcpNoDelay = true
            socket.sendBufferSize = SOCKET_BUFFER_SIZE
            socket.keepAlive = true

            synchronized(writeLock) {
                clientSocket = socket
                outputStream = BufferedOutputStream(socket.getOutputStream(), SOCKET_BUFFER_SIZE)
                isClientConnected.set(true)
            }

            // Spawn reader thread to parse incoming control packets from the PC
            Thread({
                readerLoop(socket)
            }, "Vysorix-TransportReader").apply {
                isDaemon = true
                start()
            }

            Log.i(TAG, "Client connected from ${socket.remoteSocketAddress} (TCP_NODELAY enabled)")
            onClientConnected?.invoke()
        } catch (e: Exception) {
            Log.e(TAG, "Failed to initialize client socket", e)
            try { socket.close() } catch (_: Exception) {}
        }
    }

    /**
     * Reads incoming data from the PC and parses Vysorix protocol packets.
     * The only packets the PC currently sends are control packets (e.g. RequestKeyFrame).
     *
     * Protocol header layout (little-endian, 36 bytes):
     *   [0]  magic    u32  = 0x56595358 ("VYSX")
     *   [4]  version  u16
     *   [6]  type     u16  ← we use this to dispatch
     *   [8]  flags    u32
     *   [12] frameId  u64
     *   [20] packetId u32
     *   [24] tsNs     u64
     *   [32] paySize  u32  ← bytes following the 36-byte header
     */
    private fun readerLoop(socket: Socket) {
        val MAGIC = 0x56595358.toInt()
        val HEADER_SIZE = 36

        try {
            val inStream = socket.getInputStream()
            val headerBuf = ByteBuffer.allocate(HEADER_SIZE).order(java.nio.ByteOrder.LITTLE_ENDIAN)

            while (isClientConnected.get()) {
                // --- Read header ---
                headerBuf.clear()
                var remaining = HEADER_SIZE
                while (remaining > 0) {
                    val r = inStream.read(headerBuf.array(), HEADER_SIZE - remaining, remaining)
                    if (r < 0) return // EOF
                    remaining -= r
                }
                headerBuf.position(0)

                val magic = headerBuf.int  // [0]
                if (magic != MAGIC) {
                    // Out of sync — drain 1 byte at a time until we find magic again
                    Log.w(TAG, "Packet sync lost (magic=0x${magic.toString(16)}), re-syncing")
                    continue
                }

                headerBuf.position(6)  // skip version (u16)
                val pktType = headerBuf.short.toInt() and 0xFFFF  // [6] type
                headerBuf.position(32) // skip flags/frameId/packetId/tsNs
                val payloadSize = headerBuf.int  // [32] payloadSize

                // --- Read payload ---
                val payload = if (payloadSize > 0) {
                    val buf = ByteArray(payloadSize.coerceAtMost(65536)) // cap at 64KB
                    var rem = buf.size
                    var off = 0
                    while (rem > 0) {
                        val r = inStream.read(buf, off, rem)
                        if (r < 0) return
                        off += r; rem -= r
                    }
                    buf
                } else ByteArray(0)

                // --- Dispatch ---
                onControlPacket?.invoke(pktType, payload)
            }
        } catch (_: Exception) {
            // Socket closed or connection lost
        } finally {
            disconnectClient()
        }
    }

    /**
     * Sends an encoded frame over the USB/TCP channel.
     * Bounded write prevents buffer bloat: if socket is closed, frame is safely discarded.
     */
    fun sendFrame(frame: EncodedFrame): Boolean {
        if (!isClientConnected.get()) {
            totalFramesDropped.incrementAndGet()
            return false
        }

        return synchronized(writeLock) {
            val out = outputStream
            if (out == null || !isClientConnected.get()) {
                totalFramesDropped.incrementAndGet()
                return false
            }

            try {
                val buffer: ByteBuffer = frame.data
                val length = frame.size

                // Copy buffer bytes without modifying position
                val originalPos = buffer.position()
                val chunk = if (length <= sendBuffer.size) {
                    buffer.get(sendBuffer, 0, length)
                    sendBuffer
                } else {
                    val temp = ByteArray(length)
                    buffer.get(temp)
                    temp
                }
                buffer.position(originalPos)

                out.write(chunk, 0, length)
                out.flush()

                totalBytesSent.addAndGet(length.toLong())
                totalFramesSent.incrementAndGet()
                true
            } catch (e: IOException) {
                Log.w(TAG, "Client connection lost during write (${e.message})")
                disconnectClient()
                totalFramesDropped.incrementAndGet()
                false
            }
        }
    }

    /**
     * Sends raw protocol packet bytes over the transport.
     */
    fun sendPacket(packetData: ByteArray): Boolean {
        if (!isClientConnected.get()) {
            totalFramesDropped.incrementAndGet()
            return false
        }

        return synchronized(writeLock) {
            val out = outputStream
            if (out == null || !isClientConnected.get()) {
                totalFramesDropped.incrementAndGet()
                return false
            }

            try {
                out.write(packetData, 0, packetData.size)
                out.flush()

                totalBytesSent.addAndGet(packetData.size.toLong())
                totalFramesSent.incrementAndGet()
                true
            } catch (e: IOException) {
                Log.w(TAG, "Client connection lost during write (${e.message})")
                disconnectClient()
                totalFramesDropped.incrementAndGet()
                false
            }
        }
    }

    private fun disconnectClient() {
        synchronized(writeLock) {
            if (isClientConnected.compareAndSet(true, false)) {
                try {
                    outputStream?.close()
                } catch (_: Exception) {}
                outputStream = null

                try {
                    clientSocket?.close()
                } catch (_: Exception) {}
                clientSocket = null

                Log.i(TAG, "Client disconnected")
                onClientDisconnected?.invoke()
            }
        }
    }

    /**
     * Stops the transport server and releases all sockets.
     */
    fun stop() {
        if (!isRunning.compareAndSet(true, false)) {
            return
        }

        disconnectClient()

        try {
            serverSocket?.close()
        } catch (e: Exception) {
            Log.e(TAG, "Error closing server socket", e)
        }
        serverSocket = null

        acceptThread?.interrupt()
        acceptThread = null

        Log.i(TAG, "Transport server stopped. Sent: ${totalFramesSent.get()} frames (${totalBytesSent.get()} bytes)")
    }
}
