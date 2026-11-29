package com.streampulse.app

import android.app.NativeActivity
import android.content.Context
import android.content.Intent
import android.media.AudioAttributes
import android.media.MediaPlayer
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.OpenableColumns
import android.text.Editable
import android.text.InputType
import android.text.TextWatcher
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup
import android.view.WindowInsets
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import android.widget.EditText
import java.io.File
import java.io.FileOutputStream
import java.net.HttpURLConnection
import java.net.URL

class MainActivity : NativeActivity() {
    companion object {
        private const val REQ_PICK_AUDIO = 1001
        init {
            System.loadLibrary("streampulse")
        }
    }

    private external fun nativeOnFilePicked(path: String, displayName: String)
    private external fun nativeOnInsetsChanged(topPx: Int, bottomPx: Int)
    private external fun nativeOnTextInput(text: String)
    private external fun nativeOnSpecialKey(keyCode: Int)

    private var imeEditText: EditText? = null
    private var ignoreImeText = false

    private var androidPlayer: MediaPlayer? = null
    @Volatile private var androidPlayerEnded = false
    @Volatile private var androidPlayerPrepared = false
    private val playerLock = Any()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val decor = window.decorView
        decor.setOnApplyWindowInsetsListener { _: View, insets: WindowInsets ->
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                val sys = insets.getInsets(WindowInsets.Type.systemBars() or WindowInsets.Type.displayCutout())
                nativeOnInsetsChanged(sys.top, sys.bottom)
            } else {
                @Suppress("DEPRECATION")
                nativeOnInsetsChanged(insets.systemWindowInsetTop, insets.systemWindowInsetBottom)
            }
            insets
        }

        // Hidden 1x1 EditText to capture Gboard/IME commitText & Backspace/Enter reliably
        val et = EditText(this).apply {
            isSingleLine = true
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
            imeOptions = EditorInfo.IME_ACTION_DONE or EditorInfo.IME_FLAG_NO_EXTRACT_UI
            alpha = 0f
            setBackgroundColor(0)
            isFocusable = true
            isFocusableInTouchMode = true
            setText(" ")
            setSelection(1)

            addTextChangedListener(object : TextWatcher {
                override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) {}
                override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) {
                    if (ignoreImeText || s == null) return
                    val str = s.toString()
                    if (str.isEmpty()) {
                        nativeOnSpecialKey(KeyEvent.KEYCODE_DEL)
                    } else if (str.length > 1) {
                        val added = str.substring(1)
                        if (added.isNotEmpty()) nativeOnTextInput(added)
                    }
                }
                override fun afterTextChanged(s: Editable?) {
                    if (ignoreImeText) return
                    ignoreImeText = true
                    setText(" ")
                    setSelection(1)
                    ignoreImeText = false
                }
            })

            setOnKeyListener { _, keyCode, event ->
                if (event.action == KeyEvent.ACTION_DOWN) {
                    if (keyCode == KeyEvent.KEYCODE_DEL || keyCode == KeyEvent.KEYCODE_ENTER) {
                        nativeOnSpecialKey(keyCode)
                        return@setOnKeyListener true
                    }
                }
                false
            }

            setOnEditorActionListener { _, actionId, _ ->
                if (actionId == EditorInfo.IME_ACTION_DONE || actionId == EditorInfo.IME_ACTION_SEARCH) {
                    nativeOnSpecialKey(KeyEvent.KEYCODE_ENTER)
                    true
                } else false
            }
        }
        addContentView(et, ViewGroup.LayoutParams(1, 1))
        imeEditText = et
    }

    override fun onDestroy() {
        androidMediaStop()
        super.onDestroy()
    }

    fun pickAudioFile() {
        runOnUiThread {
            val intent = Intent(Intent.ACTION_OPEN_DOCUMENT).apply {
                addCategory(Intent.CATEGORY_OPENABLE)
                type = "audio/*"
                putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true)
            }
            startActivityForResult(intent, REQ_PICK_AUDIO)
        }
    }

    fun setSoftKeyboardVisible(visible: Boolean) {
        runOnUiThread {
            val imm = getSystemService(INPUT_METHOD_SERVICE) as? InputMethodManager ?: return@runOnUiThread
            val et = imeEditText ?: window.decorView
            if (visible) {
                et.requestFocus()
                imm.showSoftInput(et, InputMethodManager.SHOW_IMPLICIT)
            } else {
                imm.hideSoftInputFromWindow(et.windowToken, 0)
            }
        }
    }

    fun isNetworkAvailable(): Boolean {
        return try {
            val cm = getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager ?: return true
            val net = cm.activeNetwork ?: return false
            val caps = cm.getNetworkCapabilities(net) ?: return false
            caps.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
        } catch (_: Exception) {
            true
        }
    }

    fun httpRequest(method: String, urlStr: String, body: String?, headers: Array<String>?): String {
        return try {
            val conn = (URL(urlStr).openConnection() as HttpURLConnection).apply {
                requestMethod = method
                connectTimeout = 12000
                readTimeout = 15000
                instanceFollowRedirects = true
                setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android 14) AppleWebKit/537.36 Chrome/124.0 Mobile Safari/537.36")
                if (headers != null) {
                    var i = 0
                    while (i + 1 < headers.size) {
                        setRequestProperty(headers[i], headers[i + 1])
                        i += 2
                    }
                }
                if (body != null && method == "POST") {
                    doOutput = true
                    outputStream.use { it.write(body.toByteArray(Charsets.UTF_8)) }
                }
            }
            val code = conn.responseCode
            val stream = if (code in 200..399) conn.inputStream else (conn.errorStream ?: conn.inputStream)
            val text = stream?.bufferedReader(Charsets.UTF_8)?.use { it.readText() } ?: ""
            conn.disconnect()
            "$code\n$text"
        } catch (e: Exception) {
            e.message ?: "HTTP error"
        }
    }

    fun downloadFile(urlStr: String, destPath: String, headers: Array<String>?): Boolean {
        return try {
            val dest = File(destPath)
            dest.parentFile?.mkdirs()
            val conn = (URL(urlStr).openConnection() as HttpURLConnection).apply {
                connectTimeout = 12000
                readTimeout = 30000
                instanceFollowRedirects = true
                setRequestProperty("User-Agent", "Mozilla/5.0 (Linux; Android 14) AppleWebKit/537.36 Chrome/124.0 Mobile Safari/537.36")
                if (headers != null) {
                    var i = 0
                    while (i + 1 < headers.size) {
                        setRequestProperty(headers[i], headers[i + 1])
                        i += 2
                    }
                }
            }
            if (conn.responseCode !in 200..299) {
                conn.disconnect()
                return false
            }
            conn.inputStream.use { input ->
                FileOutputStream(dest).use { output ->
                    input.copyTo(output)
                }
            }
            conn.disconnect()
            dest.exists() && dest.length() > 0
        } catch (_: Exception) {
            false
        }
    }

    fun androidMediaOpen(uriOrPath: String): Boolean {
        synchronized(playerLock) {
            try {
                androidPlayer?.release()
                androidPlayer = null
                androidPlayerEnded = false
                androidPlayerPrepared = false

                val mp = MediaPlayer().apply {
                    setAudioAttributes(
                        AudioAttributes.Builder()
                            .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                            .setUsage(AudioAttributes.USAGE_MEDIA)
                            .build()
                    )
                    if (uriOrPath.startsWith("http://") || uriOrPath.startsWith("https://")) {
                        val hdrs = hashMapOf(
                            "User-Agent" to "com.google.android.youtube/19.29.37 (Linux; U; Android 14) gzip"
                        )
                        setDataSource(this@MainActivity, Uri.parse(uriOrPath), hdrs)
                    } else {
                        setDataSource(uriOrPath)
                    }
                    setOnCompletionListener {
                        androidPlayerEnded = true
                    }
                    setOnErrorListener { _, what, extra ->
                        android.util.Log.e("StreamPulse", "android.media.MediaPlayer error: what=$what extra=$extra")
                        true
                    }
                    prepare()
                }
                androidPlayerPrepared = true
                mp.start()
                androidPlayer = mp
                return true
            } catch (_: Exception) {
                androidPlayer?.release()
                androidPlayer = null
                androidPlayerPrepared = false
                return false
            }
        }
    }

    fun androidMediaPlay() {
        synchronized(playerLock) {
            try {
                if (androidPlayerPrepared) androidPlayer?.start()
            } catch (_: Exception) {}
        }
    }

    fun androidMediaPause() {
        synchronized(playerLock) {
            try {
                if (androidPlayerPrepared && androidPlayer?.isPlaying == true) androidPlayer?.pause()
            } catch (_: Exception) {}
        }
    }

    fun androidMediaStop() {
        synchronized(playerLock) {
            try {
                androidPlayer?.stop()
            } catch (_: Exception) {}
            try {
                androidPlayer?.release()
            } catch (_: Exception) {}
            androidPlayer = null
            androidPlayerPrepared = false
            androidPlayerEnded = false
        }
    }

    fun androidMediaSeek(seconds: Double) {
        synchronized(playerLock) {
            try {
                if (androidPlayerPrepared) {
                    androidPlayer?.seekTo((seconds * 1000.0).toInt().coerceAtLeast(0))
                }
            } catch (_: Exception) {}
        }
    }

    fun androidMediaSetVolume(volume: Float) {
        synchronized(playerLock) {
            try {
                val v = volume.coerceIn(0f, 1f)
                androidPlayer?.setVolume(v, v)
            } catch (_: Exception) {}
        }
    }

    fun androidMediaIsPlaying(): Boolean {
        synchronized(playerLock) {
            return try {
                androidPlayerPrepared && (androidPlayer?.isPlaying == true)
            } catch (_: Exception) {
                false
            }
        }
    }

    fun androidMediaConsumeEnded(): Boolean {
        val ended = androidPlayerEnded
        androidPlayerEnded = false
        return ended
    }

    fun androidMediaPositionSeconds(): Double {
        synchronized(playerLock) {
            return try {
                if (androidPlayerPrepared) (androidPlayer?.currentPosition ?: 0) / 1000.0 else 0.0
            } catch (_: Exception) {
                0.0
            }
        }
    }

    fun androidMediaDurationSeconds(): Double {
        synchronized(playerLock) {
            return try {
                if (androidPlayerPrepared) ((androidPlayer?.duration ?: 0).coerceAtLeast(0)) / 1000.0 else 0.0
            } catch (_: Exception) {
                0.0
            }
        }
    }

    override fun onActivityResult(requestCode: Int, resultCode: Int, data: Intent?) {
        super.onActivityResult(requestCode, resultCode, data)
        if (requestCode != REQ_PICK_AUDIO || resultCode != RESULT_OK || data == null) return

        val clip = data.clipData
        if (clip != null) {
            for (i in 0 until clip.itemCount) {
                importUriToInternal(clip.getItemAt(i).uri)
            }
        } else {
            data.data?.let { importUriToInternal(it) }
        }
    }

    private fun importUriToInternal(uri: Uri) {
        val displayName = queryDisplayName(uri) ?: "audio_${System.currentTimeMillis()}.mp3"
        val importsDir = File(filesDir, "imports").apply { mkdirs() }
        val safeName = displayName.replace(Regex("[^a-zA-Z0-9._-]"), "_")
        val destFile = File(importsDir, safeName)

        try {
            contentResolver.openInputStream(uri)?.use { input ->
                FileOutputStream(destFile).use { output ->
                    input.copyTo(output)
                }
            }
            val title = displayName.substringBeforeLast('.')
            nativeOnFilePicked(destFile.absolutePath, title)
        } catch (_: Exception) {
        }
    }

    private fun queryDisplayName(uri: Uri): String? {
        contentResolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)?.use { cursor ->
            if (cursor.moveToFirst()) {
                val idx = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME)
                if (idx >= 0) return cursor.getString(idx)
            }
        }
        return uri.lastPathSegment
    }
}
