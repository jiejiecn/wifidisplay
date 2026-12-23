package org.extendeddisplay.receiver

import android.content.Context
import android.content.SharedPreferences
import android.graphics.*
import android.os.SystemClock
import android.view.KeyEvent.*
import android.view.View
import java.time.LocalTime
import java.time.format.DateTimeFormatter
import java.util.Locale
import kotlin.math.roundToInt

private const val EXIT_WINDOW_MS = 2_000L

internal class DisplayView(context: Context) : View(context) {
    private val prefs: SharedPreferences = context.getSharedPreferences("display", Context.MODE_PRIVATE)
    var receiver: (() -> Receiver?) = { null }
    var onExit: () -> Unit = {}
    private enum class Page { HOME, MENU, DECODER, NAME, UNPAIR }
    private var page = Page.HOME
    private var focus = 0
    private var link = Link()
    private var metrics: Metrics? = null
    private var notice = ""
    private var exitUntil = 0L
    private val history = ArrayDeque<Int>()
    private val dismiss = Runnable { exitUntil = 0L; notice = ""; invalidate() }
    var address = "正在获取地址"
    private val device get() = prefs.getInt("name", 0)
    private val decoder get() = prefs.getInt("decoder", 0)
    private val debug get() = prefs.getBoolean("debug", false)
    private val live get() = link.state == 3
    private val paired get() = link.state != 0
    private val mint = 0xff90ffed.toInt()
    private val white = 0xfff6faff.toInt()
    private val soft = 0xffc0cee5.toInt()
    private val ink = 0xff09182b.toInt()
    private val paint = Paint(Paint.ANTI_ALIAS_FLAG or Paint.FILTER_BITMAP_FLAG)
    private val images = mutableMapOf<Int, Bitmap>()
    private val timeFormat = DateTimeFormatter.ofPattern("HH:mm")
    private val bold = Typeface.DEFAULT_BOLD
    private val normal = Typeface.DEFAULT

    fun updateLink(next: Link) {
        if (link.state != next.state) {
            cancelExit()
            if (next.state == 3) message("按 OK 键打开显示设置")
            if (next.state != 3) { history.clear(); metrics = null }
            if (live || next.state == 3 || next.state == 0 || !paired) open(Page.HOME)
        }
        link = next
        invalidate()
    }

    fun updateMetrics(next: Metrics) {
        metrics = next
        history.addLast(next.latency)
        if (history.size > 120) history.removeFirst()
        if (debug) invalidate()
    }

    fun message(text: String, durationMs: Long = 3000) {
        exitUntil = 0L
        notice = text
        removeCallbacks(dismiss)
        postDelayed(dismiss, durationMs)
        invalidate()
    }

    fun cancelExit() {
        if (exitUntil == 0L) return
        removeCallbacks(dismiss)
        dismiss.run()
    }

    fun handleBack() {
        val now = SystemClock.uptimeMillis()
        when {
            page != Page.HOME -> {
                back()
                notice = ""
            }
            now < exitUntil -> {
                cancelExit()
                onExit()
            }
            else -> {
                message("再按一次返回键退出", EXIT_WINDOW_MS)
                exitUntil = now + EXIT_WINDOW_MS
            }
        }
    }

    private fun open(next: Page, selected: Int = 0) {
        page = next
        focus = selected
        invalidate()
    }

    private fun back() {
        when (page) {
            Page.DECODER -> open(Page.MENU, 1)
            Page.NAME -> open(Page.MENU, 2)
            Page.UNPAIR -> open(Page.MENU, 3)
            else -> open(Page.HOME)
        }
    }

