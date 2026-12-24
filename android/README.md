# Clarus on Android

Clarus as an **Android text-to-speech engine**: an app whose `TextToSpeechService`
synthesizes with the same Clarus C library as every other platform (no float, no
libm, offline, 15 languages x 8 voices = 120 voices). Once selected as the
preferred engine (Settings > Accessibility > Text-to-speech output > Preferred
engine) TalkBack and any app using `android.speech.TextToSpeech` speak with
Clarus.

## Layout

```
AndroidManifest.xml      the TTS service (android.intent.action.TTS_SERVICE), SpeakActivity, SettingsActivity
res/                     icon, strings, res/xml/tts_engine.xml (reminds Android of the settings screen)
java/com/clarus/tts/
  ClarusService.java     TextToSpeechService: voices, languages, onSynthesizeText (PCM chunks), onStop
  NativeEngine.java      the JNI declarations and the clarus.h constants
  Voices.java            the 120 voices and ISO-639/3166 matching (eng/USA -> en-US)
  Settings.java          SharedPreferences and the rate percent -> Clarus rate curve (same as Apple)
  DevLog.java            shared developer log (device-protected storage, 512 KB cap)
  LogActivity.java       view, copy, share and clear the developer log
  SettingsActivity.java  settings screen, per-voice profiles, Speak/Stop test, Developer logging toggle
  DictionaryActivity.java  user dictionary editor (per language)
  DictionaryStore.java   dictionary file in device-protected storage
  VoiceDataActivity.java answers CHECK_TTS_DATA / GET_SAMPLE_TEXT / INSTALL_TTS_DATA
  SpeakActivity.java     speaks a "text" extra, for checking from adb
native/clarus_jni.c      JNI bridge: engine per request, worker-thread streaming into a bounded ring buffer, pull, cancel
build.py                 builds the APK without Gradle (NDK clang + aapt2 + javac + d8 + apksigner)
clarus.keystore          the self-signed release key (password "android"), so updates keep the same signature
```

## Building

Needs:

- Android SDK command line tools with `platform-tools`, `platforms;android-35`,
  `build-tools;35.0.1` and an NDK (`ndk;27.2.12479018`) — installed here at
  `~/Library/Android/sdk`;
- a JDK 17 or later (here `/opt/homebrew/opt/openjdk`, JDK 27);
- Zig 0.17.1 for `zig build kernel-src` (it lays out the engine's C sources and
  generated language data in `zig-out/kernel-src`).

```sh
python3 android/build.py                      # arm64-v8a, armeabi-v7a, x86_64 -> dist/clarus-android.apk
python3 android/build.py --abis "armeabi-v7a" # one ABI, smaller
```

`build.py` compiles 157 engine sources per ABI with the NDK's clang (the same
sources as the hosted library; `src/base/thread.c`, `src/base/low32.c` and
`src/text/dict_file.c` replace the kernel's port files), links them with
`clarus_jni.c` into `libclarus.so`, then runs `aapt2`, `javac`, `d8`, `zip`,
`zipalign` and `apksigner`. No Gradle, no network. Zig is not needed at
runtime: the language data is compiled into `libclarus.so` (~11.7 MB per ABI).

## Installing and testing

```sh
adb install -r dist/clarus-android.apk
adb shell settings put secure tts_default_synth com.clarus.tts   # make it the default engine
adb shell am start -n com.clarus.tts/.SpeakActivity --es text "Hello from Clarus" --ef rate 1.0
adb logcat -s ClarusJNI ClarusService
```

`SpeakActivity` extras: `text`, `lang` (BCP 47), `rate` (1.0 = normal Android
speed), `delay` ms, `digits` (wrap the text in a TtsSpan.TYPE_DIGITS span, to
try the TtsSpan handling). Its log lines show the voice, the Android rate
percent, the synthesized sample count and peak, e.g.:

```
request voice=ja-JP:adult-male-1 lang=jpn-JPN rate%=100 pitch=100 chars=19
ClarusJNI: synthesize status=0 samples=75338 hz=22050 peak=18880
ClarusService: synthesized voice=ja-JP:adult-male-1 chars=19 samples=75338 hz=22050 rate%=100 completed=true
```

Those sample counts and peaks are bit-identical to the desktop `clarus` CLI for
the same voice and rate (checked for English at 100% and 430%, and Japanese).

## Developer logging

Settings has a **Developer** section with **Developer logging** (off by default,
because the log contains spoken text). When it is on, the TTS service records
every `onSynthesizeText` request: voice, language, Android rate/pitch, text,
all shared settings, clarity/pause/rate mapping, bytes handed to the framework,
first-chunk and total times, and whether it completed or was stopped. The app
records settings changes and Speak tests. **Developer log...** opens the viewer
with Refresh, Copy, Share and Clear; the file is `clarus-developer.log` in
device-protected app storage and has no size limit while logging is on.

## Behaviour

- **Voices.** 15 languages x 8 built-in voices, each an `android.speech.tts.Voice`
  named `tag:voice-id` (e.g. `en-US:adult-female-1`), locale from the tag.
  Language requests arrive as ISO 639-2/3166-1 alpha-3 (eng/USA) and are mapped
  (`Voices.java`), falling back by primary language, then en-US.
