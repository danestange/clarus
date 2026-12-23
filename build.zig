//! The build of Clarus: the library, the command-line program, the developer tools and the host
//! tools, every language, and every test, on any host Zig runs on and for any target Zig can build,
//! UEFI firmware included. docs/DESIGN.md describes what is built and why.
//!
//!     zig build                            the library and programs, for the host
//!     zig build test                       build and run every test
//!     zig build rules                      explain the selected language bundle in zig-out/rules.txt
//!     zig build size-inputs                copy verified packs, their report and the library to zig-out/size/
//!     zig build -Doptimize=ReleaseSmall    a release build (the size-optimised engine)
//!     zig build -Dlangs="enus engb"        the languages of the build, the first the default
//!     zig build -Deci                      the deprecated ECI compatibility library as well
//!     zig build -Dsanitize=thread          under ThreadSanitizer (or undefined: UBSan)
//!     zig build -Dtarget=x86_64-windows    a Windows build: clarus.dll, clarus.exe, the tools
//!     zig build -Dtarget=x86_64-uefi -Dlibc-include=DIR
//!                                          the static library alone, for UEFI firmware
//!     zig build dist                       the package of the target (a .zip for Windows,
//!                                          a .tar.gz with its installer for Linux)
//!     zig build nvda-addon                 the NVDA add-on: clarus.dll of every Windows architecture
//!     zig build speechd -Dspeechd=PREFIX   the Speech Dispatcher module, against an installation
//!
//! The lists of files are not kept here but found: every .c of the core's directories, of
//! tools/gen, tools/dev, src/levels and lang/<tag>/src, every test, every fixture pack. A language
//! joins the build by having lang/<tag>/module.zon, which says which family directories it shares.
//! What is read of the tree to find them is declared to Zig's cache, so a file added or removed
//! is seen on the next build.
//!
//! Every C file is compiled with the flags that decide what the engine computes (-std=c11,
//! -ffp-contract=off), so the audio is the same sample for sample on every target and in every
//! optimisation mode.
//!
//! A target without a C library (UEFI) has none for Zig to compile against: -Dlibc-include names
//! the directory of the standard headers the embedder's own C library provides, and the program the
//! library is linked into provides the functions (docs/DESIGN.md lists what the core uses).

const std = @import("std");
const Build = std.Build;
const LazyPath = Build.LazyPath;
const fatal = std.process.fatal;

/// The languages a full build has, in the order eciGetAvailableLanguages answers; the first is the
/// default. A build has those of them that have a lang/<tag>/module.zon.
const lang_order: []const []const u8 = &.{
    "enus", "engb", "dede", "eses", "esus", "frfr", "frca", "itit",
    "plpl", "jajp", "fifi", "ptbr", "kokr", "zhcn", "zhtw",
};

/// The directories of the engine core: everything below the public interfaces. src/levels is
/// for the developer tools and the tests, src/api the public interface, src/eci the deprecated
/// ECI layer.
const core_dirs: []const []const u8 = &.{
    "src/base", "src/seam", "src/synth", "src/resample", "src/pack", "src/units",
    "src/utt",  "src/lang", "src/text",  "src/model",    "src/ssml", "src/engine",
};

/// The warnings every C file of the tree is held to; -Dwerror makes them errors.
const warnings: []const []const u8 = &.{
    "-Wall",               "-Wextra",              "-Wpedantic", "-Wshadow",
    "-Wstrict-prototypes", "-Wmissing-prototypes", "-Wvla",
};

/// What the build is watched by, beyond the checks Zig's own modes make.
const Sanitize = enum {
    /// Zig's default for the optimisation mode (UBSan in debug and safe builds).
    none,
    /// ThreadSanitizer.
    thread,
    /// UndefinedBehaviorSanitizer in full, whatever the mode.
    undefined,
};

/// How the C of the target build is compiled: what every module of it shares.
const Config = struct {
    target: Build.ResolvedTarget,
    optimize: std.lang.Optimize,
    sanitize: Sanitize,
    werror: bool,
    procedural: bool = false,
    style: ?LazyPath = null,
    fuse_rules: bool = false,
    /// The C library's headers, for a target without a C library (UEFI).
    libc_include: ?LazyPath = null,
    /// The flags of every C file of the target build.
    flags: []const []const u8,

    fn os(config: Config) std.Target.Os.Tag {
        return config.target.result.os.tag;
    }

    /// Whether the target has an operating system, and so programs, a shared library and tests.
    fn hasOs(config: Config) bool {
        return config.os() != .uefi and config.os() != .freestanding;
    }

    fn exe(config: Config) []const u8 {
        return config.target.result.exeFileExt();
    }

    /// Whether Zig links its UndefinedBehaviorSanitizer runtime into the shared libraries: when
    /// the C's checks are full, under -Dsanitize=undefined and in a debug build (whose default
    /// they are; ReleaseSafe's only trap, and need no runtime).
    fn ubsanRuntime(config: Config) bool {
        return config.sanitize == .undefined or config.optimize == .debug;
    }
};

pub fn build(b: *Build) void {
    const target = b.standardTargetOptions(.{});
    // Plain, so that a program depending on the package chooses the mode.
    const optimize = b.standardOptimizeOption(.{});
    const langs_option = b.option(
        []const u8,
        "langs",
        "Languages to build, space-separated tags, the first the default (default: every language)",
    );
    const libc_include = b.option(
        LazyPath,
        "libc-include",
        "Directory of the C library's headers, for a target without one (UEFI)",
    );
    const eci = b.option(
        bool,
        "eci",
        "Build the deprecated ECI compatibility library (include/eci.h) and its tests",
    ) orelse false;
    const sanitize = b.option(
        Sanitize,
        "sanitize",
        "Build under a sanitizer: thread or undefined (default: Zig's checks for the mode)",
    ) orelse .none;
    const werror = b.option(bool, "werror", "Make every warning an error") orelse false;
    const speechd_prefix = b.option(
        LazyPath,
        "speechd",
        "Prefix of the Speech Dispatcher installation the module is built against",
    );
    const addon_version = b.option(
        []const u8,
        "nvda-addon-version",
        "Version of the NVDA add-on, numbers and dots (default: the library's version)",
    );

    const langs = if (langs_option) |list| splitWords(b, list) else defaultLangs(b);
    if (langs.len == 0) fatal("no language to build: no lang/<tag>/module.zon", .{});
    for (langs) |lang| {
        if (!exists(b, treePath(b, &.{ "lang", lang, "module.zon" })))
            fatal("{s} is not a language of this tree (no lang/{s}/module.zon)", .{ lang, lang });
    }

    const os = target.result.os.tag;
    if ((os == .uefi or os == .freestanding) and libc_include == null) {
        fatal("a {t} build has no C library: name its headers with -Dlibc-include", .{os});
    }

    const fuse_rules = b.option(bool, "fuse-rules", "Combine compatible answers and diagnostic maps (default on for ReleaseSmall rules)");
    const config: Config = .{
        .style = b.option(LazyPath, "style", "Compile an optional performance program for all selected languages"),
        .fuse_rules = fuse_rules orelse (optimize == .small),
        .procedural = b.option(bool, "procedural", "Try verified handwritten speech rules") orelse false,
        .target = target,
        .optimize = optimize,
        .sanitize = sanitize,
        .werror = werror,
        .libc_include = libc_include,
        .flags = coreFlags(b, target.result, optimize, sanitize, werror),
    };
    const version = libraryVersion(b);

    const host = Host.create(b, werror);
    host.install(b, b.getInstallStep());
    host.install(b, b.step("host", "The host tools alone: the data compiler and the table generators"));
    const sizes = b.step("size-inputs", "Verify and collect the inputs for the release size check in size/");
    const generated = generate(b, host, langs, config, sizes);
    addKernelSource(b, b.step(
        "kernel-src",
        "The engine's sources for a Linux kernel build (Kbuild), generated ones included, in kernel-src/",
    ), langs, generated);

    // Linking two archives does not combine their members. Compile the public
    // API and engine in one module so a consumer only needs the installed file.
    const static_module = coreModule(b, config, langs, generated.sources, false, .archive);
    addApiSources(b, static_module, config, .static);
    const static = b.addLibrary(.{ .linkage = .static, .name = "clarus-static", .root_module = static_module });
    static.installHeader(b.path("include/clarus.h"), "clarus.h");
    b.installArtifact(static);

    // The static library alone, for a target whose programs cannot run on the build host (iOS,
    // Android): `zig build static -Dtarget=aarch64-ios.16.0` leaves zig-out/lib/libclarus-static.a.
    const static_step = b.step("static", "The static library alone, zig-out/lib/libclarus-static.a");
    static_step.dependOn(&b.addInstallArtifact(static, .{}).step);

    const test_step = b.step("test", "Build and run every test");
    const selfhash_step = b.step(
        "test-selfhash",
        "Check every session of tests/corpus against its hashes in tests/selfhash",
    );
    const dist_step = b.step("dist", "The package of the target: clarus.zip or clarus-linux.tar.gz");
    const nightly = b.addRunArtifact(distTool(b));
    nightly.setCwd(b.path("."));
    nightly.addArg("nightly");
    nightly.addPassthruArgs();
    b.step("nightly", "Print the version or gather the nightly packages").dependOn(&nightly.step);
    const speechd_step = b.step("speechd", "The Speech Dispatcher output module, sd_clarus");
    const nvda_step = b.step("nvda-addon", "The NVDA add-on, with clarus.dll for x86, x64 and ARM64");
    const nvda_test_step = b.step("test-nvda", "Run the NVDA driver's test against the add-on");

    if (!config.hasOs()) {
        const why = b.fmt("a {t} build has the static library alone", .{os});
        for ([_]*Build.Step{ test_step, selfhash_step, dist_step, speechd_step, sizes }) |step| {
            step.dependOn(&b.addFail(why).step);
        }
        _ = nvdaAddon(b, nvda_step, host, langs, generated, version, addon_version);
        nvda_test_step.dependOn(&b.addFail(why).step);
        return;
    }

    const core = addCore(b, config, langs, generated.sources, eci);
    const shared = addInterface(b, core, config);
    sizes.dependOn(&b.addInstallFile(shared.getEmittedBin(), "size/library").step);
    shared.installHeader(b.path("include/clarus.h"), "clarus.h");
    b.installArtifact(shared);
    // eci.h declares the 72 functions __stdcall and dllexport, and on 32-bit Windows a __stdcall
    // name is exported decorated (_eciNew@0); a library exporting exactly the undecorated names
    // needs a linker that takes the decoration off (GNU ld's --kill-at), which Zig's does not.
    if (eci and os == .windows and target.result.cpu.arch == .x86) {
        b.getInstallStep().dependOn(&b.addFail(
            "-Deci: a 32-bit Windows eci.dll would export decorated names (eciNew@0), " ++
                "which callers do not ask for; build the ECI library for x64 or ARM64",
        ).step);
        test_step.dependOn(b.getInstallStep());
        return;
    }
    const eci_lib: ?*Build.Step.Compile = if (eci) addEci(b, core, config) else null;
    if (eci_lib) |lib| b.installArtifact(lib);

    const stage_core = b.addLibrary(.{
        .linkage = .static,
        .name = "clarus-stage-core",
        .root_module = coreModule(b, config, langs, generated.sources, eci, .trace),
    });
    const programs = addPrograms(b, core, stage_core, shared, eci_lib, config);
    const checkers = addCheckers(b);

    const speechd = addSpeechd(b, shared, config, speechd_prefix);
    if (speechd) |module| {
        const install = b.addInstallArtifact(module, .{
            .dest_dir = .{ .override = .{ .custom = "libexec/speech-dispatcher-modules" } },
        });
        speechd_step.dependOn(&install.step);
    } else |err| speechd_step.dependOn(&b.addFail(speechdWhy(err)).step);
    const dist = addDist(b, programs, shared, eci_lib, speechd, host, generated, config, version);
    dist_step.dependOn(dist.step);

    const extras: TestExtras = .{
        .speechd = speechd catch null,
        .linux_package = dist.linux_package,
    };
    const selfhash = addTestRun(b, programs, shared, eci_lib, host, checkers, extras, config);
    addTest(b, selfhash, "tests/selfhash/t_selfhash.zig", addZigTest(b, "tests/selfhash/t_selfhash.zig"));
    selfhash_step.dependOn(&selfhash.step);
    const all = addTestRun(b, programs, shared, eci_lib, host, checkers, extras, config);
    addNvdaLayout(b, all, config.target, if (config.os() == .windows) archName(config) else "");
    // A few format tests construct retired binary trees by hand. Keep
    // the compatibility reader out of the installed engine and tools.
    const compat = b.addLibrary(.{
        .linkage = .static,
        .name = "clarus-test-compat",
        .root_module = coreModule(b, config, langs, generated.sources, eci, .compat),
    });
    addTests(b, all, core, compat, shared, eci_lib, programs, checkers, config);
    test_step.dependOn(&all.step);

    // The driver's test, run on the add-on's own clarus.dll in every Python it is given
    // (CLARUS_WINPYTHON32, CLARUS_WINPYTHON64 and CLARUS_WINPYTHONARM64).
    if (nvdaAddon(b, nvda_step, host, langs, generated, version, addon_version)) |addon| {
        const nvda = addTestRun(b, programs, shared, eci_lib, host, checkers, extras, config);
        put(b, nvda, "nvda/clarus.nvda-addon", addon);
        if (config.os() == .windows) {
            for (nvda_archs) |arch| {
                const layout_target = if (std.mem.eql(u8, arch.name, archName(config)))
                    config.target
                else
                    b.resolveTargetQuery(arch.query);
                addNvdaLayout(b, nvda, layout_target, arch.name);
            }
        } else {
            addNvdaLayout(b, nvda, config.target, "");
        }
        addTest(b, nvda, "tests/nvda/t_driver.zig", addZigTest(b, "tests/nvda/t_driver.zig"));
        nvda_test_step.dependOn(&nvda.step);
    }
}