    private fun confirm() {
        when (page) {
            Page.HOME -> if (focus == 1 && !paired) receiver()?.refresh() else open(Page.MENU)
            Page.MENU -> when (focus) {
                0 -> {
                    prefs.edit().putBoolean("debug", !debug).apply()
                    if (live) open(Page.HOME)
                }
                1 -> open(Page.DECODER, decoder)
                2 -> open(Page.NAME, device)
                3 -> open(Page.UNPAIR)
            }
            Page.DECODER -> {
                if (focus != decoder) {
                    prefs.edit().putInt("decoder", focus).apply()
                    receiver()?.changeDecoder()
                }
                back()
            }
            Page.NAME -> {
                prefs.edit().putInt("name", focus).apply()
                receiver()?.rename()
                back()
            }
            Page.UNPAIR -> if (focus == 0) back() else { receiver()?.unpair(); open(Page.HOME) }
        }
    }

    fun handleKey(key: Int, repeats: Int): Boolean {
        if (key == KEYCODE_BACK || key == KEYCODE_ESCAPE || key == KEYCODE_BUTTON_B) {
            if (repeats == 0) handleBack()
            return true
        }
        cancelExit()
        val limit = when (page) {
            Page.MENU -> if (paired) 3 else 2
            Page.DECODER -> modes.lastIndex
            Page.NAME -> names.lastIndex
            else -> 1
        }
        when (key) {
            KEYCODE_MENU -> if (repeats == 0) open(if (page == Page.HOME) Page.MENU else Page.HOME)
            KEYCODE_ENTER, KEYCODE_NUMPAD_ENTER, KEYCODE_DPAD_CENTER, KEYCODE_BUTTON_A -> if (repeats == 0) confirm()
            KEYCODE_DPAD_UP -> if (page != Page.HOME) focus = (focus - 1).coerceAtLeast(0)
            KEYCODE_DPAD_DOWN -> if (page != Page.HOME) focus = (focus + 1).coerceAtMost(limit)
            KEYCODE_DPAD_LEFT -> if (page == Page.HOME) focus = 0 else if (repeats == 0) back()
            KEYCODE_DPAD_RIGHT -> if (page == Page.HOME && !paired) focus = 1
                else if (page == Page.MENU && focus in 1..2 && repeats == 0) confirm()
            else -> return false
        }
        notice = ""
        invalidate()
        return true
    }

    private fun Canvas.label(text: String, left: Int, middle: Int, size: Int, color: Int = white,
                             heavy: Boolean = false, align: Paint.Align = Paint.Align.LEFT, max: Int = 1800) {
        paint.color = color
        paint.textSize = size.toFloat()
        paint.typeface = if (heavy) bold else normal
        paint.textAlign = align
        val value = if (paint.measureText(text) <= max) text else text.take(paint.breakText(text, true, max-size.toFloat(), null)) + "…"
        drawText(value, left.toFloat(), middle - (paint.ascent() + paint.descent()) / 2, paint)
    }

    private fun Canvas.box(left: Int, top: Int, width: Int, height: Int, radius: Int, color: Int, stroke: Int = 0) {
        paint.color = color
        paint.style = if (stroke == 0) Paint.Style.FILL else Paint.Style.STROKE
        paint.strokeWidth = stroke.toFloat()
        drawRoundRect(left.toFloat(), top.toFloat(), (left+width).toFloat(), (top+height).toFloat(), radius.toFloat(), radius.toFloat(), paint)
        paint.style = Paint.Style.FILL
    }

    private fun Canvas.image(resource: Int, left: Int, top: Int, width: Int, height: Int = width, tint: Int? = null) {
        val bitmap = images.getOrPut(resource) { BitmapFactory.decodeResource(resources, resource) }
        paint.color = white
        if (tint != null) paint.colorFilter = PorterDuffColorFilter(tint, PorterDuff.Mode.SRC_IN)
        drawBitmap(bitmap, null, Rect(left, top, left + width, top + height), paint)
        paint.colorFilter = null
    }

    private fun Canvas.focusBox(left: Int, top: Int, width: Int, height: Int, radius: Int, selected: Boolean, fill: Int = 0x16c2d4ff) {
        if (selected) {
            box(left-6, top-6, width+12, height+12, radius+6, mint, 4)
            box(left, top, width, height, radius, white)
        } else box(left, top, width, height, radius, fill)
    }

