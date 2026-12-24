// SPDX-License-Identifier: MIT OR Apache-2.0

const std = @import("std");

const c_flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror" };
const c_shared_flags = &.{ "-std=c11", "-Wall", "-Wextra", "-Werror", "-DFX_SHADER_SHARED", "-DFX_SHADER_BUILD" };

/// The C core's sources: one file per stage, and one per target.
const core_sources = &.{ "api.c", "common.c", "lexer.c", "numbers.c", "parser.c", "check.c", "text.c", "glsl.c", "hlsl.c", "spirv.c", "dxil.c" };

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{ .default_target = oldestProcessor(b) });
    const optimize = b.standardOptimizeOption(.{});

    // The C core, always optimised: a Debug build of a program that compiles
    // its shaders at load should not pay -O0 for every token. Small stays
    // small.
    const core_optimize: std.lang.Optimize = if (optimize == .small) .small else .fast;
    const core = coreLibrary(b, target, core_optimize, "fluxion_shader_static", .static);
    const dxc = findDxc(b, target);

    // The importable module. Consumers do:
    //   const shader = @import("fluxion_shader");
    const mod = zigModule(b, target, optimize, core);
    b.modules.put(b.graph.arena, "fluxion_shader", mod) catch @panic("OOM");

    // zig build test: the module again, told where DXC is.
    const test_options = b.addOptions();
    if (dxc) |found| test_options.addOptionPathUntracked("dxc_directory", found.folder) else test_options.addOption([]const u8, "dxc_directory", "");
    const test_mod = zigModule(b, target, optimize, core);
    test_mod.addImport("test_options", test_options.createModule());
    const tests = b.addTest(.{
        .name = "fluxion-shader-tests",
        .root_module = test_mod,
    });
    const run_tests = b.addRunArtifact(tests);
    const test_step = b.step("test", "Run the library test suite");
    test_step.dependOn(&run_tests.step);

    // zig build bench [-- --out shader.json]: lexing, parsing, checking and
    // each target's emitter timed over the test corpus. Always optimised: an
    // imported module keeps its own mode, so the library is built again the
    // bench's way (the C core already is).
    const bench_optimize: std.lang.Optimize = if (optimize == .debug) .fast else optimize;
    // The corpus, from a copy: the file itself already belongs to the
    // library's module, through its tests.
    const bench_files = b.addWriteFiles();
    _ = bench_files.addCopyDirectory(b.path("src/corpus"), "corpus", .{});
    const bench_corpus = b.createModule(.{
        .root_source_file = bench_files.addCopyFile(b.path("src/corpus.zig"), "corpus.zig"),
        .target = target,
        .optimize = bench_optimize,
    });
    const bench_mod = b.createModule(.{
        .root_source_file = b.path("Tools/Bench/bench.zig"),
        .target = target,
        .optimize = bench_optimize,
        .imports = &.{
            .{ .name = "fluxion_shader", .module = zigModule(b, target, bench_optimize, core) },
            .{ .name = "shader_corpus", .module = bench_corpus },
        },
    });
    const bench = b.addExecutable(.{ .name = "fluxion-shader-bench", .root_module = bench_mod });
    const run_bench = b.addRunArtifact(bench);
    run_bench.addPassthruArgs();
    b.step("bench", "Time compiling to GLSL, HLSL and SPIR-V").dependOn(&run_bench.step);
    b.step("bench-exe", "Build the bench program into zig-out/bin").dependOn(&b.addInstallArtifact(bench, .{}).step);

    // zig build docs -> zig-out/docs
    const docs_lib = b.addLibrary(.{
        .name = "fluxion-shader",
        .root_module = mod,
    });
    const install_docs = b.addInstallDirectory(.{
        .source_dir = docs_lib.getEmittedDocs(),
        .install_dir = .prefix,
        .install_subdir = "docs",
    });
    const docs_step = b.step("docs", "Generate API documentation into zig-out/docs");
    docs_step.dependOn(&install_docs.step);

    addNative(b, target, optimize, core_optimize, core, dxc, test_step);
}

/// Microsoft's DirectX Shader Compiler, for the DXIL target: its package,
/// fetched the first time it is asked for, and the folder its
/// `dxcompiler.dll` and `dxil.dll` are in for `target`. Null off Windows,
/// and with -Ddxc=false.
const Dxc = struct { package: *std.Build.Dependency, folder: std.Build.LazyPath };

