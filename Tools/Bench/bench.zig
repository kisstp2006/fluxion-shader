// SPDX-License-Identifier: MIT OR Apache-2.0

//! Compiling shaders, timed: the lexer on its own, the front end (lexing,
//! parsing, checking) on its own, each target compiled alone, every target
//! at once, what an editor asks on a keystroke, and the compute, task and
//! mesh shaders of the modern corpus to HLSL 6.6 and SPIR-V 1.5.
//!
//!   zig build bench                          timings, printed
//!   zig build bench -- --out shader.json     and written as fluxion-bench-v1
//!   zig build bench -- --only compile --quick   some of them, five rounds
//!
//! One operation is the whole test corpus - every shader the suite hands to
//! the validators, the sprite, quad and demo shaders the examples compile
//! among them - so every run compiles the same sources. A target's emitter
//! costs what its `compile-*-only` case takes beyond `check-corpus`. DXIL is
//! not timed: that is DXC's time, not this compiler's.

const std = @import("std");
const builtin = @import("builtin");
const shader = @import("fluxion_shader");
const corpus = @import("shader_corpus");

const Allocator = std.mem.Allocator;
const Io = std.Io;

const lib_name = "shader";

pub fn main(init: std.process.Init) !void {
    const gpa = init.gpa;
    const io = init.io;
    const arena = init.arena.allocator();
    const args = try init.minimal.args.toSlice(arena);

    var options: Options = .{};
    var i: usize = 1;
    while (i < args.len) : (i += 1) {
        const a = args[i];
        const value = if (i + 1 < args.len) args[i + 1] else "";
        if (std.mem.eql(u8, a, "--out")) {
            options.out_path = value;
            i += 1;
        } else if (std.mem.eql(u8, a, "--only")) {
            options.only = value;
            i += 1;
        } else if (std.mem.eql(u8, a, "--rounds")) {
            options.rounds = std.math.clamp(try std.fmt.parseInt(usize, value, 10), 1, max_rounds);
            i += 1;
        } else if (std.mem.eql(u8, a, "--quick")) {
            options.rounds = 5;
        } else {
            std.debug.print("unknown argument: {s}\n", .{a});
            return error.BadArgument;
        }
    }

    var stdout_buffer: [4096]u8 = undefined;
    var stdout: Io.File.Writer = .init(.stdout(), io, &stdout_buffer);
    const out = &stdout.interface;
    defer out.flush() catch {};

    var bench: Bench = .{ .io = io, .arena = arena, .out = out, .options = options };

    const source_bytes = bytesOf(&corpus.all);
    const source_lines = linesOf(&corpus.all);
    try out.print("corpus: {d} shaders, {d} lines, {d} bytes\n", .{ corpus.all.len, source_lines, source_bytes });
    try out.print("modern corpus: {d} shaders, {d} lines, {d} bytes\n", .{ corpus.modern.len, linesOf(&corpus.modern), bytesOf(&corpus.modern) });
    try bench.header();

    var scratch: std.heap.ArenaAllocator = .init(gpa);
    defer scratch.deinit();

    const per: Per = .{ .units = source_lines, .unit_name = "lines_s" };
    {
        var c: Lexing = .{ .scratch = &scratch, .bytes = source_bytes };
        try bench.run("lex-corpus", &c, per);
    }
    inline for (.{
        .{ "check-corpus", &.{} },
        .{ "compile-glsl330-only-corpus", &.{.glsl_330} },
        .{ "compile-glsl-es300-only-corpus", &.{.glsl_es_300} },
        .{ "compile-hlsl50-only-corpus", &.{.hlsl_50} },
        .{ "compile-spirv-only-corpus", &.{.spirv_vulkan} },
    }) |row| {
        var c: Compiling = .{ .gpa = gpa, .options = .{ .targets = .of(row[1]) } };
        try c.run();
        try bench.run(row[0], &c, per);
    }
    {
        var c: Compiling = .{ .gpa = gpa, .options = .{} };
        try c.run();
        try bench.run("compile-all-targets-corpus", &c, per);
    }
    {
        // What an editor does on every keystroke.
        var c: Analysing = .{ .gpa = gpa, .scratch = &scratch, .bytes = source_bytes };
        try bench.run("editor-analyze-corpus", &c, per);
    }
    {
        var c: Compiling = .{ .gpa = gpa, .options = .{ .targets = .modern }, .shaders = &corpus.modern };
        try c.run();
        try bench.run("compile-modern-corpus", &c, .{ .units = linesOf(&corpus.modern), .unit_name = "lines_s" });
    }

    try bench.finish(gpa);
}

