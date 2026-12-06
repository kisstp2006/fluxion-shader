// SPDX-License-Identifier: BSL-1.0

//! Fluxion Shader - one shader, in the language of whichever backend asks.
//!
//! A small shading language, read once and written out as many times as there
//! are targets: as GLSL 3.30 core, as GLSL ES 3.00 and as HLSL for shader
//! model 5.0 - which are what [Fluxion RHI](https://github.com/kisstp2006/fluxion-rhi)'s
//! OpenGL, WebGL and Direct3D backends take - and, when asked for, as SPIR-V
//! for Vulkan. Beside them come the numbers a pipeline is described with -
//! which location an attribute is at, which slot a block is bound to, where
//! each of its fields starts - so that they are written once, in the shader,
//! and read back rather than repeated.
//!
//! ```zig
//! const shader = @import("fluxion_shader");
//!
//! var log: std.Io.Writer.Allocating = .init(gpa);
//! defer log.deinit();
//!
//! var module = shader.compile(gpa, source, &log.writer) catch {
//!     std.debug.print("{s}\n", .{log.written()});
//!     return error.ShaderFailed;
//! };
//! defer module.deinit();
//!
//! const handle = try device.createShader(.{
//!     .glsl = .{ .vertex = module.glsl.vertex, .fragment = module.glsl.fragment },
//!     .glsl_es = .{ .vertex = module.glsl_es.vertex, .fragment = module.glsl_es.fragment },
//!     .hlsl = .{ .vertex = module.hlsl.vertex, .fragment = module.hlsl.fragment },
//! });
//! ```
//!
//! And the source it read:
//!
//! ```
//! attribute vec2 corner : 0;
//! varying vec2 uv;
//! uniform Frame : 0 { mat4 projection; }
//! texture2d atlas : 0;
//!
//! vertex {
//!     uv = corner;
//!     position = projection * vec4(corner, 0.0, 1.0);
//! }
//!
//! fragment {
//!     target = sample(atlas, uv);
//! }
//! ```
//!
//! **It is a compiler, not a translator.** The source is parsed, checked and
//! emitted, so a mistake is a message with a line and a column on it rather
//! than something a driver says later in a language the author did not write.
//!
//! **The compiler is C.** The lexer, the parser, the checker and the four
//! emitters are the C core in `Code/ShaderCompiler` - which the C3 module and
//! the C# binding are too, so every language writes the same bytes for the
//! same source - and this module is the Zig API over it. `compileWith`
//! writes the targets it is asked for and `Module.output` hands back what
//! each wrote, as text or as binary words:
//!
//! ```zig
//! var module = try shader.compileWith(gpa, source, &log.writer, .{
//!     .targets = .of(&.{.spirv_vulkan}),
//! });
//! defer module.deinit();
//! const spirv = module.output(.spirv_vulkan).words; // .vertex, .fragment: []const u32
//! ```
//!
//! **SPIR-V is Vulkan 1.0's.** One module per stage, SPIR-V 1.0, capability
//! `Shader`, entry point `main`, and nothing that needs a later version or an
//! extension. What `spirv` does with an attribute, a varying, a block and a
//! texture is a pure function of its kind and its slot, and is written down in
//! the C core's `spirv.c`.
//!
//! **It does not have everything.** No arrays outside a uniform block, no
//! structs, no integer vectors, no matrix literals, no compute stage. Most of those are left out
//! for one reason: they are where GLSL and HLSL stop agreeing, and a library
//! that emitted both from one description would be promising something it
//! could not keep. The README names each one and why.
//!
//! Nothing here allocates except through the allocator handed to `compile`,
//! and nothing here talks to a driver.

const std = @import("std");
const Allocator = std.mem.Allocator;
const c = @import("c_api");

pub const ast = @import("ast.zig");
pub const lex = @import("lex.zig");
pub const glsl = @import("glsl.zig");
pub const target = @import("target.zig");
/// SPIR-V's numbers, and a reader that checks a module's structure: for
/// tests and tools that look inside `Module.spirv`.
pub const spirv = struct {
    pub const op = @import("spirv/op.zig");
    pub const check = @import("spirv/check.zig");
};
/// What an editor asks of a shader being written. See `service`.
pub const service = @import("service.zig");

/// What comes out. See `Module`.
pub const Module = @import("Module.zig");

/// Every type the language has. See `ast`.
pub const Type = ast.Type;