    private fun Canvas.hint(left: Int, middle: Int, icon: Int, title: String) {
        box(left, middle-21, 53, 42, 12, 0xaac6d4e6.toInt(), 2)
        if (icon == 0) label("OK", left+26, middle, 23, white, true, Paint.Align.CENTER)
        else image(icon, left+12, middle-14, 29)
        label(title, left+66, middle, 27, soft)
    }

    private fun Canvas.dot(left: Int, middle: Int) {
        box(left-16, middle-16, 32, 32, 16, 0x2090ffed)
        box(left-8, middle-8, 16, 16, 8, mint)
    }

    private fun Canvas.home() {
        image(R.drawable.orbit, 0, 0, 1920, 1080)
        image(R.drawable.brand, 108, 64, 303, 76)
        val ip = if (link.port == 0 || link.port == 47800) address else "$address:${link.port}"
        label(ip, 1630, 103, 32, white, true, Paint.Align.RIGHT)
        image(R.drawable.ic_wifi, 1577 - paint.measureText(ip).roundToInt(), 85, 36)
        box(1662, 86, 2, 34, 1, 0x55ffffff)
        label(LocalTime.now().format(timeFormat), 1700, 103, 32, white, true)
        dot(148, 280)
        val status = when {
            link.error.isNotEmpty() -> "连接异常"
            link.port == 0 -> "正在启动"
            link.locked > 0 -> "配对已暂停"
            link.state == 2 -> "已连接"
            paired -> "已配对"
            else -> "等待配对"
        }
        label(status, 180, 280, 31, mint)
        if (!paired) {
            label("在电脑上输入配对码", 134, 369, 78, white, true)
            label("点击「添加屏幕」，选择", 134, 472, 37, soft)
            label("「${names[device]}」", 134 + paint.measureText("点击「添加屏幕」，选择").roundToInt(), 472, 37, white, true)
            val digits = if (link.locked > 0 || link.code.isEmpty()) "------" else link.code
            digits.forEachIndexed { index, digit ->
                label(digit.toString(), 177 + index * 103 + if (index >= 3) 55 else 0, 608, 159, mint, true, Paint.Align.CENTER)
            }
            box(135, 722, 29, 29, 15, 0x5585a1c0, 4)
            paint.color = mint
            paint.style = Paint.Style.STROKE
            drawArc(135f, 722f, 164f, 751f, -90f, link.seconds * 3f, false, paint)
            paint.style = Paint.Style.FILL
            val timer = when {
                link.error.isNotEmpty() -> link.error
                link.locked > 0 -> "尝试次数过多，${link.locked} 秒后重试"
                link.port == 0 -> "正在准备配对…"
                else -> "%02d:%02d 后自动更新".format(Locale.ROOT, link.seconds/60, link.seconds%60)
            }
            label(timer, 182, 736, 30, soft)
        } else {
            label(if (link.state == 2) "正在准备画面" else "等待电脑连接", 134, 374, 78, white, true)
            label(link.host, 134, 528, 64, mint, true, max = 815)
            label("在电脑端选择「${names[device]}」即可连接", 134, 642, 36, soft)
            label("已记住这台电脑，无需再次输入配对码。", 134, 713, 30, soft)
        }
        fun action(index: Int, left: Int, width: Int, icon: Int, text: String) {
            val selected = focus == index && page == Page.HOME
            val color = if (selected) ink else white
            focusBox(left, 874, width, 94, 47, selected)
            image(icon, left+40, 902, 38, tint=color)
            label(text, left+96, 921, 33, color, true)
        }
        action(0, 134, 272, R.drawable.ic_settings, "显示设置")
        if (!paired) action(1, 436, 306, R.drawable.ic_refresh, "更换配对码")
        if (page == Page.HOME) {
            if (!paired) hint(1500, 921, R.drawable.ic_horizontal, "选择")
            hint(1660, 921, 0, "确认")
        }
    }

