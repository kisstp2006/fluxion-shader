// SPDX-License-Identifier: MIT OR Apache-2.0

//! The programs the tests ask, when they are installed.
//!
//! What an emitter writes is only worth as much as what reads it, and the
//! things that read SPIR-V and HLSL are installed with the Vulkan SDK:
//! `spirv-val`, which says whether a module is valid for a Vulkan 1.0
//! environment; `spirv-cross`, a second and independent reader that turns a
//! module back into GLSL, HLSL and MSL; and `dxc`, which compiles HLSL for
//! shader model 6 - the toolchain the Direct3D 12 backend and a DXIL cooker
//! sit on. None of them is a dependency: a machine without them runs the rest
//! of the suite, and the tests that need them report **skipped**, visibly,
//! rather than passing.
//!
//! Each tool is looked for in the same places, in this order: `dxc` in the
//! DXC package the build fetched for the DXIL target, then on `PATH`, in
//! `%VULKAN_SDK%\Bin`, and in the SDK's default install directory.
//! It is found by running it, since running it is the only way to know it can
//! run.
//!
//! Only tests use this file; nothing in the library imports it.

const std = @import("std");
const fx_meta = @import("fx_meta.zig");
const builtin = @import("builtin");
const Io = std.Io;
const testing = std.testing;

const shader = @import("root.zig");
const test_options = @import("test_options");

/// The folder of the DXC the build fetched - `dxc.exe`, `dxcompiler.dll`
/// and `dxil.dll` - or null where there is none.
pub fn dxcDirectory() ?[:0]const u8 {
    const folder = comptime std.fmt.comptimePrint("{s}", .{test_options.dxc_directory});
    return if (folder.len == 0) null else folder;
}

pub const Tool = enum {
    spirv_val,
    spirv_cross,
    dxc,

    fn stem(self: Tool) []const u8 {
        return switch (self) {
            .spirv_val => "spirv-val",
            .spirv_cross => "spirv-cross",
            .dxc => "dxc",
        };
    }
};

/// Where the SDK this was written against puts its programs, for a machine on
/// which neither `PATH` nor `VULKAN_SDK` says.
const default_sdk_bin = "C:\\VulkanSDK\\1.4.350.0\\Bin";

const tool_count = fx_meta.enumFields(@typeInfo(Tool).@"enum").len;

// Found once per run, and kept for the life of the process. The strings are
// not the testing allocator's, which would call them leaks.
var searched: [tool_count]bool = @splat(false);
var located: [tool_count]?[]const u8 = @splat(null);

/// What to run for `tool`, or null if it is nowhere.
pub fn find(tool: Tool) ?[]const u8 {
    const slot = @backingInt(tool);
    if (searched[slot]) return located[slot];
    searched[slot] = true;

    const keep = std.heap.page_allocator;
    const exe = if (builtin.target.os.tag == .windows) ".exe" else "";
    const bare = keep.print("{s}{s}", .{ tool.stem(), exe }) catch return null;

    var candidates: [4]?[]const u8 = .{ null, bare, null, null };
    if (tool == .dxc) {
        if (dxcDirectory()) |folder| candidates[0] = keep.print("{s}{c}dxc{s}", .{ folder, std.Io.Dir.path.sep, exe }) catch null;
    }
    if (testing.environ.getAlloc(keep, "VULKAN_SDK")) |sdk| {
        candidates[2] = keep.print("{s}{c}Bin{c}{s}{s}", .{
            sdk, std.Io.Dir.path.sep, std.Io.Dir.path.sep, tool.stem(), exe,
        }) catch null;
    } else |_| {}
    if (builtin.target.os.tag == .windows) {
        candidates[3] = keep.print("{s}\\{s}{s}", .{ default_sdk_bin, tool.stem(), exe }) catch null;
    }

    for (candidates) |candidate| {
        const path = candidate orelse continue;
        if (runs(path)) {
            located[slot] = path;
            return path;
        }
    }
    return null;
}

/// Does this start? Every one of the three prints its version and stops.
fn runs(path: []const u8) bool {
    var child = std.process.spawn(testing.io, .{
        .argv = &.{ path, "--version" },
        .stdin = .ignore,
        .stdout = .ignore,
        .stderr = .ignore,
        .create_no_window = true,
    }) catch return false;
    _ = child.wait(testing.io) catch return false;
    return true;
}

/// One run of one tool.
pub const Job = struct {
    tool: Tool,
    /// Everything after the program's own name.
    args: []const []const u8,
};