/// The functions it brings with it. See `ast`.
pub const Builtin = ast.Builtin;

pub const Attribute = Module.Attribute;
pub const Block = Module.Block;
pub const Field = Module.Field;
pub const Texture = Module.Texture;
pub const Sources = Module.Sources;
pub const Words = Module.Words;
pub const Output = Module.Output;

/// What `compileWith` is asked for: which targets, and how SPIR-V is laid out.
pub const Options = target.Options;
/// Where SPIR-V puts uniform blocks and textures. See `target.BindingLayout`.
pub const BindingLayout = target.BindingLayout;

pub const Error = error{
    /// The source did not compile. Everything wrong with it has been written
    /// to the log by then.
    CompileFailed,
} || Allocator.Error;

/// Read one source and write out eight: two stages in each of the four
/// languages Fluxion RHI's backends take - GLSL, GLSL ES, HLSL and SPIR-V -
/// so that the one shader, handed over whole, runs on every backend.
///
/// Every complaint goes to `log`, in the order it was found, each with the
/// line it happened on and a caret under the column. A log that stays empty
/// is the only proof that nothing was wrong.
///
/// This is `compileWith` asked for every target it ships.
pub fn compile(gpa: Allocator, source: []const u8, log: *std.Io.Writer) Error!Module {
    return compileWith(gpa, source, log, .{});
}

/// Read one source and write out whichever targets `options` names.
///
/// The default `Options` is every shipped target and is `compile`. A program
/// that wants fewer - a tool that only writes GLSL - names them by id:
///
/// ```zig
/// var module = try shader.compileWith(gpa, source, &log, .{
///     .targets = .of(&.{.glsl_330}),
/// });
/// defer module.deinit();
/// ```
///
/// A target that cannot express the shader - SPIR-V has no recursion, for
/// one - fails the compile with a line in the log naming the target and why,
/// exactly as a mistake in the source would.
pub fn compileWith(
    gpa: Allocator,
    source: []const u8,
    log: *std.Io.Writer,
    options: Options,
) Error!Module {
    var owned: std.heap.ArenaAllocator = .init(gpa);
    errdefer owned.deinit();
    const keep = owned.allocator();
    // The C core allocates through this until the module is freed, so it
    // lives in the module's arena.
    const allocator = try keep.create(Allocator);
    allocator.* = gpa;
    const handle = try run(allocator, source, .{
        .targets = @truncate(options.targets.bits & c.FX_SHADER_ALL_TARGETS),
        .uniform_set = options.binding.uniform_set,
        .texture_set = options.binding.texture_set,
        .debug_names = @intFromBool(options.debug_names),
        .depth_only = @intFromBool(options.depth_only),
    });
    errdefer c.fx_shader_free(handle);
    const m = handle.*;
    // A writer that has run out of room has nothing more to say, and losing
    // a message is not a reason to fail a compile that was already failing.
    log.writeAll(m.log.ptr[0..m.log.len]) catch {};
    if (m.status != c.FX_SHADER_OK) return error.CompileFailed;

    const outputs = try keep.alloc(Output, target.count);
    for (outputs, m.outputs) |*slot, o| slot.* = switch (o.kind) {
        c.FX_SHADER_OUTPUT_TEXT => .{ .text = .{
            .vertex = @as([*:0]const u8, @ptrCast(o.vertex.?))[0..o.vertex_length :0],
            .fragment = @as([*:0]const u8, @ptrCast(o.fragment.?))[0..o.fragment_length :0],
        } },
        c.FX_SHADER_OUTPUT_WORDS => .{ .words = .{
            .vertex = @as([*]const u32, @ptrCast(@alignCast(o.vertex.?)))[0..o.vertex_length],
            .fragment = @as([*]const u32, @ptrCast(@alignCast(o.fragment.?)))[0..o.fragment_length],
        } },
        else => .none,
    };

    const attributes = try keep.alloc(Attribute, m.attribute_count);
    for (attributes, m.attributes[0..m.attribute_count]) |*a, from| a.* = .{
        .name = string(from.name),
        .ty = @fromBackingInt(@intCast(from.type)),
        .location = from.location,
    };
    const blocks = try keep.alloc(Block, m.block_count);
    for (blocks, m.blocks[0..m.block_count]) |*b, from| {
        const fields = try keep.alloc(Field, from.field_count);
        for (fields, from.fields[0..from.field_count]) |*f, field| f.* = .{
            .name = string(field.name),
            .ty = @fromBackingInt(@intCast(field.type)),
            .count = field.count,
            .offset = field.offset,
            .default = if (field.defaults) |d| d[0..field.default_count] else null,
        };
        b.* = .{ .name = string(from.name), .slot = from.slot, .size = from.size, .fields = fields };
    }
    const textures = try keep.alloc(Texture, m.texture_count);
    for (textures, m.textures[0..m.texture_count]) |*t, from| t.* = .{
        .name = string(from.name),
        .slot = from.slot,
        .shadow = from.type == c.FX_SHADER_TEXTURE2D_SHADOW,
        .volume = from.type == c.FX_SHADER_TEXTURE3D,
        .layered = from.type == c.FX_SHADER_TEXTURE2D_ARRAY,
    };

    const none: Sources = .{ .vertex = "", .fragment = "" };
    return .{
        .arena = owned,
        .handle = handle,
        .glsl = if (outputs[0] == .text) outputs[0].text else none,
        .glsl_es = if (outputs[1] == .text) outputs[1].text else none,
        .hlsl = if (outputs[2] == .text) outputs[2].text else none,
        .spirv = if (outputs[3] == .words) outputs[3].words else .{ .vertex = &.{}, .fragment = &.{} },
        .outputs = outputs,
        .binding = options.binding,
        .depth_only = options.depth_only,
        .attributes = attributes,
        .blocks = blocks,
        .textures = textures,
    };
}