    private fun Canvas.panel() {
        paint.shader = LinearGradient(0f, 0f, 1920f, 0f, 0x0b040b19, 0x86030916.toInt(), Shader.TileMode.CLAMP)
        drawRect(0f, 0f, 1920f, 1080f, paint)
        paint.shader = LinearGradient(1230f, 90f, 1720f, 1010f, 0xfa152137.toInt(), 0xfd080f20.toInt(), Shader.TileMode.CLAMP)
        box(1196, 60, 642, 960, 44, white)
        paint.shader = null
        box(1196, 60, 642, 960, 44, 0x28ffffff, 2)
        when (page) {
            Page.MENU -> {
                label("显示设置", 1252, 154, 54, white, true)
                dot(1266, 229)
                val status = when { live -> "已连接 · ${link.host}"; paired -> "已配对 · ${link.host}"; else -> "等待配对 · $address" }
                label(status, 1298, 229, 29, soft, max=480)
                val titles = listOf("调试信息", "解码器", "设备名称", "取消配对")
                val icons = listOf(R.drawable.ic_activity, R.drawable.ic_chip, R.drawable.ic_projector, R.drawable.ic_unlink)
                for (index in 0..if (paired) 3 else 2) {
                    val middle = if (index == 3) 782 else 351 + 130 * index
                    val selected = focus == index
                    val tint = if (selected) ink else if (index == 3) 0xffffd1c5.toInt() else white
                    val dim = if (selected) 0xff34516b.toInt() else soft
                    if (index == 3) box(1250, 708, 534, 2, 1, 0x23d8e5ff)
                    focusBox(1242, middle-56, 550, 112, 24, selected, if (index == 3) 0 else 0x13b2c8ff)
                    image(icons[index], 1272, middle-20, 40, tint=tint)
                    label(titles[index], 1334, middle, 34, tint, index != 3)
                    if (index == 0) {
                        label(if (debug) "开启" else "关闭", 1665, middle, 28, dim, align=Paint.Align.RIGHT)
                        box(1687, middle-21, 75, 43, 23, if (debug) 0xff138577.toInt() else 0xff74859c.toInt())
                        box(if (debug) 1725 else 1693, middle-15, 31, 31, 16, white)
                    } else if (index < 3) {
                        label(if (index == 1) modes[decoder] else names[device], 1720, middle, 28, dim, align=Paint.Align.RIGHT)
                        image(R.drawable.ic_right, 1730, middle-15, 30, tint=dim)
                    }
                }
                if (!paired) label("连接后，调试信息会显示在画面左上角。", 1252, 740, 26, soft)
            }
            Page.NAME, Page.DECODER -> {
                val naming = page == Page.NAME
                image(if (naming) R.drawable.ic_projector else R.drawable.ic_chip, 1252, 131, 46)
                label(if (naming) "设备名称" else "解码器", 1320, 154, 54, white, true)
                label(if (naming) "电脑查找屏幕时会显示此名称。" else "选择 H.264 视频的解码方式。", 1252, 229, 29, soft)
                val options = if (naming) names else modes
                val tips = listOf("优先使用硬件解码", "减少处理器负担", "硬解花屏时可尝试")
                val height = if (naming) 100 else 139
                options.forEachIndexed { index, title ->
                    val middle = 295 + index * (height+17) + height/2
                    val selected = focus == index
                    val checked = index == if (naming) device else decoder
                    val color = if (selected) ink else white
                    focusBox(1242, middle-height/2, 550, height, 24, selected)
                    label(title, 1272, middle - if (naming) 0 else 22, 34, color, true)
                    if (!naming) label(tips[index], 1272, middle+26, 27, if (selected) 0xff34516b.toInt() else soft)
                    val radio = if (selected) 0xff226659.toInt() else if (checked) mint else soft
                    box(1726, middle-17, 34, 34, 17, radio, 3)
                    if (checked) box(1734, middle-9, 18, 18, 9, radio)
                }
                if (!naming) label("所选解码器不可用时，将切回自动。", 1252, 800, 27, soft)
            }
            Page.UNPAIR -> {
                label("取消配对？", 1252, 154, 54, white, true)
                label("将断开与「${link.host}」的连接。", 1252, 250, 30, soft, max=530)
                label("下次连接时，需要重新输入配对码。", 1252, 302, 30, soft)
                listOf("保持配对", "断开并取消配对").forEachIndexed { index, title ->
                    focusBox(1242, 400+index*132, 550, 112, 24, index==focus)
                    label(title, 1272, 456+index*132, 34, if (index==focus) ink else white, true)
                }
            }
            else -> Unit
        }
        hint(1251, 951, R.drawable.ic_vertical, "选择")
        hint(1452, 951, 0, "确认")
        hint(1656, 951, R.drawable.ic_return, "返回")
    }