pub const Outcome = struct {
    /// It ran and returned zero.
    ok: bool,
    /// What it printed, both streams, in memory of the caller's.
    log: []u8,
};

/// Run every job at once and wait for all of them. A tool takes tens of
/// milliseconds to start and a suite asks dozens of questions, so they are
/// asked together: each writes to a file of its own in `dir`, which is read
/// back afterwards, and nothing waits on a pipe.
pub fn runAll(gpa: std.mem.Allocator, dir: Io.Dir, jobs: []const Job) ![]Outcome {
    const io = testing.io;
    const children = try gpa.alloc(?std.process.Child, jobs.len);
    defer gpa.free(children);
    @memset(children, null);
    const outcomes = try gpa.alloc(Outcome, jobs.len);
    errdefer gpa.free(outcomes);

    var argv_arena: std.heap.ArenaAllocator = .init(gpa);
    defer argv_arena.deinit();

    for (jobs, 0..) |job, index| {
        var name: [32]u8 = undefined;
        const log_name = try std.mem.print(&name, "tool-{d}.log", .{index});
        const log_file = try dir.createFile(io, log_name, .{});
        defer log_file.close(io);

        const path = find(job.tool) orelse return error.ToolMissing;
        const argv = try argv_arena.allocator().alloc([]const u8, job.args.len + 1);
        argv[0] = path;
        @memcpy(argv[1..], job.args);
        children[index] = try std.process.spawn(io, .{
            .argv = argv,
            .stdin = .ignore,
            .stdout = .{ .file = log_file },
            .stderr = .{ .file = log_file },
            .create_no_window = true,
        });
    }

    for (children, outcomes, 0..) |*child, *outcome, index| {
        const term = try child.*.?.wait(io);
        var name: [32]u8 = undefined;
        const log_name = try std.mem.print(&name, "tool-{d}.log", .{index});
        outcome.* = .{
            .ok = switch (term) {
                .exited => |code| code == 0,
                else => false,
            },
            .log = try dir.readFileAlloc(io, log_name, gpa, .limited(1 << 20)),
        };
    }
    return outcomes;
}

fn freeOutcomes(gpa: std.mem.Allocator, outcomes: []Outcome) void {
    for (outcomes) |outcome| gpa.free(outcome.log);
    gpa.free(outcomes);
}

/// Which questions to ask about a shader. Each one is only asked when its
/// tool is installed.
pub const Want = struct {
    spirv_val: bool = true,
    spirv_cross: bool = true,
    dxc: bool = true,

    fn bits(self: Want) u64 {
        return @as(u64, @intFromBool(self.spirv_val)) | @as(u64, @intFromBool(self.spirv_cross)) << 1 |
            @as(u64, @intFromBool(self.dxc)) << 2;
    }
};

/// A source that has been through every tool already, so that a shader the
/// suite compiles a dozen times is asked about once.
var seen: std.AutoHashMapUnmanaged(u64, void) = .empty;

/// Hold one shader to everything that can be asked about it.
///
/// Structurally, always: the header, the lengths, the ids, the sections and
/// the blocks of both SPIR-V modules, which needs no tool. And then, for each
/// tool that is installed: `spirv-val` on both stages under
/// `--target-env vulkan1.0`; `spirv-cross` turning both back into HLSL, into Vulkan GLSL and into MSL; and
/// `dxc` compiling the HLSL of both stages as shader model 6.0 and as 5.1,
/// entry point `main`. Anything a tool rejects fails with what it said.
///
/// `hlsl_valid` is false for a shader that is fine in the language and that
/// Direct3D cannot say at all - the corpus lists why.
pub fn checkShader(
    gpa: std.mem.Allocator,
    name: []const u8,
    source: []const u8,
    hlsl_valid: bool,
    want: Want,
) !void {
    return checkShaderWith(gpa, name, source, hlsl_valid, want, .{});
}

/// What a shader is compiled with besides its targets, for `checkShaderWith`.
pub const Compiled = struct { depth_only: bool = false };

