package com.s23engine.s23

/**
 * JNI bridge to libs23_jni.so. The first four methods match the JNIEXPORT symbols in
 * app/src/main/cpp/s23_jni.cpp exactly (verified mechanically by
 * android/tests/jni_contract_test.sh -- if a name or signature drifts, that test fails).
 *
 * The Long returned by [nativeOpen] is an OPAQUE handle. It is never dereferenced or
 * interpreted in Kotlin; 0 means "open failed". No UncheckedIOException-style
 * fallbacks exist: a failed open is reported as FASTRPC_UNAVAILABLE, never as success.
 */
object S23Native {
    init {
        System.loadLibrary("s23_jni")
    }

    /** Opaque session context pointer; 0 = failure. Treat as opaque -- never dereference. */
    external fun nativeOpen(sessions: Int): Long

    external fun nativeClose()

    external fun nativeGemm(
        weights: ByteArray,
        scales: ShortArray,
        x: FloatArray,
        out: FloatArray,
        rows: Int,
        K: Int,
        m: Int,
        sessionId: Int
    ): Int

    external fun nativeGdnStep(
        state: FloatArray,
        q: FloatArray,
        k: FloatArray,
        v: FloatArray,
        b: FloatArray,
        a: FloatArray,
        dtBias: FloatArray,
        alog: FloatArray,
        out: FloatArray,
        nh: Int,
        dk: Int,
        sessionId: Int
    ): Int

    // --- UI helpers: identical probe ops to the CLI (JSON in / JSON out) ---------
    /** {"backend":...,"buffer_kind":...} -- compile-time backend honesty. */
    external fun nativeBackend(): String

    /** PING probe (same code as s23_spike --ping). Returns a JSON line. */
    external fun nativePing(iters: Int, sessionId: Int): String

    /** GEMM fixture parity (same code as s23_spike --gemm). Returns a JSON line. */
    external fun nativeGemmParity(rows: Int, K: Int, m: Int, sessionId: Int): String

    /** GDN fixture parity (same code as s23_spike --gdn). Returns a JSON line. */
    external fun nativeGdnParity(nh: Int, dk: Int, sessionId: Int): String
}