/// The flags of every C file of the target build: the language standard, no fused multiply-add
/// (so that the few computations in double give the same integers on every target), the
/// warnings, and what the target and the sanitizer need.
fn coreFlags(
    b: *Build,
    target: std.Target,
    optimize: std.lang.Optimize,
    sanitize: Sanitize,
    werror: bool,
) []const []const u8 {
    const arena = b.graph.arena;
    var flags: std.ArrayList([]const u8) = .empty;
    flags.appendSlice(arena, &.{
        "-std=c11",
        "-D_POSIX_C_SOURCE=200809L",
        "-ffp-contract=off",
        "-fvisibility=hidden",
    }) catch @panic("OOM");
    // Let the linker discard unused C functions and data. Omit unwind
    // metadata and frame pointers only in size-optimized ELF builds
    // where sanitizers do not need stack traces.
    if (optimize == .small and sanitize == .none and target.ofmt == .elf) {
        flags.appendSlice(arena, &.{
            "-ffunction-sections",
            "-fdata-sections",
            "-fno-asynchronous-unwind-tables",
            "-fno-unwind-tables",
            "-fomit-frame-pointer",
        }) catch @panic("OOM");
    }
    flags.appendSlice(arena, warnings) catch @panic("OOM");
    if (werror) flags.append(arena, "-Werror") catch @panic("OOM");
    // The budget of a stack frame, which the sanitizers enlarge (and Zig's debug and safe modes
    // compile C with UBSan). A sanitizer is named in the source for what has to know: a thread's
    // stack is four times as large under one (base/thread.h), and the test of the sanitizers
    // expects its fault caught (tests/unit/t_base_sanitize.c).
    switch (sanitize) {
        .none => if (optimize == .fast or optimize == .small) {
            flags.append(arena, "-Wframe-larger-than=8192") catch @panic("OOM");
        },
        .thread => flags.append(arena, "-DCLARUS_SANITIZE_THREAD") catch @panic("OOM"),
        .undefined => flags.append(arena, "-DCLARUS_SANITIZE_UNDEFINED") catch @panic("OOM"),
    }
    switch (target.os.tag) {
        // Zig compiles C for UEFI as for Windows, which defines _WIN32. The calling convention
        // and object format are Windows', the system is not: so _WIN32 is undefined and __UEFI__
        // defined, as clang's own UEFI target does, which selects port/uefi. Firmware has no
        // stack protector guard, and no __chkstk: a stack in firmware is memory committed in
        // full, with no guard page for a large frame to be probed past.
        .uefi => flags.appendSlice(arena, &.{
            "-U_WIN32",
            "-U_WIN64",
            "-D__UEFI__=1",
            "-fno-stack-protector",
            "-mno-stack-arg-probe",
        }) catch @panic("OOM"),
        .windows => {
            flags.append(arena, "-DWIN32_LEAN_AND_MEAN") catch @panic("OOM");
            // IEEE double, never the x87's extended registers, and a stack realigned where a
            // thread the system started gives four bytes only.
            if (target.cpu.arch == .x86) flags.appendSlice(arena, &.{
                "-msse2",
                "-mfpmath=sse",
                "-mstackrealign",
            }) catch @panic("OOM");
        },
        else => {},
    }
    return flags.items;
}

/// A module for C with the include path every file of the tree is compiled with (include/ and
/// src/, and port/win32 or port/uefi in a Windows or UEFI build), the C library when the target
/// has one, and the sanitizer of the build.
fn createModule(b: *Build, config: Config) *Build.Module {
    const module = createPublicModule(b, config);
    if (config.style != null) module.addCMacro("CLARUS_STYLE", "1");
    module.addCMacro("CLARUS_RULE_VM", "1");
    if (config.procedural) module.addCMacro("CLARUS_PROCEDURAL", "1");
    module.addIncludePath(b.path("src"));
    // The platform's half of base/thread.h.
    switch (config.os()) {
        .windows => module.addIncludePath(b.path("port/win32")),
        .uefi => module.addIncludePath(b.path("port/uefi")),
        else => {},
    }
    return module;
}

/// A module for a program over the public interface alone (cli/, tests/api, tests/eci): it sees
/// include/ and nothing of src/.
fn createPublicModule(b: *Build, config: Config) *Build.Module {
    const module = b.createModule(.{
        .target = config.target,
        .optimize = config.optimize,
        .link_libc = config.hasOs(),
        .sanitize_thread = if (config.sanitize == .thread) true else null,
        .sanitize_c = if (config.sanitize == .undefined) .full else null,
    });
    module.addIncludePath(b.path("include"));
    if (config.libc_include) |dir| module.addSystemIncludePath(dir);
    return module;
}

/// The two files of src/base that are a platform's: threads, and memory below 4 GiB for the ECI
/// layer. Windows has port/win32's in their place; UEFI has port/uefi's threads and no low memory.
fn isPlatformFile(path: []const u8) bool {
    return std.mem.eql(u8, path, "src/base/thread.c") or std.mem.eql(u8, path, "src/base/low32.c");
}

/// The engine core: the core's directories, the platform's files, the languages and the generated
/// sources, as a static library that the libraries, the developer tools and the unit tests link.
fn addCore(
    b: *Build,
    config: Config,
    langs: []const []const u8,
    generated: []const LazyPath,
    eci: bool,
) *Build.Step.Compile {
    const module = coreModule(b, config, langs, generated, eci, .engine);
    return b.addLibrary(.{ .linkage = .static, .name = "clarus-core", .root_module = module });
}

fn coreModule(
    b: *Build,
    config: Config,
    langs: []const []const u8,
    generated: []const LazyPath,
    eci: bool,
    mode: enum { engine, archive, trace, compat },
) *Build.Module {
    const arena = b.graph.arena;
    const module = createModule(b, config);
    // The core goes into a shared library too.
    module.pic = true;

    var sources: std.ArrayList([]const u8) = .empty;
    for (core_dirs) |dir| {
        for (cFiles(b, dir)) |source| {
            // src/base's own files are empty in a Windows build, which has port/win32's.
            if (config.os() == .uefi and isPlatformFile(source)) continue;
            // Only the stage drivers record individual decisions. All
            // other objects have identical flags and share the compiler cache.
            const pitch = std.mem.eql(u8, source, "src/model/pitch.c");
            const phones = std.mem.eql(u8, source, "src/model/realise.c");
            if (mode == .compat and isAny(source, &.{ "src/pack/clm.c", "src/pack/filter.c" })) {
                const flags = std.mem.concat(arena, []const u8, &.{ config.flags, &.{"-DCLARUS_LEGACY_TEST"} }) catch @panic("OOM");
                module.addCSourceFile(.{ .file = b.path(source), .flags = flags });
                continue;
            }
            if (mode == .trace and (pitch or phones)) {
                const trace = if (pitch) "-DCLARUS_TRACE_HEIGHTS" else "-DCLARUS_TRACE_SEGMENTS";
                const flags = std.mem.concat(arena, []const u8, &.{ config.flags, &.{trace} }) catch
                    @panic("OOM");
                module.addCSourceFile(.{ .file = b.path(source), .flags = flags });
                continue;
            }
            sources.append(arena, source) catch @panic("OOM");
        }
    }
    switch (config.os()) {
        .uefi => sources.append(arena, "port/uefi/thread_uefi.c") catch @panic("OOM"),
        .windows => {
            sources.appendSlice(arena, &.{
                "port/win32/thread_win32.c",
                "port/win32/low32_win32.c",
            }) catch @panic("OOM");
            // The ECI layer calls a caller's callback through a thunk that keeps the stack
            // pointer across the call, so both __stdcall and __cdecl callbacks return with an
            // intact stack (port/win32/t_thunk.c holds it on its own).
            if (config.target.result.cpu.arch == .x86 and eci) {
                sources.append(arena, "port/win32/callback_win32.c") catch @panic("OOM");
            }
        },
        else => {},
    }
    module.addCSourceFiles(.{ .files = sources.items, .flags = config.flags });

    // A language's own sources find the headers of the directories it shares by bare name, so
    // they are compiled with those directories on the include path; a shared directory's sources
    // find theirs beside them, and are compiled once however many languages share them.
    var shared_done: std.StringArrayHashMapUnmanaged(void) = .empty;
    // The front ends apply many small tests to short strings. Inlining
    // them at every use and vectorizing short loops both increase code
    // size. Leave the DSP and pack readers on the ordinary settings.
    var language_flags = config.flags;
    if (config.optimize == .small and config.sanitize == .none and config.target.result.ofmt == .elf) {
        const small = [_][]const u8{ "-finline-hint-functions", "-fno-vectorize" };
        // One text section per front-end source file keeps the extra
        // helpers from inflating the installed archive's section tables.
        // The shared link still discards individual unused functions.
        const archive = [_][]const u8{"-fno-function-sections"};
        language_flags = std.mem.concat(arena, []const u8, &.{
            config.flags, &small, if (mode == .archive) &archive else &.{},
        }) catch @panic("OOM");
    }
    for (langs) |lang| {
        if (std.mem.eql(u8, lang, "plpl")) {
            module.addCMacro("CLARUS_POLISH", "1");
            module.addCSourceFiles(.{ .files = cFiles(b, "lang/plpl/model"), .flags = language_flags });
        }
        const shared = sharedDirs(b, lang);
        var lang_flags: std.ArrayList([]const u8) = .empty;
        lang_flags.appendSlice(arena, language_flags) catch @panic("OOM");
        for (shared) |dir| {
            const include = b.root.joinString(arena, treePath(b, &.{ "lang", dir, "src" })) catch
                @panic("OOM");
            lang_flags.append(arena, b.fmt("-I{s}", .{include})) catch @panic("OOM");
        }
        module.addCSourceFiles(.{
            .files = cFiles(b, treePath(b, &.{ "lang", lang, "src" })),
            .flags = lang_flags.items,
        });
        for (shared) |dir| {
            if ((shared_done.getOrPut(arena, dir) catch @panic("OOM")).found_existing) continue;
            module.addCSourceFiles(.{
                .files = cFiles(b, treePath(b, &.{ "lang", dir, "src" })),
                .flags = language_flags,
            });
        }
    }
    for (generated) |file| module.addCSourceFile(.{ .file = file, .flags = config.flags });

    return module;
}

fn addApiSources(b: *Build, module: *Build.Module, config: Config, linkage: std.lang.LinkMode) void {
    const define = switch (linkage) {
        // CLARUS_API is dllexport while the library is compiled, the visible symbols elsewhere.
        .dynamic => "-DCLARUS_BUILDING_LIBRARY",
        // No dllimport: the engine is linked into the program (include/clarus.h).
        .static => "-DCLARUS_STATIC",
    };
    const flags = std.mem.concat(b.graph.arena, []const u8, &.{ config.flags, &.{define} }) catch
        @panic("OOM");
    module.addCSourceFiles(.{ .files = cFiles(b, "src/api"), .flags = flags });
}

