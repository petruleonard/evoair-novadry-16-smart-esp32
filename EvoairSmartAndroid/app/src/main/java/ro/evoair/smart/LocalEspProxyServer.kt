package ro.evoair.smart

import android.content.Context
import java.io.BufferedInputStream
import java.io.ByteArrayOutputStream
import java.io.InputStream
import java.io.OutputStream
import java.net.HttpURLConnection
import java.net.InetAddress
import java.net.ServerSocket
import java.net.Socket
import java.net.URL
import java.util.concurrent.Executors

/**
 * Lightweight local loopback HTTP server on 127.0.0.1.
 * Serves the bundled Evoair Novadry 16 Smart UI from APK assets and proxies
 * /api/... requests directly to the ESP32 on the LAN.
 */
class LocalEspProxyServer(
    private val context: Context,
    @Volatile var targetHost: String
) {
    private val executor = Executors.newCachedThreadPool()
    private var serverSocket: ServerSocket? = null
    @Volatile private var running = false

    val port: Int
        get() = serverSocket?.localPort ?: 0

    fun start(): Int {
        val ss = ServerSocket(0, 32, InetAddress.getByName("127.0.0.1"))
        serverSocket = ss
        running = true
        executor.execute {
            while (running && !ss.isClosed) {
                try {
                    val client = ss.accept()
                    executor.execute { handleClient(client) }
                } catch (_: Exception) {
                    if (!running) break
                }
            }
        }
        return ss.localPort
    }

    fun stop() {
        running = false
        try {
            serverSocket?.close()
        } catch (_: Exception) {
        }
        executor.shutdownNow()
    }

    private fun handleClient(socket: Socket) {
        socket.use { sock ->
            sock.soTimeout = 60_000
            val input = BufferedInputStream(sock.getInputStream())
            val output = sock.getOutputStream()

            val requestLine = readLineCrlf(input) ?: return
            val parts = requestLine.split(" ")
            if (parts.size < 2) return
            val method = parts[0].uppercase()
            val rawTarget = parts[1]

            val headers = LinkedHashMap<String, String>()
            var contentLength = 0
            while (true) {
                val line = readLineCrlf(input) ?: break
                if (line.isEmpty()) break
                val colon = line.indexOf(':')
                if (colon > 0) {
                    val k = line.substring(0, colon).trim()
                    val v = line.substring(colon + 1).trim()
                    headers[k.lowercase()] = v
                    if (k.equals("Content-Length", ignoreCase = true)) {
                        contentLength = v.toIntOrNull() ?: 0
                    }
                }
            }

            val bodyBytes = if (contentLength > 0) {
                readExactBytes(input, contentLength)
            } else {
                ByteArray(0)
            }

            val pathOnly = rawTarget.substringBefore('?')
            if (method == "GET" && (pathOnly == "/" || pathOnly == "/index.html")) {
                serveAssetHtml(output)
                return
            }
            if (pathOnly == "/favicon.ico") {
                writeResponse(output, 204, "text/plain", ByteArray(0))
                return
            }

            proxyToEsp32(output, method, rawTarget, headers, bodyBytes)
        }
    }

    private fun serveAssetHtml(output: OutputStream) {
        val bytes = context.assets.open("index.html").use { it.readBytes() }
        writeResponse(output, 200, "text/html; charset=utf-8", bytes)
    }

    private fun proxyToEsp32(
        output: OutputStream,
        method: String,
        rawTarget: String,
        reqHeaders: Map<String, String>,
        bodyBytes: ByteArray
    ) {
        val host = targetHost.trim().removePrefix("http://").removePrefix("https://").trimEnd('/')
        if (host.isEmpty()) {
            val err = """{"error":"ESP32 IP not configured"}""".toByteArray()
            writeResponse(output, 503, "application/json", err)
            return
        }

        var conn: HttpURLConnection? = null
        try {
            val url = URL("http://$host$rawTarget")
            conn = (url.openConnection() as HttpURLConnection).apply {
                requestMethod = method
                connectTimeout = 4_000
                readTimeout = 30_000
                useCaches = false
                instanceFollowRedirects = false
                reqHeaders["content-type"]?.let { setRequestProperty("Content-Type", it) }
                reqHeaders["accept"]?.let { setRequestProperty("Accept", it) }
                if (bodyBytes.isNotEmpty() || method == "POST" || method == "PUT") {
                    doOutput = true
                    setFixedLengthStreamingMode(bodyBytes.size)
                    outputStream.use { os ->
                        if (bodyBytes.isNotEmpty()) os.write(bodyBytes)
                    }
                }
            }

            val code = conn.responseCode
            val contentType = conn.contentType ?: "application/json; charset=utf-8"
            val stream = if (code in 200..399) conn.inputStream else (conn.errorStream ?: conn.inputStream)
            val respBytes = stream?.use { it.readBytes() } ?: ByteArray(0)
            writeResponse(output, code, contentType, respBytes)
        } catch (e: Exception) {
            val msg = (e.message ?: "LAN unreachable").replace("\"", "'")
            val err = """{"error":"$msg","host":"$host"}""".toByteArray()
            writeResponse(output, 502, "application/json; charset=utf-8", err)
        } finally {
            conn?.disconnect()
        }
    }

    private fun writeResponse(output: OutputStream, status: Int, contentType: String, body: ByteArray) {
        val reason = when (status) {
            200 -> "OK"
            204 -> "No Content"
            400 -> "Bad Request"
            404 -> "Not Found"
            502 -> "Bad Gateway"
            503 -> "Service Unavailable"
            else -> "OK"
        }
        val header = buildString {
            append("HTTP/1.1 ").append(status).append(' ').append(reason).append("\r\n")
            append("Content-Type: ").append(contentType).append("\r\n")
            append("Content-Length: ").append(body.size).append("\r\n")
            append("Cache-Control: no-store\r\n")
            append("Access-Control-Allow-Origin: *\r\n")
            append("Connection: close\r\n\r\n")
        }.toByteArray(Charsets.ISO_8859_1)
        output.write(header)
        if (body.isNotEmpty()) output.write(body)
        output.flush()
    }

    private fun readLineCrlf(input: InputStream): String? {
        val baos = ByteArrayOutputStream()
        while (true) {
            val b = input.read()
            if (b == -1) return if (baos.size() == 0) null else baos.toString("ISO-8859-1")
            if (b == '\n'.code) break
            if (b != '\r'.code) baos.write(b)
        }
        return baos.toString("ISO-8859-1")
    }

    private fun readExactBytes(input: InputStream, len: Int): ByteArray {
        val buf = ByteArray(len)
        var off = 0
        while (off < len) {
            val r = input.read(buf, off, len - off)
            if (r <= 0) break
            off += r
        }
        return if (off == len) buf else buf.copyOf(off)
    }
}
