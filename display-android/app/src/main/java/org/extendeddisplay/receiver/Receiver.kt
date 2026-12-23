package org.extendeddisplay.receiver

import android.content.Context
import android.content.SharedPreferences
import android.net.nsd.NsdManager
import android.net.nsd.NsdServiceInfo
import android.net.wifi.WifiManager
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import android.util.Base64
import android.util.Log
import android.view.Surface
import java.security.KeyStore
import java.security.SecureRandom
import java.util.UUID
import java.util.concurrent.ConcurrentLinkedQueue
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec
import javax.crypto.spec.SecretKeySpec

internal val names = listOf("客厅投影仪", "卧室投影仪", "书房投影仪", "影音室投影仪", "会议室投影仪")
internal val modes = listOf("自动", "硬件解码", "软件解码")
internal data class Link(val port: Int = 0, val state: Int = 0, val code: String = "", val seconds: Int = 0,
                         val locked: Int = 0, val host: String = "", val error: String = "")
internal data class Metrics(val width: Int, val height: Int, val hardware: Boolean, val latency: Int,
                            val fps: Int, val kbps: Int, val jitter: Int, val dropped: Int, val total: Int, val decode: Int)

private fun ByteArray.encode() = Base64.encodeToString(this, Base64.NO_WRAP)
private fun String.decode() = Base64.decode(this, Base64.NO_WRAP)

private fun SharedPreferences.identity(): ByteArray {
    val alias = "display.identity.v1"
    val store = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
    val saved = getString("sealed", null)
    val key = store.getKey(alias, null) as? SecretKey ?: run {
        check(saved == null)
        val generator = KeyGenerator.getInstance("AES", "AndroidKeyStore")
        generator.init(KeyGenParameterSpec.Builder(alias, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
            .setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).build())
        generator.generateKey()
    }
    val cipher = Cipher.getInstance("AES/GCM/NoPadding")
    if (saved != null) {
        val bytes = saved.decode()
        cipher.init(Cipher.DECRYPT_MODE, key, GCMParameterSpec(128, bytes, 0, 12))
        return cipher.doFinal(bytes, 12, bytes.size - 12)
    }
    val secret = ByteArray(32).also { SecureRandom().nextBytes(it) }
    cipher.init(Cipher.ENCRYPT_MODE, key)
    check(cipher.iv.size == 12)
    check(edit().putString("sealed", (cipher.iv + cipher.doFinal(secret)).encode())
        .putString("uuid", UUID.randomUUID().toString()).commit())
    return secret
}

