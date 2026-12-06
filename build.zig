// SPDX-License-Identifier: BSL-1.0

const std = @import("std");

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});

    // fluxion-text: the cursor the lexer reads with, and the line and column
    // a diagnostic is printed at.
    const text = b.dependency("fluxion_text", .{ .target = target, .optimize = optimize });

    // The importable module. Consumers do:
    //   const shader = @import("fluxion_shader");
    const mod = b.addModule("fluxion_shader", .{
        .root_source_file = b.path("src/root.zig"),
        .target = target,
        .optimize = optimize,
        .imports = &.{
            .{ .name = "fluxion_text", .module = text.module("fluxion_text") },
        },
    });

    // zig build test
    const tests = b.addTest(.{
        .name = "fluxion-shader-tests",
        .root_module = mod,
    });
    const run_tests = b.addRunArtifact(tests);
    const test_step = b.step("test", "Run the library test suite");
    test_step.dependOn(&run_tests.step);

    // zig build bench [-- --out shader.json]: lexing, parsing, checking and
    // each target's emitter timed over the test corpus. Always optimised, the
    // library and fluxion-text with it: a debug build's timings say nothing.
    const bench_optimize: std.lang.Optimize = if (optimize == .debug) .fast else optimize;
    const bench_text = b.dependency("fluxion_text", .{ .target = target, .optimize = bench_optimize }).module("fluxion_text");
    const bench_lib = b.createModule(.{
        .root_source_file = b.path("src/root.zig"),
        .target = target,
        .optimize = bench_optimize,
        .imports = &.{.{ .name = "fluxion_text", .module = bench_text }},
    });
    // The corpus, from a copy: the file itself already belongs to the
    // library's module, through its tests.
    const bench_corpus = b.createModule(.{
        .root_source_file = b.addWriteFiles().addCopyFile(b.path("src/corpus.zig"), "corpus.zig"),
        .target = target,
        .optimize = bench_optimize,
    });
    const bench_mod = b.createModule(.{
        .root_source_file = b.path("bench/bench.zig"),
        .target = target,
        .optimize = bench_optimize,
        .imports = &.{
            .{ .name = "fluxion_shader", .module = bench_lib },
            .{ .name = "shader_corpus", .module = bench_corpus },
        },
    });
    const bench = b.addExecutable(.{ .name = "fluxion-shader-bench", .root_module = bench_mod });
    const run_bench = b.addRunArtifact(bench);
    run_bench.addPassthruArgs();
    b.step("bench", "Time lexing, parsing, checking and emitting GLSL, HLSL and SPIR-V").dependOn(&run_bench.step);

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
}