- **Rate.** Android's speech-rate percent (100 = normal) goes through the same
  curve as the Apple side (`Settings.clarusRate`): slider fraction -> speed
  factor 3^(r/10) -> Clarus's own words-a-minute curve. 430% on the test device
  (TalkBack's setting) maps to Clarus rate 247; 100% to 50 (~176 wpm).
- **Pitch.** Android's pitch (Hz, 100 = normal) is applied relative to the
  voice's own pitch parameter; the settings screen can override it.
- **One engine per service, warmed.** `ClarusService` keeps one Clarus engine for
  its whole life (created in `onCreate`) instead of one per utterance, and at bind
  it warms the configured sample rate (`nativeWarm`: speaks a silent space with
  no handler). Clarus builds its resampler weight tables when a rate is first
  used: 2 phases at 22050, 4 at 44100, but 640 at 16000/48000 and 1280 at 32000
  — ~0.4–0.7 s on slow hardware, which with a per-request engine was paid on
  every utterance ("delay at 16k, fine at 22k"). With the persistent engine and
  the bind-time warm-up the first chunk arrives in ~20–30 ms at every rate.
- **Streaming output.** `nativeStart()` runs Clarus on a worker thread into a
  bounded ring buffer (at most 10 s of audio ahead of the reader); the Java
  service pulls PCM with `nativeRead(..., timeoutMs)` and hands it to
  `SynthesisCallback.audioAvailable()` in chunks no larger than
  `getMaxBufferSize()`. The first audio reaches the system in ~60–200 ms on the
  test box even for long texts; the buffer never holds more than the cap;
  `callback.done()` when the producer finished and everything was handed over,
  `callback.error()` when stopped mid-utterance. 16-bit mono PCM at the
  sample-rate setting (8000...48000 Hz, 22050 default), wideband on.
- **Stop.** `onStop()` sets a flag and calls `clarus_engine_cancel()` on the
  engine in use; the producer's handler sees the cancel within its next chunk,
  the worker stops, and the reader loop ends.
- **Settings screen.** Rate scale (50-250% of Android's rate), clarity (0/1/2),
  pause length (50-250% of Clarus's own comma, phrase and sentence pauses),
  pitch, inflection, volume, head size, roughness, breathiness (each "the
  voice's own" or 0-100), expand abbreviations, read years, built-in
  dictionary, sample rate, wideband. Stored in SharedPreferences `clarus` in
  device-protected storage; changes apply to the next request. Also a
  Speak/Stop test and a button that opens Android's text-to-speech settings.
- **Per-voice profiles.** The Voice section has a profile picker: "All voices"
  edits the shared settings, a specific voice edits overrides stored as
  `v:<voiceName>:<key>` which win over the shared value for that voice only;
  "Use the shared settings for this voice again" removes them.
- **User dictionary.** The Reading section opens the dictionary editor: per
  language, word -> other words or a pronunciation in Clarus's notation
  (`[.1klE.0r@s]). Stored as `language<TAB>word<TAB>value` lines in the
  device-protected files directory, attached to each request through
  `clarus_dict_new` / `clarus_dict_set` / `clarus_engine_use_dict`. Listen
  speaks the word through the engine with the dictionary applied.
- **TtsSpans.** Text that arrives as a `Spanned` (`SynthesisRequest.getCharSequenceText()`)
  has its `TtsSpan`s resolved before synthesis: `ARG_TEXT`/`ARG_VERBATIM` are
  used as given, digits/telephone/electronic/password spans become
  space-separated characters (Clarus says "1 2 3 4 5"), cardinal spans their
  number, decimals "i.f", fractions "n/d"; everything else keeps its text.
- **Direct boot.** The service and settings are `directBootAware`; settings
  and dictionary live in device-protected storage, so the engine can speak
  before the first unlock after a reboot.
- **TTS-data intents.** `VoiceDataActivity` (no-display) answers
  `CHECK_TTS_DATA` (reporting all 15 languages as available, nothing to
  download), `GET_SAMPLE_TEXT` and `INSTALL_TTS_DATA`.
- **SSML.** Text beginning with `<speak` is passed to Clarus as SSML (standard
  Clarus SSML: `<break>`, `<prosody>`, `<mark>`, `<emphasis>` ...). Android
  clients normally send plain text, so plain text is the common path.

## Verified on the Android 12 box

- Streaming: a 383-character utterance delivers its first chunk in ~61 ms
  (producer renders in the background); a 59-character one in ~184–199 ms;
  short TalkBack announcements in ~50–100 ms. Log lines show
  `firstChunkMs=... totalMs=...`.
- English 100%, English 430% (TalkBack's rate), and Japanese 100% all give
  sample counts and peaks identical to the desktop `clarus` for the same voice
  and rate.
- User dictionary: adding "GNU -> guh new" in the editor makes `GNU` render
  exactly as "guh new" does (13650 samples / peak 22706).
- TtsSpan: "12345" as TYPE_DIGITS renders exactly as "1 2 3 4 5"
  (37696 / 22469), not as "12345" (59784 / 19896).
- Per-voice profile picker switches to "Just en-US: Adult Female 1" and
  rebuilds the parameter rows; the shared/all-voices default is restored when
  reopened.
- `CHECK_TTS_DATA` finishes cleanly.

## Not done yet

- A release/update pipeline (no self-updater; nothing is downloaded at run
  time by design).
- More TtsSpan types (date, time, money, measure) fall back to their text.