// -------------------------------------------------------------------------
// What is timed
// -------------------------------------------------------------------------

var discarding_buffer: [256]u8 = undefined;
var discarding: Io.Writer.Discarding = .init(&discarding_buffer);
/// Where the log goes. The corpus compiles cleanly, so nothing is written.
const null_log: *Io.Writer = &discarding.writer;

fn bytesOf(shaders: []const corpus.Shader) u64 {
    var bytes: u64 = 0;
    for (shaders) |entry| bytes += entry.source.len;
    return bytes;
}

fn linesOf(shaders: []const corpus.Shader) u64 {
    var lines: u64 = 0;
    for (shaders) |entry| lines += std.mem.count(u8, entry.source, "\n") + 1;
    return lines;
}

const Lexing = struct {
    scratch: *std.heap.ArenaAllocator,
    bytes: u64,

    pub fn run(self: *Lexing) !void {
        _ = self.scratch.reset(.retain_capacity);
        for (corpus.all) |entry| {
            var failure: shader.lex.Failure = undefined;
            const tokens = try shader.lex.tokenize(self.scratch.allocator(), entry.source, &failure);
            std.mem.doNotOptimizeAway(tokens.ptr);
        }
    }
};

/// `compileWith`, the way a program calls it: a module made and freed.
const Compiling = struct {
    gpa: Allocator,
    options: shader.Options,
    /// What one operation compiles.
    shaders: []const corpus.Shader = &corpus.all,
    /// Bytes of every output it wrote.
    bytes: u64 = 0,

    pub fn run(self: *Compiling) !void {
        var written: u64 = 0;
        for (self.shaders) |entry| {
            var module = try shader.compileWith(self.gpa, entry.source, null_log, self.options);
            defer module.deinit();
            for (module.outputs) |output| inline for (comptime std.enums.values(shader.Stage)) |stage| {
                written += switch (output) {
                    .text => |s| s.of(stage).len,
                    .words => |w| w.of(stage).len * @sizeOf(u32),
                    .bytes => |b| b.of(stage).len,
                    .none => 0,
                };
            };
        }
        std.mem.doNotOptimizeAway(written);
        self.bytes = written;
    }
};

const Analysing = struct {
    gpa: Allocator,
    scratch: *std.heap.ArenaAllocator,
    bytes: u64,

    pub fn run(self: *Analysing) !void {
        _ = self.scratch.reset(.retain_capacity);
        for (corpus.all) |entry| {
            const analysis = try shader.service.analyze(self.gpa, self.scratch.allocator(), entry.source);
            std.mem.doNotOptimizeAway(&analysis);
        }
    }
};

// -------------------------------------------------------------------------
// Timing and the fluxion-bench-v1 file
// -------------------------------------------------------------------------

const max_rounds = 64;
const min_round_ns = 30 * std.time.ns_per_ms;

const Options = struct {
    out_path: ?[]const u8 = null,
    only: ?[]const u8 = null,
    rounds: usize = 9,
};

/// How a case's figures are worked out from its per-operation time.
const Per = struct {
    /// Things done per operation, for `<unit_name>` a second. Zero: none.
    units: u64 = 0,
    unit_name: []const u8 = "",
};

const Result = struct {
    name: []const u8,
    ns_median: u64,
    ns_p95: u64,
    iters: u64,
    bytes: u64,
    per: Per,
};

