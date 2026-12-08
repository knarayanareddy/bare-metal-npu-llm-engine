package com.s23engine.s23

import android.app.Activity
import android.os.Build
import android.os.Bundle
import android.widget.Button
import android.widget.TextView
import android.util.Log
import kotlin.concurrent.thread

/**
 * The first screen shows honest state, never aspirational state:
 *  - device model / SoC / Android build;
 *  - whether libs23_jni.so loaded;
 *  - backend state: LOCAL_REFERENCE, FASTRPC_UNAVAILABLE, or FASTRPC_READY.
 *    FASTRPC_READY appears ONLY after nativeOpen succeeds through the real FastRPC
 *    path. A local/reference run stays labelled as such. An app-UID refusal is a
 *    RESULT to report (see DEVICE_READINESS.md) -- never worked around with root or
 *    SELinux changes.
 *  - buttons: open, close, PING, GEMM parity, GDN parity;
 *  - raw JSON/error output and the session count.
 *
 * Launching with `adb shell am start -n com.s23engine.s23/.MainActivity -e selftest 1`
 * runs open -> PING -> GEMM -> GDN -> close on a background thread and logs each JSON
 * line under the S23App tag (the deploy_app.sh harness captures them as evidence).
 */
class MainActivity : Activity() {

    private enum class BackendState { LOCAL_REFERENCE, FASTRPC_UNAVAILABLE, FASTRPC_READY }

    private var libLoaded = false
    private var sessionHandle = 0L
    private var sessions = 0
    private var state = BackendState.FASTRPC_UNAVAILABLE

    private lateinit var deviceView: TextView
    private lateinit var stateView: TextView
    private lateinit var outputView: TextView

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)
        deviceView = findViewById(R.id.device_info)
        stateView = findViewById(R.id.backend_state)
        outputView = findViewById(R.id.raw_output)

        deviceView.text = getString(
            R.string.device_info_fmt, Build.MODEL, Build.SOC_MODEL, Build.DISPLAY
        )

        libLoaded = try {
            S23Native  // triggers System.loadLibrary in the object init
            true
        } catch (t: Throwable) {
            false
        }
        if (libLoaded) {
            append("lib: loaded; " + S23Native.nativeBackend())
        } else {
            append("lib: FAILED to load libs23_jni.so -- see logcat (UnsatisfiedLinkError)")
        }
        refreshState()

        findViewById<Button>(R.id.btn_open).setOnClickListener { onOpen() }
        findViewById<Button>(R.id.btn_close).setOnClickListener { onClose() }
        findViewById<Button>(R.id.btn_ping).setOnClickListener {
            runProbe("PING") { S23Native.nativePing(20, 0) }
        }
        findViewById<Button>(R.id.btn_gemm).setOnClickListener {
            runProbe("GEMM") { S23Native.nativeGemmParity(12, 128, 3, 0) }
        }
        findViewById<Button>(R.id.btn_gdn).setOnClickListener {
            runProbe("GDN") { S23Native.nativeGdnParity(2, 8, 0) }
        }

        if (intent?.getStringExtra("selftest") == "1") selfTest()
    }

    private fun refreshState() {
        state = when {
            !libLoaded -> BackendState.FASTRPC_UNAVAILABLE
            sessionHandle != 0L && S23Native.nativeBackend().contains("local-reference") ->
                BackendState.LOCAL_REFERENCE
            sessionHandle != 0L -> BackendState.FASTRPC_READY
            else -> BackendState.FASTRPC_UNAVAILABLE
        }
        stateView.text = getString(R.string.state_fmt, state.name, sessions)
    }

    private fun append(line: String) {
        Log.i(TAG, line)
        outputView.append(line + "\n")
    }

    private fun onOpen() {
        if (!libLoaded) { append("open: library not loaded"); return }
        thread {
            val rc = S23Native.nativeOpen(2)
            runOnUiThread {
                if (rc != 0L) {
                    sessionHandle = rc
                    sessions = 2
                    append("open: ok (opaque handle != 0; backend=" + S23Native.nativeBackend() + ")")
                } else {
                    append("open: FAILED (nativeOpen returned 0) -- app-UID FastRPC/unsigned-PD " +
                           "refused? Record this; do NOT root/remount (DEVICE_READINESS.md)")
                }
                refreshState()
            }
        }
    }

    private fun onClose() {
        if (!libLoaded) { append("close: library not loaded"); return }
        thread {
            if (sessionHandle != 0L) S23Native.nativeClose()
            sessionHandle = 0L
            sessions = 0
            runOnUiThread {
                append("close: done")
                refreshState()
            }
        }
    }

    private fun runProbe(name: String, block: () -> String) {
        if (!libLoaded) { append("$name: library not loaded"); return }
        if (sessionHandle == 0L) { append("$name: no open session (tap OPEN first)"); return }
        thread {
            val line = try { block() } catch (t: Throwable) { "$name: EXCEPTION $t" }
            runOnUiThread { append(line) }
        }
    }

    private fun selfTest() = thread {
        append("selftest: start")
        val rc = S23Native.nativeOpen(2)
        if (rc == 0L) {
            append("selftest: open FAILED -- app-UID FastRPC unavailable (RESULT; no root workarounds)")
            runOnUiThread { refreshState() }
            return@thread
        }
        sessionHandle = rc
        sessions = 2
        runOnUiThread { refreshState() }
        append("selftest: open ok; " + S23Native.nativeBackend())
        append(S23Native.nativePing(20, 0))
        append(S23Native.nativeGemmParity(12, 128, 3, 0))
        append(S23Native.nativeGdnParity(2, 8, 0))
        S23Native.nativeClose()
        sessionHandle = 0L
        sessions = 0
        runOnUiThread { refreshState() }
        append("selftest: done")
    }

    companion object {
        private const val TAG = "S23App"
    }
}