internal class Receiver(context: Context, private val surface: Surface, private val prefs: SharedPreferences,
                        private val onLink: (Link) -> Unit, private val onMetrics: (Metrics) -> Unit,
                        private val onSize: (Int, Int) -> Unit,
                        private val notice: (String) -> Unit) : Runnable {
    companion object { init { System.loadLibrary("projector") } }
    private external fun serve(id: ByteArray, name: ByteArray, secret: ByteArray, trusted: ByteArray?): Boolean
    private val manager = context.getSystemService(NsdManager::class.java)
    private val multicast = context.getSystemService(WifiManager::class.java)?.createMulticastLock("display.discovery")
    private var registration: NsdManager.RegistrationListener? = null
    @Volatile private var advertised = ""
    @Volatile private var retryAt = 0L
    private val commands = ConcurrentLinkedQueue<Int>()
    @Volatile var stopping = false
    private var decoder: VideoDecoder? = null
    private var width = 0
    private var height = 0
    private var lastTime = 0L
    private var previousFrames = 0
    private var lastLink = Link()
    private var mediaKey: SecretKeySpec? = null
    private val nonce = ByteArray(12)
    private val cipher = Cipher.getInstance("AES/GCM/NoPadding")

    override fun run() {
        try {
            runCatching { multicast?.acquire() }
            val seed = prefs.identity()
            try {
                val uuid = requireNotNull(prefs.getString("uuid", null))
                check(serve(uuid.toByteArray(), deviceName(), seed, prefs.getString("owner", null)?.decode()))
            } finally { seed.fill(0) }
        } catch (failure: Exception) {
            Log.e("Display", "Receiver stopped", failure)
            onLink(Link(error = "显示服务启动失败，请重新打开应用"))
        } finally {
            unregister()
            if (multicast?.isHeld == true) multicast.release()
            decoder?.close()
        }
    }

    fun refresh() { commands.add(2) }
    fun unpair() { commands.add(3) }
    fun changeDecoder() { commands.add(7) }
    fun rename() { commands.add(6) }
    fun deviceName() = names[prefs.getInt("name", 0)].toByteArray()

    fun command(): Int {
        if (stopping) return 1
        val action = commands.poll() ?: return 0
        if (action == 7) {
            if (decoder != null) startDecoder()
            return 4
        }
        return action
    }

    fun saveOwner(key: ByteArray?, id: ByteArray?, name: ByteArray?): Boolean {
        val ok = prefs.edit().putString("owner", key?.encode()).putString("ownerId", id?.decodeToString())
            .putString("host", name?.decodeToString()?.filterNot { it.isISOControl() }?.take(40)).commit()
        if (!ok) notice("无法保存配对信息")
        return ok
    }

    fun status(port: Int, state: Int, code: Int, seconds: Int, locked: Int, fingerprint: ByteArray) {
        if (state < 3 && decoder != null) {
            decoder?.close()
            decoder = null
            mediaKey = null
        }
        val link = Link(port, state, if (code < 0) "" else code.toString().padStart(6, '0'),
            if (state == 0) seconds else 0, locked, prefs.getString("host", "").orEmpty().ifEmpty { "电脑" })
        if (link != lastLink) {
            lastLink = link
            onLink(link)
        }
        val name = deviceName().decodeToString()
        val phase = when (state) { 0 -> "pairing"; 1 -> "paired"; else -> "busy" }
        if (advertised != "$name:$phase:$port" && System.nanoTime() >= retryAt) advertise(name, phase, port, fingerprint)
    }

    private fun unregister() {
        registration?.let { runCatching { manager.unregisterService(it) } }
        registration = null
    }

    private fun advertise(name: String, phase: String, port: Int, fingerprint: ByteArray) {
        unregister()
        advertised = "$name:$phase:$port"
        val info = NsdServiceInfo().apply {
            serviceName = name
            serviceType = "_virtdisp._tcp."
            this.port = port
            setAttribute("id", prefs.getString("uuid", null))
            setAttribute("name", name)
            setAttribute("ver", BuildConfig.VERSION_NAME)
            setAttribute("proto", "2")
            setAttribute("state", phase)
            setAttribute("auto", "1")
            setAttribute("fp", fingerprint.joinToString("") { "%02x".format(it) })
        }
        val listener = object : NsdManager.RegistrationListener {
            override fun onRegistrationFailed(info: NsdServiceInfo, error: Int) {
                Log.w("Display", "Discovery error $error")
                retryAt = System.nanoTime() + 5_000_000_000L
                advertised = ""
            }
            override fun onUnregistrationFailed(info: NsdServiceInfo, error: Int) = Unit
            override fun onServiceRegistered(info: NsdServiceInfo) = Unit
            override fun onServiceUnregistered(info: NsdServiceInfo) = Unit
        }
        runCatching { manager.registerService(info, NsdManager.PROTOCOL_DNS_SD, listener); registration = listener }
            .onFailure {
                Log.w("Display", "Use IP connection", it)
                retryAt = System.nanoTime() + 5_000_000_000L
                advertised = ""
            }
    }

    fun configure(width: Int, height: Int, key: ByteArray?): Boolean {
        if (!surface.isValid || stopping) return false
        this.width = width
        this.height = height
        onSize(width, height)
        mediaKey = key?.let { material ->
            material.copyInto(nonce, 0, 16, 20)
            SecretKeySpec(material, 0, 16, "AES").also { material.fill(0) }
        }
        startDecoder()
        return true
    }

    private fun startDecoder() {
        decoder?.close()
        previousFrames = 0
        lastTime = System.nanoTime()
        decoder = VideoDecoder(surface, width, height, prefs.getInt("decoder", 0),
            requestKey = { commands.add(4) }, failed = { commands.add(5); notice("无法解码当前画面，请降低电脑端分辨率") },
            fallback = { prefs.edit().putInt("decoder", 0).apply(); notice("所选解码器不可用，已切回自动") })
    }

    fun decrypt(packet: ByteArray): ByteArray? = try {
        packet.copyInto(nonce, 4, 24, 32)
        cipher.init(Cipher.DECRYPT_MODE, mediaKey, GCMParameterSpec(128, nonce))
        cipher.updateAAD(packet, 0, 32)
        cipher.doFinal(packet, 32, packet.size - 32)
    } catch (_: java.security.GeneralSecurityException) { null }

    fun frame(data: ByteArray, key: Boolean, timestamp: Long) = decoder?.offer(data, key, timestamp) == true

    fun statistics(upstream: Int, jitter: Int, kbps: Int, received: Int, dropped: Int): IntArray {
        val active = decoder ?: return IntArray(3)
        val now = System.nanoTime()
        val frames = active.rendered
        val rate = ((frames - previousFrames) * 100_000_000_000L / (now - lastTime).coerceAtLeast(1)).toInt()
        previousFrames = frames
        lastTime = now
        val latency = upstream + active.screenUs
        onMetrics(Metrics(width, height, active.hardware, latency, rate, kbps, jitter, dropped, received + dropped, active.decodeUs))
        return intArrayOf(rate, active.decodeUs, latency)
    }
}