const Bench = struct {
    io: Io,
    arena: Allocator,
    out: *Io.Writer,
    options: Options,
    results: std.ArrayList(Result) = .empty,

    fn header(self: *Bench) !void {
        try self.out.print("{s:<30}{s:>12}{s:>12}{s:>8}{s:>16}\n", .{ "case", "median", "p95", "spread", "rate" });
    }

    /// Times `case.run()`: once to warm up and size a round, then `rounds`
    /// rounds of at least 30 ms each. The result is per operation.
    fn run(self: *Bench, name: []const u8, case: anytype, per: Per) !void {
        if (self.options.only) |o| if (std.mem.indexOf(u8, name, o) == null) return;
        const start = Io.Timestamp.now(self.io, .awake);
        try case.run();
        const once = @max(nanosSince(self.io, start), 1);
        const reps: u64 = @max(1, min_round_ns / once);

        var samples: [max_rounds]u64 = undefined;
        const rounds = self.options.rounds;
        for (samples[0..rounds]) |*sample| {
            const t = Io.Timestamp.now(self.io, .awake);
            for (0..reps) |_| try case.run();
            sample.* = nanosSince(self.io, t) / reps;
        }
        std.mem.sort(u64, samples[0..rounds], {}, std.sort.asc(u64));
        const p95_index = @min(rounds - 1, (rounds * 95 + 99) / 100 - 1);
        const r: Result = .{
            .name = name,
            .ns_median = @max(samples[rounds / 2], 1),
            .ns_p95 = samples[p95_index],
            .iters = reps * rounds,
            .bytes = case.bytes,
            .per = per,
        };
        try self.results.append(self.arena, r);
        try self.print(r);
    }

    fn print(self: *Bench, r: Result) !void {
        try self.out.print("{s:<30}{d:>9.3} ms{d:>9.3} ms{d:>7.1}%", .{
            r.name, ms(r.ns_median), ms(r.ns_p95), spreadPct(r),
        });
        if (r.per.units != 0) try self.out.print("{d:>14.0} {s}", .{ rate(r), r.per.unit_name });
        try self.out.writeAll("\n");
        try self.out.flush();
    }

    fn finish(self: *Bench, gpa: Allocator) !void {
        const path = self.options.out_path orelse return;
        var j: Io.Writer.Allocating = .init(gpa);
        defer j.deinit();
        const w = &j.writer;
        try w.print("{{\"schema\": \"fluxion-bench-v1\", \"lib\": \"{s}\", \"machine\": {{\"cpu\": \"{s}\", \"arch\": \"{s}\", \"os\": \"{s}\"}}, \"optimize\": \"{s}\", \"rounds\": {d},\n \"results\": [\n", .{
            lib_name, builtin.cpu.model.name, @tagName(builtin.cpu.arch), @tagName(builtin.os.tag), @tagName(builtin.mode), self.options.rounds,
        });
        for (self.results.items, 0..) |r, k| {
            try w.print("  {{\"lib\": \"{s}\", \"case\": \"{s}\", \"better\": \"lower\", \"ns_median\": {d}, \"ns_p95\": {d}, \"bytes\": {d}, \"iters\": {d}, \"extra\": {{\"spread_pct\": {d:.2}", .{
                lib_name, r.name, r.ns_median, r.ns_p95, r.bytes, r.iters, spreadPct(r),
            });
            if (r.per.units != 0) try w.print(", \"{s}\": {d:.0}", .{ r.per.unit_name, rate(r) });
            if (r.bytes != 0) try w.print(", \"gb_s\": {d:.3}", .{@as(f64, @floatFromInt(r.bytes)) / @as(f64, @floatFromInt(r.ns_median))});
            try w.print("}}}}{s}\n", .{if (k + 1 < self.results.items.len) "," else ""});
        }
        try w.writeAll(" ]}\n");
        try Io.Dir.cwd().writeFile(self.io, .{ .sub_path = path, .data = j.written() });
        try self.out.print("wrote {s}\n", .{path});
    }
};

fn nanosSince(io: Io, start: Io.Timestamp) u64 {
    const elapsed = start.durationTo(Io.Timestamp.now(io, .awake));
    return @intCast(elapsed.nanoseconds);
}

fn ms(ns: u64) f64 {
    return @as(f64, @floatFromInt(ns)) / 1e6;
}

fn spreadPct(r: Result) f64 {
    const median: f64 = @floatFromInt(r.ns_median);
    return 100 * (@as(f64, @floatFromInt(r.ns_p95)) - median) / median;
}

fn rate(r: Result) f64 {
    return @as(f64, @floatFromInt(r.per.units)) / (@as(f64, @floatFromInt(r.ns_median)) / 1e9);
}
