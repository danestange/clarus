#!/usr/bin/env python3
"""Build the Clarus Android text-to-speech engine APK without Gradle.

Uses the official Android SDK/NDK command line tools and a JDK (17 or later):
  1. `zig build kernel-src` from the repository root lays out the engine's C
     sources and generated language data in zig-out/kernel-src.
  2. The NDK's clang compiles them for each ABI into libclarus.so, together
     with android/native/clarus_jni.c (the JNI bridge: a worker thread streams
     Clarus into a bounded ring buffer that the Java service pulls from).
  3. aapt2 -> javac -> d8 -> zip -> zipalign -> apksigner make the APK.

Usage:
  python3 android/build.py
  python3 android/build.py --sdk ~/Library/Android/sdk --ndk <ndk dir> --java-home <jdk>
  python3 android/build.py --abis "arm64-v8a" --output dist/clarus-android-arm64.apk

Environment defaults: ANDROID_HOME (or ~/Library/Android/sdk), ANDROID_NDK_HOME
(or the newest NDK under $SDK/ndk), JAVA_HOME (or the `java` on PATH).
"""
from __future__ import annotations
import argparse
import os
import shutil
import subprocess
import sys
import zipfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HERE = ROOT / "android"
KS = ROOT / "zig-out" / "kernel-src"
BUILD = HERE / "build"
ABIS = {"arm64-v8a": "aarch64-linux-android", "x86_64": "x86_64-linux-android",
        "armeabi-v7a": "armv7a-linux-androideabi"}
API = "26"          # Android 8
VERSION = "1.0.0"


def run(*cmd, **kw):
    cmd = [str(c) for c in cmd]
    if kw.get("quiet"):
        kw = {k: v for k, v in kw.items() if k != "quiet"}
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, **kw)
        if r.returncode != 0:
            sys.stderr.write(r.stdout)
            raise SystemExit(f"failed: {' '.join(cmd)}")
        return r.stdout
    subprocess.run(cmd, check=True, **kw)
    return ""


def find_tools(args):
    sdk = Path(args.sdk or os.environ.get("ANDROID_HOME") or Path.home() / "Library/Android/sdk")
    if not sdk.is_dir():
        raise SystemExit(f"Android SDK not found: {sdk} (pass --sdk or set ANDROID_HOME)")
    ndks = sorted((sdk / "ndk").glob("*")) if (sdk / "ndk").is_dir() else []
    ndk = Path(args.ndk or os.environ.get("ANDROID_NDK_HOME") or (ndks[-1] if ndks else ""))
    if not ndk or not (ndk / "toolchains").is_dir():
        raise SystemExit(f"Android NDK not found ({ndk}); install ndk;27 with sdkmanager")
    bt_dir = sdk / "build-tools"
    builds = sorted(bt_dir.glob("*")) if bt_dir.is_dir() else []
    if not builds:
        raise SystemExit("Android build-tools not found; install build-tools with sdkmanager")
    tools = builds[-1]
    jars = sorted((sdk / "platforms").glob("android-*/android.jar"))
    if not jars:
        raise SystemExit("Android platform android.jar not found; install platforms;android-35")
    android_jar = jars[-1]
    # A JDK: --java-home, $JAVA_HOME, Homebrew's openjdk (the macOS /usr/bin/javac is
    # only a stub that tries to open a browser, so it is never used).
    java_home = Path(args.java_home or os.environ.get("JAVA_HOME") or "/nonexistent")
    if not (java_home / "bin/javac").is_file():
        java_home = None
        for cand in (Path("/opt/homebrew/opt/openjdk"), Path("/usr/local/opt/openjdk")):
            if (cand / "bin/javac").is_file():
                java_home = cand
                break
        if java_home is None:
            javac = shutil.which("javac")
            if javac and Path(javac).resolve().as_posix() not in ("/usr/bin/javac", "/usr/bin/javac-stub"):
                java_home = Path(javac).resolve().parents[1]
        if java_home is None:
            raise SystemExit("JDK not found (pass --java-home or set JAVA_HOME)")
    prebuilt = "darwin-x86_64" if sys.platform == "darwin" else "linux-x86_64"
    host = ndk / "toolchains/llvm/prebuilt" / prebuilt / "bin"
    if not host.is_dir():
        raise SystemExit(f"NDK toolchain not found at {host}")
    return sdk, ndk, host, tools, android_jar, java_home


def ensure_kernel_src():
    # Always refresh: incremental when nothing changed, and picks up engine changes.
    zig = shutil.which("zig") or str(Path.home() / ".local/bin/zig")
    print("==> zig build kernel-src (engine sources and generated data)")
    run(zig, "build", "kernel-src", cwd=ROOT, quiet=True)