/// Zig's -fsanitize-thread links a private TSan runtime into an ELF shared library. Its
/// initialisation collides with the executable's shadow memory. Instrument the library's C
/// with Clang and resolve its __tsan_* calls against the executable, just like the core's.
fn sharedCompileConfig(b: *Build, config: Config) Config {
    if (config.sanitize != .thread or config.target.result.ofmt != .elf) return config;
    var shared = config;
    shared.sanitize = .none;
    shared.flags = std.mem.concat(b.graph.arena, []const u8, &.{ config.flags, &.{"-fsanitize=thread"} }) catch
        @panic("OOM");
    return shared;
}

/// The shared public interface over the engine core.
fn addInterface(b: *Build, core: *Build.Step.Compile, config: Config) *Build.Step.Compile {
    const compile_config = sharedCompileConfig(b, config);
    const module = createModule(b, compile_config);
    addApiSources(b, module, compile_config, .dynamic);
    module.linkLibrary(core);
    if (config.os() == .windows) {
        module.addWin32ResourceFile(.{ .file = b.path("port/win32/clarus.rc") });
    }
    const lib = b.addLibrary(.{
        .linkage = .dynamic,
        .name = "clarus",
        .root_module = module,
        .version = .{ .major = 1, .minor = 0, .patch = 0 },
    });
    sharedLinkage(b, lib, config, "src/api/exports.txt", "CLARUS_1");
    return lib;
}

/// What a shared library of the tree is linked with: exactly the names of its export list visible
/// (a version script on ELF; on Windows the dllexport of CLARUS_API or ECI's header does it), every
/// symbol resolved at link time, and in a release build no unused section and no symbol table.
fn sharedLinkage(
    b: *Build,
    lib: *Build.Step.Compile,
    config: Config,
    exports: []const u8,
    node: ?[]const u8,
) void {
    if (config.target.result.ofmt == .elf) {
        const scripts = b.addWriteFiles();
        lib.setVersionScript(scripts.add(
            b.fmt("{s}.map", .{lib.name}),
            versionScript(b, exports, node),
        ));
        // A sanitizer's runtime is resolved when the program starts.
        lib.link_z_defs = config.sanitize == .none;
    } else if (config.os() == .macos) {
        lib.install_name = b.fmt("@rpath/lib{s}.1.dylib", .{lib.name});
    }
    if (config.optimize != .debug) {
        lib.link_gc_sections = true;
        lib.root_module.strip = true;
    }
}

/// The linker version script that makes exactly the names of an export list visible: unversioned,
/// or in version node `node`.
fn versionScript(b: *Build, exports: []const u8, node: ?[]const u8) []const u8 {
    const arena = b.graph.arena;
    var out: std.ArrayList(u8) = .empty;
    out.print(arena, "/* generated by build.zig from {s}; do not edit */\n{s}{s}{{\n  global:\n", .{
        exports,
        node orelse "",
        if (node != null) " " else "",
    }) catch @panic("OOM");
    for (exportNames(b, exports)) |name| out.print(arena, "    {s};\n", .{name}) catch @panic("OOM");
    out.appendSlice(arena, "  local:\n    *;\n};\n") catch @panic("OOM");
    return out.items;
}

/// The names of an export list: one a line, '#' comments and blank lines left out, a name ending
/// at the first blank.
fn exportNames(b: *Build, path: []const u8) []const []const u8 {
    var names: std.ArrayList([]const u8) = .empty;
    var lines = std.mem.tokenizeAny(u8, readFile(b, path), "\r\n");
    while (lines.next()) |line| {
        const trimmed = std.mem.trim(u8, line, " \t");
        if (trimmed.len == 0 or trimmed[0] == '#') continue;
        const end = std.mem.findAny(u8, trimmed, " \t") orelse trimmed.len;
        names.append(b.graph.arena, trimmed[0..end]) catch @panic("OOM");
    }
    return names.items;
}

/// The deprecated ECI compatibility layer (-Deci), over the core: libeci.so.1 exporting the 72
/// names of src/eci/exports.txt, or eci.dll with its version resource and eci.ini beside it.
fn addEci(b: *Build, core: *Build.Step.Compile, config: Config) *Build.Step.Compile {
    const compile_config = sharedCompileConfig(b, config);
    const module = createModule(b, compile_config);
    var flags: std.ArrayList([]const u8) = .empty;
    flags.appendSlice(b.graph.arena, compile_config.flags) catch @panic("OOM");
    flags.append(b.graph.arena, "-DECI_BUILDING_LIBRARY") catch @panic("OOM");
    if (config.os() == .windows and config.target.result.cpu.arch == .x86) {
        // The layer says CLARUS_CALL_CALLBACK; here is what it means on 32 bits.
        const header = b.root.joinString(b.graph.arena, "port/win32/clarus_callback_win32.h") catch
            @panic("OOM");
        flags.appendSlice(b.graph.arena, &.{ "-include", header }) catch @panic("OOM");
    }
    module.addCSourceFiles(.{ .files = cFiles(b, "src/eci"), .flags = flags.items });
    module.linkLibrary(core);
    // The layer pins itself with dlopen (src/eci/instance.c), which is libdl's before glibc 2.34.
    if (config.os() == .linux) module.linkSystemLibrary("dl", .{});
    if (config.os() == .windows) {
        module.addWin32ResourceFile(.{
            .file = b.path("port/win32/eci.rc"),
            .include_paths = &.{ b.path("include"), b.path("port/win32") },
        });
        b.getInstallStep().dependOn(&b.addInstallBinFile(b.path("port/win32/eci.ini"), "eci.ini").step);
    }
    const lib = b.addLibrary(.{
        .linkage = .dynamic,
        .name = "eci",
        .root_module = module,
        .version = .{ .major = 1, .minor = 0, .patch = 0 },
    });
    sharedLinkage(b, lib, config, "src/eci/exports.txt", null);
    lib.installHeader(b.path("include/eci.h"), "eci.h");
    return lib;
}

const Programs = struct {
    /// clarus, over the shared library.
    cli: *Build.Step.Compile,
    /// clarus-events (-Deci), over the ECI library.
    events: ?*Build.Step.Compile,
    /// Every program of tools/dev, the stage driver among them, over the core.
    tools: []const *Build.Step.Compile,
    /// The level files the tools and the unit tests link (src/levels).
    levels: *Build.Step.Compile,
};

/// The programs: the command-line program over the shared library (finding it beside itself or in
/// ../lib), clarus-events over the ECI library, and the developer tools, which reach below the
/// public interface through src/levels and the core.
fn addPrograms(
    b: *Build,
    core: *Build.Step.Compile,
    stage_core: *Build.Step.Compile,
    shared: *Build.Step.Compile,
    eci_lib: ?*Build.Step.Compile,
    config: Config,
) Programs {
    const cli = addProgram(b, config, .{
        .name = "clarus-cli",
        .source = "cli/clarus.c",
        .lib = shared,
        .public = true,
    });
    if (config.target.result.ofmt == .elf) cli.root_module.addRPathSpecial("$ORIGIN:$ORIGIN/../lib");
    // The library is the artifact "clarus", so the program is "clarus-cli", installed as clarus.
    b.getInstallStep().dependOn(&b.addInstallArtifact(cli, .{
        .dest_sub_path = b.fmt("clarus{s}", .{config.exe()}),
    }).step);

    var events: ?*Build.Step.Compile = null;
    if (eci_lib) |lib| {
        const program = addProgram(b, config, .{
            .name = "clarus-events",
            .source = "cli/eci/clarus-events.c",
            .lib = lib,
            .public = true,
        });
        if (config.target.result.ofmt == .elf) program.root_module.addRPathSpecial("$ORIGIN:$ORIGIN/../lib");
        b.installArtifact(program);
        events = program;
    }

    const levels = addLevels(b, config);
    var tools: std.ArrayList(*Build.Step.Compile) = .empty;
    for (cFiles(b, "tools/dev")) |source| {
        const name = std.fs.path.stem(source);
        const driver = std.mem.eql(u8, name, "clarus-stage") or std.mem.eql(u8, name, "clarus-feat");
        const tool = addProgram(b, config, .{
            .name = name,
            .source = source,
            .lib = if (driver) stage_core else core,
            .levels = levels,
        });
        if (driver) {
            tool.root_module.addCMacro("CLARUS_TRACE_HEIGHTS", "1");
            tool.root_module.addCMacro("CLARUS_TRACE_SEGMENTS", "1");
        }
        b.getInstallStep().dependOn(&b.addInstallArtifact(tool, .{
            .dest_dir = .{ .override = .{ .custom = "tools" } },
        }).step);
        tools.append(b.graph.arena, tool) catch @panic("OOM");
    }
    return .{ .cli = cli, .events = events, .tools = tools.items, .levels = levels };
}

/// The level files the developer tools and the tests use (src/levels).
fn addLevels(b: *Build, config: Config) *Build.Step.Compile {
    const module = createModule(b, config);
    module.addCSourceFiles(.{ .files = cFiles(b, "src/levels"), .flags = programFlags(b, config) });
    return b.addLibrary(.{ .linkage = .static, .name = "clarusdev", .root_module = module });
}

/// The flags of a program and of the level files: the library's, and on Windows the header of the
/// POSIX functions they use that the C library lacks (port/win32/clarus_posix_compat.h).
fn programFlags(b: *Build, config: Config) []const []const u8 {
    if (config.os() != .windows) return config.flags;
    const arena = b.graph.arena;
    const compat = b.root.joinString(arena, "port/win32/clarus_posix_compat.h") catch
        @panic("OOM");
    return std.mem.concat(arena, []const u8, &.{ config.flags, &.{ "-include", compat } }) catch
        @panic("OOM");
}

const ProgramOptions = struct {
    name: []const u8,
    source: []const u8,
    /// The library it is linked against: the shared library, the ECI library or the core.
    lib: *Build.Step.Compile,
    /// The level files, for a developer tool or a unit test, which reach below the interface.
    levels: ?*Build.Step.Compile = null,
    /// Whether to put port/win32/clarus_posix_compat.h in front of it on Windows.
    compat: bool = true,
    /// Whether it is a program over the public interface, which sees include/ alone.
    public: bool = false,
};

/// A program of one source file over a library of the tree.
fn addProgram(b: *Build, config: Config, options: ProgramOptions) *Build.Step.Compile {
    const module = if (options.public) createPublicModule(b, config) else createModule(b, config);
    module.addCSourceFile(.{
        .file = b.path(options.source),
        .flags = if (options.compat) programFlags(b, config) else config.flags,
    });
    if (options.levels) |levels| module.linkLibrary(levels);
    // linkLibrary adds a cache RPATH for an ELF shared library even with
    // each_lib_rpath disabled. Link the file and use the explicit paths below.
    if ((config.target.result.ofmt == .elf or config.os() == .macos) and options.public)
        module.addObjectFile(options.lib.getEmittedBin())
    else
        module.linkLibrary(options.lib);
    const exe = b.addExecutable(.{
        .name = options.name,
        .root_module = module,
        .win32_manifest = windowsManifest(b, config),
    });
    // No directory of the build machine is written into a program; an installed one finds its
    // library by $ORIGIN, and a test by the runner's library path.
    exe.each_lib_rpath = false;
    if (config.os() == .macos and options.public) {
        module.addRPathSpecial("@loader_path");
        module.addRPathSpecial("@loader_path/../lib");
    }
    return exe;
}

/// The manifest of every Windows program (port/win32/clarus.manifest): run as whoever starts it,
/// never taken for an installer.
fn windowsManifest(b: *Build, config: Config) ?LazyPath {
    return if (config.os() == .windows) b.path("port/win32/clarus.manifest") else null;
}

