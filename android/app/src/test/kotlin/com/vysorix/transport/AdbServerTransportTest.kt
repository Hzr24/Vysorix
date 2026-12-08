package com.vysorix.transport

import com.vysorix.encoder.EncodedFrame
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import java.net.Socket
import java.nio.ByteBuffer
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

class AdbServerTransportTest {

    @Test
    fun testServerLifecycleAndDataTransfer() {
        val testPort = 28199
        val connectedLatch = CountDownLatch(1)
        val disconnectedLatch = CountDownLatch(1)

        val transport = AdbServerTransport(
            port = testPort,
            onClientConnected = { connectedLatch.countDown() },
            onClientDisconnected = { disconnectedLatch.countDown() }
        )

        try {
            transport.start()
            assertTrue(transport.isRunning.get())
            assertFalse(transport.isClientConnected.get())

            // Connect mock client
            var clientSocket: Socket? = null
            for (attempt in 1..20) {
                try {
                    val s = Socket("127.0.0.1", testPort)
                    s.tcpNoDelay = true
                    clientSocket = s
                    break
                } catch (_: Exception) {
                    Thread.sleep(50)
                }
            }
            org.junit.Assert.assertNotNull("Client socket should connect", clientSocket)
            val socket = clientSocket!!

            assertTrue("Client should connect within 2s", connectedLatch.await(2, TimeUnit.SECONDS))
            assertTrue(transport.isClientConnected.get())

            // Send test frame
            val payload = byteArrayOf(0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x28)
            val buffer = ByteBuffer.wrap(payload)
            val frame = EncodedFrame(
                data = buffer,
                size = payload.size,
                presentationTimeUs = 1000L,
                flags = 0,
                frameIndex = 1L,
                encoderTimestampNs = System.nanoTime()
            )

            val sent = transport.sendFrame(frame)
            assertTrue("Frame should be sent successfully", sent)
            assertEquals(payload.size.toLong(), transport.totalBytesSent.get())
            assertEquals(1L, transport.totalFramesSent.get())

            // Read back on client socket
            val inStream = socket.getInputStream()
            val received = ByteArray(payload.size)
            var bytesRead = 0
            while (bytesRead < payload.size) {
                val r = inStream.read(received, bytesRead, payload.size - bytesRead)
                if (r < 0) break
                bytesRead += r
            }

            assertEquals(payload.size, bytesRead)
            for (i in payload.indices) {
                assertEquals(payload[i], received[i])
            }

            // Close client socket
            socket.close()

            // Next frame send should detect disconnect
            val dummyBuffer = ByteBuffer.wrap(payload)
            val dummyFrame = EncodedFrame(dummyBuffer, payload.size, 2000L, 0, 2L, System.nanoTime())
            transport.sendFrame(dummyFrame)

            assertTrue("Client disconnect callback should fire", disconnectedLatch.await(2, TimeUnit.SECONDS))
            assertFalse(transport.isClientConnected.get())

        } finally {
            transport.stop()
            assertFalse(transport.isRunning.get())
        }
    }
}