fn findDxc(b: *std.Build, target: std.Build.ResolvedTarget) ?Dxc {
    const wanted = b.option(bool, "dxc", "Install DXC beside the library, for the DXIL target (Windows)") orelse true;
    if (!wanted or target.result.os.tag != .windows) return null;
    const architecture = switch (target.result.cpu.arch) {
        .x86_64 => "x64",
        .aarch64 => "arm64",
        .x86 => "x86",
        else => return null,
    };
    const package = b.lazyDependency("dxc", .{}) orelse return null;
    return .{ .package = package, .folder = package.path(b.fmt("bin/{s}", .{architecture})) };
}

/// The Zig API over the C core.
fn zigModule(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.lang.Optimize,
    core: *std.Build.Step.Compile,
) *std.Build.Module {
    const translate = b.addTranslateC(.{
        .root_source_file = b.path("Code/ShaderCompiler/fluxion_shader.h"),
        .target = target,
        .optimize = optimize,
        .link_libc = false,
    });
    useFoundation(b, translate);
    const m = b.createModule(.{
        .root_source_file = b.path("src/root.zig"),
        .target = target,
        .optimize = optimize,
        .imports = &.{.{ .name = "c_api", .module = translate.createModule() }},
    });
    m.linkLibrary(core);
    return m;
}

/// The C core as a library of its own, so it keeps its optimisation
/// whatever the module that links it is built as.
fn coreLibrary(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.lang.Optimize,
    name: []const u8,
    linkage: std.builtin.LinkMode,
) *std.Build.Step.Compile {
    // The static core needs nothing from the C library but memcpy, memset
    // and memcmp, which the program it is linked into supplies. So it is
    // built without one: a consumer's C library settings (the Android NDK's
    // libc file) do not reach a dependency's own library, and with no C
    // library to find there is nothing for them to miss.
    const static = linkage == .static;
    const m = b.createModule(.{
        .target = target,
        .optimize = optimize,
        .link_libc = !static and target.result.os.tag != .freestanding,
        .pic = true,
    });
    // fluxion-text: the cursor the lexer reads with, and the line and column
    // a diagnostic is printed at. Header only.
    m.addIncludePath(b.dependency("fluxion_text", .{}).path("Code/Foundation/Strings"));
    m.addIncludePath(b.path("Code/ShaderCompiler"));
    useFoundation(b, m);
    m.addIncludePath(b.path("Code/ShaderCompiler/Implementation"));
    // What the C takes from the C library where it has none.
    if (static or target.result.os.tag == .freestanding) m.addIncludePath(b.dependency("fluxion_foundation", .{}).path("Code/Foundation/Basics/freestanding"));
    m.addCSourceFiles(.{
        .root = b.path("Code/ShaderCompiler/Implementation"),
        .files = core_sources,
        .flags = if (static) c_flags else c_shared_flags,
    });
    // DXIL: DXC is loaded at the first use, with what Windows has for that.
    if (target.result.os.tag == .windows) m.linkSystemLibrary("kernel32", .{});
    const lib = b.addLibrary(.{ .name = name, .linkage = linkage, .root_module = m });
    lib.installHeader(b.path("Code/ShaderCompiler/fluxion_shader.h"), "fluxion_shader.h");
    lib.installHeader(b.dependency("fluxion_foundation", .{}).path("Code/Foundation/Basics/fluxion_basics.h"), "fluxion_basics.h");
    return lib;
}

