package org.extendeddisplay.receiver

import android.app.Activity
import android.content.Context
import android.net.ConnectivityManager
import android.net.LinkProperties
import android.net.Network
import android.os.Bundle
import android.view.KeyEvent
import android.view.Gravity
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.WindowInsets
import android.view.WindowInsetsController
import android.view.WindowManager
import android.widget.FrameLayout
import java.net.Inet4Address
import java.util.concurrent.Executors

class MainActivity : Activity(), SurfaceHolder.Callback {
    private val prefs by lazy { getSharedPreferences("display", Context.MODE_PRIVATE) }
    private val connectivity by lazy { getSystemService(ConnectivityManager::class.java) }
    private val worker = Executors.newSingleThreadExecutor()
    private lateinit var video: SurfaceView
    private lateinit var overlay: DisplayView
    private var receiver: Receiver? = null
    private var started = false
    private val network = object : ConnectivityManager.NetworkCallback() {
        override fun onLinkPropertiesChanged(network: Network, properties: LinkProperties) {
            val address = properties.linkAddresses.map { it.address }.filterIsInstance<Inet4Address>()
                .firstOrNull { !it.isLoopbackAddress }?.hostAddress
            runOnUiThread { overlay.address = address ?: "无 IPv4 地址"; overlay.invalidate() }
        }
        override fun onLost(network: Network) {
            runOnUiThread { overlay.address = "网络已断开"; overlay.invalidate() }
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        if (android.os.Build.VERSION.SDK_INT < 35) window.setDecorFitsSystemWindows(false)
        video = SurfaceView(this)
        overlay = DisplayView(this).also {
            it.receiver = { receiver }
            it.onExit = { finish() }
        }
        if (android.os.Build.VERSION.SDK_INT >= 33) {
            onBackInvokedDispatcher.registerOnBackInvokedCallback(
                android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, overlay::handleBack)
        }
        setContentView(FrameLayout(this).apply {
            addView(video, -1, -1)
            addView(this@MainActivity.overlay, -1, -1)
        })
        video.holder.addCallback(this)
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (!hasFocus) overlay.cancelExit()
        if (hasFocus) window.insetsController?.apply {
            systemBarsBehavior = WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            hide(WindowInsets.Type.systemBars())
        }
    }

    override fun onStart() {
        super.onStart()
        started = true
        connectivity.registerDefaultNetworkCallback(network)
        startReceiver()
    }

    private fun startReceiver() {
        val surface = video.holder.surface
        if (!started || !surface.isValid || receiver != null) return
        lateinit var current: Receiver
        fun update(block: () -> Unit) = runOnUiThread { if (receiver === current) block() }
        current = Receiver(applicationContext, surface, prefs,
            { link -> update { overlay.updateLink(link) } },
            { metrics -> update { overlay.updateMetrics(metrics) } },
            { width, height -> update {
                val scale = minOf(overlay.width.toFloat() / width, overlay.height.toFloat() / height)
                if (scale > 0) video.layoutParams = FrameLayout.LayoutParams(
                    (width * scale).toInt().coerceAtLeast(1), (height * scale).toInt().coerceAtLeast(1), Gravity.CENTER)
            } },
            { text -> update { overlay.message(text) } })
        receiver = current
        worker.execute(current)
    }

    private fun stopReceiver() {
        receiver?.stopping = true
        receiver = null
        overlay.updateLink(Link())
    }

    override fun onStop() {
        started = false
        connectivity.unregisterNetworkCallback(network)
        stopReceiver()
        super.onStop()
    }

    override fun onDestroy() {
        worker.shutdown()
        super.onDestroy()
    }

    override fun surfaceCreated(holder: SurfaceHolder) = startReceiver()
    override fun surfaceDestroyed(holder: SurfaceHolder) = stopReceiver()
    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) = Unit

    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        if (event.action == KeyEvent.ACTION_DOWN && overlay.handleKey(event.keyCode, event.repeatCount)) return true
        return super.dispatchKeyEvent(event)
    }
}