/// The host's half of the build: the data compiler and the table generators, installed under
/// host/.
const Host = struct {
    datac: *Build.Step.Compile,
    generators: []const *Build.Step.Compile,

    fn create(b: *Build, werror: bool) Host {
        const arena = b.graph.arena;
        var flag_list: std.ArrayList([]const u8) = .empty;
        flag_list.appendSlice(arena, &.{
            "-std=c11",
            "-D_POSIX_C_SOURCE=200809L",
            "-ffp-contract=off",
            "-DCLARUS_HOST_TOOL",
        }) catch @panic("OOM");
        flag_list.appendSlice(arena, warnings) catch @panic("OOM");
        if (werror) flag_list.append(arena, "-Werror") catch @panic("OOM");
        const flags = flag_list.items;
        const config: Config = .{
            .target = b.graph.host,
            .optimize = .fast,
            .sanitize = .none,
            .werror = werror,
            .flags = flags,
        };

        // The data compiler's back ends, one tools/datac/kind_<name>.c each, listed for its
        // dispatch table.
        var kinds: std.ArrayList(u8) = .empty;
        kinds.appendSlice(arena, "/* generated by build.zig from tools/datac/kind_*.c; do not edit */\n") catch
            @panic("OOM");
        for (cFiles(b, "tools/datac")) |source| {
            const name = std.mem.cutPrefix(u8, std.fs.path.stem(source), "kind_") orelse continue;
            kinds.print(arena, "CLARUS_DATAC_KIND({s})\n", .{name}) catch @panic("OOM");
        }
        const kinds_dir = b.addWriteFiles();
        _ = kinds_dir.add("datac_kinds.inc", kinds.items);

        // The compiler holds the engine's own feature schema, pack format and model evaluator,
        // so that it checks a model against exactly what the library will evaluate it with, and
        // the base library less its two platform files, which a compiler of data has no use for.
        const datac = createModule(b, config);
        datac.addIncludePath(b.path("tools/datac"));
        datac.addIncludePath(kinds_dir.getDirectory());
        var sources: std.ArrayList([]const u8) = .empty;
        sources.appendSlice(arena, cFiles(b, "tools/datac")) catch @panic("OOM");
        sources.appendSlice(arena, cFiles(b, "src/pack")) catch @panic("OOM");
        sources.appendSlice(arena, &.{
            "src/model/feat_schema.c",
            "src/seam/frame.c",
        }) catch @panic("OOM");
        for (cFiles(b, "src/base")) |source| {
            if (!isPlatformFile(source)) sources.append(arena, source) catch @panic("OOM");
        }
        datac.addCSourceFiles(.{ .files = sources.items, .flags = flags });

        // Every tools/gen/gen_<name>.c is a program that prints one C source file.
        var generators: std.ArrayList(*Build.Step.Compile) = .empty;
        for (cFiles(b, "tools/gen")) |source| {
            const name = std.fs.path.stem(source);
            if (!std.mem.startsWith(u8, name, "gen_")) continue;
            const module = createModule(b, config);
            module.addCSourceFile(.{ .file = b.path(source), .flags = flags });
            generators.append(arena, b.addExecutable(.{
                .name = name,
                .root_module = module,
            })) catch @panic("OOM");
        }

        return .{
            .datac = b.addExecutable(.{ .name = "clarus-datac", .root_module = datac }),
            .generators = generators.items,
        };
    }

    /// Makes `step` install the host tools under host/.
    fn install(host: Host, b: *Build, step: *Build.Step) void {
        const dest: Build.InstallDir = .{ .custom = "host" };
        const datac = b.addInstallArtifact(host.datac, .{ .dest_dir = .{ .override = dest } });
        step.dependOn(&datac.step);
        for (host.generators) |generator| {
            const install_generator = b.addInstallArtifact(generator, .{ .dest_dir = .{ .override = dest } });
            step.dependOn(&install_generator.step);
        }
    }
};

/// The sources the build writes, and the packs they are made from.
const Generated = struct {
    procedural: bool,
    style: ?LazyPath,
    /// The C files: the tables the generators print, the language registry, and the languages'
    /// packs bundled as C (or the empty pack of a language with no data files yet).
    sources: []const LazyPath,
    /// The file name of each of `sources`, for the kernel source tree (kernel-src/generated/).
    names: []const []const u8,
    /// Each language's pack, for the packages' notices; none for a language with no data.
    packs: []const LazyPath,
};

/// The sources the build writes: the tables the generators print, the language registry, and the
/// languages' packs bundled as C, or the empty pack of a language with no data files yet.
fn generate(b: *Build, host: Host, langs: []const []const u8, config: Config, sizes: *Build.Step) Generated {
    const procedural = config.procedural;
    const verify = b.step("check-rules", "Compare editable programs against every supported reference context");
    sizes.dependOn(verify);
    const us_acoustics: []const []const u8 = &.{
        "lang/enus/data/codes-core.tsv",      "lang/enus/data/codes.tsv",
        "lang/enus/data/language.tsv",        "lang/enus/data/mouth.tsv",
        "lang/enus/data/phones-features.tsv", "lang/enus/data/phones.tsv",
        "lang/enus/data/presets.tsv",
    };
    const arena = b.graph.arena;
    var files: std.ArrayList(LazyPath) = .empty;
    var names: std.ArrayList([]const u8) = .empty;
    var packs: std.ArrayList(LazyPath) = .empty;

    for (host.generators) |generator| {
        const run = b.addRunArtifact(generator);
        if (std.mem.eql(u8, generator.name, "gen_delivery")) {
            for (langs) |lang| {
                if (std.mem.eql(u8, lang, "enus")) {
                    run.addFileArg(b.path("lang/enus/data/phones.tsv"));
                    run.addFileArg(b.path("lang/enus/delivery.rules"));
                    break;
                }
            }
        }
        if (std.mem.eql(u8, generator.name, "gen_style")) {
            const path = config.style orelse continue;
            run.addFileArg(path);
        }
        const affixes = std.mem.eql(u8, generator.name, "gen_affixes");
        if (affixes or std.mem.eql(u8, generator.name, "gen_cues")) {
            // Only readers using the shared English front end need these lists.
            const english = outer: for (langs) |lang| {
                for (sharedDirs(b, lang)) |dir| {
                    if (std.mem.eql(u8, dir, "en")) break :outer true;
                }
            } else false;
            if (!english) continue;
            run.addFileArg(b.path(if (affixes) "lang/en/data/affixes.rules" else "lang/en/data/cues.rules"));
        }
        const name = b.fmt("{s}.c", .{generator.name});
        files.append(arena, run.captureStdOut(.{ .basename = name })) catch @panic("OOM");
        names.append(arena, name) catch @panic("OOM");
    }

    const written = b.addWriteFiles();
    files.append(arena, written.add("lang_registry.c", registry(b, langs))) catch @panic("OOM");
    names.append(arena, "lang_registry.c") catch @panic("OOM");

    // Each language's data files are compiled to a pack, from the top of the tree and with paths
    // under it, since a pack records the paths of its sources; then every pack is bundled into
    // the one deduplicated pool the library embeds.
    const notices = filesEndingWith(b, "notices", "");
    const bundle = b.addRunArtifact(host.datac);
    bundle.setCwd(b.path("."));
    if (procedural) bundle.addArg("--procedural");
    bundle.addArgs(&.{ "--bundle", "--rules", "-o" });
    const bundle_c = bundle.addOutputFileArg("packs_bundle.c");
    // The report comes from the same verified pass as the embedded data.
    // Only rules and size-inputs install a copy.
    const rules = bundle.captureStdOut(.{ .basename = "rules.txt" });
    sizes.dependOn(&b.addInstallFile(rules, "size/rules.txt").step);
    b.step("rules", "Write the selected bundle's reconstruction rules to rules.txt")
        .dependOn(&b.addInstallFile(rules, "rules.txt").step);
    // Polish borrows US acoustic models. A Polish-only build needs the pack, but
    // must not register the English reader or expose another selectable language.
    var polish = false;
    var english = false;
    for (langs) |lang| {
        if (std.mem.eql(u8, lang, "plpl")) polish = true;
        if (std.mem.eql(u8, lang, "enus")) english = true;
    }
    const acoustic_only = polish and !english;
    for (0..langs.len + @as(usize, @intFromBool(acoustic_only))) |i| {
        const lang = if (i < langs.len) langs[i] else "enus";
        const data = if (i < langs.len) dataFiles(b, lang) else us_acoustics;
        if (data.len == 0) {
            const name = b.fmt("pack_{s}.c", .{lang});
            files.append(arena, written.add(name, emptyPack(b, lang))) catch @panic("OOM");
            names.append(arena, name) catch @panic("OOM");
            continue;
        }
        const pack = b.addRunArtifact(host.datac);
        pack.setCwd(b.path("."));
        if (procedural) pack.addArg("--procedural");
        pack.addArg("-o");
        const pack_file = pack.addOutputFileArg(b.fmt("pack_{s}.pack", .{lang}));
        sizes.dependOn(&b.addInstallFile(pack_file, b.fmt("size/pack_{s}.pack", .{lang})).step);
        // The VM builds from rules and layouts. Keep reference predictions
        // on the separate verification path.
        const compare = b.addRunArtifact(host.datac);
        compare.setCwd(b.path("."));
        compare.addArg("--check");
        if (config.fuse_rules) {
            pack.addArg("--fuse-rules");
            compare.addArg("--fuse-rules");
        }
        for ([_][]const u8{ "phones.tsv", "phones-features.tsv", "mouth.tsv", "codes-core.tsv", "codes.tsv" }) |base| {
            const path = b.fmt("lang/{s}/data/{s}", .{ lang, base });
            compare.addArg(path);
            compare.addFileInput(b.path(path));
        }
        var scripts: std.ArrayList([]const u8) = .empty;
        const groups = b.fmt("lang/{s}/data/groups.rules", .{lang});
        scripts.append(arena, groups) catch @panic("OOM");
        compare.addArg(groups);
        compare.addFileInput(b.path(groups));
        // Voice settings compile to the same arithmetic and tables as
        // the reference. The comparison builds the original independently.
        const voice = b.fmt("tests/expected/{s}/voice.clm", .{lang});
        scripts.append(arena, "lang/voice.rules") catch @panic("OOM");
        scripts.append(arena, b.fmt("lang/{s}/data/voice.rules", .{lang})) catch @panic("OOM");
        compare.addArg(voice);
        compare.addFileInput(b.path(voice));
        for ([_][]const u8{ "realise", "timing", "pitch", "targets" }) |stage| {
            const realise = std.mem.eql(u8, stage, "realise");
            if (realise and i >= langs.len) continue;
            const script = b.fmt("lang/{s}/data/{s}.rules", .{ lang, stage });
            scripts.append(arena, script) catch @panic("OOM");
            const reference = b.fmt("tests/expected/{s}/{s}.expected", .{ lang, stage });
            if (!realise) {
                const layout = b.fmt("lang/{s}/data/{s}.layout", .{ lang, stage });
                scripts.append(arena, layout) catch @panic("OOM");
                compare.addArg(layout);
                compare.addFileInput(b.path(layout));
            }
            for ([_][]const u8{ script, reference }) |path| {
                compare.addArg(path);
                compare.addFileInput(b.path(path));
            }
            if (std.mem.eql(u8, stage, "timing")) {
                for ([_][]const u8{ "transition", "consonant", "nucleus" }) |kind| {
                    const path = b.fmt("lang/{s}/data/{s}.rules", .{ lang, kind });
                    if (!exists(b, path)) continue;
                    scripts.append(arena, path) catch @panic("OOM");
                    compare.addArg(path);
                    compare.addFileInput(b.path(path));
                }
            }
            if (std.mem.eql(u8, stage, "targets")) {
                for ([_][]const u8{ "bands", "formant-1", "formant-2", "formant-3", "formant-4", "formant-5", "glottal", "frication", "noise", "tilt", "aspiration", "voicing" }) |kind| {
                    const path = b.fmt("lang/{s}/data/{s}.rules", .{ lang, kind });
                    if (!exists(b, path)) continue;
                    scripts.append(arena, path) catch @panic("OOM");
                    compare.addArg(path);
                    compare.addFileInput(b.path(path));
                }
            }
            if (std.mem.eql(u8, stage, "pitch")) {
                for ([_][]const u8{
                    "accents",           "counts",
                    "placement",         "placement-ordinary",
                    "placement-nuclear", "placement-final",
                    "heights",           "heights-ordinary",
                    "heights-nuclear",   "heights-final",
                }) |kind| {
                    const path = b.fmt("lang/{s}/data/{s}.rules", .{ lang, kind });
                    if (!exists(b, path)) continue;
                    scripts.append(arena, path) catch @panic("OOM");
                    compare.addArg(path);
                    compare.addFileInput(b.path(path));
                }
            }
        }
        if (scripts.items.len != 0) verify.dependOn(&compare.step);
        // The two readers share the same spelling families. A Polish-only
        // build needs US acoustic data but no English text processing.
        if (i < langs.len and (std.mem.eql(u8, lang, "enus") or std.mem.eql(u8, lang, "engb"))) {
            const verbs = "lang/en/verbs.rules";
            pack.addArg(verbs);
            pack.addFileInput(b.path(verbs));
        }
        for (data) |path| {
            pack.addArg(path);
            pack.addFileInput(b.path(path));
        }
        for (scripts.items) |path| {
            pack.addArg(path);
            pack.addFileInput(b.path(path));
        }
        const audit = b.addRunArtifact(host.datac);
        audit.addArg("--audit-rules");
        audit.addFileArg(pack_file);
        verify.dependOn(&audit.step);
        compare.addArg("--against");
        compare.addFileArg(pack_file);
        for (notices) |path| pack.addFileInput(b.path(path));
        bundle.addPrefixedFileArg(b.fmt("{s}=", .{lang}), pack_file);
        packs.append(arena, pack_file) catch @panic("OOM");
    }
    if (packs.items.len != 0) {
        files.append(arena, bundle_c) catch @panic("OOM");
        names.append(arena, "packs_bundle.c") catch @panic("OOM");
    }
    // Ask the engine on the build host which of these exact packs and
    // readers work together. The catalog depends on the core, which never
    // reads it. Only the public and ECI interfaces need the result.
    const host_config: Config = .{
        .target = b.graph.host,
        .optimize = .small,
        .sanitize = .none,
        .werror = config.werror,
        .style = config.style,
        .procedural = config.procedural,
        .flags = coreFlags(b, b.graph.host.result, .small, .none, config.werror),
    };
    const catalog = coreModule(b, host_config, langs, files.items, false, .engine);
    catalog.addCSourceFile(.{ .file = b.path("tools/catalog.c"), .flags = host_config.flags });
    const make_catalog = b.addRunArtifact(b.addExecutable(.{ .name = "clarus-catalog", .root_module = catalog }));
    const catalog_name = "lang_catalog.c";
    files.append(arena, make_catalog.captureStdOut(.{ .basename = catalog_name })) catch @panic("OOM");
    names.append(arena, catalog_name) catch @panic("OOM");
    return .{ .sources = files.items, .names = names.items, .packs = packs.items, .procedural = procedural, .style = config.style };
}

