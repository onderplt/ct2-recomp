package com.ct2recomp.app

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.net.Uri
import android.os.Bundle
import android.view.Gravity
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.View
import android.widget.Button
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import androidx.activity.OnBackPressedCallback
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import java.io.File
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger

class MainActivity : AppCompatActivity(), SurfaceHolder.Callback {

    companion object {
        init {
            System.loadLibrary("ct2recomp")
        }
        const val BTN_A      = 1 shl 0
        const val BTN_B      = 1 shl 1
        const val BTN_SELECT = 1 shl 2
        const val BTN_START  = 1 shl 3
        const val BTN_UP     = 1 shl 4
        const val BTN_DOWN   = 1 shl 5
        const val BTN_LEFT   = 1 shl 6
        const val BTN_RIGHT  = 1 shl 7

        private val SPEED_LABELS  = arrayOf("1x", "1.5x", "2x", "3x")
        private val FILTER_LABELS = arrayOf("Sharp", "HD 2x", "CRT")
        private val PAL_LABELS    = arrayOf("Vibrant", "Classic", "Warm")
    }

    private external fun nativeInit()
    private external fun nativeSetVideoOptions(filterMode: Int, paletteMode: Int, cropOverscan: Boolean)
    private external fun nativeLoadRom(romBytes: ByteArray, patchBytes: ByteArray?): String?
    private external fun nativeSetInput(buttons: Int)
    private external fun nativeRunFrame(surface: android.view.Surface?, steps: Int, audioOut: ShortArray): Int
    private external fun nativeSaveState(path: String): Boolean
    private external fun nativeLoadState(path: String): Boolean

    private lateinit var surfaceView: SurfaceView
    private lateinit var touchOverlay: FrameLayout
    private lateinit var menuPill: Button
    private lateinit var launcherOverlay: FrameLayout
    private lateinit var launcherStatus: TextView
    private lateinit var btnPlayFresh: Button
    private lateinit var btnContinueAuto: Button
    private lateinit var btnClearPatch: Button

    private lateinit var drawerBackdrop: FrameLayout
    private lateinit var drawerPanel: ScrollView
    private lateinit var btnDrawerSlot: Button
    private lateinit var btnDrawerSpeed: Button
    private lateinit var btnDrawerFilter: Button
    private lateinit var btnDrawerPalette: Button
    private lateinit var btnDrawerAspect: Button
    private lateinit var btnDrawerTouch: Button

    private val cachedRomFile by lazy { File(filesDir, "cached.nes") }
    private val cachedPatchFile by lazy { File(filesDir, "cached.patch") }
    private val autoSaveFile by lazy { File(filesDir, "autosave.state") }
    private val prefs by lazy { getSharedPreferences("ct2_prefs", MODE_PRIVATE) }

    private var activeSlot = 1
    private var filterMode = 1
    private var paletteMode = 0
    private var wideAspect = false
    private var showTouch = true

    private val speedIdx = AtomicInteger(0)
    private val holdBoost = AtomicBoolean(false)

    private val running = AtomicBoolean(false)
    private val romReady = AtomicBoolean(false)
    private val paused = AtomicBoolean(true)
    private val keyButtons = AtomicInteger(0)
    private val axisButtons = AtomicInteger(0)
    private val touchButtons = AtomicInteger(0)
    private val dpadTouchButtons = AtomicInteger(0)
    private var renderThread: Thread? = null
    private var audioTrack: AudioTrack? = null