/// What is wrong with `source`, each message as data: the source checked
/// and nothing written. In memory from `arena`.
pub fn problems(gpa: Allocator, arena: Allocator, source: []const u8) Allocator.Error![]const service.Problem {
    const handle = run(&gpa, source, .{ .targets = 0, .uniform_set = 0, .texture_set = 1, .debug_names = 0, .depth_only = 0 }) catch |err| switch (err) {
        error.CompileFailed => unreachable,
        error.OutOfMemory => return error.OutOfMemory,
    };
    defer c.fx_shader_free(handle);
    const out = try arena.alloc(service.Problem, handle.problem_count);
    for (out, handle.problems[0..handle.problem_count]) |*p, from| p.* = .{
        .offset = from.offset,
        .line = from.line,
        .column = from.column,
        .message = try arena.dupe(u8, string(from.message)),
    };
    return out;
}

fn string(s: c.fx_shader_string) []const u8 {
    return if (s.len == 0) "" else s.ptr[0..s.len];
}

/// One run of the C core, with `gpa` as its allocator: a module, or why not.
fn run(gpa: *const Allocator, source: []const u8, options: c.fx_shader_options) Error!*const c.fx_shader_module {
    const allocator: c.fx_shader_allocator = .{ .realloc_fn = realloc, .context = @constCast(gpa) };
    var module: ?*const c.fx_shader_module = null;
    return switch (c.fx_shader_compile(source.ptr, source.len, &options, &allocator, &module)) {
        c.FX_SHADER_OK, c.FX_SHADER_COMPILE_FAILED => module.?,
        else => error.OutOfMemory,
    };
}

/// The C core's allocator, made of a Zig one: sixteen-aligned, sized on free.
fn realloc(context: ?*anyopaque, ptr: ?*anyopaque, old_size: usize, new_size: usize) callconv(.c) ?*anyopaque {
    const gpa: *const Allocator = @ptrCast(@alignCast(context.?));
    const alignment: std.mem.Alignment = .@"16";
    if (ptr) |p| {
        const old: [*]u8 = @ptrCast(p);
        if (new_size == 0) {
            gpa.rawFree(old[0..old_size], alignment, @returnAddress());
            return null;
        }
        const grown = gpa.rawAlloc(new_size, alignment, @returnAddress()) orelse return null;
        @memcpy(grown[0..@min(old_size, new_size)], old[0..@min(old_size, new_size)]);
        gpa.rawFree(old[0..old_size], alignment, @returnAddress());
        return grown;
    }
    if (new_size == 0) return null;
    return gpa.rawAlloc(new_size, alignment, @returnAddress());
}

test {
    _ = ast;
    _ = lex;
    _ = glsl;
    _ = service;
    _ = target;
    _ = Module;
    _ = spirv.op;
    _ = @import("compile_test.zig");
    _ = @import("golden_test.zig");
    _ = spirv.check;
    _ = @import("spirv_test.zig");
}
