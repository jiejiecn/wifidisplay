package org.extendeddisplay.receiver

import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaCodecList
import android.media.MediaFormat
import android.os.Process
import android.util.Log
import android.view.Surface
import java.nio.ByteBuffer
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.TimeUnit
import kotlin.concurrent.thread

internal class VideoDecoder(private val surface: Surface, private val width: Int, private val height: Int,
                            private val preferred: Int, private val requestKey: () -> Unit,
                            private val failed: () -> Unit, private val fallback: () -> Unit) {
    private data class Frame(val bytes: ByteArray, val key: Boolean, val arrived: Long)
    private val queue = ArrayBlockingQueue<Frame>(5)
    @Volatile private var stopped = false
    @Volatile var hardware = false
        private set
    @Volatile var rendered = 0
        private set
    @Volatile var screenUs = 0
        private set
    @Volatile var decodeUs = 0
        private set
    private val worker = thread(name = "Display-AVC") {
        Process.setThreadPriority(Process.THREAD_PRIORITY_DISPLAY)
        try { runDecoder() } catch (failure: Exception) {
            Log.e("Display", "Decoder failed", failure)
            if (!stopped) failed()
        }
    }

    fun offer(data: ByteArray, key: Boolean, timestamp: Long): Boolean {
        if (stopped) return false
        if (key) queue.clear()
        if (queue.offer(Frame(data, key, timestamp))) return true
        queue.clear()
        return false
    }

    fun close() {
        stopped = true
        queue.clear()
        worker.join(1200)
    }

    private fun runDecoder() {
        val mime = MediaFormat.MIMETYPE_VIDEO_AVC
        val candidates = MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos
            .filter { !it.isEncoder && !it.isAlias && mime in it.supportedTypes }
            .sortedBy { if (it.isHardwareAccelerated == (preferred != 2)) 0 else 1 }
        var reset = false
        for (info in candidates) {
            if (stopped) return
            if (preferred != 0 && !reset && info.isHardwareAccelerated != (preferred == 1)) {
                fallback()
                reset = true
            }
            var codec: MediaCodec? = null
            try {
                val first = nextKeyframe() ?: return
                val format = MediaFormat.createVideoFormat(mime, width, height).apply {
                    setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 4 * 1024 * 1024)
                    setInteger(MediaFormat.KEY_PRIORITY, 0)
                    if (info.getCapabilitiesForType(mime).isFeatureSupported(MediaCodecInfo.CodecCapabilities.FEATURE_LowLatency)) {
                        setInteger(MediaFormat.KEY_LOW_LATENCY, 1)
                    }
                    avcConfig(first.bytes).forEach { (index, bytes) -> setByteBuffer("csd-$index", ByteBuffer.wrap(bytes)) }
                }
                codec = MediaCodec.createByCodecName(info.name)
                codec.configure(format, surface, null, 0)
                codec.start()
                hardware = info.isHardwareAccelerated
                Log.i("Display", "Decoder ${info.name} ${width}x$height")
                pump(codec, first)
                return
            } catch (failure: Exception) {
                if (stopped) return
                Log.w("Display", "Cannot use ${info.name}", failure)
                queue.clear()
                requestKey()
            } finally {
                runCatching { codec?.release() }
            }
        }
        if (!stopped) failed()
    }

    private fun nextKeyframe(): Frame? {
        while (!stopped) {
            val frame = queue.poll(80, TimeUnit.MILLISECONDS)
            if (frame?.key == true) return frame
        }
        return null
    }

    private fun pump(codec: MediaCodec, first: Frame) {
        var pending: Frame? = first
        val output = MediaCodec.BufferInfo()
        val submitted = LinkedHashMap<Long, Long>()
        var progress = System.nanoTime()
        while (!stopped) {
            if (pending == null) {
                pending = if (submitted.isEmpty()) queue.poll(25, TimeUnit.MILLISECONDS) else queue.poll()
            }
            val frame = pending
            if (frame != null) {
                val input = codec.dequeueInputBuffer(1000)
                if (input >= 0) {
                    val buffer = requireNotNull(codec.getInputBuffer(input))
                    buffer.clear()
                    buffer.put(frame.bytes)
                    val sent = System.nanoTime() / 1000
                    if (submitted.isEmpty()) progress = System.nanoTime()
                    submitted[frame.arrived] = sent
                    codec.queueInputBuffer(input, 0, frame.bytes.size, frame.arrived, if (frame.key) MediaCodec.BUFFER_FLAG_KEY_FRAME else 0)
                    pending = null
                }
            }
            while (!stopped) {
                val waitForOutput = submitted.isNotEmpty() && pending == null && queue.isEmpty()
                val index = codec.dequeueOutputBuffer(output, if (waitForOutput) 2000 else 0)
                if (index == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) continue
                if (index < 0) break
                val display = output.size > 0 && output.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG == 0
                codec.releaseOutputBuffer(index, display)
                val sent = submitted.remove(output.presentationTimeUs)
                if (display) {
                    progress = System.nanoTime()
                    val now = progress / 1000
                    screenUs = (now - output.presentationTimeUs).coerceIn(0, 5_000_000).toInt()
                    if (sent != null) decodeUs = (now - sent).coerceIn(0, 5_000_000).toInt()
                    rendered++
                    if (rendered == 1) Log.i("Display", "First frame rendered")
                }
            }
            while (submitted.size > 64) submitted.remove(submitted.keys.first())
            if ((pending != null || submitted.size >= 4) && System.nanoTime() - progress > 3_000_000_000L) {
                error("Decoder stalled")
            }
        }
    }
}

internal fun avcConfig(data: ByteArray): Map<Int, ByteArray> {
    val units = mutableMapOf<Int, ByteArray>()
    var start = -1
    var zeros = 0
    fun collect(end: Int) {
        if (start < 0 || start >= end) return
        val type = data[start].toInt() and 31
        if (type == 7 || type == 8) units[type - 7] = byteArrayOf(0, 0, 0, 1) + data.copyOfRange(start, end)
    }
    for (index in data.indices) {
        val value = data[index].toInt()
        if (value == 1 && zeros >= 2) {
            collect(index - zeros)
            if (units.size == 2) return units
            start = index + 1
        }
        zeros = if (value == 0) zeros + 1 else 0
    }
    collect(data.size)
    return if (units.size == 2) units else emptyMap()
}
