# Clarus on macOS and iOS

Clarus as a **system voice**: the built-in voices of the engine show up in
VoiceOver, Spoken Content (Speak Screen, Speak Selection), `say`, and any app
that uses `AVSpeechSynthesizer`, on both macOS and iOS. Everything runs on the
device, works offline, and is built from the engine at the top of this
repository (no data files at run time).

The integration is Apple's `AVSpeechSynthesisProviderAudioUnit` app extension.
The shape follows [tgeczy/TGSpeechBox](https://github.com/tgeczy/TGSpeechBox),
[Quinton1110/DECTalkApple](https://github.com/Quinton1110/DECTalkApple),
[Quinton1110/Sapple](https://github.com/Quinton1110/Sapple) and
[Quinton1110/ReLoq-Apple](https://github.com/Quinton1110/ReLoq-Apple); the
render-block rules, rate memory and fallback lessons are from those.

## Layout

```
Sources/ClarusKit/        Swift wrapper over the Clarus C API (app and extension)
  ClarusSynthesizer.swift   engine, voices, render, phonemize, dictionaries...
  SSMLRewrite.swift         VoiceOver SSML -> Clarus SSML, word ranges
  SpeechRate.swift          VoiceOver rate percentage -> Clarus rate
  RateMemory.swift          the rate a request without one inherits
  WordMarkers.swift         Clarus mark events -> AVSpeechSynthesisMarker
  ClarusSettings.swift      shared settings (App Group JSON file)
  ClarusDictionary.swift    shared user dictionary (App Group JSON file)
  ClarusLog.swift           developer log shared by the app and the extension
  ClarusBridging.h          include/clarus.h for Swift
Sources/Voice/            the speech synthesis extension (AVSpeechSynthesisProviderAudioUnit)
  ClarusAudioUnit.swift     voices, synthesizeSpeechRequest, render block
  RenderStream.swift        bounded streaming buffer between synthesis and the render block
  AudioUnitFactory.swift    NSExtensionPrincipalClass
  Info-macOS.plist, Info-iOS.plist   AudioComponent ausp/clrs, principal class
Sources/App/              the host app (SwiftUI): voice preview, settings, dictionary editor
  DeveloperLogView.swift    Developer logging toggle, log viewer, Copy/Share/Clear
  Info-macOS.plist, Info-iOS.plist   one plist per platform (app keys differ)
  Assets.xcassets/AppIcon.appiconset  the app icon (macOS and iOS sizes)
Entitlements/             App Groups for the Xcode project (macOS + iOS)
Tests/main.swift          tests of ClarusKit (SSML, rate, marks, dictionary, stores)
scripts/build-mac.sh      builds Clarus.app without Xcode (Zig + swiftc + codesign + icon)
scripts/build-xcframework.sh  builds build/Clarus.xcframework (macOS + iOS device + simulator)
scripts/test-mac.sh       runs Tests/main.swift
scripts/build-xcode.sh    checks the Xcode project builds macOS/iOS (needs Xcode)
scripts/install-iphone.sh builds for the iPhone with your Team ID and installs it
scripts/pull-phone-log.sh  pulls the extension's USB log from a connected iPhone
project.yml               XcodeGen project for macOS and iOS
```

## macOS: build and install without Xcode

Needs Zig 0.17.1 (on this Mac: `~/.local/bin/zig` -> `~/.local/share/zig-0.17.1/zig`;
Homebrew's `zig` is 0.16.0 and does not work — set `ZIG=` to another 0.17.1
binary if `zig` on PATH is not it) and the command line tools. No Xcode.

```sh
apple/scripts/build-mac.sh
apple/scripts/build-mac.sh --install   # copies to /Applications and opens once

# signed with your own Apple Development certificate (what is installed here now):
IDENTITY="Apple Development: you@example.com (XXXXXXXXXX)" apple/scripts/build-mac.sh --install
```

The script builds the Clarus static library with Zig (ReleaseFast, all 15
languages, macOS 13.0+), compiles the extension and the app with `swiftc`,
assembles `Clarus.app`, signs it (ad hoc by default; set
`IDENTITY="Apple Development: ..."` to sign with your certificate) and embeds
`ClarusVoice.appex`. With `--install` and no `IDENTITY` set, it signs the copy
it installs with the Apple Development identity of `TEAM` in the keychain if
there is one: macOS only lets a team-signed app write the App Group container,
so an ad-hoc build's settings (and dictionary) cannot be saved. The shareable
zip stays ad hoc signed.

Open the app once (it must live in `/Applications`: macOS only picks speech
providers up from an installed app) so the system registers the extension. The
voices then appear:

- VoiceOver: **VoiceOver Utility → Speech → Voice** (`VO+Shift+V` opens the voice menu)
- Spoken Content: **System Settings → Accessibility → Spoken Content → System voice**

120 voices: 15 languages × 8 built-in voices each (`Clarus Adult Female 1`,
`Clarus Adult Male 1`, `Clarus Child 1`, …).

`say` needs the full voice identifier, because the 15 languages share the
display names (a bare name falls back to the default system voice):

```sh
say -v "com.clarus.app.voice.com.clarus.voice.en-us.adult-female-1" "Hello from Clarus."
say -v "com.clarus.app.voice.com.clarus.voice.ja-jp.adult-female-1" "こんにちは"
```

## Developer logging

On the **Speak** tab, the **Developer** section has a **Developer logging** toggle
(off by default, because the log contains the text Clarus speaks). When it is on:

- the speech extension logs every request: the raw VoiceOver SSML, the rewritten
  SSML, selected voice, shared settings, rate/pause decisions, engine status,
  markers, timing, and an audio summary with leading/trailing silence and the
  largest internal silence gaps (where pauses really are in the rendered PCM);
- the app logs launch/session info, settings changes, dictionary edits and
  preview speech.

Use **View Log...** to read it, **Copy** to put it on the clipboard, **Share Log**
to send it, or **Clear Log** to empty it. The app's log lives in the shared App Group
container (`clarus-developer.log`), or the app's caches folder when there is no App
Group; the path is shown under the buttons. On a sideloaded free-Apple-ID iPhone iOS
may deny the extension writing the App Group file; the extension then writes to its
own `Library/Caches/clarus-developer.log` and relays each block in 2 KB chunks through
the shared keychain (`group.com.clarus.app.<team>`). The app pulls those chunks into
its own log when it opens or the Developer screen refreshes, so logs work offline
without the cable. With the phone plugged in and unlocked,
`apple/scripts/pull-phone-log.sh [OUTPUT_FILE]` also pulls the extension log and status
over USB with `afcclient` (`brew install libimobiledevice ideviceinstaller`). There is
no size limit while logging is on: turn the toggle off to stop writing, or Clear Log
to empty it.

## Tests

```sh
apple/scripts/test-mac.sh
```

Builds the macOS library and runs `Tests/main.swift`: the rate mapping, the
SSML rewrite against real VoiceOver documents (entities inside words included),
rendering, word marks, the dictionary, the shared stores, the rate memory and
the voice list, settings defaults and the shared developer log (86 checks).

## How it works

- **Voices.** `speechVoices` maps every Clarus language and built-in voice to
  an `AVSpeechSynthesisProviderVoice`: identifier
  `com.clarus.voice.<lang>.<voice-id>`, primary language the BCP 47 tag,
  gender and age from the voice.
- **Rendering and latency.** `synthesizeSpeechRequest` starts a worker on a
  serial queue. Clarus runs at about 200× real time (1–3 ms for a VoiceOver
  phrase), so the worker renders the whole request, trims the trailing
  sentence silence (a period ends in ~380 ms of exact zeros; VoiceOver waits
  for the audio before starting its hint delay and the next item, so a short
  tail is kept — 300 ms at pause length 100%, as TGSpeechBox and ssi263-speech
  do, scaled with the setting — and the rest dropped), and hands the finished buffer to
  `RenderStream` at once for the real-time `internalRenderBlock` to drain.
  `RenderStream` is bounded at 10 s of audio and generation-numbered: a new
  request or `cancelSpeechRequest` bumps the generation and stops the engine
  (`clarus_engine_cancel`). The render block always reports a full buffer (the
  host plays a short one as if it were full, zeros and all) and sets
  `offlineUnitRenderAction_Complete` when the utterance is drained. Returning
  a partly filled buffer mid-speech inserted zeros into the audio and was
  heard as crackle, so it never does. Clarus makes 22050 Hz, Float32, wideband
  samples itself; nothing is resampled here.
- **SSML.** VoiceOver sends utterances like
  `<speak><prosody pitch="+0.0%" rate="400.0%" volume="+0.0dB"><lang xml:lang="en">…`.
  `SSMLRewrite` makes it into what Clarus speaks:
  - `rate="112.0%"` becomes `rate="196"` — Clarus's own SSML reads a plain
    number as words a minute, so the rate stays an inline, element-scoped
    change (nested prosody works);
  - `volume="+0.0dB"`, `duration` and `contour` are dropped: Clarus refuses a
    document with them (silence with status success, not an error), and a
    nonzero dB is turned into a linear volume ratio for the engine;
  - a `<prosody>` left with no attributes is unwrapped (Clarus refuses an
    attribute-less `<prosody>`);
  - VoiceOver's `<s>...</s>` and `<p>...</p>` phrases become a fixed 300 ms
    sentence gap (scaled by Pause length and compensated for the speaking rate);
    consecutive boundaries with no text between them fold to the longer pause,
    as TGSpeechBox does;
  - `<say-as interpret-as="characters">` becomes Clarus's `letters` (spelled);
    kinds Clarus does not know (`time`, `url`) are unwrapped so the document
    still speaks with its pauses and marks; the kinds Clarus understands pass
    through;
  - bidi marks/isolates, zero-width characters, soft hyphen and BOM are removed
    and NBSP becomes a space;
  - dropped tags leave a word boundary so words on either side never join;
  - a document's own `<mark name="...">` is reported as a bookmark marker as well
    as word markers;
  - `<break>`, `<mark>`, `<emphasis>`, `pitch`, `range`, `<lang xml:lang>` and
    `<voice name="">` pass through and Clarus handles them;
  - word boundaries are found on decoded characters, so an entity inside a
    word (`don&apos;t`, `&#39;tis`, `don&#x2019;t`) stays one word with its mark
    before the whole word (an entity used to split the word and make Clarus say
    "don tee").
- **Rate.** VoiceOver's SSML percentage is its slider: 0…100% is the lower
  half, 100…400% the upper half; the slider maps to a speed factor on a log
  scale (`3^(r/10)`, SAPI 5's: 100% = 1×, 50% = 0.58×, 400% = 7.2×), which
  scales Clarus's natural 176 words a minute and is inverted through Clarus's
  own curve (`ssml_wpm_to_speed`: rate 50 is 176 wpm). VoiceOver sends no rate
  at its exact default and on the announcement after a voice switch, so an
  absent rate means: this voice's last rate within 3 s, else any voice's,
  else 100% (the "rate memory" from ReLoq-Apple). The app's rate scale
  multiplies all of it.
- **Word markers.** `SSMLRewrite` puts `<mark name="wN"/>` before every word
  (an engine fix went with this: a mark or other control item right after
  sentence punctuation used to make Clarus add a second sentence pause, heard
  as a stutter; `src/text/front_unit.c` now keeps it to one pause, and the
  `en-voice-between-pieces` self-hash was re-recorded for it). Clarus reports
  each mark with the exact sample offset; `WordMarkers` turns
  them into `AVSpeechSynthesisMarker(.word, textRange: word's range in the
  original SSML, byteSampleOffset: samples × 4)` and delivers them through
  `speechSynthesisOutputMetadataBlock` — Braille and VoiceOver's cursor follow
  them. (Verified: the system maps the SSML ranges back to the utterance
  string, exactly as for Apple's own voices.)
- **Refused documents.** If Clarus refuses a document it returns success,
  makes a few hundred samples of silence and delivers no marks; the extension
  treats a document with words but no marks as refused, drops what was handed
  over and speaks the plain text instead (logged as "SSML refused").
- **Empty requests.** VoiceOver sends empty or break-only requests as spacers.
  The first empty request of the process gets a spoken preview ("This is
  Clarus."); later ones get 10 ms of silence so the host gets a frame and
  completes.
- **Settings & dictionary.** The app writes `clarus-settings.json` and
  `clarus-dictionary.json` (per-language word → words or phonetic notation)
  into the App Group container; the extension reads them on each request. JSON
  files, not `UserDefaults(suiteName:)`, because cfprefsd is unreliable across
  processes. Settings (the voice parameters default to the voice's own):
  - speaking: rate scale (× VoiceOver's rate), clarity (0 natural, 1 crisp
    consonants, 2 full clarity), punctuation pauses (50-250% of Clarus's own
    comma and phrase pauses, `CLARUS_PARAM_PAUSE_SCALE`), and VoiceOver gap
    sliders: phrase/item gap (default 300 ms, after `</s>`/`</p>`, which on
    iOS includes an item's name and role), inline break scale (default 100% of
    VoiceOver's 100/200 ms `<break>` values), and after-item tail (default
    300 ms, before VoiceOver's next request). VoiceOver's own hint delay is a
    VoiceOver setting and follows the item. The App Group the signed build
    grants is discovered from the embedded provisioning profile and the
    application-identifier entitlement (`ClarusSharedKeychain` now only does
    that discovery; there is no keychain storage);
  - the voice's parameters: pitch, inflection (pitch range), volume, head
    size, roughness, breathiness;
  - reading: expand abbreviations, read four-digit years as years, built-in
    pronunciation dictionary (the user dictionary goes through
    `clarus_dict_new` / `clarus_dict_set` / `clarus_engine_use_dict`);
  - output: sample rate (8000, 11025, 16000, 22050, 32000, 44100, 48000 Hz;
    22050 default; VoiceOver takes a new rate on its next start) and wideband
    (above 11025 Hz).

  An older settings file (missing keys) still loads; missing keys take their
  defaults.
- **Debug log.** The extension appends one line per request (voice, rate and
  where it came from, samples, markers, dictionary entries, and the SSML as
  received) to `clarus-voice.log` in its container's `tmp`, 200 lines per
  process:

  ```sh
  cat ~/Library/Containers/com.clarus.app.voice/Data/tmp/clarus-voice.log
  ```

## macOS and iOS with Xcode

```sh
apple/scripts/build-xcframework.sh           # build/Clarus.xcframework
brew install xcodegen && xcodegen generate   # in apple/
open Clarus.xcodeproj
```

Targets: `Clarus-macOS`, `ClarusVoice-macOS`, `Clarus-iOS`, `ClarusVoice-iOS`.
Each platform has its own Info.plist (`Info-macOS.plist`, `Info-iOS.plist`;
the app's keys differ: `NSPrincipalClass` on macOS, `LSRequiresIPhoneOS` /
`UIApplicationSceneManifest` / `UILaunchScreen` on iOS), excluded from the
copied sources so they are not also bundled as resources (a second plist in the
bundle breaks the embedded-binary check). All four targets link
`build/Clarus.xcframework`, which holds three slices:

- `macos-arm64_x86_64` — macOS 13+
- `ios-arm64` — iOS 16+ device
- `ios-arm64_x86_64-simulator` — iOS 16+ simulator

The iOS slices are built with Zig targeting `aarch64-ios.16.0` and
`…-ios.16.0-simulator`, using the C library headers of the installed SDK
(`-Dlibc-include`); Clarus uses only standard C and pthreads, which are the
same on both Darwin platforms, and the undefined libc symbols resolve at app
link. `zig build static` (new step in build.zig) is what builds one slice.

To run on your own devices: set `DEVELOPMENT_TEAM` in `project.yml`, change the
App Group to your own in `ClarusSettings.swift` and all four
`Entitlements/*.entitlements` (macOS group IDs start with your Team ID, iOS
ones with `group.`), then pick a team in Xcode and run `Clarus-iOS` on the
device. Open the app once; the voices appear under Settings → Accessibility →
VoiceOver → Speech → Voice and Settings → Accessibility → Spoken Content →
Voices. Debug log on a device:

```sh
xcrun devicectl device copy from --device <id> --domain-type appDataContainer \
  --domain-identifier com.clarus.app.voice --source tmp/clarus-voice.log --destination /tmp/clarus-voice.log
```

## What finishing the iPhone build needs

All the code is written and shared with the Mac; the iOS engine slices are
built and the Xcode project generates. What is left is Xcode itself, and on the
build Mac (macOS 26, 2.6 GB free of 228 GB) Xcode cannot be installed from the
command line:

- the disk has to hold Xcode (~15-20 GB installed plus the download):
  `~/Downloads` alone holds 11 GB (`sona.iso`, old .ipa/.dmg files);
- accepting Xcode's license and its first-launch components needs `sudo` (the
  administrator password);
- Xcode comes from the App Store signed in with an Apple ID, and installing on
  a phone needs that Apple ID signed in to Xcode (with the iPhone connected,
  trusted, Developer Mode on for iOS 16+).

With Xcode installed, the rest is two commands:

```sh
apple/scripts/build-xcode.sh                     # proves both apps + extension build unsigned
apple/scripts/install-iphone.sh <TEAM_ID>        # signs with your team, installs, launches once
```

(Or open `Clarus.xcodeproj` in Xcode, pick the `Clarus-iOS` scheme, set the
Team and Run.)

## Status

- **This Mac's toolchain:** Zig 0.17.1 installed at `~/.local/bin/zig`
  (`~/.local/share/zig-0.17.1`), Homebrew's 0.16.0 removed.
- **The installed Mac app** is signed with Apple Development
  (danestange@yahoo.com, team 88Z55GZ4J2), has the app icon, the 120 voices
  and the full settings.
- **macOS:** built, installed and tested on Apple silicon (macOS 26): the
  extension registers, 120 voices are listed by `say -v '?'` and
  `AVSpeechSynthesisVoice.speechVoices()`, synthesis works through `say` and
  `AVSpeechSynthesizer` (English, German, French, Japanese, Chinese, Polish;
  SSML breaks and rate), word markers arrive with the right ranges and byte
  offsets, the dictionary changes what the extension says, the rate memory
  works, and settings reach the extension through the App Group.
- **VoiceOver:** tested with Clarus set as VoiceOver's default voice (then
  restored): announcements speak through the extension with word markers
  (the "VoiceOver is on" greeting, Finder and TextEdit window descriptions),
  and the voice menu previews play.
- **iOS:** the library builds for iOS device and simulator (Mach-O platform
  iOS / iOS simulator, min 16.0, verified with `otool`) and the Xcode project
  generates for both platforms (four targets, icon catalog, per-platform
  plists). Not built or run yet: no Xcode or iOS SDK on this Mac. See "What
  finishing the iPhone build needs" above.
- Not done yet: sentence/paragraph markers (word markers only),
  `AVSpeechUtterance` pitch/volume hooks other than SSML, a downloadable
  notarized build, and per-voice settings (one set of settings per app).