/// The engine as a tree of sources for the Linux kernel's build system (port/linux-kernel/README):
/// the core's and the library API's sources and headers, the languages', the generated sources
/// (tables, registry, packs), port/linux-kernel, and Kbuild.clarus, which names the objects and
/// the flags. A module's Kbuild includes Kbuild.clarus; the tree's own Kbuild and Makefile build
/// port/linux-kernel/selftest as a module from it. Nothing in it needs Zig or a host tool.
fn addKernelSource(b: *Build, step: *Build.Step, langs: []const []const u8, generated: Generated) void {
    const arena = b.graph.arena;
    var objects: std.ArrayList(u8) = .empty;
    var lang_flags: std.ArrayList(u8) = .empty;

    const Put = struct {
        fn file(bb: *Build, st: *Build.Step, src: LazyPath, dest: []const u8) void {
            st.dependOn(&bb.addInstallFile(src, bb.fmt("kernel-src/{s}", .{dest})).step);
        }
        fn object(list: *std.ArrayList(u8), al: std.mem.Allocator, source: []const u8) void {
            list.print(al, " \\\n    $(CLARUS_PREFIX){s}.o", .{source[0 .. source.len - 2]}) catch @panic("OOM");
        }
    };

    var dirs: std.ArrayList([]const u8) = .empty;
    dirs.appendSlice(arena, core_dirs) catch @panic("OOM");
    dirs.append(arena, "src/api") catch @panic("OOM");
    for (dirs.items) |dir| {
        for (cFiles(b, dir)) |source| {
            // port/linux-kernel/dict_file_kernel.c is the kernel's dictionary files.
            if (isPlatformFile(source) or std.mem.eql(u8, source, "src/text/dict_file.c")) continue;
            Put.file(b, step, b.path(source), source);
            Put.object(&objects, arena, source);
        }
        for (filesEndingWith(b, dir, ".h")) |header| Put.file(b, step, b.path(header), header);
    }
    for (filesEndingWith(b, "include", ".h")) |header| Put.file(b, step, b.path(header), header);
    // port/linux-kernel whole: the C library's headers, the port's sources (engine objects), the
    // self-test, the Speakup synthesizer, their tools and their packaging.
    step.dependOn(&b.addInstallDirectory(.{
        .source_dir = b.path("port/linux-kernel"),
        .install_dir = .{ .custom = "kernel-src" },
        .install_subdir = "port/linux-kernel",
    }).step);
    for (cFiles(b, "port/linux-kernel")) |source| Put.object(&objects, arena, source);

    // A language's sources find the headers of the directories it shares by bare name, as in
    // coreModule, so each is compiled with those directories on its include path.
    var lang_dirs: std.StringArrayHashMapUnmanaged([]const []const u8) = .empty;
    for (langs) |lang| {
        lang_dirs.put(arena, lang, sharedDirs(b, lang)) catch @panic("OOM");
        for (sharedDirs(b, lang)) |dir| {
            if (lang_dirs.contains(dir)) continue;
            lang_dirs.put(arena, dir, &.{}) catch @panic("OOM");
        }
    }
    for (lang_dirs.keys(), lang_dirs.values()) |dir, shared| {
        const src = treePath(b, &.{ "lang", dir, "src" });
        for (filesEndingWith(b, src, ".h")) |header| Put.file(b, step, b.path(header), header);
        for (cFiles(b, src)) |source| {
            Put.file(b, step, b.path(source), source);
            Put.object(&objects, arena, source);
            lang_flags.print(arena, "CFLAGS_$(CLARUS_PREFIX){s}.o += -I$(CLARUS_DIR)/{s}", .{
                source[0 .. source.len - 2], src,
            }) catch @panic("OOM");
            for (shared) |other| lang_flags.print(arena, " -I$(CLARUS_DIR)/lang/{s}/src", .{other}) catch @panic("OOM");
            lang_flags.append(arena, '\n') catch @panic("OOM");
        }
    }
    // Polish voice 1's model (lang/plpl/model), as coreModule builds it, with CLARUS_POLISH for the
    // engine that calls it. Like every model it is fixed point, so the kernel compiles it as it is.
    var polish = false;
    for (langs) |lang| {
        if (!std.mem.eql(u8, lang, "plpl")) continue;
        polish = true;
        for (filesEndingWith(b, "lang/plpl/model", ".h")) |header| Put.file(b, step, b.path(header), header);
        for (cFiles(b, "lang/plpl/model")) |source| {
            Put.file(b, step, b.path(source), source);
            Put.object(&objects, arena, source);
        }
    }
    for (generated.sources, generated.names) |file, name| {
        const dest = b.fmt("generated/{s}", .{name});
        Put.file(b, step, file, dest);
        Put.object(&objects, arena, dest);
    }

    const written = b.addWriteFiles();
    const fragment = b.fmt(
        \\# Kbuild.clarus -- generated by build.zig (zig build kernel-src); do not edit.
        \\#
        \\# The Clarus engine as objects of a Linux kernel module (port/linux-kernel/README). A module's
        \\# Kbuild sets CLARUS_DIR to this directory and CLARUS_PREFIX to this directory's path from the
        \\# module's own (empty when they are one), includes this file, lists $(CLARUS_OBJS) among the
        \\# module's objects and adds $(CLARUS_CFLAGS) to ccflags-y.
        \\
        \\CLARUS_OBJS :={s}
        \\
        \\# -nostdinc is Kbuild's: port/linux-kernel/include supplies the C headers. A frame of 1024 bytes
        \\# or more is refused (src/base/scratch.h). Clarus is C11 (gnu11: kernels before 5.18
        \\# compile gnu89), which mixes declarations and code.
        \\# KASAN's stack instrumentation puts red zones round every frame, and its kernels have twice the
        \\# stack: there the limit is the kernel's own, 2048.
        \\CLARUS_FRAME_LIMIT := $(if $(CONFIG_KASAN_STACK),2048,1024)
        \\CLARUS_CFLAGS := -I$(CLARUS_DIR)/port/linux-kernel/include -I$(CLARUS_DIR)/port/linux-kernel \
        \\    -I$(CLARUS_DIR)/src -I$(CLARUS_DIR)/include -std=gnu11 \
        \\    -Wframe-larger-than=$(CLARUS_FRAME_LIMIT) -Wno-declaration-after-statement{s}{s}{s}{s}
        \\
        \\{s}
    , .{ objects.items, if (polish) " -DCLARUS_POLISH" else "", if (generated.procedural) " -DCLARUS_PROCEDURAL" else "", " -DCLARUS_RULE_VM", if (generated.style != null) " -DCLARUS_STYLE" else "", lang_flags.items });
    Put.file(b, step, written.add("Kbuild.clarus", fragment), "Kbuild.clarus");
    Put.file(b, step, written.add("Kbuild",
        \\# Kbuild -- generated by build.zig (zig build kernel-src); do not edit. Builds the Speakup
        \\# synthesizer speakup_clarus.ko (port/linux-kernel/speakup) and the self-test
        \\# clarus_selftest.ko (port/linux-kernel/selftest; CLARUS_SELFTEST=n leaves it out).
        \\CLARUS_DIR := $(src)
        \\CLARUS_PREFIX :=
        \\include $(src)/Kbuild.clarus
        \\ccflags-y += $(CLARUS_CFLAGS)
        \\ifneq ($(CLARUS_SELFTEST),n)
        \\obj-m += clarus_selftest.o
        \\clarus_selftest-y := port/linux-kernel/selftest/clarus_selftest.o $(CLARUS_OBJS)
        \\endif
        \\include $(src)/port/linux-kernel/speakup/Kbuild.speakup
        \\
    ), "Kbuild");
    Put.file(b, step, written.add("Makefile", "# Makefile -- generated by build.zig (zig build kernel-src); do not edit.\n" ++
        "# make [KDIR=...]: speakup_clarus.ko and clarus_selftest.ko against the running kernel, or\n" ++
        "# KDIR's, Speakup's headers fetched first if that kernel's tree has none\n" ++
        "# (port/linux-kernel/README). make dkms VERSION=...: the DKMS package in dkms/.\n" ++
        "KDIR ?= /lib/modules/$(shell uname -r)/build\n\n" ++
        "all: speakup-headers\n\t$(MAKE) -C $(KDIR) M=$(CURDIR) modules\n\n" ++
        "speakup-headers:\n\t-sh port/linux-kernel/tools/fetch-speakup-headers.sh $(KDIR)\n\n" ++
        "dkms:\n\tsh port/linux-kernel/tools/make-dkms.sh $(VERSION) dkms/speakup-clarus-$(VERSION)\n\n" ++
        "clean:\n\t$(MAKE) -C $(KDIR) M=$(CURDIR) clean\n\n" ++
        ".PHONY: all speakup-headers dkms clean\n"), "Makefile");
}

/// The structure checks of tools/dev (check-*.zig): programs of the host, run as tests and put in
/// the build directory's tools/ for the tests of them (t_layers, t_lexline).
fn addCheckers(b: *Build) []const *Build.Step.Compile {
    var checkers: std.ArrayList(*Build.Step.Compile) = .empty;
    for (filesEndingWith(b, "tools/dev", ".zig")) |source| {
        if (!std.mem.startsWith(u8, std.fs.path.basename(source), "check-")) continue;
        checkers.append(b.graph.arena, addZigTest(b, source)) catch @panic("OOM");
    }
    return checkers.items;
}

/// A test written in Zig, a program of the host with the modules "harness" (tests/harness.zig) and
/// "objfile" (tools/dev/objfile.zig, the reader of ELF and PE files the export checks use).
fn addZigTest(b: *Build, source: []const u8) *Build.Step.Compile {
    const module = b.createModule(.{
        .root_source_file = b.path(source),
        .target = b.graph.host,
        .optimize = .safe,
    });
    module.addImport("harness", b.createModule(.{
        .root_source_file = b.path("tests/harness.zig"),
        .target = b.graph.host,
        .optimize = .safe,
    }));
    if (exists(b, "tools/dev/objfile.zig")) module.addImport("objfile", b.createModule(.{
        .root_source_file = b.path("tools/dev/objfile.zig"),
        .target = b.graph.host,
        .optimize = .safe,
    }));
    return b.addExecutable(.{ .name = std.fs.path.stem(source), .root_module = module });
}

/// The unit tests of POSIX's half of src/base, thread.c and low32.c, which a Windows build has
/// port/win32 in place of.
const posix_port_tests: []const []const u8 = &.{
    "tests/unit/t_base_clock.c",
    "tests/unit/t_base_thread.c",
    "tests/unit/t_base_low32_taken.c",
    "tests/unit/t_base_sanitize.c",
};

