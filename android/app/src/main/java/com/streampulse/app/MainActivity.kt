package com.streampulse.app

import android.app.NativeActivity
import android.content.Intent
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.provider.OpenableColumns
import android.view.View
import android.view.WindowInsets
import android.view.inputmethod.InputMethodManager
import java.io.File
import java.io.FileOutputStream

class MainActivity : NativeActivity() {
    companion object {
        private const val REQ_PICK_AUDIO = 1001
        init {
            System.loadLibrary("streampulse")
        }
    }

    private external fun nativeOnFilePicked(path: String, displayName: String)
    private external fun nativeOnInsetsChanged(topPx: Int, bottomPx: Int)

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
            val view = window.decorView
            if (visible) {
                imm.showSoftInput(view, InputMethodManager.SHOW_FORCED)
            } else {
                imm.hideSoftInputFromWindow(view.windowToken, 0)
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
