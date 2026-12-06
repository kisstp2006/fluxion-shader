// SPDX-License-Identifier: CC0-1.0

//! Compiling shaders, timed: each stage of the front end on its own, each
//! target's emitter on its own, and the whole compile.
//!
//!   zig build bench                          timings, printed
//!   zig build bench -- --out shader.json     and written as fluxion-bench-v1
//!   zig build bench -- --only emit --quick   some of them, five rounds
//!
//! One operation is the whole test corpus - every shader the suite hands to
//! the validators, the sprite, quad and demo shaders the examples compile
//! among them - so every run compiles the same sources. Work that a stage
//! allocates goes into an arena that is reset, keeping its memory, between
//! operations, as a compiler that runs again would.

const std = @import("std");
const builtin = @import("builtin");
const shader = @import("fluxion_shader");
const corpus = @import("shader_corpus");

const Allocator = std.mem.Allocator;
const Io = std.Io;
const ast = shader.ast;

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

    // ------------------------------------------------------------- sources
    var source_bytes: u64 = 0;
    var source_lines: u64 = 0;
    for (corpus.all) |entry| {
        source_bytes += entry.source.len;
        source_lines += std.mem.count(u8, entry.source, "\n") + 1;
    }
    try out.print("corpus: {d} shaders, {d} lines, {d} bytes\n", .{ corpus.all.len, source_lines, source_bytes });
    try bench.header();

    // What each stage starts from, made once and kept: the tokens for the
    // parser, checked trees for the emitters.
    const tokens = try arena.alloc([]const shader.lex.Token, corpus.all.len);
    const programs = try arena.alloc(ast.Program, corpus.all.len);
    for (corpus.all, tokens, programs) |entry, *t, *p| {
        var failure: shader.lex.Failure = undefined;
        t.* = try shader.lex.tokenize(arena, entry.source, &failure);
        var diagnostics: shader.Diagnostics = .init(entry.source, null_log);
        p.* = shader.front(arena, entry.source, &diagnostics) catch |err| {
            std.debug.print("{s}: {t}\n", .{ entry.name, err });
            return err;
        };
    }

    var scratch: std.heap.ArenaAllocator = .init(gpa);
    defer scratch.deinit();

    const front_per: Per = .{ .units = source_lines, .unit_name = "lines_s" };
    {
        var c: Lexing = .{ .scratch = &scratch, .bytes = source_bytes };
        try bench.run("lex-corpus", &c, front_per);
    }
    {
        var c: Parsing = .{ .scratch = &scratch, .tokens = tokens, .bytes = source_bytes };
        try bench.run("parse-corpus", &c, front_per);
    }
    {
        // Lexing, parsing and checking: what is left once the two above are
        // taken away is the checker's.
        var c: FrontEnd = .{ .scratch = &scratch, .bytes = source_bytes };
        try bench.run("front-lex-parse-sema-corpus", &c, front_per);
    }

    var text: Io.Writer.Allocating = .init(gpa);
    defer text.deinit();
    inline for (.{
        .{ "emit-glsl330-corpus", shader.target.Id.glsl_330 },
        .{ "emit-glsl-es300-corpus", shader.target.Id.glsl_es_300 },
        .{ "emit-hlsl50-corpus", shader.target.Id.hlsl_50 },
    }) |row| {
        var c: TextEmitting = .{ .programs = programs, .text = &text, .emit = shader.target.builtin_targets[@backingInt(row[1])].emit.text };
        try c.run(); // to know the size of what it writes
        try bench.run(row[0], &c, front_per);
    }
    {
        var c: SpirvEmitting = .{ .scratch = &scratch, .programs = programs };
        try c.run();
        try bench.run("emit-spirv-vulkan-corpus", &c, front_per);
    }

    {
        var c: Compiling = .{ .gpa = gpa, .options = .{} };
        try c.run();
        try bench.run("compile-all-targets-corpus", &c, front_per);
    }
    {
        var c: Compiling = .{ .gpa = gpa, .options = .{ .targets = .of(&.{.spirv_vulkan}) } };
        try c.run();
        try bench.run("compile-spirv-only-corpus", &c, front_per);
    }
    {
        var c: Compiling = .{ .gpa = gpa, .options = .{ .targets = .of(&.{.glsl_330}) } };
        try c.run();
        try bench.run("compile-glsl330-only-corpus", &c, front_per);
    }
    {
        // What an editor does on every keystroke.
        var c: Analysing = .{ .gpa = gpa, .scratch = &scratch, .bytes = source_bytes };
        try bench.run("editor-analyze-corpus", &c, front_per);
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

const Parsing = struct {
    scratch: *std.heap.ArenaAllocator,
    tokens: []const []const shader.lex.Token,
    bytes: u64,

    pub fn run(self: *Parsing) !void {
        _ = self.scratch.reset(.retain_capacity);
        for (corpus.all, self.tokens) |entry, tokens| {
            var diagnostics: shader.Diagnostics = .init(entry.source, null_log);
            const program = try shader.parse.parse(self.scratch.allocator(), tokens, &diagnostics);
            std.mem.doNotOptimizeAway(&program);
        }
    }
};

const FrontEnd = struct {
    scratch: *std.heap.ArenaAllocator,
    bytes: u64,

    pub fn run(self: *FrontEnd) !void {
        _ = self.scratch.reset(.retain_capacity);
        for (corpus.all) |entry| {
            var diagnostics: shader.Diagnostics = .init(entry.source, null_log);
            const program = try shader.front(self.scratch.allocator(), entry.source, &diagnostics);
            std.mem.doNotOptimizeAway(&program);
        }
    }
};

/// One text target, both stages of every shader, into one reused buffer.
const TextEmitting = struct {
    programs: []const ast.Program,
    text: *Io.Writer.Allocating,
    emit: shader.Target.TextFn,
    /// Bytes of source written.
    bytes: u64 = 0,

    pub fn run(self: *TextEmitting) !void {
        var written: u64 = 0;
        for (self.programs) |*program| {
            inline for (.{ .vertex, .fragment }) |stage| {
                self.text.clearRetainingCapacity();
                try self.emit(program, stage, &self.text.writer);
                written += self.text.written().len;
                std.mem.doNotOptimizeAway(self.text.written().ptr);
            }
        }
        self.bytes = written;
    }
};

const SpirvEmitting = struct {
    scratch: *std.heap.ArenaAllocator,
    programs: []const ast.Program,
    /// Bytes of SPIR-V written.
    bytes: u64 = 0,

    pub fn run(self: *SpirvEmitting) !void {
        _ = self.scratch.reset(.retain_capacity);
        var written: u64 = 0;
        for (self.programs) |*program| {
            inline for (.{ .vertex, .fragment }) |stage| {
                const words = try shader.spirv.emit(self.scratch.allocator(), program, stage, .{});
                written += words.len * 4;
                std.mem.doNotOptimizeAway(words.ptr);
            }
        }
        self.bytes = written;
    }
};

/// `compileWith`, the way a program calls it: a module made and freed.
const Compiling = struct {
    gpa: Allocator,
    options: shader.Options,
    /// Bytes of every output it wrote.
    bytes: u64 = 0,

    pub fn run(self: *Compiling) !void {
        var written: u64 = 0;
        for (corpus.all) |entry| {
            var module = try shader.compileWith(self.gpa, entry.source, null_log, self.options);
            defer module.deinit();
            for (module.outputs) |output| switch (output) {
                .text => |s| written += s.vertex.len + s.fragment.len,
                .words => |w| written += (w.vertex.len + w.fragment.len) * 4,
                .none => {},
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