/// tests/run.zig with a build directory laid out where the tests look: the libraries and programs
/// at its top, the developer tools and the structure checks in tools/, both compilers in host/, the
/// runner itself in tests/, and the fixture packs of tests/vectors in tests/packs. The caller adds
/// the tests after it.
fn addTestRun(
    b: *Build,
    programs: Programs,
    shared: *Build.Step.Compile,
    eci_lib: ?*Build.Step.Compile,
    host: Host,
    checkers: []const *Build.Step.Compile,
    extras: TestExtras,
    config: Config,
) *Build.Step.Run {
    const runner = b.addExecutable(.{
        .name = "run",
        .root_module = b.createModule(.{
            .root_source_file = b.path("tests/run.zig"),
            .target = b.graph.host,
            .optimize = .safe,
        }),
    });
    const run = b.addRunArtifact(runner);
    run.addDirectoryArg(b.path("."));
    _ = run.addOutputDirectoryArg("build");
    // The tests that build something (t_exports' fixtures, t_build's trees) use this zig.
    run.setEnvironmentVariable("ZIG", b.graph.zig_exe);
    // How the build is made, for a test that compiles a program of its own to go with it
    // (tests/speechd's driver, when the build has none).
    if (config.sanitize != .none) run.setEnvironmentVariable("CLARUS_SANITIZE", @tagName(config.sanitize));
    if (config.werror) run.setEnvironmentVariable("WERROR", "1");
    // For check-exports: what that runtime imports is the runtime's, not the library's.
    if (config.ubsanRuntime()) run.setEnvironmentVariable("CLARUS_UBSAN_RUNTIME", "1");

    const exe = config.exe();
    const host_exe = b.graph.host.result.exeFileExt();
    put(b, run, b.fmt("clarus{s}", .{exe}), programs.cli.getEmittedBin());
    put(b, run, sharedName(b, shared, config), shared.getEmittedBin());
    if (eci_lib) |lib| {
        put(b, run, sharedName(b, lib, config), lib.getEmittedBin());
        if (config.os() == .windows) put(b, run, "eci.ini", b.path("port/win32/eci.ini"));
    }
    if (programs.events) |events| put(b, run, b.fmt("clarus-events{s}", .{exe}), events.getEmittedBin());
    for (programs.tools) |tool| {
        put(b, run, b.fmt("tools/{s}{s}", .{ tool.name, exe }), tool.getEmittedBin());
    }
    put(b, run, b.fmt("tests/run{s}", .{host_exe}), runner.getEmittedBin());
    if (extras.speechd) |module| {
        put(b, run, "sd_clarus", module.getEmittedBin());
        // Speech Dispatcher's side of the module protocol, for tests/speechd and packaging.
        const driver = createModule(b, config);
        driver.addCSourceFile(.{ .file = b.path("tests/speechd/driver.c"), .flags = config.flags });
        put(b, run, "tests/speechd/driver", b.addExecutable(.{
            .name = "driver",
            .root_module = driver,
        }).getEmittedBin());
    }
    if (extras.linux_package) |package| {
        put(b, run, b.fmt("dist/clarus-linux-{s}.tar.gz", .{archName(config)}), package);
    }
    put(b, run, b.fmt("host/clarus-datac{s}", .{host_exe}), host.datac.getEmittedBin());
    for (host.generators) |generator| {
        if (std.mem.eql(u8, generator.name, "gen_affixes") or std.mem.eql(u8, generator.name, "gen_cues") or
            std.mem.eql(u8, generator.name, "gen_style") or std.mem.eql(u8, generator.name, "gen_delivery"))
            put(b, run, b.fmt("host/{s}{s}", .{ generator.name, host_exe }), generator.getEmittedBin());
    }
    for (checkers) |checker| {
        put(b, run, b.fmt("tools/{s}{s}", .{ checker.name, host_exe }), checker.getEmittedBin());
    }

    // Every tests/vectors/<module>/packs/<name>/ holding data files is a fixture pack,
    // tests/packs/<module>-<name>.pack in the build directory.
    for (dirsIn(b, "tests/vectors")) |module_dir| {
        for (dirsIn(b, treePath(b, &.{ module_dir, "packs" }))) |dir| {
            const data = dataIn(b, dir, true);
            if (data.len == 0) continue;
            const name = b.fmt("{s}-{s}.pack", .{ std.fs.path.basename(module_dir), std.fs.path.basename(dir) });
            const pack = b.addRunArtifact(host.datac);
            pack.setCwd(b.path("."));
            pack.addArg("-o");
            const pack_file = pack.addOutputFileArg(name);
            for (data) |path| {
                pack.addArg(path);
                pack.addFileInput(b.path(path));
            }
            put(b, run, b.fmt("tests/packs/{s}", .{name}), pack_file);
        }
    }

    run.addArg("--");
    // The tests read the tree as they go (the corpus, the vectors, the sources the structure
    // checks look at), more than a list of inputs could follow: they run every time.
    run.has_side_effects = true;
    return run;
}

/// Build the C layout probe outside the runner's wall-clock budget. An empty compiler cache,
/// especially on Windows ARM64, can make building the probe slower than running the driver tests.
fn addNvdaLayout(b: *Build, run: *Build.Step.Run, target: Build.ResolvedTarget, arch: []const u8) void {
    const module = b.createModule(.{ .target = target, .optimize = .small, .link_libc = true });
    module.addIncludePath(b.path("include"));
    module.addCSourceFile(.{ .file = b.path("tests/nvda/layout.c"), .flags = &.{"-std=c11"} });
    const probe = b.addExecutable(.{ .name = "nvda-layout", .root_module = module });
    put(b, run, b.fmt("tests/nvda/layout{s}{s}{s}", .{
        if (arch.len == 0) "" else "-",
        arch,
        target.result.exeFileExt(),
    }), probe.getEmittedBin());
}

/// The tests that build a tree of their own with zig, or sweep a language's whole text analysis
/// over thousands of generated texts, and the seconds each may take (the runner's limit for the
/// others is CLARUS_TEST_TIMEOUT, 120 unless set). t_pt_robust takes about a minute in a debug
/// build on an idle machine.
const slow_tests: []const struct { source: []const u8, seconds: u32 } = &.{
    .{ .source = "tests/vectors/base/t_build.zig", .seconds = 900 },
    .{ .source = "tests/vectors/pack/t_backend.zig", .seconds = 600 },
    .{ .source = "tests/unit/t_pt_robust.c", .seconds = 300 },
};

/// Gives the runner a test, named by its source.
fn addTest(b: *Build, run: *Build.Step.Run, source: []const u8, program: *Build.Step.Compile) void {
    for (slow_tests) |slow| {
        if (std.mem.eql(u8, slow.source, source)) {
            run.addArgs(&.{ "--time", b.fmt("{s}={d}", .{ source, slow.seconds }) });
        }
    }
    run.addPrefixedArtifactArg(b.fmt("{s}=", .{source}), program);
}

/// What a test run has beyond the libraries and programs, when the build makes it: the Speech
/// Dispatcher module (BUILD_DIR/sd_clarus, and the protocol driver tests/speechd/driver) and the
/// Linux package (BUILD_DIR/dist/clarus-linux-ARCH.tar.gz), for tests/speechd and packaging/.
const TestExtras = struct {
    speechd: ?*Build.Step.Compile,
    linux_package: ?LazyPath,
};

/// Has the runner copy `file` to `path` under the build directory.
fn put(b: *Build, run: *Build.Step.Run, path: []const u8, file: LazyPath) void {
    run.addArg("--put");
    run.addPrefixedFileArg(b.fmt("{s}=", .{path}), file);
}

/// The file name a shared library is loaded by: libclarus.so.1, clarus.dll, libclarus.1.dylib.
fn sharedName(b: *Build, lib: *Build.Step.Compile, config: Config) []const u8 {
    const t = config.target.result;
    return switch (t.ofmt) {
        .coff => b.fmt("{s}.dll", .{lib.name}),
        .macho => b.fmt("lib{s}.1.dylib", .{lib.name}),
        else => b.fmt("lib{s}.so.1", .{lib.name}),
    };
}

/// The tests of `zig build test`, after addTestRun's: the unit tests (tests/unit, over the level
/// files and the core), the interface tests (tests/api, over the shared library; tests/eci over
/// the ECI library), the tests of the Windows port, the structure checks, and the tests written
/// in Zig (tests/*/t_*.zig, tests/vectors/*/t_*.zig and packaging/t_*.zig).
fn addTests(
    b: *Build,
    run: *Build.Step.Run,
    core: *Build.Step.Compile,
    compat: *Build.Step.Compile,
    shared: *Build.Step.Compile,
    eci_lib: ?*Build.Step.Compile,
    programs: Programs,
    checkers: []const *Build.Step.Compile,
    config: Config,
) void {
    const os = config.os();
    for (filesEndingWith(b, "tests/unit", ".c")) |source| {
        if (!std.mem.startsWith(u8, std.fs.path.basename(source), "t_")) continue;
        if (os == .windows and isAny(source, posix_port_tests)) continue;
        const legacy = isAny(source, &.{
            "tests/unit/t_clm_open.c",  "tests/unit/t_clm_eval.c",    "tests/unit/t_targets_eval.c",
            "tests/unit/t_pitch_law.c", "tests/unit/t_pitch_hnext.c", "tests/unit/t_pack_filter.c",
        });
        const test_exe = addProgram(b, config, .{
            .name = std.fs.path.stem(source),
            .source = source,
            .lib = if (legacy) compat else core,
            .levels = programs.levels,
        });
        // The test reserves the region in which a fixed-address ELF would load.
        if (os == .linux and std.mem.eql(u8, source, "tests/unit/t_base_low32_taken.c"))
            test_exe.pie = true;
        test_exe.root_module.addIncludePath(b.path("tests/unit"));
        addTest(b, run, source, test_exe);
    }
    for (filesEndingWith(b, "tests/api", ".c")) |source| {
        if (!std.mem.startsWith(u8, std.fs.path.basename(source), "t_")) continue;
        const test_exe = addProgram(b, config, .{
            .name = std.fs.path.stem(source),
            .source = source,
            .lib = shared,
            .public = true,
        });
        // The interface tests are POSIX programs: on Windows they have winpthreads.
        if (os == .windows) test_exe.root_module.linkSystemLibrary("winpthread", .{});
        addTest(b, run, source, test_exe);
    }
    if (eci_lib) |lib| {
        for (filesEndingWith(b, "tests/eci", ".c")) |source| {
            if (!std.mem.startsWith(u8, std.fs.path.basename(source), "t_")) continue;
            const test_exe = addProgram(b, config, .{
                .name = std.fs.path.stem(source),
                .source = source,
                .lib = lib,
                .compat = false,
                .public = true,
            });
            if (os == .windows) test_exe.root_module.linkSystemLibrary("winpthread", .{});
            addTest(b, run, source, test_exe);
        }
    }
    if (os == .windows) addPortTests(b, run, shared, eci_lib, config);
    for (checkers) |checker| addTest(b, run, b.fmt("tools/dev/{s}.zig", .{checker.name}), checker);
    for (zigTests(b)) |source| {
        if (eci_lib == null and isAny(source, &.{
            "tests/cli/t_events.zig", "tests/cli/t_session.zig",
            "tests/cli/t_recode.zig", "tests/selfhash/t_twopaths.zig",
        })) continue;
        addTest(b, run, source, addZigTest(b, source));
    }
}

/// The tests of the Windows port (port/win32/t_*.c): clarus.dll's version resource read through
/// the system's own functions; on 32 bits the call of a caller's callback through the thunk; with
/// the ECI library, its version resource and, on 32 bits, a callback of each calling convention.
fn addPortTests(
    b: *Build,
    run: *Build.Step.Run,
    shared: *Build.Step.Compile,
    eci_lib: ?*Build.Step.Compile,
    config: Config,
) void {
    const x86 = config.target.result.cpu.arch == .x86;
    const version = addProgram(b, config, .{
        .name = "t_version",
        .source = "port/win32/t_version.c",
        .lib = shared,
        .compat = false,
    });
    version.root_module.linkSystemLibrary("version", .{});
    addTest(b, run, "port/win32/t_version.c", version);
    if (x86) {
        const module = createModule(b, config);
        const flags = std.mem.concat(b.graph.arena, []const u8, &.{ config.flags, &.{"-Wno-pedantic"} }) catch
            @panic("OOM");
        module.addCSourceFiles(.{
            .files = &.{ "port/win32/t_thunk.c", "port/win32/callback_win32.c" },
            .flags = flags,
        });
        addTest(b, run, "port/win32/t_thunk.c", b.addExecutable(.{
            .name = "t_thunk",
            .root_module = module,
            .win32_manifest = windowsManifest(b, config),
        }));
    }
    const lib = eci_lib orelse return;
    const eci_version = addProgram(b, config, .{
        .name = "t_eci_version",
        .source = "port/win32/t_eci_version.c",
        .lib = lib,
        .compat = false,
    });
    eci_version.root_module.linkSystemLibrary("version", .{});
    addTest(b, run, "port/win32/t_eci_version.c", eci_version);
    if (x86 and std.mem.find(u8, readFile(b, "src/eci/deliver.c"), "CLARUS_CALL_CALLBACK") != null) {
        addTest(b, run, "port/win32/t_callback_conv.c", addProgram(b, config, .{
            .name = "t_callback_conv",
            .source = "port/win32/t_callback_conv.c",
            .lib = lib,
            .compat = false,
        }));
    }
}