/// `checkShader`, for a shader compiled with `compiled`.
pub fn checkShaderWith(
    gpa: std.mem.Allocator,
    name: []const u8,
    source: []const u8,
    hlsl_valid: bool,
    want: Want,
    compiled: Compiled,
) !void {
    const key = std.hash.Wyhash.hash(want.bits() << 2 | @as(u64, @intFromBool(compiled.depth_only)) << 1 | @intFromBool(hlsl_valid), source);
    const keep = std.heap.page_allocator;
    if (seen.contains(key)) return;
    try seen.put(keep, key, {});

    var log: Io.Writer.Allocating = .init(gpa);
    defer log.deinit();
    var module = shader.compileWith(gpa, source, &log.writer, .{
        .targets = .of(&.{ .hlsl_50, .spirv_vulkan }),
        .depth_only = compiled.depth_only,
    }) catch |err| {
        std.debug.print("\n`{s}` did not compile to SPIR-V: {s}\n{s}\n", .{ name, @errorName(err), log.written() });
        return err;
    };
    defer module.deinit();
    const words = module.output(.spirv_vulkan).words;

    // The structure, which needs no tool.
    inline for (.{ .{ "vertex", words.vertex }, .{ "fragment", words.fragment } }) |stage| {
        var problems: Io.Writer.Allocating = .init(gpa);
        defer problems.deinit();
        shader.spirv.check.verify(gpa, stage[1], &problems.writer) catch |err| {
            std.debug.print("\nthe {s} module of `{s}` is malformed:\n{s}\n", .{ stage[0], name, problems.written() });
            return err;
        };
    }

    const run_val = want.spirv_val and find(.spirv_val) != null;
    const run_cross = want.spirv_cross and find(.spirv_cross) != null;
    const run_dxc = want.dxc and hlsl_valid and find(.dxc) != null;
    if (!run_val and !run_cross and !run_dxc) return;

    var tmp = testing.tmpDir(.{});
    defer tmp.cleanup();
    const io = testing.io;

    var jobs: std.ArrayList(Job) = .empty;
    defer jobs.deinit(gpa);
    var labels: std.ArrayList([]const u8) = .empty;
    defer labels.deinit(gpa);
    var arena: std.heap.ArenaAllocator = .init(gpa);
    defer arena.deinit();
    const a = arena.allocator();

    // Where each file is, as the tools are told it.
    const root = try tmp.dir.realPathFileAlloc(io, ".", a);

    const stages = [_]struct { label: []const u8, words: []const u32, hlsl: []const u8, sm6: []const u8, sm51: []const u8 }{
        .{ .label = "vertex", .words = words.vertex, .hlsl = module.hlsl.vertex, .sm6 = "vs_6_0", .sm51 = "vs_5_1" },
        .{ .label = "fragment", .words = words.fragment, .hlsl = module.hlsl.fragment, .sm6 = "ps_6_0", .sm51 = "ps_5_1" },
    };
    for (stages) |stage| {
        const spv_name = try a.print("{s}.spv", .{stage.label});
        try tmp.dir.writeFile(io, .{ .sub_path = spv_name, .data = std.mem.sliceAsBytes(stage.words) });
        const spv_path = try std.Io.Dir.path.join(a, &.{ root, spv_name });

        if (run_val) {
            try jobs.append(gpa, .{ .tool = .spirv_val, .args = try dupeArgs(a, &.{ "--target-env", "vulkan1.0", spv_path }) });
            try labels.append(gpa, try a.print("spirv-val on the {s} module", .{stage.label}));
        }
        if (run_cross) {
            // Three independent writers of three languages: if they can all
            // read it, it is a module and not merely something `spirv-val`
            // let through.
            const modes = [_][]const []const u8{
                &.{ "--hlsl", "--shader-model", "50" },
                &.{"--vulkan-semantics"},
                &.{"--msl"},
            };
            for (modes) |mode| {
                const args = try a.alloc([]const u8, mode.len + 1);
                args[0] = spv_path;
                @memcpy(args[1..], mode);
                try jobs.append(gpa, .{ .tool = .spirv_cross, .args = args });
                try labels.append(gpa, try a.print("spirv-cross {s} on the {s} module", .{ mode[0], stage.label }));
            }
        }
        if (run_dxc) {
            const hlsl_name = try a.print("{s}.hlsl", .{stage.label});
            try tmp.dir.writeFile(io, .{ .sub_path = hlsl_name, .data = stage.hlsl });
            const hlsl_path = try std.Io.Dir.path.join(a, &.{ root, hlsl_name });
            for ([_][]const u8{ stage.sm6, stage.sm51 }) |profile| {
                const out_name = try a.print("{s}-{s}.bin", .{ stage.label, profile });
                const out_path = try std.Io.Dir.path.join(a, &.{ root, out_name });
                try jobs.append(gpa, .{ .tool = .dxc, .args = try dupeArgs(a, &.{ "-T", profile, "-E", "main", hlsl_path, "-Fo", out_path }) });
                try labels.append(gpa, try a.print("dxc -T {s} on the {s} HLSL", .{ profile, stage.label }));
            }
        }
    }

    const outcomes = try runAll(gpa, tmp.dir, jobs.items);
    defer freeOutcomes(gpa, outcomes);
    var failed = false;
    for (outcomes, labels.items) |outcome, label| {
        if (outcome.ok) continue;
        failed = true;
        std.debug.print("\n`{s}`: {s} said no:\n{s}\n", .{ name, label, outcome.log });
    }
    if (failed) return error.ToolRejected;
}

