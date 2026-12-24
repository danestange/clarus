# Clarus

Clarus is a self-contained, MIT-licensed C11 formant text-to-speech engine. It has a small, modern C API (`include/clarus.h`, `libclarus.so.1`), supports 15 languages, and comes with a command-line tool (`clarus`), a Speech Dispatcher output module (`sd_clarus`), an NVDA add-on for 32-bit, 64-bit and ARM64 Windows, system voices for macOS 13+ and iOS 16+, and an Android TTS engine. The same engine also runs in UEFI firmware and inside the Linux kernel; see [UEFI and the Linux Kernel](#uefi-and-the-linux-kernel).

## Overview

- **Self-contained C11 runtime.** Written in C11 (`libc` and POSIX threads on Linux, and no `libm`; Win32 threads/synchronization in `port/win32/` for Windows builds: x86, x64 and ARM64; spin locks and no threads in `port/uefi/` for UEFI firmware; the kernel's own functions in `port/linux-kernel/`). Language lexicons, rules, inventories, and acoustic models are compiled into embedded C data packs at build time by the host compiler `clarus-datac`, so the library opens no external data files at run time and requires no Python runtime.
- **Editable speech rules.** The default build compiles [pronunciation, timing, pitch and acoustic rules](docs/RULES.md) for all 15 languages. Try a [US English timing edit](docs/GROUPS.md), rebuild with `zig build` and check the change against the recorded answers with `zig build check-rules`.
- **A modern C API (`include/clarus.h`).** UTF-8 in and out for every language, BCP 47 language tags, synchronous push-based synthesis with audio, marks (sample-exact), phonemes and mouth shapes delivered to a handler on the caller's thread, streaming input, SSML, user dictionaries, a thread-safe cancel, explicit status codes, and versioned symbols. `libclarus.so.1` exports 39 functions. See [docs/api.md](docs/api.md).
- **Legacy ECI interface (deprecated, opt-in).** `zig build -Deci` also builds `libeci.so.1` (`include/eci.h`, the 72 ECI entry points) for programs written against ECI. It produces bit-identical audio to the new API and will be removed in a future release.
- **Integer arithmetic throughout, and a small stack.** There is no floating point anywhere in the engine: the pitch model's logarithms and exponentials, the resampler's window and the tables generated at build time are all exact or correctly rounded fixed point (`src/base/fixed.h`), so every system gives the same samples bit for bit. No function's frame reaches 1 KiB: large temporaries come from a scratch stack each engine allocates once (`src/base/scratch.h`), and no recursion deepens with its input. Acoustic track generation (`src/seam/`), frame generation, and cascade/parallel formant synthesis (`src/synth/`) run with bounded per-utterance arena memory. Native synthesis runs at 8,000 Hz or 11,025 Hz; higher output rates (`11026`–`48000` Hz) are produced by a deterministic fixed-point Kaiser-windowed sinc resampler (`src/resample/`), optionally with a wideband companion synthesiser for the band the 11,025 Hz synthesiser does not make.
- **15 supported languages.** Registered in `build.zig` (`lang_order`) and compiled into the library by default (API tag, then the build's compact tag):
  - **US English** (`en-US`, `enus`)
  - **British English** (`en-GB`, `engb`)
  - **German** (`de-DE`, `dede`)
  - **Castilian Spanish** (`es-ES`, `eses`)
  - **Mexican Spanish** (`es-MX`, `esus`)
  - **French** (`fr-FR`, `frfr`)
  - **Canadian French** (`fr-CA`, `frca`)
  - **Italian** (`it-IT`, `itit`)
  - **Polish** (`pl-PL`, `plpl`) — [default voice and examples](docs/polish.md)
  - **Japanese** (`ja-JP`, `jajp`)
  - **Finnish** (`fi-FI`, `fifi`)
  - **Brazilian Portuguese** (`pt-BR`, `ptbr`)
  - **Korean** (`ko-KR`, `kokr`)
  - **Mandarin Chinese** (`zh-CN`, `zhcn`)
  - **Taiwanese Mandarin** (`zh-TW`, `zhtw`)

## Nightly Builds

Every night that `main` has changed, [the nightly workflow](.github/workflows/nightly.yml) builds every package, runs every test, and publishes the packages as the [`nightly` prerelease](https://github.com/Mudb0y/clarus/releases/tag/nightly). The files keep their names from one night to the next, so these links always give the newest:

- **NVDA add-on:** [clarus-nightly.nvda-addon](https://github.com/Mudb0y/clarus/releases/download/nightly/clarus-nightly.nvda-addon), for 32-bit, 64-bit and ARM64 Windows.
- **Windows:** [x64](https://github.com/Mudb0y/clarus/releases/download/nightly/clarus-nightly-windows-x64.zip), [x86](https://github.com/Mudb0y/clarus/releases/download/nightly/clarus-nightly-windows-x86.zip), [ARM64](https://github.com/Mudb0y/clarus/releases/download/nightly/clarus-nightly-windows-arm64.zip). Each holds `clarus.dll` with its header and import library, and `clarus.exe`.
- **Linux:** [x86-64](https://github.com/Mudb0y/clarus/releases/download/nightly/clarus-nightly-linux-x86_64.tar.gz), [ARM64](https://github.com/Mudb0y/clarus/releases/download/nightly/clarus-nightly-linux-aarch64.tar.gz), for glibc 2.28 or later. Each holds `libclarus.so.1` with its header and a pkg-config file, `clarus`, and the Speech Dispatcher module `sd_clarus` (Speech Dispatcher 0.12 or later). `sudo clarus/install` installs it all; see [packaging/LINUX.md](packaging/LINUX.md).
- **Linux kernel sources:** [clarus-nightly-kernel-src.tar.gz](https://github.com/Mudb0y/clarus/releases/download/nightly/clarus-nightly-kernel-src.tar.gz), the engine for the kernel's build system (`zig build kernel-src`), built as a module against Debian's kernel before it is published; see [port/linux-kernel/README](port/linux-kernel/README).
- **Checksums:** [SHA256SUMS](https://github.com/Mudb0y/clarus/releases/download/nightly/SHA256SUMS).

This fork's own nightly, [`nightly`](https://github.com/danestange/clarus/releases/tag/nightly), is rebuilt from this fork's `main` whenever it moves (including every upstream update brought in by `tools/dev/sync-upstream.sh`) and adds the apps to the same release:

- **macOS:** [clarus-nightly-mac-universal.zip](https://github.com/danestange/clarus/releases/download/nightly/clarus-nightly-mac-universal.zip), Apple Silicon and Intel, macOS 13 or later.
- **iOS:** [clarus-nightly-ios-unsigned.ipa](https://github.com/danestange/clarus/releases/download/nightly/clarus-nightly-ios-unsigned.ipa), iOS 16 or later, unsigned for iLoader, AltStore or Sideloadly.
- **Android:** [clarus-nightly-android.apk](https://github.com/danestange/clarus/releases/download/nightly/clarus-nightly-android.apk), arm64-v8a, armeabi-v7a and x86_64.
- **Linda:** [clarus-nightly-linda-x86_64.nvda-addon](https://github.com/danestange/clarus/releases/download/nightly/clarus-nightly-linda-x86_64.nvda-addon), [clarus-nightly-linda-aarch64.nvda-addon](https://github.com/danestange/clarus/releases/download/nightly/clarus-nightly-linda-aarch64.nvda-addon), the Linda add-on with its ECI library for x86-64 and ARM64 Linux.
- It also carries upstream's Linux packages (and its Windows packages automatically once upstream's Windows tests pass again).

A nightly's version is the library's with the date of its commit as a fourth number, such as `1.0.0.20261212`, so NVDA counts it as newer than release 1.0.0 and older than 1.0.1. A nightly is published only when every test passes, but nobody has tried it by hand. [packaging/README](packaging/README) says how to build the same packages yourself.

## Building and Testing

Clarus builds with [Zig](https://ziglang.org) 0.17.1 alone, on Linux, Windows or any other system Zig runs on: Zig compiles the C, and nothing else is needed.

```sh
zig build                                   # the library, clarus, and the tools, into zig-out/
zig build test -Dwerror                     # build and run every test
zig build test -Dsanitize=thread -Dwerror   # every test under ThreadSanitizer
zig build -Doptimize=ReleaseSmall           # a release build
```

### macOS

Run `zig build` on macOS, or cross-compile with `-Dtarget=aarch64-macos` or `-Dtarget=x86_64-macos`. The programs find their dylibs in the adjacent `lib` directory. The [legacy ECI callback restrictions](docs/using.md#macos) apply to 64-bit macOS.

### Build Steps and Options

Run `zig build --help` to list steps and options. The steps:

- **`install` (default):** Builds `libclarus.so.1` (with a `libclarus.so` symlink) and the static library `libclarus-static.a` in `zig-out/lib/`, `clarus.h` in `zig-out/include/`, the CLI (`zig-out/bin/clarus`), developer tools (`zig-out/tools/*`), and host tools (`zig-out/host/clarus-datac`, `gen_pitch`, `gen_synth`, `gen_units`). With `-Deci` it also builds `libeci.so.1` (with a `libeci.so` symlink), `eci.h`, and the ECI program `zig-out/bin/clarus-events`.
- **`host`:** Builds only the host tools.
- **`speechd`:** Builds the Speech Dispatcher module (`zig-out/libexec/speech-dispatcher-modules/sd_clarus`) against the Speech Dispatcher installation `-Dspeechd=PREFIX` names (Linux only).
- **`test`:** Builds and runs all unit tests (`tests/unit/`), public API tests (`tests/api/`), CLI tests (`tests/cli/`), self-hash session checks (`tests/selfhash/`), vector tests (`tests/vectors/`), Speech Dispatcher protocol tests (`tests/speechd/`, skipped without `-Dspeechd`), the NVDA driver test (`tests/nvda/`, against the build's library), the tests of the Linux package (`packaging/`, when the build makes one), the tests of the Windows port (`port/win32/`, in a Windows build), and static architecture checks (`tools/dev/check-exports.zig`, `check-layers.zig`, `check-lexline.zig`). With `-Deci` it also runs the ECI tests (`tests/eci/`) and their checks. `tests/run.zig` runs them, in a build directory of its own.
- **`check-rules`** compares the [editable language rules](docs/RULES.md) with [independent test data](tests/expected/README.md), including every row of the [accent programs](docs/ACCENTS.md). It audits the compiled packs and checks their program sections byte for byte against the verified versions.
- **`rules`** writes the selected bundle's storage and reconstruction report to `zig-out/rules.txt`.
- **`size-inputs`** runs `check-rules` and puts the compiled packs, report and shared library in `zig-out/size/` for the [release size check](docs/LAYOUTS.md#tracking-release-size).
- **`test-selfhash`:** Only the self-hash session checks: every session of `tests/corpus/` against its hashes in `tests/selfhash/`.
- **`dist`:** The package of the target: `zig-out/dist/clarus-ARCH.zip` for Windows, `zig-out/dist/clarus-linux-ARCH.tar.gz` with its installer for Linux (which needs `-Dspeechd`); see [packaging/README](packaging/README).
- **`nvda-addon`, `test-nvda`:** The NVDA add-on with `clarus.dll` for all three Windows architectures (`zig-out/nvda/clarus-VERSION.nvda-addon`), and its driver run from the add-on in Windows Python; see [docs/nvda.md](docs/nvda.md).
- **`kernel-src`:** The engine's sources for the Linux kernel's build system, its generated sources included (`zig-out/kernel-src/`); see [UEFI and the Linux Kernel](#uefi-and-the-linux-kernel).

There is no `clean` step: deleting `zig-out/` and `.zig-cache/` starts afresh. A build's tests run on the system it is for; every system is held to the same hashes (`tests/selfhash/`).

Key options:

- **`-Doptimize=`:** `Debug` (default), `ReleaseSafe`, `ReleaseFast` or `ReleaseSmall` (the release build). Zig compiles C in `Debug` and `ReleaseSafe` with UndefinedBehaviorSanitizer's checks. There is no AddressSanitizer or coverage build: Zig has neither.
- **`-Dsanitize=thread` / `-Dsanitize=undefined`:** ThreadSanitizer, or UndefinedBehaviorSanitizer in full whatever the mode.
- **`-Dwerror`:** Turns all compiler warnings into errors (`-Werror`).
- **All 15 languages** use `.rules` and [diagnostic layouts](docs/LAYOUTS.md) for all 1,501 former decision tree outputs, plus shared and local [voice settings](docs/VOICE.md). The language directories contain no `.clm` files. Many rules still encode measured exceptions.
- **`-Dstyle=docs/examples/linden.style`** applies an [original voice variation](docs/STYLE.md) to all presets in this build. Edit the timing, pitch and vowel settings in a copy of the example. Omit the option for ordinary speech.
- **`-Dfuse-rules`** [combines compatible rule answers with their diagnostic maps](docs/LAYOUTS.md#fusing-rule-answers-with-diagnostic-maps). Editable `ReleaseSmall` builds enable this by default. The compiler emits [ordered rows](docs/LAYOUTS.md#where-trees-still-run) with shared conditions, compact answers and a block index. It gives frequent conditions one-byte codes when the dictionary saves space. Many conditions still reproduce measured distinctions. Use `-Dfuse-rules=false` for separate programs, or `-Dfuse-rules` to enable fusion in other modes. Use the same options with `zig build check-rules`.
- **`-Dprocedural`** enables experimental acoustic data reconstruction.
- **`-Deci`:** Also builds the deprecated ECI library (`libeci.so.1`), its programs and its tests.
- **`-Dlangs="..."`:** Space-separated subset of language tags (first is the default language). Defaults to every language in `lang_order` (`build.zig`) that has `lang/<tag>/module.zon`.
- **`-Dtarget=x86_64-windows-gnu` / `x86-windows-gnu` / `aarch64-windows-gnu`:** Builds Windows `clarus.dll`, its import library `clarus.lib` and `clarus.exe` for x64, x86 or ARM64 (and with `-Deci`, `eci.dll` and `eci.ini`); see [packaging/WINDOWS.md](packaging/WINDOWS.md).
- **`-Dtarget=ARCH-uefi -Dlibc-include=DIR`:** The static library alone, for UEFI firmware on `ARCH` (`x86_64`, `x86` or `aarch64`), compiled against the C library headers in `DIR`; see [UEFI and the Linux Kernel](#uefi-and-the-linux-kernel).
- **`-Dspeechd=PREFIX`:** The Speech Dispatcher installation the module is built against (`/usr` for a distribution's packages).

The test runner reads two environment variables: **`CLARUS_NO_SKIP`** fails a test that exits with skip status `77` (`1` for every test, or a list of path fragments), and **`CLARUS_TEST_TIMEOUT=N`** is the per-test timeout in seconds (default `120`).

## UEFI and the Linux Kernel

The engine needs no operating system. It runs on the thread that calls it, opens no files, starts no threads and reads no clock. It computes in fixed point only, so it needs no floating point unit and no maths library, and it uses little stack. Two ports build it for places without an operating system: UEFI firmware, and the Linux kernel.

### UEFI Firmware

A UEFI program, a driver or an application, links Clarus as a static library and supplies the few C library functions it calls.

**1. Build the library.** Firmware has no C library, so you provide the headers of one in a directory `DIR`: `stdlib.h`, `string.h`, `stdio.h` and `ctype.h`, declaring the functions below. The compiler supplies the freestanding headers (`stdint.h`, `stddef.h`, `stdbool.h`, `stdarg.h`, `stdatomic.h`, `limits.h`, `inttypes.h`).

```sh
zig build -Dtarget=x86_64-uefi -Dlibc-include=DIR -Doptimize=ReleaseSmall    # zig-out/lib/clarus-static.lib
zig build -Dtarget=aarch64-uefi -Dlibc-include=DIR                            # or any architecture UEFI runs on
zig build -Dtarget=x86_64-uefi -Dlibc-include=DIR -Dlangs="enus engb"        # only the languages you need
```

The target names the firmware's architecture: `x86_64-uefi`, `x86-uefi` (32-bit) or `aarch64-uefi`. Nothing in Clarus is specific to one. RISC-V, 32-bit ARM and LoongArch firmware also use PE/COFF images, which Zig 0.17.1 cannot yet write for those architectures (`UnsupportedCoffArchitecture`); Clarus's C compiles for them, and builds once Zig can link them.

**2. Supply what the library leaves undefined.** These are exactly the symbols it calls from outside:

| What | Functions | Notes |
|---|---|---|
| Memory | `malloc`, `calloc`, `realloc`, `free` | From the firmware's pool allocator, for example. |
| Strings and memory | `memcpy`, `memmove`, `memset`, `memcmp`, `memchr`, `strlen`, `strnlen`, `strcmp`, `strncmp`, `strcpy`, `strncpy`, `strcat`, `strncat`, `strchr`, `strpbrk`, `strstr`, `strtol` | |
| Formatting | `snprintf`, `vsnprintf` | `%d`, `%u`, `%x`, `%X`, `%c`, `%s` and `%%`, with the `l`, `ll` and `z` sizes (`inttypes.h`'s 64-bit forms are `ll` here), flags, widths and precisions. |
| Files | `fopen`, `fread`, `fwrite`, `fputc`, `fclose`, `ferror` | For dictionary files only. They may always fail: dictionaries can also be given from memory. |
| Diagnostics | `fprintf`, `stderr`, `getenv` | A language's debugging output. `getenv` may always return `NULL`. |
| The scratch stack | `clarus_port_scratch_slot` | See step 3. |

No maths library is needed. The compiler's runtime is, which Zig links: `__udivti3` on 64-bit firmware, `__alldiv` and its family on 32-bit x86.

**3. Say where each task keeps its scratch stack.** Firmware has no thread-local storage, so the program defines `clarus_port_scratch_slot` ([src/base/scratch.h](src/base/scratch.h)). It returns where the current thread of execution keeps the engine's scratch-stack pointer. A program that calls Clarus from one place at a time returns one static slot:

```c
typedef struct clarus_scratch clarus_scratch;      /* opaque: only Clarus looks inside */

clarus_scratch **clarus_port_scratch_slot(void)
{
    static clarus_scratch *slot;
    return &slot;
}
```

A program that runs Clarus on several processors, or switches between tasks of its own while a call is in progress, gives each task, and each processor outside any task, a slot of its own. Clarus's locks are spin locks ([port/uefi/clarus_thread_uefi.h](port/uefi/clarus_thread_uefi.h)): never switch tasks while one is held.

**4. Speak.** The engine works through [include/clarus.h](include/clarus.h) as anywhere else, delivering 16-bit samples to your handler, which plays them however the firmware can, through the HD Audio controller for example:

```c
#include "clarus.h"

static int on_event(void *user, const clarus_event *ev)
{
    if (ev->type == CLARUS_EVENT_AUDIO)
        play(ev->samples, ev->sample_count, ev->sample_rate);    /* your audio output */
    return CLARUS_CONTINUE;
}

clarus_engine *e = NULL;
if (clarus_engine_new("en-US", &e) == CLARUS_OK &&
    clarus_engine_set_handler(e, on_event, NULL) == CLARUS_OK)
    clarus_engine_speak(e, "Press F2 to enter setup.", CLARUS_NUL_TERMINATED, 0);
clarus_engine_free(e);
```

### The Linux Kernel

For the kernel, the build writes the engine out as plain C sources for Kbuild, the kernel's build system. The kernel's own compiler then builds it with the kernel's flags and mitigations, like any other kernel code; nothing in the tree needs Zig. The tree also carries two modules:
- `speakup_clarus.ko`, a [Speakup](https://docs.kernel.org/admin-guide/spkguide.html) synthesizer. It speaks the console from the initramfs on, and a kernel panic, through the sound card, and hands the card to userspace when a screen reader starts.
- `clarus_selftest.ko`, which checks the kernel build against the hosted library.

Get the tree from the nightly release ([clarus-nightly-kernel-src.tar.gz](https://github.com/Mudb0y/clarus/releases/download/nightly/clarus-nightly-kernel-src.tar.gz), which unpacks to `kernel-src/`), or build it:

```sh
zig build kernel-src -Doptimize=ReleaseSmall    # zig-out/kernel-src/
zig build kernel-src -Dlangs="enus plpl"        # only the languages you need: each makes the module larger
```

64-bit kernels from Linux 5.10 on are supported. Speakup must be enabled in the kernel (`CONFIG_SPEAKUP`, as most distributions ship it).

#### Install speakup_clarus on a distribution

As root, from the unpacked tree, with DKMS, `curl` and your kernel's headers package installed:

```sh
sudo sh kernel-src/port/linux-kernel/tools/install.sh
```

This does four things:
- It builds the module with DKMS for every installed kernel that has its headers, and DKMS rebuilds it for each new kernel.
- It adds it to the initramfs (dracut, mkinitcpio or initramfs-tools, whichever the system uses) and regenerates the initramfs, so speech starts there.
- It installs a unit (systemd, OpenRC, or a plain script for other init systems) that hands the sound card over to userspace once the system starts its logins. A boot that fails into an emergency shell keeps speech.
- Distribution headers packages leave out Speakup's own headers, so the build fetches that kernel release's copies from kernel.org.

`install.sh --uninstall` removes all of it. On NixOS, use the module in [port/linux-kernel/speakup/dist/nixos/](port/linux-kernel/speakup/dist/nixos/) instead:

```nix
imports = [ ./speakup-clarus.nix ];
services.speakupClarus = { enable = true; source = ./kernel-src; soundModules = [ "snd_hda_intel" ]; };
```

#### Build and load it by hand

```sh
make -C kernel-src                                  # both modules, against the running kernel
make -C kernel-src KDIR=/lib/modules/VERSION/build  # or another kernel's build directory
sudo modprobe speakup
sudo insmod kernel-src/speakup_clarus.ko language=en-US
```

The module speaks through the first sound card that will play, as soon as one appears.

| Module parameter | What it sets |
|---|---|
| `language` | The language, a BCP 47 tag (default: en-US). |
| `card`, `device` | The ALSA card and PCM device to play on (default: the first that plays). |
| `sample_rate` | The rate to play at, if the card has it (default 48000). |
| `panic_speech` | Speak a kernel panic (default 1). |
| `handover` | Writable at run time in `/sys/module/speakup_clarus/parameters/handover`: `1` gives the sound card up to userspace, `0` takes it back. |

Speakup's own controls work as for any synthesizer: `rate`, `pitch`, `inflection`, `vol`, `voice` and `punct` under `/sys/accessibility/speakup/clarus/`. Selecting another synthesizer in `/sys/accessibility/speakup/synth` also hands the card over.

#### Build it into the kernel

Built in, together with Speakup, ALSA and the sound card's driver, speech starts when Speakup does, before any initramfs exists. The patch script works on any kernel from 5.10 on: it adds one directory and two marked lines, found by what they say rather than by line number.

```sh
sh kernel-src/port/linux-kernel/tools/make-kernel-patch.sh /path/to/linux          # add it to the tree
sh kernel-src/port/linux-kernel/tools/make-kernel-patch.sh --diff /path/to/linux clarus.patch  # or write a patch
sh kernel-src/port/linux-kernel/tools/make-kernel-patch.sh --builtin /path/to/linux    # build it in, with the sound drivers
sh kernel-src/port/linux-kernel/tools/make-kernel-patch.sh --check /path/to/linux/.config      # what the config lacks
sh kernel-src/port/linux-kernel/tools/make-kernel-patch.sh --remove /path/to/linux # take it out again
```

Then set `CONFIG_SPEAKUP_SYNTH_CLARUS` (Device Drivers → Accessibility → Speakup), to `y` with `CONFIG_SPEAKUP=y`, `CONFIG_SND=y` and the card's driver built in, or to `m`.

`--builtin` does that for a whole configuration. It takes the tree's `.config` (a distribution's own, for instance) and builds in speakup_clarus, Speakup, ALSA and every sound driver on a bus the kernel enumerates: PCI, USB, HD Audio, ASoC's platforms and codecs, and virtio. It also builds in what codecs sit on: the I2C, SPI and pin controllers, SoundWire, and the multi-function cores. ISA drivers stay modules, since built in they would probe I/O ports at every boot. Run `make olddefconfig` afterwards, with your build's flags (`LLVM=1` for Clang). It keeps as modules the few drivers that depend on a module outside these, such as a GPU's HDMI audio, and `--check` then says what remains.

```sh
cp /boot/config-$(uname -r) /path/to/linux/.config     # or any configuration
sh kernel-src/port/linux-kernel/tools/make-kernel-patch.sh /path/to/linux
sh kernel-src/port/linux-kernel/tools/make-kernel-patch.sh --builtin /path/to/linux
make -C /path/to/linux olddefconfig
```

Built-in drivers can still take their firmware from the initramfs: the kernel's firmware loader waits for it to be unpacked, and speakup_clarus's initramfs integrations (for dracut, mkinitcpio and initramfs-tools) add what built-in drivers declare. `CONFIG_EXTRA_FIRMWARE` is only needed for a kernel booted without an initramfs. The DKMS package skips a kernel that has speakup_clarus built in.

#### Use the engine in a module of your own

The tree's `Kbuild.clarus` lists the engine's objects and flags. Include it in your module's Kbuild, here with the tree in a subdirectory `clarus/`:

```make
CLARUS_DIR := $(src)/clarus
CLARUS_PREFIX := clarus/
include $(CLARUS_DIR)/Kbuild.clarus
obj-m += speech.o
speech-y := main.o $(CLARUS_OBJS)
ccflags-y += $(CLARUS_CFLAGS)
```

Then call [include/clarus.h](include/clarus.h) as any program does. Some rules apply in the kernel:
- Call Clarus from one kernel thread at a time, in process context, since opening a language allocates memory and may sleep.
- To speak where the kernel cannot allocate, such as in a panic, give the engine its memory beforehand with `clarus_kernel_pool_begin`.
- Call `clarus_kernel_release()` when the module unloads.

Dictionary files are not available in the kernel; a dictionary reaches an engine through the API, from memory. The C library's headers are stood in for by [port/linux-kernel/include/](port/linux-kernel/include/), which maps each function onto the kernel's own. [port/linux-kernel/README](port/linux-kernel/README) has the details, and [port/linux-kernel/speakup/DESIGN.md](port/linux-kernel/speakup/DESIGN.md) how speakup_clarus works and how it is tested.

## Command-Line Tools and C API

Speak text to a WAV file with `clarus`:

```sh
zig-out/bin/clarus -o hello.wav 'The cat sat on the mat.'
zig-out/bin/clarus -L list
zig-out/bin/clarus -L en-GB -v adult-female-1 -s 60 -o british.wav 'Good morning.'
zig-out/bin/clarus -A -o pron.wav '`[.1hE.0lo] there.'
zig-out/bin/clarus -S -e - -o /dev/null '<speak>Hello <mark name="here"/>world.</speak>'
zig-out/bin/clarus -t 'The cat sat on the mat.'
```

`-e FILE` writes the events (marks, phonemes with mouth shapes, sound cues, the end) one a line, and `-t` prints the phonetic transcription instead of speaking.

A minimal C program:

```c
#include "clarus.h"

clarus_engine *e;
clarus_engine_new("en-US", &e);
clarus_engine_set_handler(e, on_event, user);   /* audio, marks, phonemes, the end */
clarus_engine_speak(e, "Hello, world.", CLARUS_NUL_TERMINATED, 0);
clarus_engine_free(e);
```

See [docs/api.md](docs/api.md) for the API, [docs/using.md](docs/using.md) for the CLI, and [docs/examples/hello.c](docs/examples/hello.c) for a complete program.

## Speech Dispatcher Setup

`sd_clarus` connects Clarus to Speech Dispatcher (`speech-dispatcher`) so Linux screen readers such as Orca, Emacspeak, BRLTTY, or speakup can use it:

```sh
zig build
zig build speechd -Dspeechd=/usr
```

Place `zig-out/libexec/speech-dispatcher-modules/sd_clarus` and `zig-out/lib/libclarus.so.1` together in your Speech Dispatcher modules directory (for example `~/.local/libexec/speech-dispatcher-modules/`), create an `clarus.conf` in your Speech Dispatcher `modules/` directory, and enable it in `speechd.conf`:

```text
AddModule "clarus" "sd_clarus" "clarus.conf"
DefaultModule clarus
```

See [docs/speech-dispatcher.md](docs/speech-dispatcher.md) for configuration settings (`SampleRate`, `SpeedMax`, `Wideband`, `Clarity`), voice mapping, and protocol testing.

## NVDA Add-on

The NVDA add-on makes Clarus a speech synthesizer for the NVDA screen reader on Windows. It carries `clarus.dll` for 32-bit, 64-bit and ARM64 Windows and loads the one that matches the NVDA running it:

```sh
zig build nvda-addon     # zig-out/nvda/clarus-1.0.0.nvda-addon
zig build test-nvda      # its driver run from the add-on, in 32-bit and 64-bit Windows Python
```

Open the `.nvda-addon` file on Windows to install it, then choose Clarus in NVDA's speech settings. See [docs/nvda.md](docs/nvda.md).

For a Visual Studio build of the optional x64 ECI driver, see [Clarus ECI for NVDA](packaging/nvda/README.md). It installs under a separate name and can coexist with the multiarchitecture driver.

## Linda Add-on

On Linux, run `python3 addon/linda/build.py` to package the [Linda driver](addon/linda/README.md) with its ECI library and data notices.

## macOS and iOS System Voices

`apple/` makes Clarus a system voice on macOS 13+ and iOS 16+: an `AVSpeechSynthesisProviderAudioUnit` extension that registers all 120 voices for VoiceOver, Spoken Content, `say` and every app using `AVSpeechSynthesizer`. It carries the Swift wrapper over the C API (`apple/Sources/ClarusKit/`), the extension (`apple/Sources/Voice/`: SSML rewriting, streaming, word markers for Braille and the VoiceOver cursor), the SwiftUI host app with settings and a pronunciation dictionary editor (`apple/Sources/App/`), a script that builds `Clarus.app` without Xcode (`apple/scripts/build-mac.sh`), a Zig-built `Clarus.xcframework` for macOS/iOS device/simulator (`apple/scripts/build-xcframework.sh`), an XcodeGen project, and tests (`apple/scripts/test-mac.sh`). See [apple/README.md](apple/README.md).

## Android TTS Engine

`android/` makes Clarus an Android text-to-speech engine for TalkBack and any app using `android.speech.TextToSpeech`: a `TextToSpeechService` with a JNI bridge that streams Clarus from a worker thread into a bounded ring buffer, the same 120 voices and the same rate curve as the Apple voices, per-voice profiles, a pronunciation dictionary editor, TtsSpan handling and direct-boot awareness. It builds without Gradle from the Android SDK/NDK and a JDK (`python3 android/build.py`). See [android/README.md](android/README.md).

## Keeping This Fork Up To Date

This fork adds the macOS and iOS system voices (`apple/`) and the Android TTS engine (`android/`) to [Mudb0y/clarus](https://github.com/Mudb0y/clarus); everything else is upstream's. One command brings in upstream's latest commits, puts this fork's commits back on top, runs the tests and rebuilds the apps:

```sh
tools/dev/sync-upstream.sh            # fetch, rebase, test, rebuild the apps
tools/dev/sync-upstream.sh --push     # the same, then push main to origin
tools/dev/sync-upstream.sh --no-apps  # only fetch, rebase and test
```

It rebases instead of merging, so upstream's history is never rewritten. The one conflict that happens regularly (`tests/selfhash/en-voice-between-pieces.tsv`) is resolved and re-recorded automatically; any other conflict stops and names the file. `--push` only pushes to `origin`, the fork.

On GitHub, [`.github/workflows/sync-upstream.yml`](.github/workflows/sync-upstream.yml) does this daily at 01:41 UTC without any machine of yours: it rebases and tests new upstream commits, pushes them and starts the nightly. It opens an issue listing the commits that arrived and flags any file this fork also patches (so if upstream's version does something better, the matching fork commit can be dropped). If a conflict or test fails, it stops before pushing and opens an issue with the red run's link instead.

## Repository Layout

- **`include/`:** The public C header (`clarus.h`) and the deprecated ECI header (`eci.h`).
- **`src/`:** Engine core modules (`base`, `seam`, `synth`, `resample`, `pack`, `units`, `utt`, `lang`, `text`, `model`, `ssml`, `engine`, `levels`), the public API (`api`) and the legacy ECI layer (`eci`).
- **`lang/`:** Per-language text analysis (`lang/<tag>/src/`, shared family code such as `lang/en/src/`), data tables, `.rules` programs, `.layout` files, and voice setup (`lang/<tag>/data/`), test cases (`lang/<tag>/cases/`), and build metadata (`lang/<tag>/module.zon`).
- **`cli/`:** The command-line tool (`clarus.c`), using only `include/clarus.h`; `cli/eci/` holds the ECI programs (`clarus-events.c`, `claruscommon.h`) built with `-Deci`.
- **`speechd/`:** Speech Dispatcher output module (`sd_clarus.c`) and a commented sample of its settings (`clarus.conf`).
- **`nvda/`:** The NVDA add-on: its synthesizer driver (`addon/synthDrivers/clarus/`), and its manifest (`manifest.ini.in`).
- **`apple/`:** The macOS and iOS system voices: Swift wrapper (`Sources/ClarusKit/`), `AVSpeechSynthesisProvider` extension (`Sources/Voice/`), host app (`Sources/App/`), entitlements, XcodeGen project, build/test scripts (`apple/README.md`).
- **`android/`:** The Android TTS engine: Java service (`java/com/clarus/tts/`), JNI bridge (`native/clarus_jni.c`), resources and manifest, build script (`android/README.md`).
- **`port/`:** Platform backends: Windows (`port/win32/`), UEFI firmware (`port/uefi/`), and the Linux kernel (`port/linux-kernel/`: the C library's headers mapped onto the kernel's, the lock, the scratch-stack slot, the self-test module, the Speakup synthesizer `speakup_clarus` with its install tools, and their QEMU tests).
- **`packaging/`:** The Linux package's installer (`install.zig`), the tests of the Linux package, and the documentation of the packages (`README`, `WINDOWS.md`, `LINUX.md`).
- **`.github/workflows/`:** The nightly build and release (`nightly.yml`).
- **`tools/`:** Host data compiler (`tools/datac/`, `clarus-datac`), build-time table generators (`tools/gen/`), developer/check utilities, the architecture layer rules (`tools/dev/`, `layers.txt`) and `tools/dev/sync-upstream.sh` (updating this fork from upstream), and the packaging tool (`tools/dist/`), which makes the packages and the nightly release.
- **`tests/`:** Unit tests (`tests/unit/`), public API tests (`tests/api/`), ECI tests (`tests/eci/`, `-Deci`), CLI tests (`tests/cli/`), Speech Dispatcher tests (`tests/speechd/`), NVDA driver tests (`tests/nvda/`), session corpus and self-hash regression checks (`tests/corpus/`, `tests/selfhash/`), and format/invariant test vectors (`tests/vectors/`), run by `tests/run.zig`.
- **`docs/`:** Technical documentation (`api.md`, `DESIGN.md`, `FORMATS.md`, `LEVELS.md`, `NOTATION.md`, `using.md`, `speech-dispatcher.md`, `nvda.md`, `examples/hello.c`).
- **`notices/`:** Open-data license notices (`notices/*.txt`), accepted license list (`notices/LICENCES`), and bibliographic citations (`notices/cite/*.txt`).
- **`LICENSE`, `NOTICE`, `build.zig`, `build.zig.zon`:** Project license, third-party notice summary, the build, and the package's manifest.

## Documentation

- [Editing speech rules](docs/RULES.md) covers pronunciation, timing, pitch, acoustic targets, [English word groups](docs/RULES.md#english-word-groups) and [verb families](docs/VERBS.md).
- [US English delivery and listening examples](docs/US-ENGLISH.md) cover pronunciation changes, pitch, reduced vowels and transitions.
- [Build a voice](docs/STYLE.md) and hear how stress affects pitch, vowel reduction and transitions.
- [Compatibility checks and measurements](docs/COMPATIBILITY.md) cover the default speech programs and the optional Linden voice.
- [Building without reference trees](docs/LAYOUTS.md) explains the ordered rule compiler, its [measured costs](docs/LAYOUTS.md#release-measurements) and the equivalence checks.
- [docs/api.md](docs/api.md) — The C API: engines, languages and voices, parameters, speaking and streaming, events, cancelling, dictionaries, and moving from ECI.
- [docs/using.md](docs/using.md) — Building, `clarus` CLI options, and annotations.
- [docs/speech-dispatcher.md](docs/speech-dispatcher.md) — Building, installing, and configuring `sd_clarus`.
- [docs/nvda.md](docs/nvda.md) — The NVDA add-on: building, installing, settings, and how it is tested.
- [docs/DESIGN.md](docs/DESIGN.md) — Engine architecture, 8-level pipeline, DAG layering, fixed-point DSP, and threading model.
- [docs/FORMATS.md](docs/FORMATS.md) — Data headers, binary pack container, compiled model format, and `clarus-datac`.
- [docs/LEVELS.md](docs/LEVELS.md) — Internal representation levels (`L0`–`L7`, `LE`) and text serialization formats.
- [docs/NOTATION.md](docs/NOTATION.md) — Pronunciation annotation and report syntax.
- [packaging/WINDOWS.md](packaging/WINDOWS.md) — Windows builds (`clarus.dll` and `clarus.exe`, x86, x64 and ARM64).
- [packaging/LINUX.md](packaging/LINUX.md) — The Linux packages (x86-64 and ARM64, glibc 2.28 or later), their installer and the Speech Dispatcher module.
- [apple/README.md](apple/README.md) — macOS and iOS system voices: building without Xcode, the extension's SSML/rate/marker handling, the Xcode project, and the iPhone steps.
- [android/README.md](android/README.md) — The Android TTS engine: building the APK, the service, settings, dictionary and verified behaviour.
- [packaging/README](packaging/README) — The packages, the notices they carry, and the nightly release.

## Licence and Trademarks

Clarus is licensed under the MIT licence; see [LICENSE](LICENSE). Third-party open data notices and published literature citations are documented in [NOTICE](NOTICE) and under [notices/](notices/README).

IBM, ViaVoice and Embedded ViaVoice are trademarks of International Business Machines Corporation. Eloquence is a trademark of its respective owner. This project is not affiliated with, endorsed by or supported by any of them.