/// The tests written in Zig, in name order: tests/*/t_*.zig, tests/vectors/*/t_*.zig and
/// packaging/t_*.zig.
fn zigTests(b: *Build) []const []const u8 {
    const arena = b.graph.arena;
    var tests: std.ArrayList([]const u8) = .empty;
    var dirs: std.ArrayList([]const u8) = .empty;
    dirs.appendSlice(arena, dirsIn(b, "tests")) catch @panic("OOM");
    dirs.appendSlice(arena, dirsIn(b, "tests/vectors")) catch @panic("OOM");
    dirs.append(arena, "packaging") catch @panic("OOM");
    for (dirs.items) |dir| {
        for (filesEndingWith(b, dir, ".zig")) |path| {
            if (std.mem.startsWith(u8, std.fs.path.basename(path), "t_")) {
                tests.append(arena, path) catch @panic("OOM");
            }
        }
    }
    std.mem.sort([]const u8, tests.items, {}, stringLessThan);
    return tests.items;
}

const SpeechdError = error{ NotLinux, NoPrefix };

fn speechdWhy(err: SpeechdError) []const u8 {
    return switch (err) {
        error.NotLinux => "the Speech Dispatcher module is for Linux",
        error.NoPrefix => "the Speech Dispatcher module needs -Dspeechd=PREFIX, the installation " ++
            "it is built against (include/speech-dispatcher/, and libspeechd_module.so in lib/ or " ++
            "lib/ARCH-linux-gnu/)",
    };
}

/// The Speech Dispatcher output module (speechd/), sd_clarus, over the shared library and the
/// module library of the Speech Dispatcher installation at `prefix`; nothing of Speech Dispatcher
/// is copied into the tree. It looks for libclarus.so.1 beside it and in ../../lib (a package's
/// lib/ from its libexec/speech-dispatcher-modules/). docs/speech-dispatcher.md says more.
fn addSpeechd(
    b: *Build,
    shared: *Build.Step.Compile,
    config: Config,
    prefix: ?LazyPath,
) SpeechdError!*Build.Step.Compile {
    if (config.os() != .linux) return error.NotLinux;
    const dir = prefix orelse return error.NoPrefix;
    const module = createModule(b, config);
    // The installed spd_module_main.h includes <spd_audio.h>, which the package does not install;
    // a one-line stand-in names the installed spd_audio_plugin.h that holds the two types it is
    // needed for.
    const shim = b.addWriteFiles();
    _ = shim.add("spd_audio.h", "#include <spd_audio_plugin.h>\n");
    module.addIncludePath(shim.getDirectory());
    module.addSystemIncludePath(dir.path(b, "include/speech-dispatcher"));
    // lib/ of the prefix, or its multiarch directory (Debian's /usr/lib/x86_64-linux-gnu).
    module.addLibraryPath(dir.path(b, "lib"));
    const t = config.target.result;
    module.addLibraryPath(dir.path(b, b.fmt("lib/{t}-linux-gnu", .{t.cpu.arch})));
    // libspeechd_module calls back into this executable by symbol name.
    const flags = std.mem.concat(b.graph.arena, []const u8, &.{ config.flags, &.{"-fvisibility=default"} }) catch
        @panic("OOM");
    module.addCSourceFile(.{ .file = b.path("speechd/sd_clarus.c"), .flags = flags });
    module.addObjectFile(shared.getEmittedBin());
    module.linkSystemLibrary("speechd_module", .{ .use_pkg_config = .no });
    module.addRPathSpecial("$ORIGIN:$ORIGIN/../../lib");
    if (config.optimize != .debug) module.strip = true;
    const exe = b.addExecutable(.{ .name = "sd_clarus", .root_module = module });
    exe.each_lib_rpath = false;
    return exe;
}

/// The package of the target, made by tools/dist (a host program): for Windows clarus.zip, for
/// Linux clarus-linux-ARCH.tar.gz with its installer. Each carries LICENSE, NOTICE and the notice
/// of every data set the packs of its languages name.
fn addDist(
    b: *Build,
    programs: Programs,
    shared: *Build.Step.Compile,
    eci_lib: ?*Build.Step.Compile,
    speechd: SpeechdError!*Build.Step.Compile,
    host: Host,
    generated: Generated,
    config: Config,
    version: []const u8,
) Dist {
    const dist = distTool(b);
    const exe = config.exe();
    const run = b.addRunArtifact(dist);
    run.setCwd(b.path("."));
    switch (config.os()) {
        .windows => {
            run.addArgs(&.{ "package", "zip", "--top", "clarus", "-o" });
            const out = run.addOutputFileArg(b.fmt("clarus-{s}.zip", .{archName(config)}));
            distPut(b, run, "clarus.dll", shared.getEmittedBin());
            distPut(b, run, "clarus.lib", shared.getEmittedImplib());
            distPut(b, run, b.fmt("clarus{s}", .{exe}), programs.cli.getEmittedBin());
            distPut(b, run, "clarus.h", b.path("include/clarus.h"));
            if (eci_lib) |lib| {
                distPut(b, run, "eci.dll", lib.getEmittedBin());
                distPut(b, run, "eci.ini", b.path("port/win32/eci.ini"));
            }
            distCommon(b, run, host, generated);
            const install = b.addInstallFile(out, b.fmt("dist/clarus-{s}.zip", .{archName(config)}));
            return .{ .step = &install.step };
        },
        .linux => {
            const module = speechd catch |err| return .{ .step = &b.addFail(speechdWhy(err)).step };
            const installer = b.addExecutable(.{
                .name = "install",
                .root_module = b.createModule(.{
                    .root_source_file = b.path("packaging/install.zig"),
                    .target = config.target,
                    .optimize = .small,
                    .strip = true,
                }),
            });
            const options = b.addOptions();
            options.addOption([]const u8, "version", version);
            options.addOption([]const u8, "arch", archName(config));
            installer.root_module.addOptions("package", options);
            run.addArgs(&.{ "package", "tar.gz", "--top", "clarus", "-o" });
            const out = run.addOutputFileArg(b.fmt("clarus-linux-{s}.tar.gz", .{archName(config)}));
            run.addArgs(&.{ "--check-linux", archName(config) });
            // Nothing newer than the glibc the target names is asked for.
            if (config.target.result.os.versionRange().gnuLibCVersion()) |glibc| {
                run.addArgs(&.{ "--glibc", b.fmt("{d}.{d}", .{ glibc.major, glibc.minor }) });
            }
            distPut(b, run, "install", installer.getEmittedBin());
            distPut(b, run, "bin/clarus", programs.cli.getEmittedBin());
            distPut(b, run, "lib/libclarus.so.1", shared.getEmittedBin());
            run.addArgs(&.{ "--link", "lib/libclarus.so=libclarus.so.1" });
            distPut(b, run, "lib/pkgconfig/clarus.pc", pkgConfig(b, version));
            distPut(b, run, "include/clarus.h", b.path("include/clarus.h"));
            distPut(b, run, "libexec/speech-dispatcher-modules/sd_clarus", module.getEmittedBin());
            distCommon(b, run, host, generated);
            const install = b.addInstallFile(out, b.fmt("dist/clarus-linux-{s}.tar.gz", .{archName(config)}));
            return .{ .step = &install.step, .linux_package = out };
        },
        else => return .{ .step = &b.addFail(b.fmt("there is no package for {t}", .{config.os()})).step },
    }
}

const Dist = struct {
    /// Makes the package and installs it under dist/.
    step: *Build.Step,
    /// The Linux package, which the packaging tests unpack.
    linux_package: ?LazyPath = null,
};

/// What every package carries: LICENSE, NOTICE, and under notices/ the notices the packs name,
/// read from the packs themselves by the data compiler (a notice missing from notices/ stops the
/// package).
fn distCommon(b: *Build, run: *Build.Step.Run, host: Host, generated: Generated) void {
    distPut(b, run, "LICENSE", b.path("LICENSE"));
    distPut(b, run, "NOTICE", b.path("NOTICE"));
    run.addArg("--datac");
    run.addArtifactArg(host.datac);
    for (generated.packs) |pack| {
        run.addArg("--notices-of");
        run.addFileArg(pack);
    }
    for (filesEndingWith(b, "notices", "")) |path| run.addFileInput(b.path(path));
}

fn distPut(b: *Build, run: *Build.Step.Run, path: []const u8, file: LazyPath) void {
    run.addArg("--put");
    run.addPrefixedFileArg(b.fmt("{s}=", .{path}), file);
}

/// tools/dist/dist.zig, the program that makes the packages, with the modules "objfile" and
/// "api_exports" (tools/dev).
fn distTool(b: *Build) *Build.Step.Compile {
    const module = b.createModule(.{
        .root_source_file = b.path("tools/dist/dist.zig"),
        .target = b.graph.host,
        .optimize = .safe,
    });
    for ([_][]const u8{ "objfile", "api_exports" }) |name| {
        module.addImport(name, b.createModule(.{
            .root_source_file = b.path(b.fmt("tools/dev/{s}.zig", .{name})),
            .target = b.graph.host,
            .optimize = .safe,
        }));
    }
    return b.addExecutable(.{ .name = "dist", .root_module = module });
}

/// The pkg-config file of the Linux package, valid wherever the tree is put.
fn pkgConfig(b: *Build, version: []const u8) LazyPath {
    const files = b.addWriteFiles();
    return files.add("clarus.pc", b.fmt(
        \\prefix=${{pcfiledir}}/../..
        \\includedir=${{prefix}}/include
        \\libdir=${{prefix}}/lib
        \\
        \\Name: clarus
        \\Description: Clarus formant text-to-speech engine
        \\Version: {s}
        \\Libs: -L${{libdir}} -lclarus
        \\Cflags: -I${{includedir}}
        \\
    , .{version}));
}

/// The name a package gives the target's architecture: x86, x64 and arm64 for Windows (as NVDA
/// names them), x86_64 and aarch64 for Linux.
fn archName(config: Config) []const u8 {
    const arch = config.target.result.cpu.arch;
    if (config.os() == .windows) return switch (arch) {
        .x86 => "x86",
        .x86_64 => "x64",
        .aarch64 => "arm64",
        else => @tagName(arch),
    };
    return @tagName(arch);
}

/// The Windows architectures of the NVDA add-on, as it names their directories.
const nvda_archs: []const struct { name: []const u8, query: std.Target.Query } = &.{
    .{ .name = "x86", .query = .{ .cpu_arch = .x86, .os_tag = .windows, .abi = .gnu } },
    .{ .name = "x64", .query = .{ .cpu_arch = .x86_64, .os_tag = .windows, .abi = .gnu } },
    .{ .name = "arm64", .query = .{ .cpu_arch = .aarch64, .os_tag = .windows, .abi = .gnu } },
};