    private fun Canvas.osd(data: Metrics) {
        box(85, 65, 493, 635, 26, 0xe6061022.toInt())
        image(R.drawable.ic_activity, 121, 100, 34, tint=mint)
        label("调试信息 · ${link.host}", 171, 117, 31, white, true, max=369)
        label("${data.width} × ${data.height}  ·  H.264  ·  ${if (data.hardware) "硬件" else "软件"}解码", 121, 169, 26, soft, max=425)
        box(121, 204, 421, 2, 1, 0x21d7ebff)
        fun decimal(value: Double) = "%.1f".format(Locale.ROOT, value)
        fun metric(index: Int, title: String, value: String, unit: String) {
            val left = 121 + 225 * (index % 2)
            val top = 245 + 111 * (index / 2)
            val accent = if (index==0) mint else white
            label(title, left, top, 27, soft)
            label(value, left, top+48, 42, accent, true)
            label(unit, left+paint.measureText(value).roundToInt()+9, top+53, 25, accent)
        }
        metric(0, "画面延迟", (data.latency/1000.0).roundToInt().toString(), "ms")
        metric(1, "帧率", (data.fps/100.0).roundToInt().toString(), "FPS")
        metric(2, "占用网速", decimal(data.kbps/1000.0), "Mbps")
        metric(3, "网络波动", decimal(data.jitter/1000.0), "ms")
        metric(4, "丢帧率", decimal(100.0*data.dropped/data.total.coerceAtLeast(1)), "%")
        metric(5, "解码耗时", decimal(data.decode/1000.0), "ms")
        box(121, 558, 421, 2, 1, 0x21d7ebff)
        val path = Path()
        val peak = (history.maxOrNull() ?: 0).coerceAtLeast(50000)
        history.forEachIndexed { index, value ->
            val horizontal = 542f - (history.size-1-index)*421f/119
            val vertical = 641f - 62f*value/peak
            if (index == 0) path.moveTo(horizontal, vertical) else path.lineTo(horizontal, vertical)
        }
        paint.color = mint
        paint.style = Paint.Style.STROKE
        paint.strokeWidth = 3.5f
        drawPath(path, paint)
        paint.style = Paint.Style.FILL
        label("画面延迟", 121, 665, 24, soft)
        label("最近 60 秒", 542, 665, 24, soft, align=Paint.Align.RIGHT)
    }

    override fun onDraw(canvas: Canvas) {
        val scale = minOf(width/1920f, height/1080f)
        canvas.translate((width-1920*scale)/2, (height-1080*scale)/2)
        canvas.scale(scale, scale)
        if (!live) {
            canvas.home()
            if (paired) postInvalidateDelayed(1000)
        } else if (debug) metrics?.let { canvas.osd(it) }
        if (page != Page.HOME) canvas.panel()
        if (notice.isNotEmpty()) {
            val center = if (page == Page.HOME) 960 else 610
            canvas.box(center-362, 926, 724, 76, 38, 0xf0081225.toInt())
            canvas.label(notice, center, 964, 29, white, align=Paint.Align.CENTER, max=670)
        }
    }
}