def parse_kbuild():
    """Objects (relative paths without .o), per-file flags and the global -D defines from
    Kbuild.clarus. The defines (CLARUS_POLISH, CLARUS_RULE_VM, ...) matter: the engine's sources
    compile differently without them (without CLARUS_RULE_VM the language packs open nothing)."""
    lines = (KS / "Kbuild.clarus").read_text().splitlines()
    objs, flags, defines = [], {}, []
    for i, line in enumerate(lines):
        if line.startswith("CLARUS_CFLAGS"):
            val = line.partition(":=")[2]
            j = i
            while lines[j].rstrip().endswith("\\") and j + 1 < len(lines):
                j += 1
                val += " " + lines[j].rstrip().rstrip("\\")
            defines = [t for t in val.split() if t.startswith("-D")]
    in_objs = False
    for line in lines:
        if line.startswith("CLARUS_OBJS"):
            in_objs = True
            continue
        if in_objs:
            tok = line.strip().rstrip("\\").strip()
            if tok.startswith("$(CLARUS_PREFIX)"):
                path = tok[len("$(CLARUS_PREFIX)"):]
                if path.endswith(".o"):
                    objs.append(path[:-2])
                continue
            if tok == "":
                in_objs = False
                continue
            in_objs = False
        if line.startswith("CFLAGS_$(CLARUS_PREFIX)"):
            key, _, val = line.partition("+=")
            path = key[len("CFLAGS_$(CLARUS_PREFIX)"):].strip()
            if path.endswith(".o"):
                path = path[:-2]
            val = val.replace("$(CLARUS_DIR)", str(KS))
            flags[path] = [a for a in val.split() if a.startswith(("-I", "-D"))]
    return objs, flags, defines


def engine_sources():
    """The hosted (POSIX) engine's C sources: everything Kbuild.clarus lists except the kernel
    port, plus the POSIX thread/dict-file/low-address files from the repository, and the global
    defines."""
    objs, flags, defines = parse_kbuild()
    sources = []
    for o in objs:
        if o.startswith("port/linux-kernel/"):
            continue
        sources.append((o, KS / (o + ".c"), flags.get(o, [])))
    posix_flags = ["-I" + str(KS / "src"), "-I" + str(KS / "include")]
    # Hosted files the kernel build replaces with its own port:
    #   src/base/thread.c, src/base/low32.c  (POSIX threads and low memory)
    #   src/text/dict_file.c                 (clarus_dict_load / clarus_dict_save on a libc FILE)
    for rel in ("src/base/thread.c", "src/base/low32.c", "src/text/dict_file.c"):
        sources.append((rel[:-2], ROOT / rel, posix_flags))
    return sources, defines


