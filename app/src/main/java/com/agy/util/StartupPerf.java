package com.agy.util;

import android.os.SystemClock;
import android.util.Log;

/** Lightweight startup phase logger using monotonic {@link SystemClock#elapsedRealtime()}. */
public final class StartupPerf {

    private static final String TAG = "StartupPerf";
    private static volatile long originMs;

    private StartupPerf() {
    }

    public static void reset(String phase) {
        long now = SystemClock.elapsedRealtime();
        originMs = now;
        Log.i(TAG, phase + " (+0ms)");
    }

    public static void mark(String phase) {
        long now = SystemClock.elapsedRealtime();
        long start = originMs;
        if (start == 0L) {
            originMs = now;
            start = now;
        }
        Log.i(TAG, phase + " (+" + (now - start) + "ms)");
    }
}
