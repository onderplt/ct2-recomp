package com.ct2recomp.app

import android.annotation.SuppressLint
import android.graphics.Color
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
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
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
    private lateinit var statusText: TextView
    private lateinit var touchOverlay: FrameLayout
    private lateinit var topBarScroll: HorizontalScrollView
    private lateinit var slotButton: Button
    private lateinit var speedButton: Button
    private lateinit var filterButton: Button
    private lateinit var paletteButton: Button
    private lateinit var aspectButton: Button

    private val cachedRomFile by lazy { File(filesDir, "cached.nes") }
    private val cachedPatchFile by lazy { File(filesDir, "cached.patch") }
    private val autoSaveFile by lazy { File(filesDir, "autosave.state") }
    private val prefs by lazy { getSharedPreferences("ct2_prefs", MODE_PRIVATE) }

    private var activeSlot = 1
    private var filterMode = 1  // 1 = Scale2x HD default
    private var paletteMode = 0 // 0 = Vibrant Anime default
    private var wideAspect = false

    private val speedIdx = AtomicInteger(0)
    private val holdBoost = AtomicBoolean(false)

    private val running = AtomicBoolean(false)
    private val romReady = AtomicBoolean(false)
    private val keyButtons = AtomicInteger(0)
    private val axisButtons = AtomicInteger(0)
    private val touchButtons = AtomicInteger(0)
    private var renderThread: Thread? = null
    private var audioTrack: AudioTrack? = null

    private val pickRom = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) {
            val bytes = contentResolver.openInputStream(uri)?.use { it.readBytes() }
            if (bytes != null && bytes.isNotEmpty()) {
                cachedRomFile.writeBytes(bytes)
                Toast.makeText(this, "ROM saved (${bytes.size / 1024} KB)", Toast.LENGTH_SHORT).show()
                startFromCached(resumeAutoSave = false)
            }
        }
    }

    private val pickPatch = registerForActivityResult(ActivityResultContracts.OpenDocument()) { uri: Uri? ->
        if (uri != null) {
            val bytes = contentResolver.openInputStream(uri)?.use { it.readBytes() }
            if (bytes != null && bytes.isNotEmpty()) {
                cachedPatchFile.writeBytes(bytes)
                Toast.makeText(this, "Patch saved (${bytes.size / 1024} KB)", Toast.LENGTH_SHORT).show()
                if (cachedRomFile.exists()) {
                    startFromCached(resumeAutoSave = false)
                }
            }
        }
    }

    private fun dp(v: Int): Int = (v * resources.displayMetrics.density).toInt()

    private fun applySurfaceAspect() {
        val dm = resources.displayMetrics
        val lp = if (wideAspect) {
            FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT,
                Gravity.CENTER
            )
        } else {
            // Crisp 4:3 centered viewport (eliminates stretched wide pixels)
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
            setColor(0x66FFFFFF)
            setStroke(dp(1), 0xAAFFFFFF.toInt())
        }
        return Button(this).apply {
            text = label
            setTextColor(Color.WHITE)
            textSize = 14f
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
                        alpha = 0.7f
                    }
                }
                true
            }
            alpha = 0.7f
        }
    }

    private fun buildTouchOverlay(): FrameLayout {
        val overlay = FrameLayout(this)

        val dpad = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
        }
        val rowTop = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            addView(makeTouchButton("▲", BTN_UP, 56, 56))
        }
        val rowMid = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            addView(makeTouchButton("◀", BTN_LEFT, 56, 56))
            addView(View(this@MainActivity).apply { layoutParams = LinearLayout.LayoutParams(dp(44), dp(56)) })
            addView(makeTouchButton("▶", BTN_RIGHT, 56, 56))
        }
        val rowBot = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            addView(makeTouchButton("▼", BTN_DOWN, 56, 56))
        }
        dpad.addView(rowTop)
        dpad.addView(rowMid)
        dpad.addView(rowBot)

        overlay.addView(dpad, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT,
            FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM or Gravity.START
        ).apply { setMargins(dp(20), 0, 0, dp(20)) })

        val abBox = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            addView(makeTouchButton("B", BTN_B, 68, 68, circle = true))
            addView(View(this@MainActivity).apply { layoutParams = LinearLayout.LayoutParams(dp(14), dp(1)) })
            addView(makeTouchButton("A", BTN_A, 68, 68, circle = true))
        }
        overlay.addView(abBox, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT,
            FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM or Gravity.END
        ).apply { setMargins(0, 0, dp(24), dp(36)) })

        val sysBox = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            addView(makeTouchButton("SELECT", BTN_SELECT, 76, 36))
            addView(View(this@MainActivity).apply { layoutParams = LinearLayout.LayoutParams(dp(12), dp(1)) })
            addView(makeTouchButton("START", BTN_START, 76, 36))
        }
        overlay.addView(sysBox, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.WRAP_CONTENT,
            FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.BOTTOM or Gravity.CENTER_HORIZONTAL
        ).apply { setMargins(0, 0, 0, dp(16)) })

        return overlay
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        nativeInit()
        activeSlot  = prefs.getInt("slot", 1).coerceIn(1, 5)
        filterMode  = prefs.getInt("filter", 1).coerceIn(0, 2)
        paletteMode = prefs.getInt("palette", 0).coerceIn(0, 2)
        wideAspect  = prefs.getBoolean("wide", false)
        val showTouch = prefs.getBoolean("show_touch", true)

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

        val bar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            setBackgroundColor(0x99000000.toInt())
            setPadding(dp(6), dp(4), dp(6), dp(4))
        }

        val btnRom = Button(this).apply {
            text = "ROM"
            setOnClickListener { pickRom.launch(arrayOf("*/*")) }
        }
        val btnPatch = Button(this).apply {
            text = "Patch"
            setOnClickListener { pickPatch.launch(arrayOf("*/*")) }
        }
        speedButton = Button(this).apply {
            text = SPEED_LABELS[speedIdx.get()]
            setOnClickListener { cycleSpeed() }
        }
        filterButton = Button(this).apply {
            text = FILTER_LABELS[filterMode]
            setOnClickListener {
                filterMode = (filterMode + 1) % FILTER_LABELS.size
                prefs.edit().putInt("filter", filterMode).apply()
                text = FILTER_LABELS[filterMode]
                nativeSetVideoOptions(filterMode, paletteMode, true)
            }
        }
        paletteButton = Button(this).apply {
            text = PAL_LABELS[paletteMode]
            setOnClickListener {
                paletteMode = (paletteMode + 1) % PAL_LABELS.size
                prefs.edit().putInt("palette", paletteMode).apply()
                text = PAL_LABELS[paletteMode]
                nativeSetVideoOptions(filterMode, paletteMode, true)
            }
        }
        aspectButton = Button(this).apply {
            text = if (wideAspect) "Wide" else "4:3"
            setOnClickListener {
                wideAspect = !wideAspect
                prefs.edit().putBoolean("wide", wideAspect).apply()
                text = if (wideAspect) "Wide" else "4:3"
                applySurfaceAspect()
            }
        }
        slotButton = Button(this).apply {
            text = "Slot $activeSlot"
            setOnClickListener {
                activeSlot = (activeSlot % 5) + 1
                prefs.edit().putInt("slot", activeSlot).apply()
                text = "Slot $activeSlot"
            }
        }
        val btnSave = Button(this).apply {
            text = "Save"
            setOnClickListener {
                val f = File(filesDir, "slot$activeSlot.state")
                val ok = nativeSaveState(f.absolutePath)
                Toast.makeText(this@MainActivity, if (ok) "Saved Slot $activeSlot" else "Save failed", Toast.LENGTH_SHORT).show()
            }
        }
        val btnLoad = Button(this).apply {
            text = "Load"
            setOnClickListener {
                val f = File(filesDir, "slot$activeSlot.state")
                val ok = nativeLoadState(f.absolutePath)
                Toast.makeText(this@MainActivity, if (ok) "Loaded Slot $activeSlot" else "Slot $activeSlot empty", Toast.LENGTH_SHORT).show()
            }
        }
        val btnTouch = Button(this).apply {
            text = "Touch"
            setOnClickListener {
                val nowVisible = touchOverlay.visibility != View.VISIBLE
                touchOverlay.visibility = if (nowVisible) View.VISIBLE else View.GONE
                prefs.edit().putBoolean("show_touch", nowVisible).apply()
            }
        }
        val btnReset = Button(this).apply {
            text = "Reset"
            setOnClickListener {
                if (cachedRomFile.exists()) startFromCached(resumeAutoSave = false)
            }
        }

        statusText = TextView(this).apply {
            text = "Tap ROM once to select .nes (+ optional Patch)"
            setTextColor(Color.WHITE)
            setPadding(dp(8), 0, dp(8), 0)
        }

        bar.addView(btnRom)
        bar.addView(btnPatch)
        bar.addView(speedButton)
        bar.addView(filterButton)
        bar.addView(paletteButton)
        bar.addView(aspectButton)
        bar.addView(slotButton)
        bar.addView(btnSave)
        bar.addView(btnLoad)
        bar.addView(btnTouch)
        bar.addView(btnReset)
        bar.addView(statusText)

        topBarScroll = HorizontalScrollView(this).apply {
            isHorizontalScrollBarEnabled = false
            addView(bar)
        }
        root.addView(topBarScroll, FrameLayout.LayoutParams(
            FrameLayout.LayoutParams.MATCH_PARENT,
            FrameLayout.LayoutParams.WRAP_CONTENT,
            Gravity.TOP
        ))

        setContentView(root)

        if (cachedRomFile.exists()) {
            startFromCached(resumeAutoSave = true)
        }
    }

    private fun cycleSpeed() {
        val next = (speedIdx.get() + 1) % SPEED_LABELS.size
        speedIdx.set(next)
        runOnUiThread { speedButton.text = SPEED_LABELS[next] }
    }

    private fun startFromCached(resumeAutoSave: Boolean) {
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
        statusText.visibility = View.GONE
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
        nativeSetInput(keyButtons.get() or axisButtons.get() or touchButtons.get())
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
            val frameNs = 16_639_267L // 1 display VSync (~60.0988 Hz)
            var frameCounter = 0
            var halfTick = 0
            while (running.get()) {
                val t0 = System.nanoTime()
                val steps = when {
                    holdBoost.get() -> 3
                    speedIdx.get() == 1 -> { halfTick = 1 - halfTick; 1 + halfTick } // 1.5x (1,2,1,2...)
                    speedIdx.get() == 2 -> 2
                    speedIdx.get() == 3 -> 3
                    else -> 1
                }
                if (romReady.get()) {
                    val n = nativeRunFrame(holder.surface, steps, pcm)
                    if (n > 0) {
                        audioTrack?.write(pcm, 0, n, AudioTrack.WRITE_NON_BLOCKING)
                    }
                    frameCounter += steps
                    if (frameCounter >= 3600) {
                        frameCounter = 0
                        saveAutoState()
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