def build_native(abi, host, sources, defines, jobs):
    triple = ABIS[abi]
    cc = host / f"{triple}{API}-clang"
    objdir = BUILD / "native" / abi
    shutil.rmtree(objdir, ignore_errors=True)
    objdir.mkdir(parents=True)
    base = [str(cc), "-target", f"{triple}{API}", "-fPIC", "-O2", "-ffp-contract=off",
            "-fvisibility=hidden", "-std=gnu11",
            "-I" + str(KS / "src"), "-I" + str(KS / "include")] + defines
    tasks = []
    objs = []
    for rel, src, extra in sources:
        obj = objdir / (rel + ".o")
        obj.parent.mkdir(parents=True, exist_ok=True)
        tasks.append((base + extra + ["-c", str(src), "-o", str(obj)]))
        objs.append(obj)
    jni_src = HERE / "native" / "clarus_jni.c"
    jni_obj = objdir / "clarus_jni.o"
    tasks.append(([str(cc), "-target", f"{triple}{API}", "-fPIC", "-O2", "-std=gnu11",
                   "-I" + str(ROOT / "include"), "-c", str(jni_src), "-o", str(jni_obj)]))
    objs.append(jni_obj)

    def compile_one(cmd):
        r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        return r.returncode, r.stdout, cmd

    with ThreadPoolExecutor(max_workers=jobs) as pool:
        for rc, out, cmd in pool.map(compile_one, tasks):
            if rc != 0:
                sys.stderr.write(out)
                raise SystemExit(f"compile failed: {' '.join(cmd)}")
    so = objdir / "libclarus.so"
    run(cc, "-target", f"{triple}{API}", "-shared", "-o", so, *objs, "-lm", "-llog", quiet=True)
    run(host / "llvm-strip", "--strip-unneeded", so, quiet=True)
    print(f"    {abi}: {so.stat().st_size // 1024} KB")
    return so


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sdk")
    ap.add_argument("--ndk")
    ap.add_argument("--java-home")
    ap.add_argument("--abis", default="arm64-v8a armeabi-v7a x86_64")
    ap.add_argument("--output", default=str(ROOT / "dist" / "clarus-android.apk"))
    ap.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--keystore", default=str(HERE / "clarus.keystore"))
    args = ap.parse_args()

    sdk, ndk, host, tools, android_jar, java_home = find_tools(args)
    ensure_kernel_src()
    BUILD.mkdir(exist_ok=True)
    java_env = {**os.environ, "JAVA_HOME": str(java_home),
                "PATH": str(java_home / "bin") + os.pathsep + os.environ["PATH"]}

    # ---- native ----
    sources, defines = engine_sources()
    print(f"==> building libclarus.so ({len(sources)} engine sources {defines}) for {args.abis}")
    libs = {}
    for abi in args.abis.split():
        if abi not in ABIS:
            raise SystemExit(f"unknown ABI {abi}")
        libs[abi] = build_native(abi, host, sources, defines, args.jobs)

    # ---- resources ----
    print("==> resources (aapt2)")
    res = BUILD / "res"
    shutil.rmtree(res, ignore_errors=True)
    res.mkdir(parents=True)
    gen = res / "gen"
    gen.mkdir()
    run(tools / "aapt2", "compile", "--dir", HERE / "res", "-o", res / "resources.zip", quiet=True)
    assets = BUILD / "assets"
    assets.mkdir(parents=True, exist_ok=True)
    for name in ("LICENSE", "NOTICE"):
        shutil.copyfile(ROOT / name, assets / name)
    run(tools / "aapt2", "link", "-o", res / "resources.apk", "-I", android_jar,
        "--manifest", HERE / "AndroidManifest.xml", "--java", gen, "-A", assets,
        res / "resources.zip", quiet=True)

    # ---- java -> dex ----
    print("==> java (javac, d8)")
    classes = BUILD / "classes"
    shutil.rmtree(classes, ignore_errors=True)
    classes.mkdir(parents=True)
    java_sources = sorted(str(p) for p in (HERE / "java").rglob("*.java"))
    java_sources += sorted(str(p) for p in gen.rglob("*.java"))
    run(java_home / "bin/javac", "-encoding", "UTF-8", "-source", "11", "-target", "11",
        "-nowarn", "-Xlint:-options", "-classpath", android_jar, "-d", classes, *java_sources,
        env=java_env, quiet=True)
    classes_jar = BUILD / "classes.jar"
    run(java_home / "bin/jar", "cf", classes_jar, "-C", classes, ".", env=java_env, quiet=True)
    dex = BUILD / "dex"
    shutil.rmtree(dex, ignore_errors=True)
    dex.mkdir()
    run(tools / "d8", "--release", "--min-api", API, "--lib", android_jar,
        "--output", dex, classes_jar, env=java_env, quiet=True)

    # ---- package ----
    print("==> packaging and signing")
    unsigned = BUILD / "unsigned.apk"
    with zipfile.ZipFile(res / "resources.apk") as rz, \
            zipfile.ZipFile(unsigned, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as apk:
        for entry in rz.infolist():
            # keep aapt2's storage method (resources.arsc must stay uncompressed)
            apk.writestr(entry, rz.read(entry), compress_type=entry.compress_type)
        apk.write(dex / "classes.dex", "classes.dex")
        for abi, so in libs.items():
            apk.write(so, f"lib/{abi}/libclarus.so")
    aligned = BUILD / "aligned.apk"
    run(tools / "zipalign", "-P", "16", "-f", "4", unsigned, aligned, quiet=True)

    keystore = Path(args.keystore)
    if not keystore.is_file():
        run(java_home / "bin/keytool", "-genkeypair", "-keystore", keystore, "-alias", "clarus",
            "-keyalg", "RSA", "-keysize", "2048", "-validity", "10000",
            "-storepass", "android", "-keypass", "android", "-storetype", "PKCS12",
            "-dname", "CN=Clarus, O=Clarus, C=US", env=java_env, quiet=True)

    out = Path(args.output).resolve()
    out.parent.mkdir(parents=True, exist_ok=True)
    run(tools / "apksigner", "sign", "--ks", keystore, "--ks-key-alias", "clarus",
        "--ks-pass", "pass:android", "--key-pass", "pass:android", "--out", out, aligned,
        env=java_env, quiet=True)
    run(tools / "apksigner", "verify", out, env=java_env, quiet=True)
    print(f"done: {out} ({out.stat().st_size // 1024} KB)")

    # A tiny badging printout is useful on a phone.
    try:
        info = run(tools / "aapt2", "dump", "badging", out, quiet=True)
        for line in info.splitlines():
            if line.startswith(("package:", "sdkVersion:", "targetSdkVersion:")):
                print("   ", line)
    except SystemExit:
        pass

if __name__ == "__main__":
    main()