/// Every stage, and what DXC calls its shader model 6.6 profile.
const modern_stages = [_]struct { stage: shader.Stage, profile: []const u8 }{
    .{ .stage = .vertex, .profile = "vs_6_6" },
    .{ .stage = .fragment, .profile = "ps_6_6" },
    .{ .stage = .compute, .profile = "cs_6_6" },
    .{ .stage = .task, .profile = "as_6_6" },
    .{ .stage = .mesh, .profile = "ms_6_6" },
};

/// Hold a shader with anything newer than a vertex and a fragment stage to
/// everything that can be asked about it.
///
/// Always: the structure of every stage's SPIR-V, which is 1.5, and - when
/// the build fetched DXC - its DXIL, which DXC compiled, validated and
/// signed. And then, for each tool that is installed: `dxc` compiling every
/// stage's HLSL 6.6, and its HLSL 5.0 where `hlsl_50` says there is one;
/// `spirv-val` on every module under `--target-env vulkan1.3`; and
/// `spirv-cross` turning every module back into Vulkan GLSL and HLSL 6.6.
pub fn checkModern(gpa: std.mem.Allocator, name: []const u8, source: []const u8, hlsl_50: bool) !void {
    const folder = dxcDirectory();
    var targets: shader.target.Set = .modern;
    if (hlsl_50) targets = targets.with(.hlsl_50);
    if (folder != null) targets = targets.with(.dxil);

    var log: Io.Writer.Allocating = .init(gpa);
    defer log.deinit();
    var module = shader.compileWith(gpa, source, &log.writer, .{ .targets = targets, .dxc_directory = folder }) catch |err| {
        std.debug.print("\n`{s}` did not compile: {s}\n{s}\n", .{ name, @errorName(err), log.written() });
        return err;
    };
    defer module.deinit();
    const words = module.output(.spirv_vulkan).words;
    const hlsl = module.output(.hlsl_66).text;

    for (modern_stages) |each| {
        if (!module.has(each.stage)) continue;
        const stage_words = words.of(each.stage);
        if (stage_words.len < 5 or stage_words[1] != shader.spirv.op.version_1_5) {
            std.debug.print("\nthe {t} module of `{s}` is not SPIR-V 1.5\n", .{ each.stage, name });
            return error.ToolRejected;
        }
        var problems: Io.Writer.Allocating = .init(gpa);
        defer problems.deinit();
        shader.spirv.check.verify(gpa, stage_words, &problems.writer) catch |err| {
            std.debug.print("\nthe {t} module of `{s}` is malformed:\n{s}\n", .{ each.stage, name, problems.written() });
            return err;
        };
        if (folder != null and !std.mem.startsWith(u8, module.output(.dxil).bytes.of(each.stage), "DXBC")) {
            std.debug.print("\nthe {t} DXIL of `{s}` is not a DXIL container\n", .{ each.stage, name });
            return error.ToolRejected;
        }
    }

    const run_val = find(.spirv_val) != null;
    const run_cross = find(.spirv_cross) != null;
    const run_dxc = find(.dxc) != null;
    if (!run_val and !run_cross and !run_dxc) return;

    var tmp = testing.tmpDir(.{});
    defer tmp.cleanup();
    const io = testing.io;
    var jobs: std.ArrayList(Job) = .empty;
    defer jobs.deinit(gpa);
    var labels: std.ArrayList([]const u8) = .empty;
    defer labels.deinit(gpa);
    var arena: std.heap.ArenaAllocator = .init(gpa);
    defer arena.deinit();
    const a = arena.allocator();
    const root = try tmp.dir.realPathFileAlloc(io, ".", a);

    for (modern_stages) |each| {
        if (!module.has(each.stage)) continue;
        const spv_name = try a.print("{t}.spv", .{each.stage});
        try tmp.dir.writeFile(io, .{ .sub_path = spv_name, .data = std.mem.sliceAsBytes(words.of(each.stage)) });
        const spv_path = try std.Io.Dir.path.join(a, &.{ root, spv_name });
        if (run_val) {
            try jobs.append(gpa, .{ .tool = .spirv_val, .args = try dupeArgs(a, &.{ "--target-env", "vulkan1.3", spv_path }) });
            try labels.append(gpa, try a.print("spirv-val on the {t} module", .{each.stage}));
        }
        if (run_cross) {
            const modes = [_][]const []const u8{ &.{"--vulkan-semantics"}, &.{ "--hlsl", "--shader-model", "66" } };
            for (modes) |mode| {
                const args = try a.alloc([]const u8, mode.len + 1);
                args[0] = spv_path;
                @memcpy(args[1..], mode);
                try jobs.append(gpa, .{ .tool = .spirv_cross, .args = args });
                try labels.append(gpa, try a.print("spirv-cross {s} on the {t} module", .{ mode[0], each.stage }));
            }
        }
        if (run_dxc) {
            const hlsl_name = try a.print("{t}.hlsl", .{each.stage});
            try tmp.dir.writeFile(io, .{ .sub_path = hlsl_name, .data = hlsl.of(each.stage) });
            const hlsl_path = try std.Io.Dir.path.join(a, &.{ root, hlsl_name });
            const out_path = try std.Io.Dir.path.join(a, &.{ root, try a.print("{t}.dxil", .{each.stage}) });
            try jobs.append(gpa, .{ .tool = .dxc, .args = try dupeArgs(a, &.{ "-T", each.profile, "-E", "main", "-HV", "2021", hlsl_path, "-Fo", out_path }) });
            try labels.append(gpa, try a.print("dxc -T {s} on the {t} HLSL", .{ each.profile, each.stage }));
        }
    }
    if (run_dxc and hlsl_50) {
        const hlsl_path = try std.Io.Dir.path.join(a, &.{ root, "compute-50.hlsl" });
        try tmp.dir.writeFile(io, .{ .sub_path = "compute-50.hlsl", .data = module.hlsl.compute });
        const out_path = try std.Io.Dir.path.join(a, &.{ root, "compute-50.bin" });
        try jobs.append(gpa, .{ .tool = .dxc, .args = try dupeArgs(a, &.{ "-T", "cs_5_1", "-E", "main", hlsl_path, "-Fo", out_path }) });
        try labels.append(gpa, "dxc -T cs_5_1 on the HLSL 5.0");
    }

    const outcomes = try runAll(gpa, tmp.dir, jobs.items);
    defer freeOutcomes(gpa, outcomes);
    var failed = false;
    for (outcomes, labels.items) |outcome, label| {
        if (outcome.ok) continue;
        failed = true;
        std.debug.print("\n`{s}`: {s} said no:\n{s}\n", .{ name, label, outcome.log });
    }
    if (failed) return error.ToolRejected;
}