/// The NVDA add-on: the driver (nvda/addon), manifest.ini with the version, and clarus.dll of each
/// Windows architecture, built here whatever the target, under synthDrivers/clarus/<arch>/, with
/// LICENSE, NOTICE and the notices; installed as nvda/clarus-VERSION.nvda-addon (a zip with
/// manifest.ini at its top). Returns the add-on, for its test.
fn nvdaAddon(
    b: *Build,
    step: *Build.Step,
    host: Host,
    langs: []const []const u8,
    generated: Generated,
    version: []const u8,
    addon_version: ?[]const u8,
) ?LazyPath {
    const v = addon_version orelse version;
    for (v, 0..) |c, i| {
        const ok = std.ascii.isDigit(c) or (c == '.' and i != 0 and i != v.len - 1 and v[i - 1] != '.');
        if (!ok) {
            step.dependOn(&b.addFail(b.fmt("the add-on's version {s} is not numbers and dots", .{v})).step);
            return null;
        }
    }
    const run = b.addRunArtifact(distTool(b));
    run.setCwd(b.path("."));
    run.addArgs(&.{ "package", "zip", "-o" });
    const out = run.addOutputFileArg(b.fmt("clarus-{s}.nvda-addon", .{v}));
    for (nvda_archs) |arch| {
        const target = b.resolveTargetQuery(arch.query);
        const config: Config = .{
            .procedural = generated.procedural,
            .style = generated.style,
            .target = target,
            .optimize = .small,
            .sanitize = .none,
            .werror = false,
            .flags = coreFlags(b, target.result, .small, .none, false),
        };
        const core = addCore(b, config, langs, generated.sources, false);
        const dll = addInterface(b, core, config);
        distPut(b, run, b.fmt("synthDrivers/clarus/{s}/clarus.dll", .{arch.name}), dll.getEmittedBin());
    }
    for (filesUnder(b, "nvda/addon")) |path| {
        if (std.mem.endsWith(u8, path, ".pyc") or std.mem.find(u8, path, "__pycache__") != null) continue;
        distPut(b, run, path["nvda/addon/".len..], b.path(path));
    }
    const manifest = b.addWriteFiles();
    const text = std.mem.replaceOwned(u8, b.graph.arena, readFile(b, "nvda/manifest.ini.in"), "@VERSION@", v) catch
        @panic("OOM");
    distPut(b, run, "manifest.ini", manifest.add("manifest.ini", text));
    distCommon(b, run, host, generated);
    step.dependOn(&b.addInstallFile(out, b.fmt("nvda/clarus-{s}.nvda-addon", .{v})).step);
    return out;
}

/// The library's version, CLARUS_VERSION_MAJOR.MINOR.PATCH of include/clarus.h.
fn libraryVersion(b: *Build) []const u8 {
    var parts: [3][]const u8 = .{ "", "", "" };
    var lines = std.mem.tokenizeAny(u8, readFile(b, "include/clarus.h"), "\r\n");
    while (lines.next()) |line| {
        inline for (.{ "MAJOR", "MINOR", "PATCH" }, 0..) |name, i| {
            if (std.mem.cutPrefix(u8, line, "#define CLARUS_VERSION_" ++ name ++ " ")) |rest| {
                parts[i] = std.mem.trim(u8, rest, " \t");
            }
        }
    }
    for (parts) |part| if (part.len == 0) fatal("include/clarus.h has no CLARUS_VERSION_*", .{});
    return b.fmt("{s}.{s}.{s}", .{ parts[0], parts[1], parts[2] });
}

fn isAny(item: []const u8, list: []const []const u8) bool {
    for (list) |entry| {
        if (std.mem.eql(u8, item, entry)) return true;
    }
    return false;
}

/// The language registry for the languages of the build, in order.
fn registry(b: *Build, langs: []const []const u8) []const u8 {
    const arena = b.graph.arena;
    var out: std.ArrayList(u8) = .empty;
    out.appendSlice(arena,
        \\/* generated by build.zig from the languages of the build; do not edit */
        \\#include "lang/lang.h"
        \\
        \\
    ) catch @panic("OOM");
    for (langs) |lang| {
        out.print(arena, "extern const clarus_lang clarus_lang_{s};\n", .{lang}) catch @panic("OOM");
    }
    out.appendSlice(arena,
        \\
        \\extern const clarus_lang *const clarus_lang_registry[];
        \\extern const int clarus_lang_registry_count;
        \\
        \\const clarus_lang *const clarus_lang_registry[] = {
        \\
    ) catch @panic("OOM");
    for (langs) |lang| out.print(arena, "    &clarus_lang_{s},\n", .{lang}) catch @panic("OOM");
    out.print(arena,
        \\    0
        \\}};
        \\const int clarus_lang_registry_count = {d};
        \\
    , .{langs.len}) catch @panic("OOM");
    return out.items;
}

/// The embedded pack of a language that has no data files yet: the 32-byte header of
/// src/pack/pack.h and nothing after it.
fn emptyPack(b: *Build, lang: []const u8) []const u8 {
    return b.fmt(
        \\/* generated by build.zig: lang/{0s}/data holds no data files yet; do not edit */
        \\#include <stddef.h>
        \\
        \\extern const unsigned char clarus_pack_{0s}[];
        \\extern const size_t clarus_pack_{0s}_size;
        \\
        \\_Alignas(8) const unsigned char clarus_pack_{0s}[32] = {{
        \\    'C', 'L', 'P', 'K',             /* magic                                */
        \\    1, 0, 0, 0,                     /* format                               */
        \\    32, 0, 0, 0,                    /* total size: the header alone         */
        \\    0, 0, 0, 0,                     /* no section                           */
        \\    0xC5, 0x9D, 0x1C, 0x81,         /* FNV-1a over the no bytes that follow */
        \\    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
        \\}};
        \\const size_t clarus_pack_{0s}_size = 32;
        \\
    , .{lang});
}

/// The languages a build has by default: those of lang_order that have a lang/<tag>/module.zon.
fn defaultLangs(b: *Build) []const []const u8 {
    var langs: std.ArrayList([]const u8) = .empty;
    for (lang_order) |lang| {
        if (exists(b, treePath(b, &.{ "lang", lang, "module.zon" }))) {
            langs.append(b.graph.arena, lang) catch @panic("OOM");
        }
    }
    return langs.items;
}

/// What lang/<tag>/module.zon says of a language.
const LangModule = struct {
    /// The directories under lang/ whose src/ it shares with other languages.
    shared: []const []const u8 = &.{},
};

/// The directories under lang/ whose src/ a language shares (its module.zon's .shared).
fn sharedDirs(b: *Build, lang: []const u8) []const []const u8 {
    const path = treePath(b, &.{ "lang", lang, "module.zon" });
    const text = b.graph.arena.dupeSentinel(u8, readFile(b, path), 0) catch @panic("OOM");
    var diagnostics: std.zon.parse.Diagnostics = undefined;
    const module = std.zon.parse.fromSlice(LangModule, .{
        .gpa = b.graph.arena,
        .arena = b.graph.arena,
        .source = text,
        .diagnostics = &diagnostics,
    }) catch |err| switch (err) {
        error.OutOfMemory => @panic("OOM"),
        error.ParseZon => {
            diagnostics.log(path);
            fatal("{s} is not a language module", .{path});
        },
    };
    return module.shared;
}

/// A language's data files, in name order.
fn dataFiles(b: *Build, lang: []const u8) []const []const u8 {
    return dataIn(b, treePath(b, &.{ "lang", lang, "data" }), false);
}

/// The data files of a directory (.tsv, .dict), in name order.
fn dataIn(b: *Build, dir: []const u8, fixture: bool) []const []const u8 {
    const arena = b.graph.arena;
    var files: std.ArrayList([]const u8) = .empty;
    const extensions: []const []const u8 = if (fixture) &.{ ".tsv", ".dict", ".rules", ".clm" } else &.{ ".tsv", ".dict" };
    for (extensions) |ext| {
        files.appendSlice(arena, filesEndingWith(b, dir, ext)) catch @panic("OOM");
    }
    std.mem.sort([]const u8, files.items, {}, stringLessThan);
    return files.items;
}

fn cFiles(b: *Build, dir: []const u8) []const []const u8 {
    return filesEndingWith(b, dir, ".c");
}

/// The files of `dir`, a directory under the top of the tree, whose names end in `suffix`, as
/// paths under the top in name order; none if there is no such directory. Always with forward
/// slashes, which a pack records.
fn filesEndingWith(b: *Build, dir: []const u8, suffix: []const u8) []const []const u8 {
    const arena = b.graph.arena;
    const io = b.graph.io;
    var handle = b.root.openDir(io, dir, .{ .iterate = true }) catch |err| switch (err) {
        error.FileNotFound => {
            dependOnParent(b, dir);
            return &.{};
        },
        else => fatal("unable to open '{s}': {t}", .{ dir, err }),
    };
    b.dependOnDirectoryContents(b.path(dir));
    defer handle.close(io);
    var files: std.ArrayList([]const u8) = .empty;
    var it = handle.iterate();
    while (it.next(io) catch |err| fatal("unable to read '{s}': {t}", .{ dir, err })) |entry| {
        if (entry.kind != .file or !std.mem.endsWith(u8, entry.name, suffix)) continue;
        files.append(arena, b.fmt("{s}/{s}", .{ dir, entry.name })) catch @panic("OOM");
    }
    std.mem.sort([]const u8, files.items, {}, stringLessThan);
    return files.items;
}

/// Every file under `dir`, at any depth, in name order.
fn filesUnder(b: *Build, dir: []const u8) []const []const u8 {
    const arena = b.graph.arena;
    var files: std.ArrayList([]const u8) = .empty;
    files.appendSlice(arena, filesEndingWith(b, dir, "")) catch @panic("OOM");
    for (dirsIn(b, dir)) |sub| files.appendSlice(arena, filesUnder(b, sub)) catch @panic("OOM");
    std.mem.sort([]const u8, files.items, {}, stringLessThan);
    return files.items;
}

/// The directories in `dir`, a directory under the top of the tree, as paths under the top in
/// name order; none if there is no such directory.
fn dirsIn(b: *Build, dir: []const u8) []const []const u8 {
    const arena = b.graph.arena;
    const io = b.graph.io;
    var handle = b.root.openDir(io, dir, .{ .iterate = true }) catch |err| switch (err) {
        error.FileNotFound => {
            dependOnParent(b, dir);
            return &.{};
        },
        else => fatal("unable to open '{s}': {t}", .{ dir, err }),
    };
    b.dependOnDirectoryContents(b.path(dir));
    defer handle.close(io);
    var dirs: std.ArrayList([]const u8) = .empty;
    var it = handle.iterate();
    while (it.next(io) catch |err| fatal("unable to read '{s}': {t}", .{ dir, err })) |entry| {
        if (entry.kind != .directory) continue;
        dirs.append(arena, b.fmt("{s}/{s}", .{ dir, entry.name })) catch @panic("OOM");
    }
    std.mem.sort([]const u8, dirs.items, {}, stringLessThan);
    return dirs.items;
}

// What the build reads of the tree as it is configured -- the lists of files, each language's
// module.zon, the export lists -- is declared, so that the configuration is made again when any
// of it changes, and never comes stale from the cache.

/// Declares that the configuration depends on which entries the directory holding `path` has.
fn dependOnParent(b: *Build, path: []const u8) void {
    // The nearest directory above it that is there: the one whose entries would change.
    var dir = std.fs.path.dirnamePosix(path) orelse ".";
    while (!std.mem.eql(u8, dir, ".")) : (dir = std.fs.path.dirnamePosix(dir) orelse ".") {
        b.root.access(b.graph.io, dir, .{}) catch continue;
        break;
    }
    b.dependOnDirectoryContents(b.path(dir));
}

/// A path under the top of the tree, from its parts. With forward slashes on every host: a pack
/// records the paths of its sources, and clarus-datac tells a fixture pack's files by theirs.
fn treePath(b: *Build, parts: []const []const u8) []const u8 {
    return std.mem.join(b.graph.arena, std.fs.path.sep_str_posix, parts) catch @panic("OOM");
}

fn exists(b: *Build, path: []const u8) bool {
    dependOnParent(b, path);
    b.root.access(b.graph.io, path, .{}) catch return false;
    return true;
}

fn readFile(b: *Build, path: []const u8) []const u8 {
    b.dependOnFileContents(b.path(path));
    const io = b.graph.io;
    var file = b.root.openFile(io, path, .{}) catch |err|
        fatal("unable to open '{s}': {t}", .{ path, err });
    defer file.close(io);
    var buffer: [4096]u8 = undefined;
    var reader = file.reader(io, &buffer);
    return reader.interface.allocRemaining(b.graph.arena, .limited(1 << 20)) catch |err|
        fatal("unable to read '{s}': {t}", .{ path, err });
}

fn splitWords(b: *Build, text: []const u8) []const []const u8 {
    var words: std.ArrayList([]const u8) = .empty;
    var it = std.mem.tokenizeAny(u8, text, " \t\r\n");
    while (it.next()) |word| words.append(b.graph.arena, word) catch @panic("OOM");
    return words.items;
}

fn stringLessThan(_: void, a: []const u8, b: []const u8) bool {
    return std.mem.lessThan(u8, a, b);
}
