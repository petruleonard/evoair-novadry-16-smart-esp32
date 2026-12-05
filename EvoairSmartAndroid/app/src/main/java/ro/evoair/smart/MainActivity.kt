package ro.evoair.smart

import android.annotation.SuppressLint
import android.app.AlertDialog
import android.content.Context
import android.content.Intent
import android.graphics.Color
import android.net.Uri
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.net.wifi.WifiManager
import android.os.Bundle
import android.text.InputType
import android.view.ViewGroup
import android.webkit.JavascriptInterface
import android.webkit.ValueCallback
import android.webkit.WebChromeClient
import android.webkit.WebResourceRequest
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.Toast
import androidx.activity.OnBackPressedCallback
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import java.net.HttpURLConnection
import java.net.Inet4Address
import java.net.InetAddress
import java.net.NetworkInterface
import java.net.URL
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean

class MainActivity : AppCompatActivity() {

    private lateinit var webView: WebView
    private lateinit var proxyServer: LocalEspProxyServer
    private var proxyPort: Int = 0

    private var filePathCallback: ValueCallback<Array<Uri>>? = null
    private val bgExecutor = Executors.newCachedThreadPool()

    private val fileChooserLauncher =
        registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
            val uris = WebChromeClient.FileChooserParams.parseResult(result.resultCode, result.data)
            filePathCallback?.onReceiveValue(uris)
            filePathCallback = null
        }

    private val prefs by lazy { getSharedPreferences("evoair_lan_prefs", Context.MODE_PRIVATE) }

    inner class AndroidLanBridge {
        @JavascriptInterface
        fun openLanDialog() {
            runOnUiThread { showHostDialog() }
        }

        @JavascriptInterface
        fun getHost(): String = proxyServer.targetHost
    }

    @SuppressLint("SetJavaScriptEnabled")
    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        WindowCompat.setDecorFitsSystemWindows(window, false)
        window.statusBarColor = Color.parseColor("#070D19")
        window.navigationBarColor = Color.parseColor("#070D19")

        val savedHost = prefs.getString("esp32_host", "evoair.local") ?: "evoair.local"
        proxyServer = LocalEspProxyServer(applicationContext, savedHost)
        proxyPort = proxyServer.start()

        val root = FrameLayout(this).apply {
            setBackgroundColor(Color.parseColor("#070D19"))
            layoutParams = ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            )
        }

        ViewCompat.setOnApplyWindowInsetsListener(root) { view, insets ->
            val bars = insets.getInsets(WindowInsetsCompat.Type.systemBars())
            view.setPadding(bars.left, bars.top, bars.right, bars.bottom)
            insets
        }

        webView = WebView(this).apply {
            setBackgroundColor(Color.parseColor("#070D19"))
            overScrollMode = WebView.OVER_SCROLL_NEVER
            layoutParams = FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT
            )
            settings.javaScriptEnabled = true
            settings.domStorageEnabled = true
            settings.cacheMode = WebSettings.LOAD_NO_CACHE
            settings.mixedContentMode = WebSettings.MIXED_CONTENT_ALWAYS_ALLOW
            addJavascriptInterface(AndroidLanBridge(), "AndroidLanBridge")

            webViewClient = object : WebViewClient() {
                override fun shouldOverrideUrlLoading(view: WebView?, request: WebResourceRequest?): Boolean {
                    val url = request?.url?.toString() ?: return false
                    if (url.startsWith("http://127.0.0.1:$proxyPort")) return false
                    startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)))
                    return true
                }
            }

            webChromeClient = object : WebChromeClient() {
                override fun onShowFileChooser(
                    webView: WebView?,
                    filePathCallback: ValueCallback<Array<Uri>>?,
                    fileChooserParams: FileChooserParams?
                ): Boolean {
                    this@MainActivity.filePathCallback?.onReceiveValue(null)
                    this@MainActivity.filePathCallback = filePathCallback
                    val intent = fileChooserParams?.createIntent() ?: return false
                    fileChooserLauncher.launch(intent)
                    return true
                }
            }
        }

        root.addView(webView)
        setContentView(root)

        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                if (webView.canGoBack()) webView.goBack() else finish()
            }
        })

        webView.loadUrl("http://127.0.0.1:$proxyPort/")

        if (savedHost == "evoair.local") {
            resolveEvoairMdnsAsync(silent = true)
        } else {
            bgExecutor.execute {
                if (!probeEvoairStatus(savedHost)) {
                    resolveEvoairMdnsAsync(silent = true)
                }
            }
        }
    }

    private fun updateTargetHost(host: String) {
        val clean = host.trim().removePrefix("http://").removePrefix("https://").trimEnd('/')
        if (clean.isEmpty()) return
        proxyServer.targetHost = clean
        prefs.edit().putString("esp32_host", clean).apply()
        runOnUiThread {
            webView.reload()
        }
    }

    private fun showHostDialog() {
        val input = EditText(this).apply {
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_URI
            setText(proxyServer.targetHost)
            hint = "evoair.local sau 192.168.x.x"
        }

        AlertDialog.Builder(this)
            .setTitle("Conectare Evoair ESP32 în LAN")
            .setMessage("IP curent: ${proxyServer.targetHost}\nPoți introduce IP-ul manual sau scana rețeaua Wi-Fi.")
            .setView(input)
            .setPositiveButton("Salvează") { _, _ ->
                updateTargetHost(input.text.toString())
            }
            .setNeutralButton("Scanează LAN") { _, _ ->
                scanLanForEsp32()
            }
            .setNegativeButton("Anulează", null)
            .show()
    }

    private fun resolveEvoairMdnsAsync(silent: Boolean) {
        bgExecutor.execute {
            try {
                val addr = InetAddress.getByName("evoair.local")
                val ip = addr.hostAddress
                if (!ip.isNullOrEmpty() && !ip.contains(':') && probeEvoairStatus(ip)) {
                    updateTargetHost(ip)
                    return@execute
                }
            } catch (_: Exception) {
            }
            discoverViaNsd(silent)
        }
    }

    private fun discoverViaNsd(silent: Boolean) {
        val nsd = getSystemService(Context.NSD_SERVICE) as? NsdManager ?: return
        val lock = (applicationContext.getSystemService(Context.WIFI_SERVICE) as? WifiManager)
            ?.createMulticastLock("evoair_mdns")
        lock?.setReferenceCounted(false)
        lock?.acquire()

        val found = AtomicBoolean(false)
        var discoveryListener: NsdManager.DiscoveryListener? = null
        discoveryListener = object : NsdManager.DiscoveryListener {
            override fun onDiscoveryStarted(regType: String) {}
            override fun onServiceFound(serviceInfo: NsdServiceInfo) {
                if (found.get()) return
                if (serviceInfo.serviceName.contains("evoair", ignoreCase = true)) {
                    @Suppress("DEPRECATION")
                    nsd.resolveService(serviceInfo, object : NsdManager.ResolveListener {
                        override fun onResolveFailed(si: NsdServiceInfo, errorCode: Int) {}
                        override fun onServiceResolved(si: NsdServiceInfo) {
                            @Suppress("DEPRECATION")
                            val ip = si.host?.hostAddress
                            if (!ip.isNullOrEmpty() && found.compareAndSet(false, true)) {
                                updateTargetHost(ip)
                                try { discoveryListener?.let { nsd.stopServiceDiscovery(it) } } catch (_: Exception) {}
                                lock?.release()
                            }
                        }
                    })
                }
            }
            override fun onServiceLost(serviceInfo: NsdServiceInfo) {}
            override fun onDiscoveryStopped(serviceType: String) { lock?.release() }
            override fun onStartDiscoveryFailed(serviceType: String, errorCode: Int) { lock?.release() }
            override fun onStopDiscoveryFailed(serviceType: String, errorCode: Int) { lock?.release() }
        }
        try {
            discoveryListener.let { nsd.discoverServices("_http._tcp.", NsdManager.PROTOCOL_DNS_SD, it) }
            bgExecutor.execute {
                try {
                    Thread.sleep(3000)
                } catch (_: InterruptedException) {
                    return@execute
                }
                if (found.compareAndSet(false, true)) {
                    try { discoveryListener.let { nsd.stopServiceDiscovery(it) } } catch (_: Exception) {}
                    lock?.release()
                    scanLanForEsp32(silent)
                }
            }
        } catch (_: Exception) {
            lock?.release()
            if (!silent) runOnUiThread { Toast.makeText(this, "mDNS indisponibil", Toast.LENGTH_SHORT).show() }
            scanLanForEsp32(silent)
        }
    }

    private fun scanLanForEsp32(silent: Boolean = false) {
        if (!silent) {
            runOnUiThread {
                Toast.makeText(this, "Scanare rețea Wi-Fi pentru Evoair ESP32...", Toast.LENGTH_SHORT).show()
            }
        }
        bgExecutor.execute {
            val prefix = getLocalIpv4Prefix()
            if (prefix == null) {
                if (!silent) {
                    runOnUiThread {
                        Toast.makeText(this, "Nu s-a detectat IP Wi-Fi local", Toast.LENGTH_LONG).show()
                    }
                }
                return@execute
            }

            val found = AtomicBoolean(false)
            val pool = Executors.newFixedThreadPool(32)
            for (i in 1..254) {
                val candidate = "$prefix.$i"
                pool.execute {
                    if (found.get()) return@execute
                    if (probeEvoairStatus(candidate) && found.compareAndSet(false, true)) {
                        updateTargetHost(candidate)
                        runOnUiThread {
                            Toast.makeText(this, "Găsit Evoair la $candidate", Toast.LENGTH_SHORT).show()
                        }
                    }
                }
            }
            pool.shutdown()
            while (!pool.isTerminated) {
                Thread.sleep(100)
            }
            if (!found.get() && !silent) {
                runOnUiThread {
                    Toast.makeText(this, "Evoair negăsit în $prefix.1-254. Introdu IP-ul manual.", Toast.LENGTH_LONG).show()
                }
            }
        }
    }

    private fun probeEvoairStatus(ip: String): Boolean {
        var conn: HttpURLConnection? = null
        return try {
            conn = (URL("http://$ip/api/status").openConnection() as HttpURLConnection).apply {
                connectTimeout = 450
                readTimeout = 600
                requestMethod = "GET"
            }
            if (conn.responseCode == 200) {
                val body = conn.inputStream.bufferedReader().readText()
                body.contains("evoair") && body.contains("sensor_mode")
            } else {
                false
            }
        } catch (_: Exception) {
            false
        } finally {
            conn?.disconnect()
        }
    }

    private fun getLocalIpv4Prefix(): String? {
        val ifaces = NetworkInterface.getNetworkInterfaces() ?: return null
        for (iface in ifaces) {
            if (!iface.isUp || iface.isLoopback) continue
            for (addr in iface.inetAddresses) {
                if (addr is Inet4Address && !addr.isLoopbackAddress && addr.isSiteLocalAddress) {
                    val parts = addr.hostAddress?.split(".") ?: continue
                    if (parts.size == 4) return "${parts[0]}.${parts[1]}.${parts[2]}"
                }
            }
        }
        return null
    }

    override fun onDestroy() {
        proxyServer.stop()
        bgExecutor.shutdownNow()
        super.onDestroy()
    }
}