fn dupeArgs(a: std.mem.Allocator, args: []const []const u8) ![]const []const u8 {
    return a.dupe([]const u8, args);
}

/// What `dxc` prints for one HLSL source when it is not asked to write a
/// file: the disassembly, which begins with the layout of every constant
/// buffer it kept - each member and the byte offset Direct3D put it at.
/// Owned by the caller. Null-free: it fails with `error.ToolRejected` when the
/// source does not compile.
pub fn dxcListing(gpa: std.mem.Allocator, hlsl: []const u8, profile: []const u8) ![]u8 {
    var tmp = testing.tmpDir(.{});
    defer tmp.cleanup();
    const io = testing.io;

    try tmp.dir.writeFile(io, .{ .sub_path = "listing.hlsl", .data = hlsl });
    var arena: std.heap.ArenaAllocator = .init(gpa);
    defer arena.deinit();
    const path = try std.Io.Dir.path.join(arena.allocator(), &.{
        try tmp.dir.realPathFileAlloc(io, ".", arena.allocator()), "listing.hlsl",
    });

    const outcomes = try runAll(gpa, tmp.dir, &.{.{
        .tool = .dxc,
        .args = &.{ "-T", profile, "-E", "main", path },
    }});
    defer gpa.free(outcomes);
    errdefer gpa.free(outcomes[0].log);
    if (!outcomes[0].ok) {
        std.debug.print("\ndxc -T {s} said no:\n{s}\n", .{ profile, outcomes[0].log });
        return error.ToolRejected;
    }
    return outcomes[0].log;
}
