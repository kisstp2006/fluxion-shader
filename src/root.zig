// SPDX-License-Identifier: MIT OR Apache-2.0

//! Fluxion Shader - one shader, in the language of whichever backend asks.
//!
//! A small shading language, read once and written out as many times as there
//! are targets: as GLSL 3.30 core, as GLSL ES 3.00 and as HLSL for shader
//! model 5.0 - which are what [Fluxion RHI](https://github.com/kisstp2006/fluxion-rhi)'s
//! OpenGL, WebGL and Direct3D backends take - and, when asked for, as SPIR-V
//! for Vulkan, as HLSL for shader model 6.6 and, through DXC, as DXIL for
//! Direct3D 12. Beside them come the numbers a pipeline is described with -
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
//! **The compiler is C.** The lexer, the parser, the checker and the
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
//! **SPIR-V is Vulkan 1.0's, until a shader wants more.** One module per
//! stage, SPIR-V 1.0, capability `Shader`, entry point `main`; a compute, task
//! or mesh stage, a buffer, an image, shared memory, an atomic, a barrier, a
//! wave operation, a table or a ray query makes it SPIR-V 1.5, for Vulkan 1.2,
//! and GLSL refuses it. What `spirv` does with each resource is a pure function of its
//! kind and its slot, and is written down in the C core's `spirv.c`.
//!
//! **It does not have everything.** No arrays outside a uniform block, shared
//! memory and the payload, no struct but a buffer's element, no matrix
//! literals. Most of those are left out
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
pub const Buffer = Module.Buffer;
pub const Image = Module.Image;
pub const Raytree = Module.Raytree;
pub const About = Module.About;
pub const Hint = Module.Hint;
pub const Function = Module.Function;
pub const Parameter = Module.Parameter;
pub const Sources = Module.Sources;
pub const Words = Module.Words;
pub const Binaries = Module.Binaries;
pub const Output = Module.Output;
/// A stage, by number. See `target.Stage`.
pub const Stage = target.Stage;
/// What a writable image holds. See `ast`.
pub const ImageFormat = ast.ImageFormat;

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
        .targets = @truncate(options.targets.bits & ((1 << target.count) - 1)),
        .uniform_set = options.binding.uniform_set,
        .texture_set = options.binding.texture_set,
        .debug_names = @intFromBool(options.debug_names),
        .depth_only = @intFromBool(options.depth_only),
        .describe = @intFromBool(options.describe),
        .library = @intFromBool(options.library),
        .storage_set = options.binding.storage_set,
        .bindless_set = options.binding.bindless_set,
        .dxc_directory = if (options.dxc_directory) |d| d.ptr else null,
        .dxil_cache = null,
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
            .vertex = text(o.vertex, o.vertex_length),
            .fragment = text(o.fragment, o.fragment_length),
            .compute = text(o.compute, o.compute_length),
            .task = text(o.task, o.task_length),
            .mesh = text(o.mesh, o.mesh_length),
        } },
        c.FX_SHADER_OUTPUT_WORDS => .{ .words = .{
            .vertex = words(o.vertex, o.vertex_length),
            .fragment = words(o.fragment, o.fragment_length),
            .compute = words(o.compute, o.compute_length),
            .task = words(o.task, o.task_length),
            .mesh = words(o.mesh, o.mesh_length),
        } },
        c.FX_SHADER_OUTPUT_BYTES => .{ .bytes = .{
            .vertex = bytes(o.vertex, o.vertex_length),
            .fragment = bytes(o.fragment, o.fragment_length),
            .compute = bytes(o.compute, o.compute_length),
            .task = bytes(o.task, o.task_length),
            .mesh = bytes(o.mesh, o.mesh_length),
        } },
        else => .none,
    };

    const attributes = try keep.alloc(Attribute, m.attribute_count);
    for (attributes, m.attributes[0..m.attribute_count]) |*a, from| a.* = .{
        .name = string(from.name),
        .ty = @fromBackingInt(@intCast(from.type)),
        .location = from.location,
        .about = try about(keep, from.about),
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
            .about = try about(keep, field.about),
        };
        b.* = .{ .name = string(from.name), .slot = from.slot, .size = from.size, .fields = fields, .about = try about(keep, from.about) };
    }
    const textures = try keep.alloc(Texture, m.texture_count);
    for (textures, m.textures[0..m.texture_count]) |*t, from| t.* = .{
        .name = string(from.name),
        .slot = from.slot,
        .shadow = from.type == c.FX_SHADER_TEXTURE2D_SHADOW,
        .volume = from.type == c.FX_SHADER_TEXTURE3D,
        .layered = from.type == c.FX_SHADER_TEXTURE2D_ARRAY,
        .bindless = from.bindless != 0,
        .sampler = from.type == c.FX_SHADER_SAMPLER,
        .about = try about(keep, from.about),
    };
    const buffers = try keep.alloc(Buffer, m.buffer_count);
    for (buffers, m.buffers[0..m.buffer_count]) |*b, from| {
        const fields = try keep.alloc(Field, from.field_count);
        if (from.fields) |given| for (fields, given[0..from.field_count]) |*f, field| {
            f.* = .{ .name = string(field.name), .ty = @fromBackingInt(@intCast(field.type)), .count = field.count, .offset = field.offset, .about = try about(keep, field.about) };
        };
        b.* = .{
            .name = string(from.name),
            .slot = from.slot,
            .writable = from.writable != 0,
            .bindless = from.bindless != 0,
            .ty = if (from.struct_name.len == 0) @fromBackingInt(@intCast(from.type)) else null,
            .stride = from.stride,
            .struct_name = string(from.struct_name),
            .fields = fields,
            .about = try about(keep, from.about),
        };
    }
    const images = try keep.alloc(Image, m.image_count);
    for (images, m.images[0..m.image_count]) |*i, from| i.* = .{
        .name = string(from.name),
        .slot = from.slot,
        .ty = @fromBackingInt(@intCast(from.type)),
        .format = @fromBackingInt(@intCast(from.format)),
        .about = try about(keep, from.about),
    };
    const raytrees = try keep.alloc(Raytree, m.raytree_count);
    for (raytrees, m.raytrees[0..m.raytree_count]) |*r, from| r.* = .{ .name = string(from.name), .slot = from.slot, .about = try about(keep, from.about) };
    const functions = try keep.alloc(Function, m.function_count);
    if (m.functions) |given| for (functions, given[0..m.function_count]) |*f, from| {
        const parameters = try keep.alloc(Parameter, from.parameter_count);
        for (parameters, from.parameters[0..from.parameter_count]) |*p, parameter| p.* = .{
            .name = string(parameter.name),
            .ty = @fromBackingInt(@intCast(parameter.type)),
            .about = try about(keep, parameter.about),
        };
        f.* = .{
            .name = string(from.name),
            .returns = @fromBackingInt(@intCast(from.returns)),
            .parameters = parameters,
            .source_offset = from.source_offset,
            .source_length = from.source_length,
            .about = try about(keep, from.about),
        };
    };
    var about_stages: [target.stage_count]About = undefined;
    for (&about_stages, m.about_stages) |*to, from| to.* = try about(keep, from);
    var groups: [target.stage_count][3]u32 = undefined;
    for (&groups, m.groups) |*g, from| g.* = .{ from.x, from.y, from.z };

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
        .buffers = buffers,
        .images = images,
        .raytrees = raytrees,
        .uses_rays = m.features & c.FX_SHADER_FEATURE_RAYS != 0,
        .stage_bits = @intCast(m.stages),
        .groups = groups,
        .mesh = .{
            .vertices = m.mesh_vertices,
            .primitives = m.mesh_primitives,
            .topology = if (m.mesh_topology == c.FX_SHADER_LINES) .lines else .triangles,
        },
        .shared_bytes = m.shared_bytes,
        .payload_bytes = m.payload_bytes,
        .spirv_version = m.spirv_version,
        .colours = @intCast(m.colours),
        .about_stages = about_stages,
        .functions = functions,
    };
}

