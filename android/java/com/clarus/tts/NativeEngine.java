package com.clarus.tts;

/** JNI bridge to the Clarus engine (libclarus.so) and the clarus.h constants. */
final class NativeEngine {
    static {
        System.loadLibrary("clarus");
    }

    private NativeEngine() {}

    /** Every voice of the build: "tag\tid\tname\tgender\tage". */
    static native String[] nativeVoices();

    static native long nativeCreate();

    static native void nativeDestroy(long h);

    static native boolean nativeSetVoice(long h, String tag, String id);

    static native boolean nativeSetParam(long h, int param, int value);

    /** Starts streaming synthesis of text on a worker thread (16-bit mono PCM).
     *  Returns 0 on success, -1 on failure. */
    static native int nativeStart(long h, String text, int sampleRate, int wideband);

    /** Pulls up to maxBytes of PCM, waiting up to timeoutMs for audio.
     *  Returns >0 bytes copied, 0 finished, -1 timeout (no audio yet), -2 synthesis failed. */
    static native int nativeRead(long h, byte[] dst, int maxBytes, int timeoutMs);

    static native void nativeCancel(long h);

    static native String nativePhonemize(long h, String text);

    /** The Clarus engine's version, e.g. "1.0.0". */
    static native String nativeVersion();

    /** Builds the resampler tables for a sample rate ahead of time (speaks silence). */
    static native void nativeWarm(long h, int sampleRate, int wideband);

    /** Attaches a user dictionary for a language ("word<TAB>value" lines); "" drops it. */
    static native boolean nativeSetDictionary(long h, String tag, String entries);

    // clarus_param (include/clarus.h)
    static final int PARAM_GENDER = 0;
    static final int PARAM_HEAD_SIZE = 1;
    static final int PARAM_PITCH = 2;
    static final int PARAM_PITCH_RANGE = 3;
    static final int PARAM_ROUGHNESS = 4;
    static final int PARAM_BREATHINESS = 5;
    static final int PARAM_RATE = 6;
    static final int PARAM_VOLUME = 7;
    static final int PARAM_TEXT_MODE = 16;
    static final int PARAM_READ_YEARS = 17;
    static final int PARAM_ABBREVIATIONS = 18;
    static final int PARAM_BUILTIN_DICTIONARY = 19;
    static final int PARAM_CLARITY = 20;
    static final int PARAM_PAUSE_SCALE = 22;
    static final int PARAM_SAMPLE_RATE = 32;
    static final int PARAM_SAMPLE_FORMAT = 33;
    static final int PARAM_WIDEBAND = 34;
}