/// The C core for everything that is not Zig: a shared library (C#, C3,
/// anything with a C ABI), a static one, and the tests that use them.
fn addNative(
    b: *std.Build,
    target: std.Build.ResolvedTarget,
    optimize: std.lang.Optimize,
    core_optimize: std.lang.Optimize,
    static: *std.Build.Step.Compile,
    dxc: ?Dxc,
    test_step: *std.Build.Step,
) void {
    const shared = coreLibrary(b, target, core_optimize, "fluxion_shader", .dynamic);
    const native = b.step("native", "Build the C core as a shared and a static library, with its header");
    native.dependOn(&b.addInstallArtifact(static, .{}).step);
    native.dependOn(&b.addInstallArtifact(shared, .{}).step);
    // DXC beside the shared library, where the DXIL target looks for it, and
    // its licences.
    if (dxc) |found| {
        for ([_][]const u8{ "dxcompiler.dll", "dxil.dll" }) |name| native.dependOn(&b.addInstallBinFile(found.folder.path(b, name), name).step);
        for ([_][]const u8{ "LICENSE-MS.txt", "LICENSE-LLVM.txt", "LICENCE-MIT.txt" }) |name|
            native.dependOn(&b.addInstallFileWithDir(found.package.path(name), .prefix, b.fmt("licenses/dxc/{s}", .{name})).step);
    }
    b.getInstallStep().dependOn(native);

    // zig build test-native: the C API from C.
    const c_test_mod = b.createModule(.{ .target = target, .optimize = optimize, .link_libc = true });
    c_test_mod.addIncludePath(b.path("Code/ShaderCompiler"));
    useFoundation(b, c_test_mod);
    c_test_mod.addCSourceFile(.{ .file = b.path("UnitTests/ShaderCompilerTest/shader_compiler_test.c"), .flags = c_flags });
    c_test_mod.linkLibrary(static);
    const c_test = b.addExecutable(.{ .name = "fluxion-shader-c-tests", .root_module = c_test_mod });
    const run_c_test = b.addRunArtifact(c_test);
    // A compute shader of the corpus, one that follows rays, and where DXC is
    // for their DXIL: none, and that part is skipped.
    run_c_test.addFileArg(b.path("src/corpus/particles.fxs"));
    run_c_test.addFileArg(b.path("src/corpus/rays.fxs"));
    if (dxc) |found| run_c_test.addDirectoryArg(found.folder);
    run_c_test.expectExitCode(0);
    const native_tests = b.step("test-native", "Run the C API tests");
    native_tests.dependOn(&run_c_test.step);
    test_step.dependOn(native_tests);

    // zig build test-managed: the C# binding against the shared library.
    const dotnet = b.option([]const u8, "dotnet", "Path to the .NET SDK's dotnet") orelse "dotnet";
    const managed = b.addSystemCommand(&.{ dotnet, "run", "--project" });
    managed.addFileArg(b.path("UnitTests/ShaderCompilerTest/Managed/Fluxion.ShaderCompiler.Tests.csproj"));
    managed.addArgs(&.{ "--configuration", "Release" });
    // The directory the shared library was built into, wherever that is.
    managed.addDirectoryArg2(shared.getEmittedBin().dirname(), .{ .prefix = "--property:FluxionShaderNativeDir=", .make_absolute = true });
    if (dxc) |found| managed.addDirectoryArg2(found.folder, .{ .prefix = "--property:FluxionDxcDir=", .make_absolute = true });
    b.step("test-managed", "Run the C# binding's tests (.NET 10)").dependOn(&managed.step);

    // zig build test-c3: the C3 module's tests, linked against the static
    // library. c3c is looked for on PATH unless -Dc3c says where.
    const c3c = b.option([]const u8, "c3c", "Path to the C3 compiler (c3c)") orelse "c3c";
    const c3 = b.addSystemCommand(&.{ c3c, "compile-test", "--test-quiet" });
    c3.addFileArg2(b.path("Code/ShaderCompiler/C3/fluxion_shader.c3"), .{ .make_absolute = true });
    c3.addFileArg2(b.path("UnitTests/ShaderCompilerTest/shader_compiler_test.c3"), .{ .make_absolute = true });
    c3.addArg("-l");
    c3.addFileArg2(static.getEmittedBin(), .{ .make_absolute = true });
    c3.addArg("--obj-out");
    _ = c3.addOutputDirectoryArg2("c3-obj", .{ .make_absolute = true });
    c3.addArg("-o");
    _ = c3.addOutputFileArg2("fluxion-shader-c3-tests", .{ .make_absolute = true });
    // c3c leaves a build/ directory wherever it runs; somewhere that is not
    // the source tree.
    const c3_scratch = b.addWriteFiles();
    _ = c3_scratch.add("README", "c3c working directory");
    c3.setCwd(c3_scratch.getDirectory());
    b.step("test-c3", "Run the C3 module's tests").dependOn(&c3.step);
}

/// The Fluxion Foundation's headers: fluxion_basics.h, which the C header
/// includes, and fluxion_test.h, which the C tests do.
fn useFoundation(b: *std.Build, m: anytype) void {
    const foundation = b.dependency("fluxion_foundation", .{});
    m.addIncludePath(foundation.path("Code/Foundation/Basics"));
    m.addIncludePath(foundation.path("Code/Foundation/Testing"));
}

/// The oldest processor the library runs on, stated so that it does not depend
/// on the building computer's own: x86-64-v3 (AVX2 and FMA), as the games
/// compiled ahead of time are for. `-Dcpu` names another. A computer of another
/// kind builds for itself.
fn oldestProcessor(b: *std.Build) std.Target.Query {
    if (b.graph.host.result.cpu.arch != .x86_64) return .{};
    return .{ .cpu_model = .{ .explicit = &std.Target.x86.cpu.x86_64_v3 } };
}