/// What is wrong with `source`, each message as data: the source checked
/// and nothing written. In memory from `arena`.
pub fn problems(gpa: Allocator, arena: Allocator, source: []const u8) Allocator.Error![]const service.Problem {
    var options = c.fx_shader_default_options();
    options.targets = 0;
    const handle = run(&gpa, source, options) catch |err| switch (err) {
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

/// What is said of a declaration: the C core's words, in lists of this
/// module's.
fn about(keep: Allocator, from: c.fx_shader_about) Allocator.Error!About {
    const hints = try keep.alloc(Hint, from.hint_count);
    if (from.hints) |given| for (hints, given[0..from.hint_count]) |*to, hint| {
        const arguments = try keep.alloc(Hint.Argument, hint.argument_count);
        if (hint.arguments) |told| for (arguments, told[0..hint.argument_count]) |*argument, one| {
            argument.* = .{ .kind = @fromBackingInt(one.kind), .number = one.number, .text = string(one.text), .place = one.place };
        };
        to.* = .{ .name = string(hint.name), .arguments = arguments, .place = hint.place };
    };
    return .{ .hints = hints, .comment = string(from.comment), .place = from.place };
}

fn string(s: c.fx_shader_string) []const u8 {
    return if (s.len == 0) "" else s.ptr[0..s.len];
}

/// One stage of an output, or nothing for a stage the source has not.
fn text(ptr: ?*const anyopaque, len: usize) [:0]const u8 {
    return if (ptr) |p| @as([*:0]const u8, @ptrCast(p))[0..len :0] else "";
}

fn words(ptr: ?*const anyopaque, len: usize) []const u32 {
    return if (ptr) |p| @as([*]const u32, @ptrCast(@alignCast(p)))[0..len] else &.{};
}

fn bytes(ptr: ?*const anyopaque, len: usize) []const u8 {
    return if (ptr) |p| @as([*]const u8, @ptrCast(p))[0..len] else &.{};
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
    _ = @import("stages_test.zig");
}