    private val pickRom = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) {
            val bytes = contentResolver.openInputStream(uri)?.use { it.readBytes() }
            if (bytes != null && bytes.isNotEmpty()) {
                cachedRomFile.writeBytes(bytes)
                Toast.makeText(this, "ROM saved (${bytes.size / 1024} KB)", Toast.LENGTH_SHORT).show()
                refreshLauncherUi()
            }
        }
    }

    private val pickPatch = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) {
            val bytes = contentResolver.openInputStream(uri)?.use { it.readBytes() }
            if (bytes != null && bytes.isNotEmpty()) {
                cachedPatchFile.writeBytes(bytes)
                Toast.makeText(this, "Patch saved (${bytes.size / 1024} KB)", Toast.LENGTH_SHORT).show()
                refreshLauncherUi()
            }
        }
    }

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()

    private fun roundedBg(fillColor: Int, strokeColor: Int = 0, radiusDp: Int = 12): GradientDrawable =
        GradientDrawable().apply {
            cornerRadius = dp(radiusDp).toFloat()
            setColor(fillColor)
            if (strokeColor != 0) setStroke(dp(1), strokeColor)
        }

    private fun makeStyledButton(
        label: String,
        bgColor: Int = 0xFF1E293B.toInt(),
        strokeColor: Int = 0xFF334155.toInt(),
        textColor: Int = Color.WHITE,
        textSp: Float = 13f,
        onClick: () -> Unit
    ): Button = Button(this).apply {
        text = label
        isAllCaps = false
        setTextColor(textColor)
        textSize = textSp
        typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
        background = roundedBg(bgColor, strokeColor, 10)
        setPadding(dp(14), dp(8), dp(14), dp(8))
        minHeight = dp(40)
        minimumHeight = dp(40)
        isFocusable = true
        setOnClickListener { onClick() }
    }

    private fun makeSectionHeader(title: String): TextView = TextView(this).apply {
        text = title
        setTextColor(0xFF38BDF8.toInt())
        textSize = 11f
        typeface = Typeface.create("sans-serif-medium", Typeface.BOLD)
        setPadding(dp(4), dp(12), dp(4), dp(6))
    }

    private fun enterImmersive() {
        @Suppress("DEPRECATION")
        window.decorView.systemUiVisibility = (
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                or View.SYSTEM_UI_FLAG_FULLSCREEN
                or View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                or View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN
                or View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                or View.SYSTEM_UI_FLAG_LAYOUT_STABLE
            )
    }

    private fun applySurfaceAspect() {
        val dm = resources.displayMetrics
        val lp = if (wideAspect) {
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT,
                Gravity.CENTER
            )
        } else {
            val h = dm.heightPixels
            val w = minOf(dm.widthPixels, (h * 4) / 3)
            FrameLayout.LayoutParams(w, h, Gravity.CENTER)
        }
        surfaceView.layoutParams = lp
    }

    @SuppressLint("ClickableViewAccessibility")
    private fun makeTouchButton(label: String, mask: Int, wDp: Int, hDp: Int, circle: Boolean = false): Button {
        val bg = GradientDrawable().apply {
            shape = if (circle) GradientDrawable.OVAL else GradientDrawable.RECTANGLE
            if (!circle) cornerRadius = dp(10).toFloat()
            setColor(0x55FFFFFF)
            setStroke(dp(1), 0x88FFFFFF.toInt())
        }
        return Button(this).apply {
            text = label
            setTextColor(Color.WHITE)
            textSize = 13f
            background = bg
            setPadding(0, 0, 0, 0)
            layoutParams = LinearLayout.LayoutParams(dp(wDp), dp(hDp)).apply {
                setMargins(dp(4), dp(4), dp(4), dp(4))
            }
            setOnTouchListener { _, ev ->
                when (ev.actionMasked) {
                    MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                        touchButtons.set(touchButtons.get() or mask)
                        syncInput()
                        alpha = 1.0f
                    }
                    MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP, MotionEvent.ACTION_CANCEL -> {
                        touchButtons.set(touchButtons.get() and mask.inv())
                        syncInput()
                        alpha = 0.65f
                    }
                }
                true
            }
            alpha = 0.65f
        }
    }

    private inner class TouchDpadView(ctx: Context) : View(ctx) {
        private var activeMask = 0
        private val bgPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = 0x38FFFFFF
            style = Paint.Style.FILL
        }
        private val armPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = 0x55FFFFFF
            style = Paint.Style.FILL
        }
        private val activePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = 0xBB38BDF8.toInt()
            style = Paint.Style.FILL
        }
        private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = 0x88FFFFFF.toInt()
            style = Paint.Style.STROKE
            strokeWidth = dp(1).toFloat()
        }
        private val arrowPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            color = Color.WHITE
            textSize = dp(14).toFloat()
            textAlign = Paint.Align.CENTER
        }
        private val rect = RectF()

        override fun onDraw(canvas: Canvas) {
            val w = width.toFloat()
            val h = height.toFloat()
            val cx = w / 2f
            val cy = h / 2f
            val r = minOf(w, h) / 2f - dp(2)
            val arm = r * 0.36f
            val rad = dp(8).toFloat()

            canvas.drawCircle(cx, cy, r, bgPaint)
            canvas.drawCircle(cx, cy, r, strokePaint)

            rect.set(cx - arm, cy - r + dp(4), cx + arm, cy - arm * 0.6f)
            canvas.drawRoundRect(rect, rad, rad, if ((activeMask and BTN_UP) != 0) activePaint else armPaint)
            canvas.drawText("▲", cx, rect.centerY() + dp(5), arrowPaint)

            rect.set(cx - arm, cy + arm * 0.6f, cx + arm, cy + r - dp(4))
            canvas.drawRoundRect(rect, rad, rad, if ((activeMask and BTN_DOWN) != 0) activePaint else armPaint)
            canvas.drawText("▼", cx, rect.centerY() + dp(5), arrowPaint)

            rect.set(cx - r + dp(4), cy - arm, cx - arm * 0.6f, cy + arm)
            canvas.drawRoundRect(rect, rad, rad, if ((activeMask and BTN_LEFT) != 0) activePaint else armPaint)
            canvas.drawText("◀", rect.centerX(), cy + dp(5), arrowPaint)

            rect.set(cx + arm * 0.6f, cy - arm, cx + r - dp(4), cy + arm)
            canvas.drawRoundRect(rect, rad, rad, if ((activeMask and BTN_RIGHT) != 0) activePaint else armPaint)
            canvas.drawText("▶", rect.centerX(), cy + dp(5), arrowPaint)
        }

        private fun maskFromPoint(x: Float, y: Float): Int {
            val cx = width / 2f
            val cy = height / 2f
            val dx = x - cx
            val dy = y - cy
            val dist = kotlin.math.hypot(dx.toDouble(), dy.toDouble())
            val deadzone = minOf(width, height) * 0.12
            if (dist < deadzone) return 0

            var deg = Math.toDegrees(kotlin.math.atan2(dy.toDouble(), dx.toDouble()))
            if (deg < 0.0) deg += 360.0
            return when {
                deg < 22.5 || deg >= 337.5 -> BTN_RIGHT
                deg < 67.5  -> BTN_RIGHT or BTN_DOWN
                deg < 112.5 -> BTN_DOWN
                deg < 157.5 -> BTN_LEFT or BTN_DOWN
                deg < 202.5 -> BTN_LEFT
                deg < 247.5 -> BTN_LEFT or BTN_UP
                deg < 292.5 -> BTN_UP
                else        -> BTN_RIGHT or BTN_UP
            }
        }

        @SuppressLint("ClickableViewAccessibility")
        override fun onTouchEvent(ev: MotionEvent): Boolean {
            val newMask = when (ev.actionMasked) {
                MotionEvent.ACTION_DOWN, MotionEvent.ACTION_MOVE -> maskFromPoint(ev.x, ev.y)
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> 0
                else -> activeMask
            }
            if (newMask != activeMask) {
                activeMask = newMask
                dpadTouchButtons.set(newMask)
                syncInput()
                invalidate()
            }
            return true
        }
    }

    private fun buildTouchOverlay(): FrameLayout {
        val overlay = FrameLayout(this)

        val dpad = TouchDpadView(this)
        overlay.addView(dpad, FrameLayout.LayoutParams(
            dp(164),
            dp(164),
            Gravity.BOTTOM or Gravity.START
        ).apply { setMargins(dp(18), 0, 0, dp(18)) })

        val abBox = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            addView(makeTouchButton("B", BTN_B, 66, 66, circle = true))
            addView(View(this@MainActivity).apply { layoutParams = LinearLayout.LayoutParams(dp(14), dp(1)) })
            addView(makeTouchButton("A", BTN_A, 66, 66, circle = true))
        }
        overlay.addView(abBox, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT,
            FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM or Gravity.END
        ).apply { setMargins(0, 0, dp(22), dp(34)) })

        val sysBox = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            addView(makeTouchButton("SELECT", BTN_SELECT, 74, 34))
            addView(View(this@MainActivity).apply { layoutParams = LinearLayout.LayoutParams(dp(12), dp(1)) })
            addView(makeTouchButton("START", BTN_START, 74, 34))
        }
        overlay.addView(sysBox, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT,
            FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL
        ).apply { setMargins(0, 0, 0, dp(14)) })

        return overlay
    }

    private fun buildLauncherScreen(): FrameLayout {
        val bg = GradientDrawable(
            GradientDrawable.Orientation.TL_BR,
            intArrayOf(0xFF07142B.toInt(), 0xFF0F264C.toInt(), 0xFF050B18.toInt())
        )
        val container = FrameLayout(this).apply {
            background = bg
            isClickable = true
        }

        val card = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            background = roundedBg(0xD90F172A.toInt(), 0xFF1E3A5F.toInt(), 18)
            setPadding(dp(28), dp(22), dp(28), dp(22))
        }

        val header = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        val logo = ImageView(this).apply {
            setImageResource(R.drawable.ic_launcher_foreground)
            layoutParams = LinearLayout.LayoutParams(dp(64), dp(64)).apply {
                setMargins(0, 0, dp(12), 0)
            }
        }
        val titleCol = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        val titleTxt = TextView(this).apply {
            text = "CT2-RECOMP"
            setTextColor(Color.WHITE)
            textSize = 22f
            typeface = Typeface.create("sans-serif-black", Typeface.BOLD)
        }
        val subTxt = TextView(this).apply {
            text = "v1.0 • Native Android Port"
            setTextColor(0xFF94A3B8.toInt())
            textSize = 12f
        }
        titleCol.addView(titleTxt)
        titleCol.addView(subTxt)
        header.addView(logo)
        header.addView(titleCol)
        card.addView(header)

        launcherStatus = TextView(this).apply {
            setTextColor(0xFFCBD5E1.toInt())
            textSize = 12f
            gravity = Gravity.CENTER
            background = roundedBg(0xFF1E293B.toInt(), 0xFF334155.toInt(), 8)
            setPadding(dp(12), dp(6), dp(12), dp(6))
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { setMargins(0, dp(12), 0, dp(14)) }
        }
        card.addView(launcherStatus)

        val playRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            ).apply { setMargins(0, 0, 0, dp(10)) }
        }

        btnPlayFresh = makeStyledButton(
            "▶  Play",
            bgColor = 0xFF0284C7.toInt(),
            strokeColor = 0xFF38BDF8.toInt(),
            textSp = 15f
        ) { startFromCached(resumeAutoSave = false) }.apply {
            layoutParams = LinearLayout.LayoutParams(0, dp(46), 1f).apply {
                setMargins(0, 0, dp(6), 0)
            }
        }

        btnContinueAuto = makeStyledButton(
            "↺  Continue",
            bgColor = 0xFF059669.toInt(),
            strokeColor = 0xFF34D399.toInt(),
            textSp = 15f
        ) { startFromCached(resumeAutoSave = true) }.apply {
            layoutParams = LinearLayout.LayoutParams(0, dp(46), 1f).apply {
                setMargins(dp(6), 0, 0, 0)
            }
        }

        playRow.addView(btnPlayFresh)
        playRow.addView(btnContinueAuto)
        card.addView(playRow)

        val fileRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                LinearLayout.LayoutParams.WRAP_CONTENT
            )
        }
        val btnPickRom = makeStyledButton("📂 Select ROM (.nes)") {
            pickRom.launch(arrayOf("*/*"))
        }.apply {
            layoutParams = LinearLayout.LayoutParams(0, dp(40), 1f).apply { setMargins(0, 0, dp(6), 0) }
        }
        val btnPickPatch = makeStyledButton("🌐 Patch (.ips/.bps)") {
            pickPatch.launch(arrayOf("*/*"))
        }.apply {
            layoutParams = LinearLayout.LayoutParams(0, dp(40), 1f).apply { setMargins(dp(6), 0, 0, 0) }
        }
        fileRow.addView(btnPickRom)
        fileRow.addView(btnPickPatch)
        card.addView(fileRow)

        btnClearPatch = makeStyledButton(
            "✕ Remove Language Patch",
            bgColor = 0xFF3B1D2A.toInt(),
            strokeColor = 0xFF7F1D1D.toInt(),
            textSp = 12f
        ) {
            if (cachedPatchFile.exists()) cachedPatchFile.delete()
            Toast.makeText(this, "Patch removed", Toast.LENGTH_SHORT).show()
            refreshLauncherUi()
        }.apply {
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                dp(36)
            ).apply { setMargins(0, dp(8), 0, 0) }
        }
        card.addView(btnClearPatch)

        val hint = TextView(this).apply {
            text = "Press Back, L2, or tap ☰ in-game to open the menu"
            setTextColor(0xFF64748B.toInt())
            textSize = 11f
            gravity = Gravity.CENTER
            setPadding(0, dp(10), 0, 0)
        }
        card.addView(hint)

        container.addView(card, FrameLayout.LayoutParams(dp(440), FrameLayout.LayoutParams.WRAP_CONTENT, Gravity.CENTER))
        return container
    }

    private fun buildSideDrawer(): FrameLayout {
        val backdrop = FrameLayout(this).apply {
            setBackgroundColor(0x99000000.toInt())
            visibility = View.GONE
            isClickable = true
            setOnClickListener { closeDrawer() }
        }

        val inner = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(16), dp(14), dp(16), dp(20))
        }

        val drawerTitle = TextView(this).apply {
            text = "CT2-RECOMP MENU"
            setTextColor(Color.WHITE)
            textSize = 16f
            typeface = Typeface.create("sans-serif-black", Typeface.BOLD)
            setPadding(dp(4), 0, dp(4), dp(10))
        }
        inner.addView(drawerTitle)

        val btnResume = makeStyledButton(
            "▶  Resume Game",
            bgColor = 0xFF0284C7.toInt(),
            strokeColor = 0xFF38BDF8.toInt(),
            textSp = 14f
        ) { closeDrawer() }.apply {
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(44))
        }
        inner.addView(btnResume)

        inner.addView(makeSectionHeader("SAVE SLOTS"))
        btnDrawerSlot = makeStyledButton("Active Slot: Slot $activeSlot") {
            activeSlot = (activeSlot % 5) + 1
            prefs.edit().putInt("slot", activeSlot).apply()
            btnDrawerSlot.text = "Active Slot: Slot $activeSlot"
        }.apply {
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(40)).apply {
                setMargins(0, 0, 0, dp(6))
            }
        }
        inner.addView(btnDrawerSlot)

        val saveRow = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT)
        }
        val btnSave = makeStyledButton("💾 Save", bgColor = 0xFF065F46.toInt(), strokeColor = 0xFF10B981.toInt()) {
            val f = File(filesDir, "slot$activeSlot.state")
            val ok = nativeSaveState(f.absolutePath)
            Toast.makeText(this, if (ok) "Saved to Slot $activeSlot" else "Save failed", Toast.LENGTH_SHORT).show()
            if (ok) closeDrawer()
        }.apply {
            layoutParams = LinearLayout.LayoutParams(0, dp(40), 1f).apply { setMargins(0, 0, dp(4), 0) }
        }
        val btnLoad = makeStyledButton("📂 Load", bgColor = 0xFF1E3A8A.toInt(), strokeColor = 0xFF3B82F6.toInt()) {
            val f = File(filesDir, "slot$activeSlot.state")
            val ok = nativeLoadState(f.absolutePath)
            Toast.makeText(this, if (ok) "Loaded Slot $activeSlot" else "Slot $activeSlot is empty", Toast.LENGTH_SHORT).show()
            if (ok) closeDrawer()
        }.apply {
            layoutParams = LinearLayout.LayoutParams(0, dp(40), 1f).apply { setMargins(dp(4), 0, 0, 0) }
        }
        saveRow.addView(btnSave)
        saveRow.addView(btnLoad)
        inner.addView(saveRow)

        val btnLoadAuto = makeStyledButton("↺ Load Auto-Save") {
            val ok = autoSaveFile.exists() && nativeLoadState(autoSaveFile.absolutePath)
            Toast.makeText(this, if (ok) "Auto-Save loaded" else "No Auto-Save found", Toast.LENGTH_SHORT).show()
            if (ok) closeDrawer()
        }.apply {
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(38)).apply {
                setMargins(0, dp(6), 0, 0)
            }
        }
        inner.addView(btnLoadAuto)

        inner.addView(makeSectionHeader("SPEED & VIDEO"))
        btnDrawerSpeed = makeStyledButton("Speed: ${SPEED_LABELS[speedIdx.get()]}") {
            cycleSpeed()
        }.apply {
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(40)).apply {
                setMargins(0, 0, 0, dp(6))
            }
        }
        inner.addView(btnDrawerSpeed)

        btnDrawerFilter = makeStyledButton("Video Filter: ${FILTER_LABELS[filterMode]}") {
            filterMode = (filterMode + 1) % FILTER_LABELS.size
            prefs.edit().putInt("filter", filterMode).apply()
            btnDrawerFilter.text = "Video Filter: ${FILTER_LABELS[filterMode]}"
            nativeSetVideoOptions(filterMode, paletteMode, true)
        }.apply {
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(40)).apply {
                setMargins(0, 0, 0, dp(6))
            }
        }
        inner.addView(btnDrawerFilter)

        btnDrawerPalette = makeStyledButton("Color Palette: ${PAL_LABELS[paletteMode]}") {
            paletteMode = (paletteMode + 1) % PAL_LABELS.size
            prefs.edit().putInt("palette", paletteMode).apply()
            btnDrawerPalette.text = "Color Palette: ${PAL_LABELS[paletteMode]}"
            nativeSetVideoOptions(filterMode, paletteMode, true)
        }.apply {
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(40)).apply {
                setMargins(0, 0, 0, dp(6))
            }
        }
        inner.addView(btnDrawerPalette)

        btnDrawerAspect = makeStyledButton("Aspect Ratio: ${if (wideAspect) "Wide" else "4:3"}") {
            wideAspect = !wideAspect
            prefs.edit().putBoolean("wide", wideAspect).apply()
            btnDrawerAspect.text = "Aspect Ratio: ${if (wideAspect) "Wide" else "4:3"}"
            applySurfaceAspect()
        }.apply {
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(40))
        }
        inner.addView(btnDrawerAspect)

        inner.addView(makeSectionHeader("CONTROLS"))
        btnDrawerTouch = makeStyledButton("Touch Controls: ${if (showTouch) "On" else "Off"}") {
            showTouch = !showTouch
            prefs.edit().putBoolean("show_touch", showTouch).apply()
            touchOverlay.visibility = if (showTouch) View.VISIBLE else View.GONE
            btnDrawerTouch.text = "Touch Controls: ${if (showTouch) "On" else "Off"}"
        }.apply {
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(40))
        }
        inner.addView(btnDrawerTouch)

        inner.addView(makeSectionHeader("GAME"))
        val btnReset = makeStyledButton("↻ Reset Game") {
            startFromCached(resumeAutoSave = false)
            closeDrawer()
        }.apply {
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(40)).apply {
                setMargins(0, 0, 0, dp(6))
            }
        }
        inner.addView(btnReset)

        val btnMainMenu = makeStyledButton("⌂ Back to Title", bgColor = 0xFF334155.toInt(), strokeColor = 0xFF475569.toInt()) {
            saveAutoState()
            closeDrawer()
            paused.set(true)
            romReady.set(false)
            launcherOverlay.visibility = View.VISIBLE
            menuPill.visibility = View.GONE
            refreshLauncherUi()
        }.apply {
            layoutParams = LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, dp(40))
        }
        inner.addView(btnMainMenu)

        drawerPanel = ScrollView(this).apply {
            background = GradientDrawable().apply {
                setColor(0xF20B1220.toInt())
                setStroke(dp(1), 0xFF1E3A5F.toInt())
            }
            isClickable = true
            addView(inner)
        }
        backdrop.addView(drawerPanel, FrameLayout.LayoutParams(
            dp(290),
            FrameLayout.LayoutParams.MATCH_PARENT,
            Gravity.END
        ))

        return backdrop
    }

    private fun openDrawer() {
        if (launcherOverlay.visibility == View.VISIBLE) return
        paused.set(true)
        drawerBackdrop.visibility = View.VISIBLE
        drawerPanel.translationX = dp(290).toFloat()
        drawerPanel.animate().translationX(0f).setDuration(180).start()
    }

    private fun closeDrawer() {
        drawerPanel.animate().translationX(dp(290).toFloat()).setDuration(140).withEndAction {
            drawerBackdrop.visibility = View.GONE
            if (launcherOverlay.visibility != View.VISIBLE && romReady.get()) {
                paused.set(false)
            }
            enterImmersive()
        }.start()
    }

    private fun refreshLauncherUi() {
        val hasRom = cachedRomFile.exists()
        val hasPatch = cachedPatchFile.exists()
        val hasAuto = autoSaveFile.exists()

        launcherStatus.text = when {
            hasRom && hasPatch -> "✓ ROM Ready (${cachedRomFile.length() / 1024} KB)  •  Patch: Active"
            hasRom -> "✓ ROM Ready (${cachedRomFile.length() / 1024} KB)  •  Patch: None"
            else -> "Select your .nes ROM to get started"
        }

        btnPlayFresh.isEnabled = hasRom
        btnPlayFresh.alpha = if (hasRom) 1.0f else 0.4f
        btnContinueAuto.visibility = if (hasRom && hasAuto) View.VISIBLE else View.GONE
        btnClearPatch.visibility = if (hasPatch) View.VISIBLE else View.GONE
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        nativeInit()
        enterImmersive()

        activeSlot  = prefs.getInt("slot", 1).coerceIn(1, 5)
        filterMode  = prefs.getInt("filter", 1).coerceIn(0, 2)
        paletteMode = prefs.getInt("palette", 0).coerceIn(0, 2)
        wideAspect  = prefs.getBoolean("wide", false)
        showTouch   = prefs.getBoolean("show_touch", true)

        nativeSetVideoOptions(filterMode, paletteMode, true)

        val root = FrameLayout(this).apply { setBackgroundColor(Color.BLACK) }

        surfaceView = SurfaceView(this)
        surfaceView.holder.addCallback(this)
        root.addView(surfaceView)
        applySurfaceAspect()

        touchOverlay = buildTouchOverlay().apply {
            visibility = if (showTouch) View.VISIBLE else View.GONE
        }
        root.addView(touchOverlay, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT,
            FrameLayout.LayoutParams.MATCH_PARENT
        ))

        menuPill = Button(this).apply {
            text = "☰"
            setTextColor(Color.WHITE)
            textSize = 15f
            background = roundedBg(0x660F172A, 0x8838BDF8.toInt(), 18)
            setPadding(0, 0, 0, 0)
            visibility = View.GONE
            setOnClickListener { openDrawer() }
        }
        root.addView(menuPill, FrameLayout.LayoutParams(dp(42), dp(36), Gravity.TOP or Gravity.END).apply {
            setMargins(0, dp(10), dp(12), 0)
        })

        drawerBackdrop = buildSideDrawer()
        root.addView(drawerBackdrop, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT,
            FrameLayout.LayoutParams.MATCH_PARENT
        ))

        launcherOverlay = buildLauncherScreen()
        root.addView(launcherOverlay, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT,
            FrameLayout.LayoutParams.MATCH_PARENT
        ))

        setContentView(root)
        refreshLauncherUi()

        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                when {
                    drawerBackdrop.visibility == View.VISIBLE -> closeDrawer()
                    launcherOverlay.visibility != View.VISIBLE && romReady.get() -> openDrawer()
                    else -> finish()
                }
            }
        })
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        if (hasFocus) enterImmersive()
    }

    private fun cycleSpeed() {
        val next = (speedIdx.get() + 1) % SPEED_LABELS.size
        speedIdx.set(next)
        runOnUiThread {
            btnDrawerSpeed.text = "Speed: ${SPEED_LABELS[next]}"
            Toast.makeText(this, "Speed: ${SPEED_LABELS[next]}", Toast.LENGTH_SHORT).show()
        }
    }

    private fun startFromCached(resumeAutoSave: Boolean) {
        try {
            if (!cachedRomFile.exists()) return
            val rom = cachedRomFile.readBytes()
            val patch = if (cachedPatchFile.exists()) cachedPatchFile.readBytes() else null
            val err = nativeLoadRom(rom, patch)
            if (err != null) {
                Toast.makeText(this, "Error: $err", Toast.LENGTH_LONG).show()
                return
            }
            if (resumeAutoSave && autoSaveFile.exists()) {
                nativeLoadState(autoSaveFile.absolutePath)
            }
            romReady.set(true)
            paused.set(false)
            launcherOverlay.visibility = View.GONE
            menuPill.visibility = View.VISIBLE
            enterImmersive()
        } catch (t: Throwable) {
            Toast.makeText(this, "Launch error: ${t.message}", Toast.LENGTH_LONG).show()
        }
    }

    private fun saveAutoState() {
        if (romReady.get()) {
            nativeSaveState(autoSaveFile.absolutePath)
        }
    }

    override fun onPause() {
        super.onPause()
        saveAutoState()
    }

    private fun syncInput() {
        nativeSetInput(keyButtons.get() or axisButtons.get() or touchButtons.get() or dpadTouchButtons.get())
    }

    private fun mapKeyCode(keyCode: Int): Int = when (keyCode) {
        KeyEvent.KEYCODE_DPAD_UP    -> BTN_UP
        KeyEvent.KEYCODE_DPAD_DOWN  -> BTN_DOWN
        KeyEvent.KEYCODE_DPAD_LEFT  -> BTN_LEFT
        KeyEvent.KEYCODE_DPAD_RIGHT -> BTN_RIGHT
        KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B -> BTN_A
        KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_BUTTON_Y -> BTN_B
        KeyEvent.KEYCODE_BUTTON_START  -> BTN_START
        KeyEvent.KEYCODE_BUTTON_SELECT -> BTN_SELECT
        else -> 0
    }

    override fun onKeyDown(keyCode: Int, event: KeyEvent): Boolean {
        if (keyCode == KeyEvent.KEYCODE_BUTTON_L2 && event.repeatCount == 0) {
            if (drawerBackdrop.visibility == View.VISIBLE) closeDrawer() else openDrawer()
            return true
        }
        if (paused.get() || launcherOverlay.visibility == View.VISIBLE) {
            return super.onKeyDown(keyCode, event)
        }
        if (keyCode == KeyEvent.KEYCODE_BUTTON_L1 && event.repeatCount == 0) {
            cycleSpeed()
            return true
        }
        if (keyCode == KeyEvent.KEYCODE_BUTTON_R1) {
            holdBoost.set(true)
            return true
        }
        val mask = mapKeyCode(keyCode)
        if (mask != 0) {
            keyButtons.set(keyButtons.get() or mask)
            syncInput()
            return true
        }
        return super.onKeyDown(keyCode, event)
    }

    override fun onKeyUp(keyCode: Int, event: KeyEvent): Boolean {
        if (keyCode == KeyEvent.KEYCODE_BUTTON_R1) {
            holdBoost.set(false)
            return true
        }
        val mask = mapKeyCode(keyCode)
        if (mask != 0) {
            keyButtons.set(keyButtons.get() and mask.inv())
            syncInput()
            return true
        }
        return super.onKeyUp(keyCode, event)
    }

    override fun onGenericMotionEvent(event: MotionEvent): Boolean {
        if (paused.get() || launcherOverlay.visibility == View.VISIBLE) {
            return super.onGenericMotionEvent(event)
        }
        if ((event.source and InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK &&
            event.action == MotionEvent.ACTION_MOVE) {
            var bits = 0
            val hx = event.getAxisValue(MotionEvent.AXIS_HAT_X)
            val hy = event.getAxisValue(MotionEvent.AXIS_HAT_Y)
            val lx = event.getAxisValue(MotionEvent.AXIS_X)
            val ly = event.getAxisValue(MotionEvent.AXIS_Y)
            if (hx < -0.5f || lx < -0.5f) bits = bits or BTN_LEFT
            if (hx > 0.5f  || lx > 0.5f)  bits = bits or BTN_RIGHT
            if (hy < -0.5f || ly < -0.5f) bits = bits or BTN_UP
            if (hy > 0.5f  || ly > 0.5f)  bits = bits or BTN_DOWN
            axisButtons.set(bits)
            syncInput()
            return true
        }
        return super.onGenericMotionEvent(event)
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        val minBuf = AudioTrack.getMinBufferSize(
            44100, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_16BIT
        )
        audioTrack = AudioTrack.Builder()
            .setAudioAttributes(
                AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_GAME)
                    .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                    .build()
            )
            .setAudioFormat(
                AudioFormat.Builder()
                    .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                    .setSampleRate(44100)
                    .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                    .build()
            )
            .setBufferSizeInBytes(maxOf(minBuf, 4096))
            .setTransferMode(AudioTrack.MODE_STREAM)
            .build().also { it.play() }

        running.set(true)
        renderThread = Thread {
            val pcm = ShortArray(2048)
            val frameNs = 16_639_267L
            var frameCounter = 0
            var halfTick = 0
            while (running.get()) {
                val t0 = System.nanoTime()
                if (romReady.get() && !paused.get()) {
                    val surf = holder.surface
                    if (surf != null && surf.isValid) {
                        val steps = when {
                            holdBoost.get() -> 3
                            speedIdx.get() == 1 -> { halfTick = 1 - halfTick; 1 + halfTick }
                            speedIdx.get() == 2 -> 2
                            speedIdx.get() == 3 -> 3
                            else -> 1
                        }
                        val n = nativeRunFrame(surf, steps, pcm)
                        if (n > 0) {
                            audioTrack?.write(pcm, 0, n, AudioTrack.WRITE_NON_BLOCKING)
                        }
                        frameCounter += steps
                        if (frameCounter >= 3600) {
                            frameCounter = 0
                            saveAutoState()
                        }
                    }
                }
                val dt = System.nanoTime() - t0
                val sleepMs = (frameNs - dt) / 1_000_000L
                if (sleepMs > 0) Thread.sleep(sleepMs)
            }
        }.also { it.start() }
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {}

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        saveAutoState()
        running.set(false)
        renderThread?.join(500)
        renderThread = null
        audioTrack?.stop()
        audioTrack?.release()
        audioTrack = null
    }
}
